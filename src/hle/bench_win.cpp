// The in-game benchmark: a script hook on Neo's entry hook (loader/callhook.h), the route of bench/tour.h or
// bench/flight.h, and the presents timed while a stop (a flight's area) is measured.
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
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include "larp/bench/flight.h"
#include "larp/bench/report.h"
#include "larp/bench/tour.h"
#include "larp/core/base.h"
#include "larp/core/log.h"
#include "larp/loader/callhook.h"
#include "larp/loader/detour.h"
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

// The script camera's director and its calls (a flight route).
constexpr uptr kGetDirector = 0x4ee'7630;
constexpr uptr kCreateCamera = 0x5a7'34c0;
constexpr uptr kCreateBody = kCreateCamera + 0x0f;
constexpr uptr kDestroyCamera = 0x57f'3240;
constexpr uptr kStartRendering = 0x5b7'edc0;
constexpr uptr kStopRendering = 0x18e'dfa0;
constexpr uptr kStopHeldFrom = 0x18e'dde6;
constexpr uptr kSetFocus = 0x275'ff60;
constexpr uptr kClearFocus = 0x588'5500;
constexpr uptr kLockEnter = 0x4b40;
constexpr uptr kLockLeave = 0x4d9'dab0;
constexpr uptr kScriptLock = 0xaad'44e0;
constexpr uptr kRenderState = 0x258;
constexpr u32 kDefaultScriptedCamera = 0x0192'86a9;
// The byte of the pause menu, as hle/vehicle_win.cpp reads them.
constexpr uptr kUiFrontendActive = 0x0984'8c01;
constexpr uptr kUserPause = 0x0abb'e2e0;
constexpr uptr kMenuPause = 0x0abb'e2e1;

struct Site {
  const char* name;
  uptr rva;
  std::span<const u8> head;
};

constexpr std::array<u8, 8> kGetDirectorHead = {0x48, 0x8b, 0x05, 0xb9, 0x76, 0xb1, 0x04, 0xc3};
// `push rsi; push rdi; sub rsp, 28h`, then -1 unless the byte at +0xab7'f998 is 1, then the body at +0x0f.
constexpr std::array<u8, 24> kCreateCameraHead = {0x56, 0x57, 0x48, 0x83, 0xec, 0x28, 0x80, 0x3d, 0xcb, 0xc4, 0x10, 0x05,
                                                  0x01, 0x75, 0x66, 0x48, 0x89, 0xcf, 0x89, 0xd1, 0xba, 0x88, 0xce, 0x12};
constexpr std::array<u8, 24> kDestroyCameraHead = {0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x89, 0xce, 0x89, 0xd1,
                                                   0xe8, 0x8f, 0x77, 0x34, 0xfc, 0x48, 0x85, 0xc0, 0x74, 0x57, 0x48, 0x8d};
constexpr std::array<u8, 24> kStartRenderingHead = {0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xec, 0x20, 0x85, 0xd2,
                                                    0x75, 0x15, 0xc7, 0x81, 0x58, 0x02, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00};
constexpr std::array<u8, 24> kStopRenderingHead = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xec, 0x28,
                                                   0x85, 0xd2, 0x75, 0x17, 0xc7, 0x81, 0x58, 0x02, 0x00, 0x00, 0x03, 0x00};
constexpr std::array<u8, 24> kSetFocusHead = {0xc7, 0x05, 0xb6, 0x6f, 0x3f, 0x08, 0x02, 0x00, 0x00, 0x00, 0xc5, 0xf8,
                                              0x28, 0x01, 0xc5, 0xf8, 0x29, 0x05, 0xba, 0x6f, 0x3f, 0x08, 0xc5, 0xf8};
constexpr std::array<u8, 11> kClearFocusHead = {0xc7, 0x05, 0x16, 0x1a, 0x2d, 0x05, 0x00, 0x00, 0x00, 0x00, 0xc3};
// The recursive lock every native handler takes, named by the `lea` in SET_CAM_ACTIVE's handler.
// Only up to the gs:[58h] read: the loader rewrites the title's thread-local reads, so the bytes after differ.
constexpr std::array<u8, 18> kLockEnterHead = {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48,
                                               0x83, 0xec, 0x28, 0x8b, 0x69, 0x1c, 0x48, 0x8b, 0x19};
constexpr std::array<u8, 24> kLockLeaveHead = {0x48, 0x8b, 0x01, 0xff, 0x49, 0x10, 0x75, 0x2a, 0x49, 0xb8, 0x00, 0x00,
                                               0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0x44, 0x8d, 0x48, 0xff, 0x48, 0x89};
constexpr uptr kLockLea = 0x3cd'64af;
constexpr std::array<u8, 7> kLockLeaHead = {0x48, 0x8d, 0x3d, 0x2a, 0xe0, 0xdf, 0x06};

constexpr std::array<Site, 10> kSites = {{
    {"GetScriptCamDirector", kGetDirector, kGetDirectorHead},
    {"camScriptDirector::CreateCamera", kCreateCamera, kCreateCameraHead},
    {"camScriptDirector::DestroyCamera", kDestroyCamera, kDestroyCameraHead},
    {"camBaseDirector::StartRendering", kStartRendering, kStartRenderingHead},
    {"camBaseDirector::StopRendering", kStopRendering, kStopRenderingHead},
    {"Streaming_SetFocusPosAndVel", kSetFocus, kSetFocusHead},
    {"Streaming_ClearFocus", kClearFocus, kClearFocusHead},
    {"Lock_Enter", kLockEnter, kLockEnterHead},
    {"Lock_Leave", kLockLeave, kLockLeaveHead},
    {"the script lock's lea in SET_CAM_ACTIVE", kLockLea, kLockLeaHead},
}};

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
  kFreezeEntityPosition,
  kSetCamActive,
  kDoesCamExist,
  kSetCamCoord,
  kSetCamRot,
  kSetCamFov,
  kNativeCount,
};

struct NativeEntry {
  Native native;
  const char* name;
  u64 id;
  uptr rva;  // where 1.0.2.1 has its handler
};

// The natives the tour and the flight call.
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
    {kFreezeEntityPosition, "FREEZE_ENTITY_POSITION", 0x294E'68AB'8261'0485, 0x3c0'8a00},
    {kSetCamActive, "SET_CAM_ACTIVE", 0x9EC7'FF37'78D6'A435, 0x3CD'64A0},
    {kDoesCamExist, "DOES_CAM_EXIST", 0x89B0'28FB'EAC5'2BA8, 0x3CD'0250},
    {kSetCamCoord, "SET_CAM_COORD", 0x611B'6219'0611'82BE, 0x3CD'6540},
    {kSetCamRot, "SET_CAM_ROT", 0xF528'78E6'9C20'597E, 0x3CD'67E0},
    {kSetCamFov, "SET_CAM_FOV", 0x7726'2BD6'D899'91A6, 0x3CD'6640},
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

// The script camera's functions, each as 1.0.2.1 has them, and the stop at `kStopHeldFrom` a call of the
// override's to StopRendering.
bool check_sites(uptr base, std::string& why) {
  bool ok = true;
  for (const Site& site : kSites) {
    if (std::memcmp(reinterpret_cast<const void*>(base + site.rva), site.head.data(), site.head.size()) != 0) {
      why += std::format("{}{}: its first bytes at +{:#x} are not 1.0.2.1's", why.empty() ? "" : "; ", site.name, site.rva);
      ok = false;
    }
  }
  const uptr call = base + kStopHeldFrom - 5;
  if (!callhook::is_call_to(std::span<const u8>(reinterpret_cast<const u8*>(call), 5), call, base + kStopRendering)) {
    why += std::format("{}no call to StopRendering ends at +{:#x}", why.empty() ? "" : "; ", kStopHeldFrom);
    ok = false;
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
// While the flight's camera is up, a tick at the first script call of each of the title's script updates (the
// first after kUpdateGapNs without one), not at the first of each frame number. The frame number does not change
// once for each script update: with it, where the card was the limit, the camera kept its place over about one
// presented frame in seven and made twice its step in the next (RTX 5080, 3840x2160; a jitter, plainest under
// frame generation). LARP_BENCHMARK_TICK=frame is the tick by the frame number, to compare.
constexpr u64 kUpdateGapNs = 2'000'000;
std::atomic<u64> g_last_call_ns{0};
std::atomic<bool> g_update_pending{false};
std::atomic<bool> g_by_update{true};
std::atomic<u32> g_fly_ticks{0};
std::atomic<u32> g_fly_same_frame{0};  // of them, at a frame number that already had its tick

// The flight's camera (the script thread's), and the guard on the title's own stop of its rendering.
std::atomic<uptr> g_guarded{0};        // the director whose stop is held back, or 0
std::atomic<uptr> g_stop_original{0};  // StopRendering's displaced prologue + jump back
std::atomic<u32> g_held{0};
std::atomic<u32> g_let_through{0};
uptr g_director = 0;
i32 g_camera = -1;
// `push rsi; push rdi; sub rsp, 28h; jmp r8`: CreateCamera's prologue, then the body in r8 (past its check).
using PastCheck = i32 (*)(uptr director, u32 metadata, uptr body);
PastCheck g_past_check = nullptr;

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
class NativeWorld final : public lb::FlightWorld {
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

  bool begin_camera(const lb::FlightPose& at) override {
    const uptr base = g_base.load(std::memory_order_relaxed);
    const uptr director = reinterpret_cast<uptr (*)()>(base + kGetDirector)();
    if (director < 0x10000) {
      LARP_LOG(Warn, "bench", "benchmark: no script camera director", log_arg("director", director));
      return false;
    }
    locked(base, [&] { g_camera = g_past_check(director, kDefaultScriptedCamera, base + kCreateBody); });
    if (g_camera < 0) {
      LARP_LOG(Warn, "bench", "benchmark: the title made no script camera");
      return false;
    }
    g_director = director;
    call(kSetCamFov, {camera(), bits(lb::kFlightFov)}, 0);
    place(at);
    call(kSetCamActive, {camera(), 1}, 0);
    g_held.store(0, std::memory_order_relaxed);
    g_let_through.store(0, std::memory_order_relaxed);
    g_guarded.store(director, std::memory_order_release);
    rendering(base, true);
    focus(base, at);
    LARP_LOG(Info, "bench", "benchmark: the script camera is flying", log_arg("camera", g_camera));
    return true;
  }
  void place_camera(const lb::FlightPose& at) override {
    place(at);
    focus(g_base.load(std::memory_order_relaxed), at);
  }
  bool camera_exists() override { return (call(kDoesCamExist, {camera()}, 1).v[0] & 0xFFFF'FFFFull) != 0; }
  bool camera_taken() override { return g_director != 0 && rd<u32>(g_director + kRenderState) > 1; }
  void end_camera() override {
    if (g_camera < 0) return;
    const uptr base = g_base.load(std::memory_order_relaxed);
    g_guarded.store(0, std::memory_order_release);
    rendering(base, false);
    locked(base, [&] { reinterpret_cast<void (*)(uptr, i32)>(base + kDestroyCamera)(g_director, g_camera); });
    reinterpret_cast<void (*)()>(base + kClearFocus)();
    LARP_LOG(Info, "bench", "benchmark: the script camera is gone", log_arg("held_stops", g_held.load()),
             log_arg("let_through", g_let_through.load()));
    LARP_LOG(Info, "bench", "benchmark: the flight's ticks",
             log_arg("by", g_by_update.load() ? "script update" : "frame number"),
             log_arg("ticks", g_fly_ticks.exchange(0)),
             log_arg("at_a_frame_number_already_ticked", g_fly_same_frame.exchange(0)));
    g_camera = -1;
    g_director = 0;
  }
  void freeze(lb::Ped ped, bool on) override { call(kFreezeEntityPosition, {ped[0], ped[1], on ? 1u : 0u}, 0); }
  bool menu_open() override {
    const uptr base = g_base.load(std::memory_order_relaxed);
    return rd<u8>(base + kUiFrontendActive) != 0 || rd<u8>(base + kUserPause) != 0 || rd<u8>(base + kMenuPause) != 0;
  }

 private:
  static u64 camera() { return static_cast<u32>(g_camera); }
  // The calls that are not natives take the lock a native's handler takes.
  template <class F>
  static void locked(uptr base, F&& f) {
    reinterpret_cast<void (*)(uptr)>(base + kLockEnter)(base + kScriptLock);
    f();
    reinterpret_cast<void (*)(uptr)>(base + kLockLeave)(base + kScriptLock);
  }
  static void rendering(uptr base, bool on) {
    reinterpret_cast<void (*)(uptr, u32, u8)>(base + (on ? kStartRendering : kStopRendering))(g_director, 0, 1);
  }
  // The position, then the rotation in radians (pitch, roll, heading) in order 2.
  static void place(const lb::FlightPose& at) {
    constexpr f32 kRadians = std::numbers::pi_v<f32> / 180.0f;
    const auto position = vector(at.at);
    call(kSetCamCoord, {camera(), position[0], position[1]}, 0);
    const auto rotation = vector({at.pitch * kRadians, 0.0f, at.heading * kRadians});
    call(kSetCamRot, {camera(), rotation[0], rotation[1], 2, 0}, 0);
  }
  // The streaming follows the camera, as the title's own cameras make it.
  static void focus(uptr base, const lb::FlightPose& at) {
    struct alignas(16) Float4 {
      std::array<f32, 4> v;
    };
    const Float4 position{{at.at[0], at.at[1], at.at[2], 0.0f}};
    const Float4 velocity{{at.velocity[0], at.velocity[1], at.velocity[2], 0.0f}};
    reinterpret_cast<void (*)(const Float4*, const Float4*)>(base + kSetFocus)(&position, &velocity);
  }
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
std::optional<lb::Tour> g_tour;      // the script thread's (g_busy)
std::optional<lb::Flight> g_flight;  // the same, when the route is a flight
Path g_results;
std::string g_route_name;
bool g_flying = false;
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

void finish(bool lost, const std::string& why, const std::vector<bool>& timed_out) {
  g_measuring.store(-1, std::memory_order_release);
  std::vector<lb::StopFrames> frames;
  {
    std::lock_guard held(g_frames_lock);
    frames = g_frames;
  }
  for (usize i = 0; i < frames.size() && i < timed_out.size(); ++i) frames[i].load_timed_out = timed_out[i];
  const i32 layer = g_layer.load(std::memory_order_relaxed);
  g_info.layer = layer == static_cast<i32>(Layer::Rust) ? "rust" : (layer == static_cast<i32>(Layer::Cpp) ? "cpp" : "?");
  if (lost) g_info.lost = why;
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
  if (g_guarded.load(std::memory_order_relaxed) != 0) {
    g_fly_ticks.fetch_add(1, std::memory_order_relaxed);
    if (frame == g_last_frame.load(std::memory_order_relaxed)) g_fly_same_frame.fetch_add(1, std::memory_order_relaxed);
  }
  g_update_pending.store(false, std::memory_order_relaxed);
  g_last_frame.store(frame, std::memory_order_relaxed);
  NativeWorld world;
  const lb::Phase before = g_flying ? g_flight->phase() : g_tour->phase();
  const lb::Step step = g_flying ? g_flight->tick(ped, now_ns() / 1000, world) : g_tour->tick(ped, now_ns() / 1000, world);
  *id = id_was;
  *current = was;
  const lb::Phase after = g_flying ? g_flight->phase() : g_tour->phase();
  const auto stop_name = [](usize i) {
    if (g_flying) return g_flight->label(i);
    return i < g_tour->stops().size() ? g_tour->stops()[i].name : std::string();
  };
  if (after != before) {
    const usize at = g_flying ? g_flight->area() : g_tour->stop();
    LARP_LOG(Info, "bench", "benchmark: phase", log_arg("phase", std::string(lb::phase_name(after))),
             log_arg("stop", at + 1), log_arg("name", stop_name(at)));
  }
  if (step.measure_ended) g_measuring.store(-1, std::memory_order_release);
  if (step.measure_began) {
    {
      std::lock_guard held(g_frames_lock);
      if (g_frames.size() <= *step.measure_began) g_frames.resize(*step.measure_began + 1);
      g_frames[*step.measure_began].name = stop_name(*step.measure_began);
      g_frames[*step.measure_began].present_ns.clear();
    }
    g_measuring.store(static_cast<i32>(*step.measure_began), std::memory_order_release);
  }
  if (step.finished) {
    if (g_flying) {
      finish(after == lb::Phase::Lost, g_flight->lost_why(), g_flight->load_timed_out());
    } else {
      finish(after == lb::Phase::Lost, g_tour->lost_why(), g_tour->load_timed_out());
    }
  }
}

// StopRendering, detoured: while the flight's camera is up, the title's own stop of it (the one its override
// makes when no script renders, returning to kStopHeldFrom) is held back and returns without running
// StopRendering. Any other stop goes on (the flight sees it and ends the run).
void stop_guarded(uptr dir, u32 blend_ms, u8 flag, uptr from) {
  const uptr guarded = g_guarded.load(std::memory_order_acquire);
  if (dir != 0 && dir == guarded) {
    const uptr offset = from - g_base.load(std::memory_order_relaxed);
    if (offset != kStopHeldFrom) {
      g_let_through.fetch_add(1, std::memory_order_relaxed);
      LARP_LOG(Warn, "bench", "camera flight: let through a stop of the script camera",
               log_arg("blend_ms", blend_ms), log_arg("from", std::format("+{:#x}", offset)));
    } else {
      const u32 n = g_held.fetch_add(1, std::memory_order_relaxed) + 1;
      if (n <= 5) {
        LARP_LOG(Warn, "bench", "camera flight: held back the title's stop of the script camera",
                 log_arg("count", n), log_arg("blend_ms", blend_ms), log_arg("from", std::format("+{:#x}", offset)));
      }
      return;
    }
  }
  const uptr original = g_stop_original.load(std::memory_order_acquire);
  reinterpret_cast<void (*)(uptr, u32, u8)>(original)(dir, blend_ms, flag);
}

void script_call_entered(callhook::Regs* r) {
  const uptr base = g_base.load(std::memory_order_acquire);
  if (base == 0) return;
  const u32 frame = rd<u32>(base + kFrameNumber);
  const u64 now = now_ns();
  if (now - g_last_call_ns.exchange(now, std::memory_order_relaxed) > kUpdateGapNs) {
    g_update_pending.store(true, std::memory_order_relaxed);
  }
  const bool by_update = g_by_update.load(std::memory_order_relaxed) && g_guarded.load(std::memory_order_relaxed) != 0;
  if (by_update ? !g_update_pending.load(std::memory_order_relaxed)
                : frame == g_last_frame.load(std::memory_order_relaxed)) {
    return;
  }
  if (g_busy.exchange(true, std::memory_order_acquire)) return;
  const std::optional<lb::Phase> phase = g_flying ? std::optional(g_flight->phase())
                                           : g_tour ? std::optional(g_tour->phase()) : std::nullopt;
  if (phase && *phase != lb::Phase::Done && *phase != lb::Phase::Lost) tick(base, r->rcx, frame);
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

// What a flight needs of the title beyond the script hook: CreateCamera's body entered past its check, and
// the detour on StopRendering.
namespace {
bool place_flight_hooks(uptr base) {
  // Offset 0: push rsi; push rdi; sub rsp, 28h; jmp r8 (CreateCamera's prologue, then body in r8).
  constexpr std::array<u8, 9> kPastCheck = {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x41, 0xFF, 0xE0};
  // Offset 16: mov r9, [rsp]; jmp [rip+0]; dq &stop_guarded (passes caller's return address in r9).
  constexpr usize kStopEntryOffset = 16;
  std::array<u8, 18> stop_entry = {0x4C, 0x8B, 0x0C, 0x24, 0xFF, 0x25, 0, 0, 0, 0};
  const u64 target = reinterpret_cast<uptr>(&stop_guarded);
  std::memcpy(stop_entry.data() + 10, &target, sizeof target);
  void* page = VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  DWORD was = 0;
  if (page == nullptr) {
    LARP_LOG(Warn, "bench", "benchmark: no memory for the camera thunk; no benchmark");
    return false;
  }
  auto* bytes = static_cast<u8*>(page);
  std::memcpy(bytes, kPastCheck.data(), kPastCheck.size());
  std::memcpy(bytes + kStopEntryOffset, stop_entry.data(), stop_entry.size());
  if (!VirtualProtect(page, 0x1000, PAGE_EXECUTE_READ, &was)) {
    VirtualFree(page, 0, MEM_RELEASE);
    LARP_LOG(Warn, "bench", "benchmark: the camera thunk cannot be made executable; no benchmark");
    return false;
  }
  FlushInstructionCache(GetCurrentProcess(), page, 0x1000);
  g_past_check = reinterpret_cast<PastCheck>(page);
  g_base.store(base, std::memory_order_release);
  // kStopRenderingHead's first 12 bytes are whole instructions, no branch, nothing PC-relative.
  const detour::Res<> hooked =
      detour::detour(base + kStopRendering, std::span<const u8>(kStopRenderingHead).first(12), {},
                     reinterpret_cast<uptr>(bytes + kStopEntryOffset), g_stop_original);
  if (!hooked) {
    g_base.store(0, std::memory_order_release);
    LARP_LOG(Warn, "bench", "benchmark: the detour on StopRendering was not placed; no benchmark",
             log_arg("error", static_cast<u32>(hooked.error().code)));
    return false;
  }
  return true;
}
}  // namespace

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
  const bool flying = lb::is_flight(text);
  std::vector<lb::Stop> stops;
  std::vector<lb::FlightArea> areas;
  if (flying) {
    areas = lb::parse_flight(text, &why);
  } else {
    stops = lb::parse_route(text, &why);
  }
  if (stops.empty() && areas.empty()) {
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
  if (flying && !check_sites(base, why)) {
    LARP_LOG(Warn, "bench", "benchmark: the script camera's functions not found as expected; no benchmark",
             log_arg("why", why));
    return;
  }
  for (usize i = 0; i < kNativeCount; ++i) g_handlers[i] = base + rvas[i];
  if (flying && !place_flight_hooks(base)) return;
  u32 spin_ms = lb::kSpinTurnMs;
  if (const char* s = std::getenv("LARP_BENCHMARK_TICK")) {  // NOLINT(concurrency-mt-unsafe)
    g_by_update.store(std::string_view(s) != "frame", std::memory_order_relaxed);
  }
  if (const char* s = std::getenv("LARP_BENCHMARK_SPIN_MS")) {  // NOLINT(concurrency-mt-unsafe)
    const long v = std::strtol(s, nullptr, 10);
    if (v >= 1000 && v <= 120'000) spin_ms = static_cast<u32>(v);
  }
  if (flying) {
    g_flight.emplace(std::move(areas));
    g_flying = true;
    g_frames.resize(g_flight->areas().size());
    for (usize i = 0; i < g_frames.size(); ++i) g_frames[i].name = g_flight->label(i);
  } else {
    g_tour.emplace(std::move(stops), spin_ms);
  }
  g_results = results;
  g_info.started = utc_now();
  g_info.route = g_route_name;
  g_info.kind = flying ? "flight" : "tour";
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
           log_arg("route", g_route_name), log_arg("kind", g_info.kind),
           log_arg("stops", flying ? g_flight->areas().size() : g_tour->stops().size()), log_arg("spin_ms", spin_ms));
}

}  // namespace larp::hle::bench
