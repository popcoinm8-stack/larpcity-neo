// The vignette left out (screenfx.h), after larp-hle screenfx.rs.
#include "larp/hle/screenfx.h"

#include <array>
#include <atomic>
#include <cstring>
#include <string>

#include "larp/core/log.h"
#include "larp/loader/callhook.h"

namespace larp::hle::screenfx {

namespace {

// The first 16 hex digits of build 1.0.2.1's BLAKE3 hash.
constexpr std::string_view kBuild_1_0_2_1 = "b99f876b74d4a77f";

// `0x14162dda4: call 0x14162ddb0`, the post-processing settings built.
constexpr usize kBuildCallSite = 0x0162'dda4;
constexpr usize kBuilder = 0x0162'ddb0;
// The frame's values, one f32 a variable, by the variable's index in the
// title's table of them (0x1465d9a20).
constexpr usize kValues = 0x0ab4'8d40;
// The vignettes asked for: two tables, each four entries of 0x40 bytes from
// +0x10; an entry's enabled is at +0x18, its strength at +0x30.
constexpr std::array<usize, 2> kVignetteTables = {0x0765'9a80, 0x0765'9b90};
constexpr usize kEntries = 4;

// Variables: the first index, how many, the value that does nothing.
struct Neutral {
  usize first;
  usize count;
  f32 to;
};

constexpr std::array<Neutral, 5> kVignette = {{
    {0x2e5, 1, 0.0f},  // postfx_vignette_intensity
    // The screen gradient from top to bottom: its colours, their factors;
    // white, its default.
    {0x2af, 9, 1.0f},
    {0x2bb, 6, 1.0f},
    // And from side to side.
    {0x2c5, 9, 1.0f},
    {0x2d1, 6, 1.0f},
}};

constexpr usize kVariables = [] {
  usize n = 0;
  for (const Neutral& v : kVignette) n += v.count;
  return n;
}();

struct Entry {
  u64 enabled;
  f32 strength;
};

// While the builder runs on this thread: what to put back as it returns.
struct UnderWay {
  // Where the builder returns to; 0 while none runs.
  u64 back;
  std::array<f32, kVariables> values;
  std::array<std::array<Entry, kEntries>, kVignetteTables.size()> entries;
};

constinit thread_local UnderWay t_under_way{};

std::atomic<uptr> g_base{0};
std::atomic<uptr> g_return_stub{0};

f32* value_at(uptr base, usize index) noexcept { return reinterpret_cast<f32*>(base + kValues) + index; }

u8* entry_at(uptr base, usize table, usize entry) noexcept {
  return reinterpret_cast<u8*>(base + kVignetteTables[table] + 0x10 + entry * 0x40);
}

// Before the builder: the values that do nothing in the title's place, and
// its return taken.
void building(callhook::Regs* regs) {
  UnderWay& w = t_under_way;
  const uptr base = g_base.load(std::memory_order_acquire);
  const uptr stub = g_return_stub.load(std::memory_order_acquire);
  if (base == 0 || stub == 0 || w.back != 0) return;
  usize n = 0;
  for (const Neutral& v : kVignette) {
    for (usize i = v.first; i < v.first + v.count; ++i) {
      f32* const at = value_at(base, i);
      w.values[n++] = *at;
      *at = v.to;
    }
  }
  for (usize t = 0; t < kVignetteTables.size(); ++t) {
    for (usize e = 0; e < kEntries; ++e) {
      u8* const at = entry_at(base, t, e);
      Entry& was = w.entries[t][e];
      std::memcpy(&was.enabled, at + 0x18, sizeof was.enabled);
      std::memcpy(&was.strength, at + 0x30, sizeof was.strength);
      std::memset(at + 0x18, 0, sizeof was.enabled);
      std::memset(at + 0x30, 0, sizeof was.strength);
    }
  }
  w.back = regs->ret;
  regs->ret = stub;
}

// The builder returned: the title's values back, and on to its caller.
void built(u64 /*rax*/, u64* back_to) {
  UnderWay& w = t_under_way;
  const uptr base = g_base.load(std::memory_order_acquire);
  usize n = 0;
  for (const Neutral& v : kVignette)
    for (usize i = v.first; i < v.first + v.count; ++i) *value_at(base, i) = w.values[n++];
  for (usize t = 0; t < kVignetteTables.size(); ++t) {
    for (usize e = 0; e < kEntries; ++e) {
      u8* const at = entry_at(base, t, e);
      const Entry& was = w.entries[t][e];
      std::memcpy(at + 0x18, &was.enabled, sizeof was.enabled);
      std::memcpy(at + 0x30, &was.strength, sizeof was.strength);
    }
  }
  *back_to = w.back;
  w.back = 0;
}

}  // namespace

bool vignette_off(std::string_view value) noexcept {
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
  while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
  for (const std::string_view off : {std::string_view("off"), std::string_view("0"), std::string_view("false"),
                                     std::string_view("no")}) {
    if (value.size() != off.size()) continue;
    bool same = true;
    for (usize i = 0; i < off.size(); ++i) {
      const char c = value[i] >= 'A' && value[i] <= 'Z' ? static_cast<char>(value[i] - 'A' + 'a') : value[i];
      same = same && c == off[i];
    }
    if (same) return true;
  }
  return false;
}

void install(std::string_view blake3_hex, uptr base) noexcept {
  if (!blake3_hex.starts_with(kBuild_1_0_2_1)) {
    LARP_LOG(Warn, "screenfx", "vignette: not for this build of the title, it stays as the title draws it");
    return;
  }
  const Result<uptr> stub = callhook::after_stub(built);
  if (!stub) {
    LARP_LOG(Warn, "screenfx", "vignette: no return stub, it stays as the title draws it",
             log_arg("error", errc_text(stub.error().code)));
    return;
  }
  g_return_stub.store(*stub, std::memory_order_release);
  g_base.store(base, std::memory_order_release);
  // The caller's promise; `redirect_call` checks the call is there first.
  if (const Result<void> r = callhook::redirect_call(base + kBuildCallSite, base + kBuilder, building); !r) {
    g_base.store(0, std::memory_order_release);
    LARP_LOG(Warn, "screenfx", "vignette: not hooked, it stays as the title draws it",
             log_arg("error", errc_text(r.error().code)));
    return;
  }
  LARP_LOG(Info, "screenfx", "vignette: left out (LARP_VIGNETTE)");
}

}  // namespace larp::hle::screenfx
