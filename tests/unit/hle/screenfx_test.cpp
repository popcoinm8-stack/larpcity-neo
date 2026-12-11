// The vignette switch (larp::hle::screenfx) on a made title image: the code
// and data it touches at the title's own addresses, and nothing else.
#include "check.h"

#include <array>
#include <bit>
#include <cstring>
#include <initializer_list>
#include <string_view>

#include <windows.h>

#include "larp/core/base.h"
#include "larp/hle/screenfx.h"

using namespace larp;
namespace sfx = larp::hle::screenfx;

namespace {

constexpr std::string_view kBuild = "b99f876b74d4a77f03af5f878223b27bd647b5c35a79d5decd9f716504239e93";
constexpr usize kImageSize = 0x0ab5'0000;
constexpr usize kCaller = 0x0162'dda0;  // the function that calls the builder
constexpr usize kSite = 0x0162'dda4;    // its call
constexpr usize kBuilder = 0x0162'ddb0;
constexpr usize kValues = 0x0ab4'8d40;
constexpr usize kValueCount = 0x580;
constexpr usize kTables[2] = {0x0765'9a80, 0x0765'9b90};
constexpr usize kTableSize = 0x110;

using Values = std::array<f32, kValueCount>;
using Table = std::array<u8, kTableSize>;

// What the title's builder saw when it ran.
uptr g_image = 0;
Values g_seen;
std::array<Table, 2> g_seen_tables;
int g_built = 0;

u64 title_builder() {
  std::memcpy(g_seen.data(), reinterpret_cast<const void*>(g_image + kValues), sizeof g_seen);
  for (usize t = 0; t < 2; ++t)
    std::memcpy(g_seen_tables[t].data(), reinterpret_cast<const void*>(g_image + kTables[t]), kTableSize);
  ++g_built;
  return 0x1234'5678'9abc'def0ull;
}

// A title image with the call, the builder, the frame's values and the
// vignettes asked for where the title has them.
struct Image {
  u8* base = nullptr;

  Image() {
    base = static_cast<u8*>(VirtualAlloc(nullptr, kImageSize, MEM_RESERVE, PAGE_READWRITE));
    if (base == nullptr) return;
    VirtualAlloc(base + (kCaller & ~usize{0xfff}), 0x1000, MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    VirtualAlloc(base + kValues, kValueCount * sizeof(f32), MEM_COMMIT, PAGE_READWRITE);
    VirtualAlloc(base + kTables[0], 2 * kTableSize, MEM_COMMIT, PAGE_READWRITE);
    put(kCaller, {0x48, 0x83, 0xEC, 0x28, 0xE8, 0x07, 0, 0, 0, 0x48, 0x83, 0xC4, 0x28, 0xC3});
    put(kBuilder, {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0});  // mov rax, title_builder; jmp rax
    const u64 to = reinterpret_cast<u64>(&title_builder);
    std::memcpy(base + kBuilder + 2, &to, 8);
    for (usize i = 0; i < kValueCount; ++i) values()[i] = static_cast<f32>(i) * 0.25f + 3.0f;
    for (usize t = 0; t < 2; ++t)
      for (usize i = 0; i < kTableSize; ++i) base[kTables[t] + i] = static_cast<u8>(i * 7 + t + 1) | 1;
    g_image = reinterpret_cast<uptr>(base);
    g_built = 0;
  }
  ~Image() {
    if (base != nullptr) VirtualFree(base, 0, MEM_RELEASE);
  }
  Image(const Image&) = delete;
  Image& operator=(const Image&) = delete;

  void put(usize at, std::initializer_list<u8> bytes) { std::memcpy(base + at, bytes.begin(), bytes.size()); }
  f32* values() const { return reinterpret_cast<f32*>(base + kValues); }
  uptr address() const { return reinterpret_cast<uptr>(base); }
  Values values_now() const {
    Values v;
    std::memcpy(v.data(), values(), sizeof v);
    return v;
  }
  Table table_now(usize t) const {
    Table v;
    std::memcpy(v.data(), base + kTables[t], kTableSize);
    return v;
  }
  std::array<u8, 5> site() const {
    std::array<u8, 5> b;
    std::memcpy(b.data(), base + kSite, 5);
    return b;
  }
  // The title's frame: it builds its post-processing settings.
  u64 frame() const { return reinterpret_cast<u64 (*)()>(base + kCaller)(); }
};

// The value that leaves the vignette out, for a variable that has one.
bool neutral(usize index, f32& to) {
  const auto in = [index](usize first, usize count) { return index >= first && index < first + count; };
  if (index == 0x2e5) {
    to = 0.0f;
    return true;
  }
  to = 1.0f;
  return in(0x2af, 9) || in(0x2bb, 6) || in(0x2c5, 9) || in(0x2d1, 6);
}

}  // namespace

TEST(screenfx_the_title_builds_its_frame_without_the_vignettes_values) {
  const Image image;
  REQUIRE(image.base != nullptr);
  const Values before = image.values_now();
  sfx::install(kBuild, image.address());
  image.frame();
  REQUIRE(g_built == 1);
  usize changed = 0;
  for (usize i = 0; i < kValueCount; ++i) {
    f32 to = 0.0f;
    const f32 want = neutral(i, to) ? to : before[i];
    CHECK(std::bit_cast<u32>(g_seen[i]) == std::bit_cast<u32>(want));
    changed += g_seen[i] != before[i] ? 1 : 0;
  }
  CHECK(changed == 31);
}

TEST(screenfx_the_title_builds_its_frame_with_no_vignette_asked_for) {
  const Image image;
  REQUIRE(image.base != nullptr);
  const Table before[2] = {image.table_now(0), image.table_now(1)};
  sfx::install(kBuild, image.address());
  image.frame();
  REQUIRE(g_built == 1);
  for (usize t = 0; t < 2; ++t) {
    for (usize i = 0; i < kTableSize; ++i) {
      // Four entries of 0x40 from +0x10: enabled (+0x18, 8 bytes), strength (+0x30, 4).
      const usize in_entry = i >= 0x10 ? (i - 0x10) % 0x40 : 0;
      const bool dropped = i >= 0x10 && ((in_entry >= 0x18 && in_entry < 0x20) || (in_entry >= 0x30 && in_entry < 0x34));
      CHECK(g_seen_tables[t][i] == (dropped ? 0 : before[t][i]));
    }
  }
}

TEST(screenfx_the_title_has_its_own_values_back_after_each_frame) {
  const Image image;
  REQUIRE(image.base != nullptr);
  const Values before = image.values_now();
  const Table tables[2] = {image.table_now(0), image.table_now(1)};
  sfx::install(kBuild, image.address());
  for (int frame = 1; frame <= 3; ++frame) {
    image.frame();
    CHECK(g_built == frame);
    CHECK(image.values_now() == before);
    CHECK(image.table_now(0) == tables[0]);
    CHECK(image.table_now(1) == tables[1]);
  }
}

TEST(screenfx_the_title_gets_what_its_builder_returned) {
  const Image image;
  REQUIRE(image.base != nullptr);
  sfx::install(kBuild, image.address());
  CHECK(image.frame() == 0x1234'5678'9abc'def0ull);
}

TEST(screenfx_another_build_of_the_title_is_left_alone) {
  const Image image;
  REQUIRE(image.base != nullptr);
  const std::array<u8, 5> before = image.site();
  sfx::install("0123456789abcdef", image.address());
  CHECK(image.site() == before);
}

TEST(screenfx_a_site_that_is_not_that_call_is_left_alone) {
  Image image;
  REQUIRE(image.base != nullptr);
  image.put(kSite, {0xE8, 0x08, 0, 0, 0});
  const std::array<u8, 5> before = image.site();
  sfx::install(kBuild, image.address());
  CHECK(image.site() == before);
}

TEST(screenfx_the_vignette_goes_only_when_its_switch_says_off) {
  for (const char* off : {"off", "OFF", "0", "false", "no", " off "}) CHECK(sfx::vignette_off(off));
  for (const char* on : {"on", "1", "default", "", "offf"}) CHECK(!sfx::vignette_off(on));
}
