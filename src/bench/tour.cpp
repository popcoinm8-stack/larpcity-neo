// Derived from PengVIn (GPL-3.0-or-later).
#include "larp/bench/tour.h"

#include <charconv>
#include <cmath>
#include <numbers>
#include <format>

namespace larp::bench {

namespace {

std::string_view trimmed(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
  return s;
}

f32 distance_xy(std::array<f32, 3> a, std::array<f32, 3> b) {
  return std::max(std::fabs(a[0] - b[0]), std::fabs(a[1] - b[1]));
}

}  // namespace

// A finite f32.
std::optional<f32> parse_number(std::string_view s) {
  s = trimmed(s);
  if (!s.empty() && s.front() == '+') s.remove_prefix(1);
  f32 v = 0;
  const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
  if (s.empty() || ec != std::errc{} || end != s.data() + s.size() || !std::isfinite(v)) return std::nullopt;
  return v;
}

std::vector<std::string_view> split_words(std::string_view line) {
  std::vector<std::string_view> out;
  usize i = 0;
  while (i < line.size()) {
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
    const usize from = i;
    while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
    if (i > from) out.push_back(line.substr(from, i - from));
  }
  return out;
}

// The built-in tour.
std::string_view builtin_tour() noexcept {
  return "# Tour stops: name x y z [heading|- [dwell ticks]], z at the feet.\n"
         "# Ordered so each jump is long (fresh streaming at every stop).\n"
         "busydowntown -652.87 -182.82 2.39 - 150\n"
         "golfisland 723.04 2385.31 6.41 - 150\n"
         "busybeach 2201.70 1547.74 2.58 - 150\n"
         "middleofnowhere -742.87 3587.12 12.23 - 150\n"
         "clothingstore 1586.08 1304.55 2.00 - 150\n"
         "roadconstructionsite -318.08 5639.35 21.37 - 150\n"
         "yhotelentrance 1968.40 1533.61 3.44 - 150\n";
}

// Parses a route (feet heights only: the tour has no air stops).
std::vector<Stop> parse_route(std::string_view text, std::string* error) {
  std::vector<Stop> stops;
  usize n = 0;
  const auto fail = [&](std::string why) {
    if (error != nullptr) *error = std::format("line {}: {}", n, why);
    return std::vector<Stop>{};
  };
  while (!text.empty()) {
    ++n;
    const usize nl = text.find('\n');
    std::string_view line = text.substr(0, nl);
    text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
    line = line.substr(0, line.find('#'));
    const auto w = split_words(line);
    if (w.empty()) continue;
    if (w.size() < 4 || w.size() > 6) return fail(std::format("{} words; want name x y z [heading|- [dwell]]", w.size()));
    Stop s;
    s.name = std::string(w[0]);
    for (usize k = 0; k < 3; ++k) {
      const auto v = parse_number(w[1 + k]);
      if (!v) return fail(std::format("`{}` is not a number", w[1 + k]));
      s.at[k] = *v;
    }
    if (w.size() >= 5 && trimmed(w[4]) != "-") {
      const auto h = parse_number(w[4]);
      if (!h) return fail(std::format("heading `{}` is not a number", w[4]));
      s.heading = *h;
    }
    if (w.size() == 6) {
      u32 d = 0;
      const auto [end, ec] = std::from_chars(w[5].data(), w[5].data() + w[5].size(), d);
      if (ec != std::errc{} || end != w[5].data() + w[5].size()) {
        return fail(std::format("dwell `{}` is not a count of ticks", w[5]));
      }
      s.dwell = d;
    }
    stops.push_back(std::move(s));
  }
  if (stops.empty() && error != nullptr) *error = "no stops";
  return stops;
}

// The title's string hash (joaat).
u32 joaat(std::string_view text) noexcept {
  u32 h = 0;
  for (const char ch : text) {
    const u8 c = static_cast<u8>(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
    h += c;
    h += h << 10;
    h ^= h >> 6;
  }
  h += h << 3;
  h ^= h >> 11;
  return h + (h << 15);
}

// One turn in `spin_ms` (SPIN_TURN_MS is one full turn).
Pan Pan::turn(u32 spin_ms, u64 now_us) noexcept {
  Pan p;
  p.rate = 2.0 * std::numbers::pi / (static_cast<f64>(kSpinTurnMs) * 1000.0);
  p.goal = p.rate * static_cast<f64>(spin_ms) * 1000.0;
  p.last_us = now_us;
  return p;
}

f32 Pan::step(u64 now_us) noexcept {
  const u64 since = now_us > last_us ? now_us - last_us : 0;
  last_us = now_us;
  turned = std::min(turned + std::fabs(rate) * static_cast<f64>(std::min(since, kPanStepMostUs)), goal);
  return heading();
}

// Counter-clockwise headings; the stick pushed right turned clockwise.
f32 Pan::heading() const noexcept {
  constexpr f64 kPi = std::numbers::pi;
  constexpr f64 kTau = 2.0 * std::numbers::pi;
  const f64 sign = rate > 0 ? 1.0 : (rate < 0 ? -1.0 : 0.0);
  f64 a = std::fmod(-sign * turned, kTau);
  if (a < 0) a += kTau;
  return static_cast<f32>(a > kPi ? a - kTau : a);
}

std::string_view phase_name(Phase p) noexcept {
  switch (p) {
    case Phase::Ready: return "ready";
    case Phase::Wait: return "wait";
    case Phase::Place: return "place";
    case Phase::Teleport: return "teleport";
    case Phase::Load: return "load";
    case Phase::Spin: return "spin";
    case Phase::Done: return "done";
    case Phase::Lost: return "lost";
    case Phase::Fly: return "fly";
  }
  return "?";
}

void Tour::place(World& world, u64 now_us) {
  const Stop& s = stops_[stop_];
  world.invincible(world.player(), true);
  world.start_teleport(s.at, s.heading.value_or(0.0f));
  phase_ = Phase::Teleport;
  waited_ = 0;
  since_us_ = now_us;
}

Step Tour::lose(std::string why) {
  Step out;
  if (phase_ == Phase::Spin) out.measure_ended = stop_;
  phase_ = Phase::Lost;
  lost_ = std::move(why);
  out.finished = true;
  return out;
}

// The route, one tick: Wait, Place, Teleport, Load, Spin.
Step Tour::tick(bool ped_exists, u64 now_us, World& world) {
  if (phase_ == Phase::Done || phase_ == Phase::Lost) return {};
  if (stops_.empty()) return lose("no stops");
  if (timed_out_.size() != stops_.size()) timed_out_.assign(stops_.size(), false);
  if (phase_ == Phase::Ready) {
    // Nothing runs until the player's ped has been there READY_TICKS ticks.
    ready_ = ped_exists ? ready_ + 1 : 0;
    if (ready_ < kReadyTicks) return {};
    phase_ = Phase::Wait;
    ticks_ = 0;
    return {};
  }
  ++ticks_;
  switch (phase_) {
    case Phase::Wait: {
      if (ticks_ < kAfterTicks) return {};
      if (!conditions_set_) {
        // The fixed conditions, so every run sees the same light and streets.
        world.max_wanted_level(0);
        world.set_clock(kClockHours, kClockMinutes);
        world.set_weather(joaat(kWeather));
        conditions_set_ = true;
      }
      stop_ = 0;
      replaced_ = false;
      place(world, now_us);
      return {};
    }
    case Phase::Teleport: {
      ++waited_;
      if (waited_ < 3) return {};
      const bool active = world.teleport_active();
      const auto at = world.coords(world.player());
      const bool arrived = distance_xy(at, stops_[stop_].at) < kArriveM;
      const u64 elapsed = now_us - since_us_;
      if (active && elapsed < kTeleportWaitUs) return {};
      if (arrived) {
        if (active) world.stop_teleport();
        phase_ = Phase::Load;
        waited_ = 0;
        since_us_ = now_us;
        return {};
      }
      if (elapsed >= kTeleportWaitUs) {
        return lose(std::format("stop {} ({}) not reached in {} s", stop_ + 1, stops_[stop_].name,
                                kTeleportWaitUs / 1'000'000));
      }
      if (waited_ % kTeleportRetryTicks == 0) world.start_teleport(stops_[stop_].at, stops_[stop_].heading.value_or(0.0f));
      return {};
    }
    case Phase::Load: {
      ++waited_;
      if (waited_ == 1) {
        world.cam_relative(0.0f, kAimPitch);
        return {};
      }
      const u64 elapsed = now_us - since_us_;
      const bool loaded = world.collision_loaded();
      if (!(elapsed >= kLoadMostUs || (elapsed >= kLoadLeastUs && loaded))) return {};
      // Still at the stop (it re-places once; a second move loses the route).
      const auto at = world.coords(world.player());
      if (distance_xy(at, stops_[stop_].at) >= kArriveM) {
        if (replaced_) return lose(std::format("moved away from stop {} ({}) twice", stop_ + 1, stops_[stop_].name));
        replaced_ = true;
        place(world, now_us);
        return {};
      }
      timed_out_[stop_] = !loaded;
      phase_ = Phase::Spin;
      pan_ = Pan::turn(spin_ms_, now_us);
      dwelt_ = 0;
      Step out;
      out.measure_began = stop_;
      return out;
    }
    case Phase::Spin: {
      ++dwelt_;
      if (!pan_.done()) world.cam_relative(pan_.step(now_us), kAimPitch);
      if (!pan_.done() || dwelt_ < stops_[stop_].dwell) return {};
      world.cam_relative(0.0f, kAimPitch);
      Step out;
      out.measure_ended = stop_;
      if (stop_ + 1 < stops_.size()) {
        ++stop_;
        replaced_ = false;
        place(world, now_us);
      } else {
        phase_ = Phase::Done;
        out.finished = true;
      }
      return out;
    }
    default: return {};
  }
}

}  // namespace larp::bench
