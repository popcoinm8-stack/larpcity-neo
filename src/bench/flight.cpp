// Derived from PengVIn (GPL-3.0-or-later).
#include "larp/bench/flight.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace larp::bench {

namespace {

using Values = std::array<f32, 5>;

f32 turn(f32 a, f32 b) {
  f32 r = std::fmod(b - a + 180.0f, 360.0f);
  if (r < 0.0f) r += 360.0f;
  return r - 180.0f;
}

// A waypoint's x y z heading pitch, its heading the turn from `near` that is shortest.
Values values(const Waypoint& w, f32 near) {
  return {w.at[0], w.at[1], w.at[2], near + turn(near, w.heading), w.pitch};
}

f32 speed(const Values& v) { return std::hypot(std::hypot(v[0], v[1]), v[2]); }

Values rates(const std::vector<Waypoint>& route, usize i) {
  if (i == 0) {
    if (hold(route) > 0.0f) return {};
    const Values p = values(route[0], route[0].heading);
    const Values q = values(route[1], route[0].heading);
    Values out{};
    for (usize k = 0; k < out.size(); ++k) out[k] = (q[k] - p[k]) / route[1].seconds;
    return out;
  }
  if (i + 1 == route.size()) return {};
  const f32 h = route[i].heading;
  const Values p = values(route[i - 1], h);
  const Values c = values(route[i], h);
  const Values q = values(route[i + 1], h);
  const f32 s = route[i].seconds;
  const f32 t = route[i + 1].seconds;
  Values m{};
  for (usize k = 0; k < m.size(); ++k) m[k] = (q[k] - p[k]) / (s + t);
  const auto leg = [](const Values& a, const Values& b, f32 dt) {
    Values d{};
    for (usize k = 0; k < d.size(); ++k) d[k] = (b[k] - a[k]) / dt;
    return speed(d);
  };
  const f32 most = 3.0f * std::min(leg(p, c, s), leg(c, q, t));
  const f32 fast = speed(m);
  if (fast > most) {
    for (f32& v : m) v = v * most / fast;
  }
  return m;
}

FlightPose stationary(const Waypoint& w) { return {w.at, w.heading, w.pitch, {}}; }

}  // namespace

bool is_flight(std::string_view text) noexcept {
  while (!text.empty()) {
    const usize nl = text.find('\n');
    std::string_view line = text.substr(0, nl);
    text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
    line = line.substr(0, line.find('#'));
    usize i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
    const usize from = i;
    while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
    if (line.substr(from, i - from) == "area") return true;
  }
  return false;
}

std::vector<FlightArea> parse_flight(std::string_view text, std::string* error) {
  std::vector<FlightArea> areas;
  usize n = 0;
  std::string_view shown;
  const auto fail = [&](std::string why) {
    if (error != nullptr) *error = std::format("line {}: {}: {}", n, why, shown);
    return std::vector<FlightArea>{};
  };
  const auto fail_plain = [&](std::string why) {
    if (error != nullptr) *error = std::move(why);
    return std::vector<FlightArea>{};
  };
  while (!text.empty()) {
    ++n;
    const usize nl = text.find('\n');
    std::string_view line = text.substr(0, nl);
    text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
    line = line.substr(0, line.find('#'));
    const auto w = split_words(line);
    if (w.empty()) continue;
    usize from = 0;
    while (from < line.size() && (line[from] == ' ' || line[from] == '\t' || line[from] == '\r')) ++from;
    usize to = line.size();
    while (to > from && (line[to - 1] == ' ' || line[to - 1] == '\t' || line[to - 1] == '\r')) --to;
    shown = line.substr(from, to - from);
    if (w[0] == "area") {
      if (w.size() != 2) return fail("want area NAME");
      if (!areas.empty() && !areas.front().name) {
        return fail("waypoints or a `player` line before the first `area` line");
      }
      areas.push_back({std::string(w[1]), {}, std::nullopt});
      continue;
    }
    std::vector<f32> v;
    for (usize k = 1; k < w.size(); ++k) {
      const auto x = parse_number(w[k]);
      if (!x) return fail("not numbers after the name");
      v.push_back(*x);
    }
    if (areas.empty()) areas.push_back({std::nullopt, {}, std::nullopt});
    FlightArea& area = areas.back();
    if (w[0] == "player") {
      if (v.size() != 3) return fail("want player x y z");
      if (area.player) return fail("a second `player` line in one area");
      area.player = std::array<f32, 3>{v[0], v[1], v[2]};
      continue;
    }
    if (v.size() != 6) return fail("want name x y z heading pitch seconds");
    if (!(v[4] >= -89.0f && v[4] <= 89.0f)) return fail("pitch outside -89..89 degrees");
    if (v[5] < 0.0f || (!area.route.empty() && v[5] <= 0.0f)) {
      return fail("a leg takes more than 0 seconds (an area's first line: 0 or more)");
    }
    area.route.push_back({std::string(w[0]), {v[0], v[1], v[2]}, v[3], v[4], v[5]});
  }
  if (areas.empty()) return fail_plain("fewer than two waypoints");
  for (const FlightArea& a : areas) {
    if (a.route.size() < 2) {
      return fail_plain(std::format("fewer than two waypoints in {}", a.name ? *a.name : std::string("the file")));
    }
  }
  if (!areas[0].player) {
    return fail_plain(std::format("no `player x y z` line in {}", areas[0].name ? *areas[0].name : std::string("the file")));
  }
  for (const FlightArea& a : areas) {
    std::string why;
    if (!measurement(a.route, &why)) {
      return fail_plain(std::format("{}: {}", a.name ? *a.name : std::string("the file"), why));
    }
  }
  return areas;
}

f32 hold(const std::vector<Waypoint>& route) noexcept { return route.empty() ? 0.0f : route.front().seconds; }

f32 length(const std::vector<Waypoint>& route) noexcept {
  f32 sum = 0;
  for (const Waypoint& w : route) sum += w.seconds;
  return sum;
}

f32 total(const std::vector<FlightArea>& areas) noexcept {
  f32 sum = 0;
  for (const FlightArea& a : areas) sum += length(a.route);
  return sum;
}

std::optional<Window> measurement(const std::vector<Waypoint>& route, std::string* error) {
  f64 time = 0;
  std::optional<f64> start;
  std::optional<f64> end;
  for (const Waypoint& w : route) {
    time += static_cast<f64>(w.seconds);
    if (w.name == "measured" && !start && !end) {
      start = time;
    } else if (w.name == "cooldown" && start && !end) {
      end = time;
    } else if (w.name == "measured" || w.name == "cooldown") {
      if (error != nullptr) *error = "duplicate or misordered benchmark marker";
      return std::nullopt;
    }
  }
  const Window window{start.value_or(static_cast<f64>(hold(route))), end.value_or(time), end.has_value()};
  if (window.start >= window.end || (end && *end == time)) {
    if (error != nullptr) *error = "benchmark markers must enclose measurement and leave a cooldown leg";
    return std::nullopt;
  }
  return window;
}

FlightPose pose(const std::vector<Waypoint>& route, f32 t) {
  if (route.empty()) return {};
  f32 s = t - hold(route);
  if (s < 0.0f) return stationary(route.front());
  for (usize i = 0; i + 1 < route.size(); ++i) {
    const Waypoint& a = route[i];
    const Waypoint& b = route[i + 1];
    if (s < b.seconds) {
      const f32 span = b.seconds;
      const f32 f = s / span;
      const Values p = values(a, a.heading);
      const Values q = values(b, a.heading);
      const Values m = rates(route, i);
      const Values n = rates(route, i + 1);
      const f32 f2 = f * f;
      const f32 f3 = f * f * f;
      const auto v = [&](usize k) {
        return (2.0f * f3 - 3.0f * f2 + 1.0f) * p[k] + (f3 - 2.0f * f2 + f) * span * m[k] +
               (3.0f * f2 - 2.0f * f3) * q[k] + (f3 - f2) * span * n[k];
      };
      const auto dv = [&](usize k) {
        return (6.0f * f2 - 6.0f * f) * (p[k] - q[k]) / span + (3.0f * f2 - 4.0f * f + 1.0f) * m[k] +
               (3.0f * f2 - 2.0f * f) * n[k];
      };
      return {{v(0), v(1), v(2)}, v(3), v(4), {dv(0), dv(1), dv(2)}};
    }
    s -= b.seconds;
  }
  return stationary(route.back());
}

AreaAt area_at(const std::vector<FlightArea>& areas, f32 t) {
  f32 s = t;
  for (usize k = 0; k < areas.size(); ++k) {
    if (s < length(areas[k].route) || k + 1 == areas.size()) return {k, s};
    s -= length(areas[k].route);
  }
  return {};
}

FlightPose flight_pose(const std::vector<FlightArea>& areas, f32 t) {
  if (areas.empty()) return {};
  const AreaAt at = area_at(areas, t);
  return pose(areas[at.index].route, at.t);
}

Flight::Flight(std::vector<FlightArea> areas) : areas_(std::move(areas)) {
  f64 start = 0;
  for (const FlightArea& a : areas_) {
    starts_.push_back(start);
    start += static_cast<f64>(length(a.route));
    windows_.push_back(measurement(a.route).value_or(Window{}));
  }
  total_ = start;
  measured_.assign(areas_.size(), false);
  timed_out_.assign(areas_.size(), false);
}

std::string Flight::label(usize area) const {
  if (area >= areas_.size()) return "";
  return areas_[area].name ? *areas_[area].name : std::string("route");
}

Window Flight::window(usize area) const noexcept {
  if (area >= areas_.size()) return {};
  return {starts_[area] + windows_[area].start, starts_[area] + windows_[area].end, windows_[area].has_markers};
}

// The engine's teleport, asked again every kTeleportRetryTicks when it ends away from the place, and
// given up after kFlightTeleportMaxTicks. While it runs the player is at the place for a few ticks and then
// put back, so only an ended teleport (or the cap when `require_ended` is false) arrives.
Flight::Arrival Flight::step(Trip& trip, FlightWorld& world, bool require_ended) {
  ++trip.waited;
  if (trip.waited < 3) return Arrival::Under;
  const bool active = world.teleport_active();
  const auto at = world.coords(world.player());
  const bool there = std::hypot(at[0] - trip.to[0], at[1] - trip.to[1]) <= kArriveM;
  if (active && trip.waited < kFlightTeleportMaxTicks) return Arrival::Under;
  if (!there || (active && require_ended)) {
    if (trip.waited >= kFlightTeleportMaxTicks) {
      if (active) world.stop_teleport();
      return Arrival::Not;
    }
    if (trip.waited - trip.asked >= kTeleportRetryTicks) {
      trip.asked = trip.waited;
      world.start_teleport(trip.to, 0.0f);
    }
    return Arrival::Under;
  }
  if (active) world.stop_teleport();
  return Arrival::There;
}

// The camera away, the engine's teleport stopped if one runs, the player free again.
void Flight::leave(FlightWorld& world, bool ped_exists) {
  world.end_camera();
  const bool was_moving = moving_.has_value();
  moving_.reset();
  if (!ped_exists) return;
  if (was_moving && world.teleport_active()) world.stop_teleport();
  world.freeze(player_, false);
}

Step Flight::lose(std::string why) {
  phase_ = Phase::Lost;
  lost_ = std::move(why);
  Step out;
  out.finished = true;
  return out;
}

Step Flight::lose_flying(FlightWorld& world, bool ped_exists, std::string why) {
  const std::optional<usize> was = measuring_;
  measuring_.reset();
  leave(world, ped_exists);
  Step out = lose(std::format("{} {:.1f} s in", why, t_));
  out.measure_ended = was;
  return out;
}

// The route, one tick: Ready, Wait, Teleport (to the first area's place), Load, Fly.
Step Flight::tick(bool ped_exists, u64 now_us, FlightWorld& world) {
  if (phase_ == Phase::Done || phase_ == Phase::Lost) return {};
  if (areas_.empty()) return lose("no areas");
  switch (phase_) {
    case Phase::Ready: {
      // Nothing runs until the player's ped has been there kReadyTicks ticks and no menu is open.
      ready_ = ped_exists && !world.menu_open() ? ready_ + 1 : 0;
      if (ready_ < kReadyTicks) return {};
      phase_ = Phase::Wait;
      ticks_ = 0;
      return {};
    }
    case Phase::Wait: {
      if (!ped_exists || world.menu_open()) {
        ticks_ = 0;
        return {};
      }
      if (++ticks_ < kAfterTicks) return {};
      if (!areas_[0].player) return lose("the first area has no player place");
      // The fixed conditions, so every run sees the same light and streets.
      world.max_wanted_level(0);
      world.set_clock(kClockHours, kClockMinutes);
      world.set_weather(joaat(kWeather));
      world.invincible(world.player(), true);
      first_ = Trip{*areas_[0].player, 0, 0};
      world.start_teleport(first_->to, 0.0f);
      phase_ = Phase::Teleport;
      return {};
    }
    case Phase::Teleport: {
      if (!ped_exists || world.menu_open()) {
        if (world.teleport_active()) world.stop_teleport();
        first_.reset();
        return lose(!ped_exists ? "the player's ped went away" : "the title opened its menu");
      }
      const Arrival arrival = step(*first_, world, true);
      if (arrival == Arrival::Under) return {};
      if (arrival == Arrival::Not) {
        const u32 waited = first_->waited;
        first_.reset();
        return lose(std::format("the player is not at the first place after {} ticks", waited));
      }
      first_.reset();
      world.request_collision(*areas_[0].player);
      phase_ = Phase::Load;
      load_since_us_ = now_us;
      return {};
    }
    case Phase::Load: {
      if (!ped_exists || world.menu_open()) {
        return lose(!ped_exists ? "the player's ped went away" : "the title opened its menu");
      }
      const u64 elapsed = now_us > load_since_us_ ? now_us - load_since_us_ : 0;
      const bool loaded = world.collision_loaded();
      if (!loaded && elapsed < kLoadMostUs) return {};
      if (!loaded) timed_out_[0] = true;
      player_ = world.player();
      if (!world.begin_camera(flight_pose(areas_, 0.0f))) return lose("the title made no script camera");
      world.invincible(player_, true);
      world.freeze(player_, true);
      phase_ = Phase::Fly;
      t_ = 0;
      last_us_ = now_us;
      area_ = 0;
      return {};
    }
    case Phase::Fly: break;
    default: return {};
  }
  const char* gone = !ped_exists                ? "the player's ped went away"
                     : !world.camera_exists()   ? "the title removed the camera"
                     : world.menu_open()        ? "the title opened its menu"
                     : world.camera_taken()     ? "the title stopped rendering the script camera"
                                                : nullptr;
  if (gone != nullptr) return lose_flying(world, ped_exists, gone);
  t_ += static_cast<f64>(now_us > last_us_ ? now_us - last_us_ : 0) * 1e-6;
  last_us_ = now_us;
  const usize k = area_at(areas_, static_cast<f32>(t_)).index;
  if (k != area_) {
    area_ = k;
    if (areas_[k].player) {
      if (moving_) {
        if (world.teleport_active()) world.stop_teleport();
        timed_out_[moving_->first] = true;
      }
      world.freeze(player_, false);
      moving_ = {k, Trip{*areas_[k].player, 0, 0}};
      world.start_teleport(*areas_[k].player, 0.0f);
    }
  }
  const f64 begins = window(k).start;
  // The measured window waits for the area's player, up to the teleport's cap.
  if (moving_ && moving_->first == k && t_ >= begins) t_ = begins;
  if (moving_) {
    const Arrival arrival = step(moving_->second, world, false);
    if (arrival != Arrival::Under) {
      if (arrival == Arrival::Not) timed_out_[moving_->first] = true;
      world.freeze(player_, true);
      moving_.reset();
    }
  }
  const bool waiting_for_player = moving_ && moving_->first == k;
  Step out;
  if (measuring_ && (*measuring_ != k || t_ >= window(*measuring_).end)) {
    out.measure_ended = *measuring_;
    measuring_.reset();
  }
  if (!measuring_ && !measured_[k] && !waiting_for_player && t_ >= begins && t_ < window(k).end) {
    out.measure_began = k;
    measuring_ = k;
    measured_[k] = true;
  }
  if (t_ >= total_) {
    if (measuring_) out.measure_ended = *measuring_;
    measuring_.reset();
    leave(world, ped_exists);
    phase_ = Phase::Done;
    out.finished = true;
    return out;
  }
  world.place_camera(flight_pose(areas_, static_cast<f32>(t_)));
  return out;
}

}  // namespace larp::bench
