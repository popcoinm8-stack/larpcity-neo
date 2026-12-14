// The benchmark's route: seven stops, each reached
// with the engine's own teleport, then a wait until the place has loaded, then one full turn of the camera.
// Frame times are measured only during each stop's turn, so teleports and streaming stay out of the numbers.
// Derived from PengVIn (GPL-3.0-or-later).
//
// The machine is pure: the title is reached through `World` (script natives in bench_win.cpp), the clock is
// passed in, and tests drive it with a fake world.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "larp/core/base.h"

namespace larp::bench {

using Ped = std::array<u64, 2>;

// What the route asks of the title (the calls the tour makes).
class World {
 public:
  virtual ~World() = default;
  virtual Ped player() = 0;
  virtual std::array<f32, 3> coords(Ped ped) = 0;
  virtual void request_collision(std::array<f32, 3> at) = 0;
  virtual bool collision_loaded() = 0;
  virtual void max_wanted_level(i32 level) = 0;
  virtual void invincible(Ped ped, bool on) = 0;
  virtual void start_teleport(std::array<f32, 3> at, f32 radians) = 0;
  virtual bool teleport_active() = 0;
  virtual void stop_teleport() = 0;
  virtual void set_clock(u32 hours, u32 minutes) = 0;
  virtual void set_weather(u32 name_hash) = 0;
  virtual void cam_relative(f32 heading, f32 pitch) = 0;
};

struct Stop {
  std::string name;
  std::array<f32, 3> at{};  // z at the feet
  std::optional<f32> heading;
  u32 dwell = 600;  // ticks (600 when omitted)
};

// `name x y z [heading|-] [dwell]`, `#` starts a comment. Empty on any bad line
// (`error` names it).
[[nodiscard]] std::vector<Stop> parse_route(std::string_view text, std::string* error = nullptr);
// The built-in tour.
[[nodiscard]] std::string_view builtin_tour() noexcept;

// A finite f32 (a leading + is fine); empty when `s` is not one. Shared with the flight route (flight.h).
[[nodiscard]] std::optional<f32> parse_number(std::string_view s);
// The words of a line, split at spaces and tabs.
[[nodiscard]] std::vector<std::string_view> split_words(std::string_view line);

// joaat, the title's string hash (weather names).
[[nodiscard]] u32 joaat(std::string_view text) noexcept;

// The fixed conditions of a run: noon, sunny, no wanted level, invincible.
inline constexpr u32 kClockHours = 12;
inline constexpr u32 kClockMinutes = 0;
inline constexpr std::string_view kWeather = "sunny";

// The route's timings.
inline constexpr u32 kReadyTicks = 60;
inline constexpr u32 kAfterTicks = 500;
inline constexpr f32 kArriveM = 5.0f;
inline constexpr u64 kTeleportWaitUs = 60'000'000;
inline constexpr u32 kTeleportRetryTicks = 60;
inline constexpr u64 kLoadLeastUs = 2'000'000;
inline constexpr u64 kLoadMostUs = 20'000'000;
inline constexpr f32 kAimPitch = -0.1f;
inline constexpr u32 kSpinTurnMs = 11'300;
inline constexpr u64 kPanStepMostUs = 50'000;

// One stop's turn of the camera, as far and as fast as the stick would turn it without a stall; a
// stall only delays it.
struct Pan {
  f64 rate = 0;  // radians a microsecond
  f64 goal = 0;  // radians to turn
  f64 turned = 0;
  u64 last_us = 0;
  [[nodiscard]] static Pan turn(u32 spin_ms, u64 now_us) noexcept;
  [[nodiscard]] bool done() const noexcept { return turned >= goal; }
  // Moves on to `now_us`; the camera's heading relative to the player, radians in (-pi, pi].
  f32 step(u64 now_us) noexcept;
  [[nodiscard]] f32 heading() const noexcept;
};

enum class Phase : u8 { Ready, Wait, Place, Teleport, Load, Spin, Done, Lost, Fly };
[[nodiscard]] std::string_view phase_name(Phase p) noexcept;

// What the machine tells the benchmark after a tick.
struct Step {
  // A stop's measured turn began (`stop` set) or ended.
  std::optional<usize> measure_began;
  std::optional<usize> measure_ended;
  bool finished = false;  // the route is over (Done or Lost)
};

class Tour {
 public:
  explicit Tour(std::vector<Stop> stops, u32 spin_ms = kSpinTurnMs) : stops_(std::move(stops)), spin_ms_(spin_ms) {}

  // One tick, once per title frame, on the script thread. `ped_exists`: the title's player ped is there.
  Step tick(bool ped_exists, u64 now_us, World& world);

  [[nodiscard]] Phase phase() const noexcept { return phase_; }
  [[nodiscard]] usize stop() const noexcept { return stop_; }
  [[nodiscard]] const std::vector<Stop>& stops() const noexcept { return stops_; }
  [[nodiscard]] const std::string& lost_why() const noexcept { return lost_; }
  // Per stop: whether its load wait ran out (it is measured anyway, and the report says so).
  [[nodiscard]] const std::vector<bool>& load_timed_out() const noexcept { return timed_out_; }

 private:
  void place(World& world, u64 now_us);
  Step lose(std::string why);

  std::vector<Stop> stops_;
  u32 spin_ms_;
  Phase phase_ = Phase::Ready;
  usize stop_ = 0;
  u32 ready_ = 0;
  u32 ticks_ = 0;
  u32 waited_ = 0;  // ticks in the current phase
  u64 since_us_ = 0;  // start of the current phase
  bool conditions_set_ = false;
  bool replaced_ = false;
  Pan pan_{};
  u32 dwelt_ = 0;
  std::string lost_;
  std::vector<bool> timed_out_;
};

}  // namespace larp::bench
