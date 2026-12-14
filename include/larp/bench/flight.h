// The benchmark's flight route: a script camera of the title moves along the streets without a
// stop, the player stands at each area's place, and frame times are measured over each area's flight.
// Derived from PengVIn (GPL-3.0-or-later).
//
// A route file is areas of waypoints (`#` starts a comment):
//   area NAME                      starts an area (a file of one area may leave it out)
//   player x y z                   where the player stands during the area (feet z; the first area needs one)
//   name x y z heading pitch s     a camera pose: degrees, and the seconds from the line before to reach it
// The first waypoint's seconds are a hold there (0 or more; the place loads), every other leg takes more than 0.
// The measured window of an area is from the hold's end to the area's end, or from a waypoint named `measured`
// to one named `cooldown` (which leaves a leg after it).
//
// The machine is pure like the tour's: the title is reached through `FlightWorld`, the clock is passed in,
// and tests drive it with a fake world.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "larp/bench/tour.h"
#include "larp/core/base.h"

namespace larp::bench {

struct Waypoint {
  std::string name;
  std::array<f32, 3> at{};
  f32 heading = 0;  // degrees
  f32 pitch = 0;    // degrees, within -89..89
  f32 seconds = 0;

  friend bool operator==(const Waypoint&, const Waypoint&) = default;
};

struct FlightArea {
  std::optional<std::string> name;
  std::vector<Waypoint> route;
  std::optional<std::array<f32, 3>> player;
};

// Where the camera is at a moment of an area's route.
struct FlightPose {
  std::array<f32, 3> at{};
  f32 heading = 0;  // degrees, unwrapped along the route
  f32 pitch = 0;
  std::array<f32, 3> velocity{};  // metres a second
};

// The route's seconds that are measured: [start, end).
struct Window {
  f64 start = 0;
  f64 end = 0;
  bool has_markers = false;
};

// Whether `text` is a flight route: some line starts with the word `area`.
[[nodiscard]] bool is_flight(std::string_view text) noexcept;

// Empty on any bad line, a pose or leg out of range, or markers out of order (`error` names it).
[[nodiscard]] std::vector<FlightArea> parse_flight(std::string_view text, std::string* error = nullptr);

[[nodiscard]] f32 hold(const std::vector<Waypoint>& route) noexcept;
[[nodiscard]] f32 length(const std::vector<Waypoint>& route) noexcept;
[[nodiscard]] f32 total(const std::vector<FlightArea>& areas) noexcept;
[[nodiscard]] std::optional<Window> measurement(const std::vector<Waypoint>& route, std::string* error = nullptr);

// The pose at `t` seconds into one area's route: a cubic Hermite curve through the waypoints, its speed
// capped at three times the slower neighbouring leg's so a long slow leg between fast ones is not overshot.
[[nodiscard]] FlightPose pose(const std::vector<Waypoint>& route, f32 t);
struct AreaAt {
  usize index = 0;
  f32 t = 0;  // seconds into that area
};
// The area `t` seconds into the whole flight is in (the last one past the end).
[[nodiscard]] AreaAt area_at(const std::vector<FlightArea>& areas, f32 t);
[[nodiscard]] FlightPose flight_pose(const std::vector<FlightArea>& areas, f32 t);

inline constexpr f32 kFlightFov = 60.0f;
inline constexpr u32 kFlightTeleportMaxTicks = 900;

// What the flight asks of the title: the tour's calls, a script camera, and the player's state.
class FlightWorld : public World {
 public:
  // Makes the camera, with a fov and `at`, active and rendering, and the streaming focus. False (nothing left
  // made) when the title refuses.
  virtual bool begin_camera(const FlightPose& at) = 0;
  virtual void place_camera(const FlightPose& at) = 0;
  virtual bool camera_exists() = 0;
  // The title stopped rendering the camera.
  virtual bool camera_taken() = 0;
  // Stops rendering, destroys the camera, clears the streaming focus.
  virtual void end_camera() = 0;
  virtual void freeze(Ped ped, bool on) = 0;
  virtual bool menu_open() = 0;
};

class Flight {
 public:
  // `areas` as parse_flight returns them.
  explicit Flight(std::vector<FlightArea> areas);

  // One tick, once per title frame, on the script thread. `ped_exists`: the title's player ped is there.
  // `measure_began` / `measure_ended` name an area.
  Step tick(bool ped_exists, u64 now_us, FlightWorld& world);

  [[nodiscard]] Phase phase() const noexcept { return phase_; }
  [[nodiscard]] usize area() const noexcept { return area_; }
  [[nodiscard]] const std::vector<FlightArea>& areas() const noexcept { return areas_; }
  [[nodiscard]] std::string label(usize area) const;
  [[nodiscard]] const std::string& lost_why() const noexcept { return lost_; }
  // Per area: whether its player had not arrived when its measuring began or was due to (it is measured
  // anyway, and the report says so).
  [[nodiscard]] const std::vector<bool>& load_timed_out() const noexcept { return timed_out_; }
  // The measured window of an area in the whole flight's seconds.
  [[nodiscard]] Window window(usize area) const noexcept;

 private:
  struct Trip {
    std::array<f32, 3> to{};
    u32 waited = 0;
    u32 asked = 0;
  };
  enum class Arrival : u8 { Under, There, Not };

  Arrival step(Trip& trip, FlightWorld& world, bool require_ended);
  void leave(FlightWorld& world, bool ped_exists);
  Step lose(std::string why);
  Step lose_flying(FlightWorld& world, bool ped_exists, std::string why);

  std::vector<FlightArea> areas_;
  std::vector<f64> starts_;
  std::vector<Window> windows_;
  f64 total_ = 0;
  Phase phase_ = Phase::Ready;
  u32 ready_ = 0;
  u32 ticks_ = 0;
  u64 load_since_us_ = 0;
  std::optional<Trip> first_;
  std::optional<std::pair<usize, Trip>> moving_;
  Ped player_{};
  f64 t_ = 0;
  u64 last_us_ = 0;
  usize area_ = 0;
  std::optional<usize> measuring_;
  std::vector<bool> measured_;
  std::vector<bool> timed_out_;
  std::string lost_;
};

}  // namespace larp::bench
