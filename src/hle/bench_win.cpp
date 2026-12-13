// The in-game benchmark: a script hook on Neo's entry hook (loader/callhook.h), the route of bench/tour.h, and
// the presents timed while a stop is measured.
// Derived from PengVIn (GPL-3.0-or-later).
#include "larp/hle/bench.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "larp/bench/report.h"
#include "larp/bench/tour.h"
#include "larp/core/base.h"
#include "larp/core/log.h"
#include "larp/loader/callhook.h"
#include "larp/loader/tls.h"

#include <intrin.h>
#include <windows.h>

namespace larp::hle::bench {

namespace {

namespace lb = larp::bench;

// ---- the title 1.0.2.1 ----
constexpr u32 kTimestamp = 1'794'606'036;
constexpr uptr kScriptCall = 0x3de'1f10;
constexpr std::array<u8, 14> kScriptCallHead = {0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56,
                                                0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x30};
constexpr uptr kFrameNumber = 0xa94'37ac;
constexpr uptr kPlayerPed = 0xab5'6e38;
constexpr uptr kTlsScriptThread = 0x1478;
constexpr uptr kTlsScriptId = 0xf38;
constexpr uptr kTlsVmReady = 0xf48;
constexpr uptr kThreadInstance = 0x8;
constexpr uptr kThreadCalls = 0x60;
constexpr uptr kInstanceId = 0x348;

enum Native : u8 {
  kPlayerPedId,
  kGetEntityCoords,
  kRequestCollisionAtCoord,
  kHasCollisionLoadedAroundEntity,
  kSetMaxWantedLevel,
  kSetEntityInvincible,
  kStartPlayerTeleport,
  kIsPlayerTeleportActive,
  kStopPlayerTeleport,
  kSetClockTime,
  kSetCamRelative,
  kSetWeatherType,
  kNativeCount,
};

struct NativeEntry {
  Native native;
  const char* name;
  u64 id;
  uptr rva;  // where 1.0.2.1 has its handler
};

// The natives the tour calls.
constexpr std::array<NativeEntry, kNativeCount> kNatives = {{
    {kPlayerPedId, "PLAYER_PED_ID", 0x6471'F11F'F69D'8A77, 0x450'4480},
    {kGetEntityCoords, "GET_ENTITY_COORDS", 0x6C66'0BB2'5792'A0F9, 0x3c0'9d00},
    {kRequestCollisionAtCoord, "REQUEST_COLLISION_AT_COORD", 0x9D5F'CC36'F5C8'DF0E, 0x446'9e80},
    {kHasCollisionLoadedAroundEntity, "HAS_COLLISION_LOADED_AROUND_ENTITY", 0xAD46'30A3'414E'9FF6, 0x3c0'ce60},
    {kSetMaxWantedLevel, "SET_MAX_WANTED_LEVEL", 0x11DC'91E6'D75B'42D3, 0x3e9'0b70},
    {kSetEntityInvincible, "SET_ENTITY_INVINCIBLE", 0x3BD9'0347'5A3C'78C9, 0x3c1'4370},
    {kStartPlayerTeleport, "START_PLAYER_TELEPORT", 0xA122'59A4'2077'DD3A, 0x450'9330},
    {kIsPlayerTeleportActive, "IS_PLAYER_TELEPORT_ACTIVE", 0x787C'014A'F7A1'1514, 0x450'3460},
    {kStopPlayerTeleport, "STOP_PLAYER_TELEPORT", 0xB99F'E417'F7A7'479E, 0x450'93d0},
    {kSetClockTime, "SET_CLOCK_TIME", 0x04D2'1127'C5AD'3A60, 0x3cd'69a0},
    {kSetCamRelative, "_0x9DE5429C2D9AB686 (camera heading, pitch)", 0x9DE5'429C'2D9A'B686, 0x3CC'DBD0},
    {kSetWeatherType, "SET_WEATHER_TYPE", 0x01F6'A4A5'A6E8'B0E5, 0x3E9'20D0},
}};

template <class T>
T rd(uptr at) noexcept {
  T v;
  std::memcpy(&v, reinterpret_cast<const void*>(at), sizeof v);
  return v;
}

struct Section {
  uptr rva = 0;
  usize size = 0;
};

std::optional<Section> section(uptr base, std::string_view name) {
  const uptr nt = base + rd<u32>(base + 0x3c);
  const u16 count = rd<u16>(nt + 6);
  const u16 optional = rd<u16>(nt + 20);
  const uptr first = nt + 24 + optional;
  for (u16 i = 0; i < count; ++i) {
    const uptr s = first + static_cast<uptr>(i) * 40;
    char n[9] = {};
    std::memcpy(n, reinterpret_cast<const void*>(s), 8);
    if (std::string_view(n) == name) return Section{rd<u32>(s + 12), rd<u32>(s + 8)};
  }
  return std::nullopt;
}

// A native handler starts `cmp dword [rcx+10h], 0`, maybe `mov r, rcx`, then a `js` to the `mov rax, [r]`
// three bytes before the `mov rcx, id`.
bool handler_shape(uptr base, uptr start, uptr site) {
  const auto head = [&](usize k) { return rd<u8>(base + start + k); };
  for (usize k = 0; k < 24; ++k) {
    if (head(k) != 0x83 || head(k + 1) != 0x79 || head(k + 2) != 0x10 || head(k + 3) != 0x00) continue;
    const usize j = head(k + 4) == 0x48 && head(k + 5) == 0x89 && (head(k + 6) & 0xF8) == 0xC8 ? k + 7 : k + 4;
    uptr target = 0;
    if (head(j) == 0x78) {
      target = start + j + 2 + static_cast<uptr>(static_cast<iptr>(static_cast<i8>(head(j + 1))));
    } else if (head(j) == 0x0F && head(j + 1) == 0x88) {
      const i32 rel = rd<i32>(base + start + j + 2);
      target = start + j + 6 + static_cast<uptr>(static_cast<iptr>(rel));
    } else {
      continue;
    }
    if (target + 3 == site && rd<u8>(base + target) == 0x48 && rd<u8>(base + target + 1) == 0x8B) return true;
  }
  return false;
}

// The id counts when `48 B9 <id>` is in .text once, in a .pdata function that starts
// as a native's handler. Fills `rvas` (0 where not found) and names what failed.
bool find_handlers(uptr base, std::array<uptr, kNativeCount>& rvas, std::string& why) {
  const auto text = section(base, ".text");
  const auto pdata = section(base, ".pdata");
  if (!text || !pdata) {
    why = "no .text or .pdata section";
    return false;
  }
  std::vector<std::pair<u32, u32>> functions;
  for (usize i = 0; i + 12 <= pdata->size; i += 12) {
    const u32 b = rd<u32>(base + pdata->rva + i);
    const u32 e = rd<u32>(base + pdata->rva + i + 4);
    if (b != 0 && e > b) functions.emplace_back(b, e);
  }
  std::ranges::sort(functions);
  std::array<std::vector<uptr>, kNativeCount> hits;
  const u8* code = reinterpret_cast<const u8*>(base + text->rva);
  for (usize i = 0; i + 10 <= text->size;) {
    const void* p = std::memchr(code + i, 0x48, text->size - 9 - i);
    if (p == nullptr) break;
    i = static_cast<usize>(static_cast<const u8*>(p) - code);
    if (code[i + 1] == 0xB9) {
      u64 value;
      std::memcpy(&value, code + i + 2, 8);
      for (const NativeEntry& n : kNatives)
        if (n.id == value) hits[n.native].push_back(text->rva + i);
    }
    ++i;
  }
  bool ok = true;
  for (const NativeEntry& n : kNatives) {
    const auto fail = [&](std::string w) {
      why += std::format("{}{}: {}", why.empty() ? "" : "; ", n.name, w);
      ok = false;
    };
    if (hits[n.native].size() != 1) {
      fail(std::format("`mov rcx, id` found {} times, not once", hits[n.native].size()));
      continue;
    }
    const uptr site = hits[n.native][0];
    auto at = std::ranges::upper_bound(functions, site, {}, [](const auto& f) { return static_cast<uptr>(f.first); });
    if (at == functions.begin() || site >= (at - 1)->second) {
      fail("in no function of .pdata");
      continue;
    }
    const uptr start = (at - 1)->first;
    if (!handler_shape(base, start, site)) {
      fail(std::format("its function +{:#x} does not start as a native's handler", start));
      continue;
    }
    if (start != n.rva) {
      fail(std::format("found at +{:#x}, 1.0.2.1 has it at +{:#x}", start, n.rva));
      continue;
    }
    rvas[n.native] = start;
  }
  return ok;
}

// The handler's one argument.
struct Context {
  u64* args;
  u64* ret;
  i32 argc;
  u32 retc;
};
struct alignas(16) Cells {
  std::array<u64, 16> v{};
};

std::atomic<uptr> g_base{0};
std::array<uptr, kNativeCount> g_handlers{};
std::atomic<u32> g_last_frame{0};
std::atomic<bool> g_busy{false};
std::atomic<u32> g_ticks{0};

Cells call(Native native, std::initializer_list<u64> args, u32 retc) {
  Cells in;
  Cells out;
  usize k = 0;
  for (const u64 a : args) in.v[k++] = a;
  Context c{in.v.data(), retc == 0 ? nullptr : out.v.data(), static_cast<i32>(k), retc};
  using Handler = void (*)(Context*);
  reinterpret_cast<Handler>(g_handlers[native])(&c);
  return out;
}

std::array<u64, 2> vector(std::array<f32, 3> at) {
  return {static_cast<u64>(std::bit_cast<u32>(at[0])) | static_cast<u64>(std::bit_cast<u32>(at[1])) << 32,
          std::bit_cast<u32>(at[2])};
}

u64 bits(f32 v) { return std::bit_cast<u32>(v); }

// Each native's arguments and returns.
class NativeWorld final : public lb::World {
 public:
  lb::Ped player() override {
    const Cells r = call(kPlayerPedId, {}, 2);
    return {r.v[0], r.v[1]};
  }
  std::array<f32, 3> coords(lb::Ped ped) override {
    const Cells r = call(kGetEntityCoords, {ped[0], ped[1], 1}, 2);
    return {std::bit_cast<f32>(static_cast<u32>(r.v[0])), std::bit_cast<f32>(static_cast<u32>(r.v[0] >> 32)),
            std::bit_cast<f32>(static_cast<u32>(r.v[1]))};
  }
  void request_collision(std::array<f32, 3> at) override {
    const auto v = vector(at);
    call(kRequestCollisionAtCoord, {v[0], v[1]}, 0);
  }
  bool collision_loaded() override {
    const lb::Ped ped = player();
    return (call(kHasCollisionLoadedAroundEntity, {ped[0], ped[1]}, 1).v[0] & 0xFF) != 0;
  }
  void max_wanted_level(i32 level) override { call(kSetMaxWantedLevel, {static_cast<u32>(level)}, 0); }
  void invincible(lb::Ped ped, bool on) override { call(kSetEntityInvincible, {ped[0], ped[1], on ? 1u : 0u}, 0); }
  // The player byte (0) at +0, the vector at +8, the heading at +18h, five flag dwords.
  void start_teleport(std::array<f32, 3> at, f32 radians) override {
    const auto v = vector(at);
    call(kStartPlayerTeleport, {0, v[0], v[1], bits(radians), 0, 0, 0, 0, 0}, 0);
  }
  bool teleport_active() override { return (call(kIsPlayerTeleportActive, {}, 1).v[0] & 0xFF) != 0; }
  void stop_teleport() override { call(kStopPlayerTeleport, {}, 0); }
  void set_clock(u32 h, u32 m) override { call(kSetClockTime, {h, m, 0, 0}, 0); }
  void set_weather(u32 name) override { call(kSetWeatherType, {name, 1, 1, 0, 0, 0, 0}, 0); }
  void cam_relative(f32 heading, f32 pitch) override { call(kSetCamRelative, {bits(heading), bits(pitch), 0}, 0); }
};

// ---- the run ----
u64 now_ns() noexcept {
  static const i64 freq = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return f.QuadPart;
  }();
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  return static_cast<u64>(static_cast<f64>(c.QuadPart) * 1e9 / static_cast<f64>(freq));
}

std::mutex g_frames_lock;
std::vector<lb::StopFrames> g_frames;  // under g_frames_lock
std::atomic<i32> g_measuring{-1};      // the stop being measured, or -1
std::atomic<i32> g_layer{-1};
std::optional<lb::Tour> g_tour;  // the script thread's (g_busy)
Path g_results;
std::string g_route_name;
lb::RunInfo g_info;

std::string utc_now() {
  SYSTEMTIME t;
  GetSystemTime(&t);
  return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}Z", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
}

std::string env_or(const char* name, const char* fallback) {
  const char* v = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): read at install, before title threads
  return v != nullptr ? v : fallback;
}

void finish(const lb::Tour& tour) {
  g_measuring.store(-1, std::memory_order_release);
  std::vector<lb::StopFrames> frames;
  {
    std::lock_guard held(g_frames_lock);
    frames = g_frames;
  }
  for (usize i = 0; i < frames.size() && i < tour.load_timed_out().size(); ++i)
    frames[i].load_timed_out = tour.load_timed_out()[i];
  const i32 layer = g_layer.load(std::memory_order_relaxed);
  g_info.layer = layer == static_cast<i32>(Layer::Rust) ? "rust" : (layer == static_cast<i32>(Layer::Cpp) ? "cpp" : "?");
  if (tour.phase() == lb::Phase::Lost) g_info.lost = tour.lost_why();
  const lb::RunResult result = lb::evaluate(frames);
  const std::string json = lb::report_json(g_info, result);
  std::error_code ec;
  const Path dir = g_results / "benchmarks";
  std::filesystem::create_directories(dir, ec);
  std::string stamp = g_info.started;
  for (char& c : stamp)
    if (c == ':') c = '-';
  const Path file = dir / std::format("{}-{}.json", stamp, g_info.layer);
  bool written = false;
  if (std::FILE* f = _wfopen(file.c_str(), L"wb")) {
    written = std::fwrite(json.data(), 1, json.size(), f) == json.size();
    written = std::fclose(f) == 0 && written;
  }
  LARP_LOG(Info, "bench", "benchmark: run over", log_arg("layer", g_info.layer),
           log_arg("complete", g_info.lost ? "no" : "yes"), log_arg("result", lb::summary_line(result)),
           log_arg("file", written ? file.string() : std::string("NOT WRITTEN")));
  for (const lb::StopResult& s : result.stops) {
    LARP_LOG(Info, "bench", "benchmark: stop", log_arg("name", s.name),
             log_arg("result", s.summary ? std::format("{:.1f} fps mean, median {:.2f} ms, {} hitches{}",
                                                       s.summary->mean_fps, s.summary->median_frame_ms, s.hitches,
                                                       s.load_timed_out ? " (load wait ran out)" : "")
                                         : std::string("no frames")));
  }
  if (g_info.lost) LARP_LOG(Warn, "bench", "benchmark: the route ended early", log_arg("why", *g_info.lost));
}

// On a new title frame, at an outermost script call on a thread whose VM is
// ready, our natives run as that script thread (the TLS's current thread and script id set, then put back).
void tick(uptr base, uptr thread, u32 frame) {
  const auto index = tls::title_tls_index();
  if (!index) return;
  const uptr array = static_cast<uptr>(__readgsqword(0x58));
  if (array == 0) return;
  const uptr block = rd<uptr>(array + static_cast<uptr>(*index) * 8);
  if (block == 0 || thread == 0 || rd<u8>(block + kTlsVmReady) == 0) return;
  auto* current = reinterpret_cast<uptr*>(block + kTlsScriptThread);
  const uptr was = *current;
  const auto running = [](uptr t) { return t != 0 && rd<u32>(t + kThreadCalls) != 0; };
  if (running(thread) || running(was)) return;
  const uptr instance = rd<uptr>(thread + kThreadInstance);
  if (instance == 0) return;
  const u32 thread_id = rd<u32>(instance + kInstanceId);
  const bool ped = rd<uptr>(base + kPlayerPed) != 0;
  auto* id = reinterpret_cast<u32*>(block + kTlsScriptId);
  const u32 id_was = *id;
  if (g_ticks.fetch_add(1, std::memory_order_relaxed) == 0) {
    LARP_LOG(Info, "bench", "benchmark: first script tick", log_arg("frame", frame));
  }
  *current = thread;
  *id = thread_id;
  g_last_frame.store(frame, std::memory_order_relaxed);
  NativeWorld world;
  const lb::Phase before = g_tour->phase();
  const lb::Step step = g_tour->tick(ped, now_ns() / 1000, world);
  *id = id_was;
  *current = was;
  if (g_tour->phase() != before) {
    LARP_LOG(Info, "bench", "benchmark: phase", log_arg("phase", std::string(lb::phase_name(g_tour->phase()))),
             log_arg("stop", g_tour->stop() + 1),
             log_arg("name", g_tour->stop() < g_tour->stops().size() ? g_tour->stops()[g_tour->stop()].name : ""));
  }
  if (step.measure_began) {
    {
      std::lock_guard held(g_frames_lock);
      if (g_frames.size() <= *step.measure_began) g_frames.resize(*step.measure_began + 1);
      g_frames[*step.measure_began].name = g_tour->stops()[*step.measure_began].name;
      g_frames[*step.measure_began].present_ns.clear();
    }
    g_measuring.store(static_cast<i32>(*step.measure_began), std::memory_order_release);
  }
  if (step.measure_ended) g_measuring.store(-1, std::memory_order_release);
  if (step.finished) finish(*g_tour);
}

void script_call_entered(callhook::Regs* r) {
  const uptr base = g_base.load(std::memory_order_acquire);
  if (base == 0) return;
  const u32 frame = rd<u32>(base + kFrameNumber);
  if (frame == g_last_frame.load(std::memory_order_relaxed)) return;
  if (g_busy.exchange(true, std::memory_order_acquire)) return;
  if (g_tour && g_tour->phase() != lb::Phase::Done && g_tour->phase() != lb::Phase::Lost) tick(base, r->rcx, frame);
  g_busy.store(false, std::memory_order_release);
}

}  // namespace

void presented(Layer layer) noexcept {
  g_layer.store(static_cast<i32>(layer), std::memory_order_relaxed);
  const i32 stop = g_measuring.load(std::memory_order_acquire);
  if (stop < 0) return;
  const u64 at = now_ns();
  std::lock_guard held(g_frames_lock);
  if (static_cast<usize>(stop) < g_frames.size()) g_frames[static_cast<usize>(stop)].present_ns.push_back(at);
}

void install(uptr base, const Path& results) noexcept {
  const std::string asked = env_or("LARP_BENCHMARK", "");
  if (asked.empty() || asked == "0" || asked == "off") return;
  std::string text;
  if (asked == "1" || asked == "on" || asked == "tour") {
    text = std::string(lb::builtin_tour());
    g_route_name = "tour";
  } else {
    std::FILE* f = std::fopen(asked.c_str(), "rb");
    if (f == nullptr) {
      LARP_LOG(Warn, "bench", "benchmark: the route file cannot be read; no benchmark", log_arg("route", asked));
      return;
    }
    char buf[4096];
    for (usize n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) text.append(buf, n);
    std::fclose(f);
    g_route_name = asked;
  }
  std::string why;
  std::vector<lb::Stop> stops = lb::parse_route(text, &why);
  if (stops.empty()) {
    LARP_LOG(Warn, "bench", "benchmark: the route does not parse; no benchmark", log_arg("why", why));
    return;
  }
  // The title 1.0.2.1 only: its header's timestamp and the script call's first bytes.
  const uptr nt = base + rd<u32>(base + 0x3c);
  if (rd<u32>(nt + 8) != kTimestamp) {
    LARP_LOG(Warn, "bench", "benchmark: not the title 1.0.2.1; no benchmark", log_arg("timestamp", rd<u32>(nt + 8)));
    return;
  }
  std::array<uptr, kNativeCount> rvas{};
  if (!find_handlers(base, rvas, why)) {
    LARP_LOG(Warn, "bench", "benchmark: natives not found as expected; no benchmark", log_arg("why", why));
    return;
  }
  for (usize i = 0; i < kNativeCount; ++i) g_handlers[i] = base + rvas[i];
  u32 spin_ms = lb::kSpinTurnMs;
  if (const char* s = std::getenv("LARP_BENCHMARK_SPIN_MS")) {  // NOLINT(concurrency-mt-unsafe)
    const long v = std::strtol(s, nullptr, 10);
    if (v >= 1000 && v <= 120'000) spin_ms = static_cast<u32>(v);
  }
  g_tour.emplace(std::move(stops), spin_ms);
  g_results = results;
  g_info.started = utc_now();
  g_info.route = g_route_name;
  g_info.build = std::string("larp-neo ") + __DATE__ + " " + __TIME__;
  g_info.settings = std::format(
      "resolution={} upscaler={} upscaler_scale={} frame_rate={} frame_generation={} fsr_auto_exposure={}",
      env_or("LARP_RESOLUTION", "default"), env_or("LARP_UPSCALER", "default"),
      env_or("LARP_UPSCALER_SCALE", "default"), env_or("LARP_FRAME_RATE", "default"),
      env_or("LARP_FRAME_GENERATION", "default"), env_or("LARP_FSR_AUTO_EXPOSURE", "default"));
  g_base.store(base, std::memory_order_release);
  const Result<void> hooked = callhook::hook_entry(base + kScriptCall, kScriptCallHead, &script_call_entered);
  if (!hooked) {
    g_base.store(0, std::memory_order_release);
    LARP_LOG(Warn, "bench", "benchmark: the script hook was not placed; no benchmark",
             log_arg("error", errc_text(hooked.error().code)));
    return;
  }
  LARP_LOG(Info, "bench", "benchmark: script hook placed; the route starts once the player is in the world",
           log_arg("route", g_route_name), log_arg("stops", g_tour->stops().size()), log_arg("spin_ms", spin_ms));
}

}  // namespace larp::hle::bench
