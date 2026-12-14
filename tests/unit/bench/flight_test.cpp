// bench/flight.h: the route parser, the pose, the measured windows, and the machine on a fake world.
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "larp/bench/flight.h"

using namespace larp;
using namespace larp::bench;

namespace {

bool near(f32 a, f32 b, f32 eps = 1e-4f) { return std::fabs(a - b) <= eps * std::max(1.0f, std::fabs(b)); }

bool pose_is(const FlightPose& p, std::array<f32, 3> at, f32 heading, f32 pitch, std::array<f32, 3> velocity) {
  return near(p.at[0], at[0]) && near(p.at[1], at[1]) && near(p.at[2], at[2]) && near(p.heading, heading) &&
         near(p.pitch, pitch) && near(p.velocity[0], velocity[0]) && near(p.velocity[1], velocity[1]) &&
         near(p.velocity[2], velocity[2]);
}

std::vector<Waypoint> route_of(std::string_view text) {
  const auto areas = parse_flight(text);
  return areas.empty() ? std::vector<Waypoint>{} : areas[0].route;
}

std::string why_not(std::string_view text) {
  std::string why;
  CHECK(parse_flight(text, &why).empty());
  return why;
}

constexpr std::string_view kTwoAreas =
    "area first\nplayer 0 0 0\na 0 0 5 0 0 1\nb 10 0 5 0 0 2\n"
    "area second\nplayer 100 0 0\nc 100 0 5 90 0 1\nd 100 10 5 90 0 2\n";

// A world where a teleport lands `lag` ticks after it is asked.
struct FakeWorld final : FlightWorld {
  std::array<f32, 3> at{0, 0, 0};
  std::optional<std::array<f32, 3>> going;
  u32 lag = 5;
  u32 since_ask = 0;
  bool teleport_moves = true;
  bool camera_ok = true;
  bool camera_there = false;
  bool collision = true;
  bool taken = false;
  bool menu = false;
  bool frozen = false;
  u32 begun = 0, ended = 0, placed = 0, teleports = 0, stops = 0;
  std::array<f32, 3> last_camera{};

  void advance() {
    if (going && ++since_ask >= lag) {
      if (teleport_moves) at = *going;
      going.reset();
    }
  }
  Ped player() override { return {1, 2}; }
  std::array<f32, 3> coords(Ped) override { return at; }
  void request_collision(std::array<f32, 3>) override {}
  bool collision_loaded() override { return collision; }
  void max_wanted_level(i32) override {}
  void invincible(Ped, bool) override {}
  void start_teleport(std::array<f32, 3> to, f32) override {
    going = to;
    since_ask = 0;
    ++teleports;
  }
  bool teleport_active() override { return going.has_value(); }
  void stop_teleport() override { ++stops; going.reset(); }
  void set_clock(u32, u32) override {}
  void set_weather(u32) override {}
  void cam_relative(f32, f32) override {}
  bool begin_camera(const FlightPose& p) override {
    if (!camera_ok) return false;
    ++begun;
    camera_there = true;
    last_camera = p.at;
    return true;
  }
  void place_camera(const FlightPose& p) override {
    ++placed;
    last_camera = p.at;
  }
  bool camera_exists() override { return camera_there; }
  bool camera_taken() override { return taken; }
  void end_camera() override {
    ++ended;
    camera_there = false;
  }
  void freeze(Ped, bool on) override { frozen = on; }
  bool menu_open() override { return menu; }
};

struct Seen {
  std::vector<usize> began;
  std::vector<usize> ended;
  bool finished = false;
};

// Ticks at 60 Hz until the flight is over or `most` ticks; the measuring seen.
Seen fly(Flight& flight, FakeWorld& w, u64& now_us, u32 most) {
  Seen seen;
  for (u32 i = 0; i < most && flight.phase() != Phase::Done && flight.phase() != Phase::Lost; ++i) {
    w.advance();
    now_us += 16'667;
    const Step s = flight.tick(true, now_us, w);
    if (s.measure_ended) seen.ended.push_back(*s.measure_ended);
    if (s.measure_began) seen.began.push_back(*s.measure_began);
    seen.finished = seen.finished || s.finished;
  }
  return seen;
}

// Through Ready and Wait to the first teleport's end and the camera.
void to_flying(Flight& flight, FakeWorld& w, u64& now_us) {
  for (u32 i = 0; i < 2000 && flight.phase() != Phase::Fly; ++i) {
    w.advance();
    now_us += 16'667;
    (void)flight.tick(true, now_us, w);
  }
}

}  // namespace

TEST(bench_flight_parses_areas_players_and_waypoints) {
  std::string why;
  const auto areas = parse_flight(kTwoAreas, &why);
  REQUIRE(areas.size() == 2);
  CHECK(why.empty());
  CHECK(areas[0].name == std::optional<std::string>("first"));
  CHECK((areas[0].player == std::optional<std::array<f32, 3>>(std::array<f32, 3>{0, 0, 0})));
  REQUIRE(areas[0].route.size() == 2);
  CHECK(areas[0].route[1].name == "b");
  CHECK(near(areas[1].route[0].heading, 90.0f));
  CHECK(near(total(areas), 6.0f));
  CHECK(is_flight(kTwoAreas));
  CHECK(!is_flight("busydowntown -652.87 -182.82 2.39 - 150\n# area x\n"));
  CHECK(!is_flight(builtin_tour()));
}

TEST(bench_flight_file_may_leave_out_the_one_area) {
  const auto areas = parse_flight("# one area\nplayer 0 0 0  # here\na 1 2 3 0 0 0\nb 5 8 11 0 0 2\n");
  REQUIRE(areas.size() == 1);
  CHECK(!areas[0].name.has_value());
  CHECK(areas[0].route.size() == 2);
}

TEST(bench_flight_parse_rejects_bad_lines) {
  CHECK(why_not("") == "fewer than two waypoints");
  CHECK(why_not("a 1 2 3 0 0 1") == "fewer than two waypoints in the file");
  CHECK(why_not("player 0 0 0\na 1 2 3 0 0 0") == "fewer than two waypoints in the file");
  CHECK(why_not("area x\na 1 2 3 0 0 0\nb 1 2 3 0 0 1") == "no `player x y z` line in x");
  CHECK(why_not("player 0 0 0\na 1 2 3 0 90 0\nb 1 2 3 0 0 1") == "line 2: pitch outside -89..89 degrees: a 1 2 3 0 90 0");
  CHECK(why_not("player 0 0 0\na 1 2 3 0 -89.5 0\nb 1 2 3 0 0 1").find("pitch outside") != std::string::npos);
  CHECK(why_not("player 0 0 0\na 1 2 3 0 0 0\nb 1 2 3 0 0 0") ==
        "line 3: a leg takes more than 0 seconds (an area's first line: 0 or more): b 1 2 3 0 0 0");
  CHECK(why_not("player 0 0 0\na 1 2 3 0 0 -1\nb 1 2 3 0 0 1").find("line 2: a leg takes more than 0") == 0);
  CHECK(why_not("area x\nplayer 0 0 0\na 1 2 3 0 0 0\nb 1 2 3 0 0 1\nplayer 1 1 1") ==
        "line 5: a second `player` line in one area: player 1 1 1");
  CHECK(why_not("player 0 0 0\na 1 2 3 0 0 0\nb 1 2 3 0 0 1\narea z\nplayer 1 1 1\na 1 2 3 0 0 0\nb 1 2 3 0 0 1") ==
        "line 4: waypoints or a `player` line before the first `area` line: area z");
  CHECK(why_not("area\n") == "line 1: want area NAME: area");
  CHECK(why_not("area a b\n") == "line 1: want area NAME: area a b");
  CHECK(why_not("player 1 2\n") == "line 1: want player x y z: player 1 2");
  CHECK(why_not("player 0 0 0\na 1 2 x 0 0 0\n") == "line 2: not numbers after the name: a 1 2 x 0 0 0");
  CHECK(why_not("player 0 0 0\na 1 2 3 0 0\nb 1 2 3 0 0 1\n").find("want name x y z heading pitch seconds") != std::string::npos);
  CHECK(why_not("player 0 0 0\na 1 2 3 0 0 0 9\nb 1 2 3 0 0 1\n").find("line 2") == 0);
  CHECK(why_not("player 0 0 0\na 1 2 inf 0 0 0\nb 1 2 3 0 0 1\n").find("not numbers") != std::string::npos);
  CHECK(why_not("player 0 0 0\na 1 2 nan 0 0 0\nb 1 2 3 0 0 1\n").find("not numbers") != std::string::npos);
}

TEST(bench_flight_first_sample_uses_the_moving_warmup_tangent) {
  const auto route = route_of("player 0 0 0\na 1 2 3 0 0 0\nb 5 8 11 0 0 2");
  REQUIRE(route.size() == 2);
  CHECK(pose_is(pose(route, 0.0f), {1, 2, 3}, 0, 0, {2, 3, 4}));
  CHECK(pose_is(pose(route, 0.5f), {2.1875f, 3.78125f, 5.375f}, 0, 0, {2.625f, 3.9375f, 5.25f}));
  CHECK(pose_is(pose(route, 1.0f), {3.5f, 5.75f, 8.0f}, 0, 0, {2.5f, 3.75f, 5.0f}));
  CHECK(pose_is(pose(route, 1.5f), {4.5625f, 7.34375f, 10.125f}, 0, 0, {1.625f, 2.4375f, 3.25f}));
  CHECK(pose_is(pose(route, 2.0f), {5, 8, 11}, 0, 0, {0, 0, 0}));
  CHECK(pose_is(pose(route, 30.0f), {5, 8, 11}, 0, 0, {0, 0, 0}));
}

TEST(bench_flight_pose_holds_then_eases_through_the_waypoints) {
  const auto route = route_of("player 0 0 0\na 0 0 0 350 0 2\nb 10 0 0 10 10 4\nc 20 5 0 30 -10 2\nd 20 5 8 30 -10 0.5");
  REQUIRE(route.size() == 4);
  CHECK(pose_is(pose(route, 0.0f), {0, 0, 0}, 350, 0, {0, 0, 0}));
  CHECK(pose_is(pose(route, 1.9f), {0, 0, 0}, 350, 0, {0, 0, 0}));
  CHECK(pose_is(pose(route, 3.0f), {0.9375f, -0.15625f, 0}, 351.875f, 1.875f, {1.7708334f, -0.26041666f, 0}));
  CHECK(pose_is(pose(route, 4.0f), {3.3333335f, -0.41666666f, 0}, 356.66666f, 5.8333335f, {2.9166667f, -0.20833333f, 0}));
  // The heading goes the short way round, past 360.
  CHECK(pose_is(pose(route, 5.0f), {6.5625f, -0.46875f, 0}, 363.125f, 9.375f, {3.4375f, 0.15625f, 0}));
  CHECK(pose_is(pose(route, 6.0f), {10, 0, 0}, 10, 10, {3.3333333f, 0.8333333f, 0}));
  CHECK(pose_is(pose(route, 7.5f), {17.625f, 3.734375f, -0.90000004f}, 25.25f, -4.78125f, {5.3333335f, 2.9270833f, 0.6f}));
  // The last leg is short and steep: its speed is not the mean of its neighbours'.
  CHECK(pose_is(pose(route, 8.2f), {20.288f, 5.144f, 3.0463958f}, 30.576f, -10.576f, {-0.47999763f, -0.23999882f, 22.655994f}));
  CHECK(pose_is(pose(route, 9.0f), {20, 5, 8}, 30, -10, {0, 0, 0}));
}

TEST(bench_flight_pose_caps_the_speed_beside_a_slow_leg) {
  const auto route = route_of("player 0 0 0\na 0 0 0 0 0 0\nb 100 0 0 0 0 10\nc 101 0 0 0 0 10\nd 201 0 0 0 0 1");
  REQUIRE(route.size() == 4);
  CHECK(pose_is(pose(route, 1.0f), {10.873f, 0, 0}, 0, 0, {11.649001f, 0, 0}));
  CHECK(pose_is(pose(route, 5.0f), {62.125f, 0, 0}, 0, 0, {12.425f, 0, 0}));
  CHECK(pose_is(pose(route, 9.0f), {97.856995f, 0, 0}, 0, 0, {3.8889987f, 0, 0}));
  CHECK(pose_is(pose(route, 10.0f), {100, 0, 0}, 0, 0, {0.3f, 0, 0}));
  CHECK(pose_is(pose(route, 12.0f), {100.392006f, 0, 0}, 0, 0, {0.107999995f, 0, 0}));
  CHECK(pose_is(pose(route, 20.5f), {151.0375f, 0, 0}, 0, 0, {149.925f, 0, 0}));
}

TEST(bench_flight_heading_is_unwrapped_across_the_turn) {
  const auto route = route_of("player 0 0 0\na 0 0 0 170 0 3\nb 10 0 0 -170 0 4\nc 20 0 0 170 0 4");
  REQUIRE(route.size() == 3);
  CHECK(pose_is(pose(route, 5.0f), {3.75f, 0, 0}, 180, 0, {3.125f, 0, 0}));
  CHECK(pose_is(pose(route, 7.0f), {10, 0, 0}, -170, 0, {2.5f, 0, 0}));
  CHECK(pose_is(pose(route, 10.0f), {18.90625f, 0, 0}, -186.875f, 0, {2.03125f, 0, 0}));
}

TEST(bench_flight_areas_follow_each_other) {
  const auto areas = parse_flight(kTwoAreas);
  REQUIRE(areas.size() == 2);
  CHECK(area_at(areas, 0.5f).index == 0);
  CHECK(near(area_at(areas, 3.5f).t, 0.5f));
  CHECK(area_at(areas, 3.5f).index == 1);
  CHECK(area_at(areas, 99.0f).index == 1);
  CHECK(near(flight_pose(areas, 3.0f).at[0], 100.0f));
}

TEST(bench_flight_measured_window) {
  std::string why;
  const auto plain = measurement(route_of("player 0 0 0\na 0 0 0 0 0 1\nb 1 0 0 0 0 2"), &why);
  REQUIRE(plain.has_value());
  CHECK(why.empty());
  CHECK(plain->start == 1.0 && plain->end == 3.0 && !plain->has_markers);
  const auto marked = measurement(route_of("player 0 0 0\na 0 0 0 0 0 1\nmeasured 1 0 0 0 0 2\ncooldown 2 0 0 0 0 3\nz 3 0 0 0 0 1"), &why);
  REQUIRE(marked.has_value());
  CHECK(why.empty());
  CHECK(marked->start == 3.0 && marked->end == 6.0 && marked->has_markers);
  const auto later = measurement(route_of("player 0 0 0\na 0 0 0 0 0 3\nb 1 0 0 0 0 2\nmeasured 1 0 0 0 0 0.5\ncooldown 2 0 0 0 0 1\nz 3 0 0 0 0 1"), &why);
  REQUIRE(later.has_value());
  CHECK(why.empty());
  CHECK(later->start == 5.5 && later->end == 6.5);
}

TEST(bench_flight_measured_window_rejects_bad_markers) {
  std::string why;
  const auto no_cooldown_leg = parse_flight("player 0 0 0\na 0 0 0 0 0 1\nmeasured 1 0 0 0 0 2\ncooldown 2 0 0 0 0 3", &why);
  CHECK(no_cooldown_leg.empty());
  CHECK(why.find("must enclose measurement and leave a cooldown leg") != std::string::npos);
  CHECK(why_not("player 0 0 0\na 0 0 0 0 0 1\nmeasured 1 0 0 0 0 2\nmeasured 2 0 0 0 0 3\ncooldown 2 0 0 0 0 3\nz 3 0 0 0 0 1")
            .find("duplicate or misordered") != std::string::npos);
  CHECK(why_not("player 0 0 0\na 0 0 0 0 0 1\ncooldown 1 0 0 0 0 2\nmeasured 2 0 0 0 0 3\nz 3 0 0 0 0 1")
            .find("duplicate or misordered") != std::string::npos);
}

TEST(bench_flight_runs_every_area_and_measures_each) {
  Flight flight(parse_flight(kTwoAreas));
  FakeWorld w;
  u64 now = 0;
  const Seen seen = fly(flight, w, now, 20000);
  CHECK(flight.phase() == Phase::Done);
  CHECK(seen.finished);
  CHECK((seen.began == std::vector<usize>{0, 1}));
  CHECK((seen.ended == std::vector<usize>{0, 1}));
  CHECK(w.begun == 1);
  CHECK(w.ended == 1);
  CHECK(!w.frozen);
  CHECK(w.placed > 100);
  CHECK(flight.load_timed_out().size() == 2);
  CHECK(!flight.load_timed_out()[0] && !flight.load_timed_out()[1]);
  // The player went to the first place, then to the second one at the cut.
  CHECK(w.teleports == 2);
  CHECK(near(w.at[0], 100.0f));
  CHECK(flight.label(0) == "first");
}

TEST(bench_flight_unnamed_area_is_called_route) {
  Flight flight(parse_flight("player 0 0 0\na 1 2 3 0 0 0\nb 5 8 11 0 0 2\n"));
  CHECK(flight.label(0) == "route");
  CHECK(flight.label(7).empty());
}

TEST(bench_flight_waits_for_the_player_first) {
  Flight flight(parse_flight(kTwoAreas));
  FakeWorld w;
  u64 now = 0;
  for (u32 i = 0; i < 400; ++i) {
    now += 16'667;
    (void)flight.tick(false, now, w);
  }
  CHECK(flight.phase() == Phase::Ready);
  CHECK(w.teleports == 0);
}

TEST(bench_flight_camera_refused_loses_the_route) {
  Flight flight(parse_flight(kTwoAreas));
  FakeWorld w;
  w.camera_ok = false;
  u64 now = 0;
  const Seen seen = fly(flight, w, now, 5000);
  CHECK(flight.phase() == Phase::Lost);
  CHECK(seen.finished);
  CHECK(flight.lost_why() == "the title made no script camera");
  CHECK(w.begun == 0 && w.ended == 0);
}

TEST(bench_flight_lost_when_the_teleport_never_lands) {
  // A teleport that stays active through the tick cap loses before the camera begins, without retrying
  // while active, even when the player started at the first place.
  Flight flight(parse_flight(kTwoAreas));
  FakeWorld w;
  w.lag = 100'000;
  u64 now = 0;
  const Seen seen = fly(flight, w, now, 5000);
  CHECK(flight.phase() == Phase::Lost);
  CHECK(seen.finished);
  CHECK(flight.lost_why().find("not at the first place") != std::string::npos);
  CHECK(w.begun == 0);
  CHECK(w.teleports == 1);
  CHECK(w.stops == 1);
}

TEST(bench_flight_retries_when_the_teleport_ends_away_from_place) {
  // When the engine ends the teleport without moving the player to the first place, it retries every
  // kTeleportRetryTicks until the cap and then loses before the camera begins.
  Flight flight(parse_flight(kTwoAreas));
  FakeWorld w;
  w.at = {500, 0, 0};
  w.teleport_moves = false;
  u64 now = 0;
  const Seen seen = fly(flight, w, now, 5000);
  CHECK(flight.phase() == Phase::Lost);
  CHECK(seen.finished);
  CHECK(flight.lost_why().find("not at the first place") != std::string::npos);
  CHECK(w.begun == 0);
  CHECK(w.teleports > 3);
}

TEST(bench_flight_every_loss_ends_the_camera_once) {
  struct Case {
    const char* why;
    void (*cause)(FakeWorld&);
    bool ped;
  };
  const Case cases[] = {
      {"the player's ped went away", [](FakeWorld&) {}, false},
      {"the title removed the camera", [](FakeWorld& w) { w.camera_there = false; }, true},
      {"the title opened its menu", [](FakeWorld& w) { w.menu = true; }, true},
      {"the title stopped rendering the script camera", [](FakeWorld& w) { w.taken = true; }, true},
  };
  for (const Case& c : cases) {
    Flight flight(parse_flight(kTwoAreas));
    FakeWorld w;
    u64 now = 0;
    to_flying(flight, w, now);
    REQUIRE(flight.phase() == Phase::Fly);
    (void)flight.tick(true, now += 16'667, w);
    (void)flight.tick(true, now += 16'667, w);
    c.cause(w);
    const Step s = flight.tick(c.ped, now += 16'667, w);
    CHECK(flight.phase() == Phase::Lost);
    CHECK(s.finished);
    CHECK(flight.lost_why().find(c.why) == 0);
    CHECK(w.ended == 1);
    CHECK((flight.tick(c.ped, now += 16'667, w).finished == false));
    CHECK(w.ended == 1);
  }
}

TEST(bench_flight_loss_inside_a_window_ends_it) {
  Flight flight(parse_flight(kTwoAreas));
  FakeWorld w;
  u64 now = 0;
  to_flying(flight, w, now);
  Seen seen;
  for (u32 i = 0; i < 200 && seen.began.empty(); ++i) {
    w.advance();
    const Step s = flight.tick(true, now += 16'667, w);
    if (s.measure_began) seen.began.push_back(*s.measure_began);
  }
  REQUIRE(seen.began.size() == 1);
  w.menu = true;
  const Step s = flight.tick(true, now += 16'667, w);
  CHECK(s.finished);
  CHECK(s.measure_ended == std::optional<usize>(0));
}

TEST(bench_flight_clock_waits_for_the_next_player_at_the_window) {
  // The second area's player takes longer than its 1 s hold (120 ticks = 2 s at 60 Hz): the window holds t and
  // does not open before the player has landed.
  Flight flight(parse_flight(kTwoAreas));
  FakeWorld w;
  u64 now = 0;
  to_flying(flight, w, now);
  w.lag = 120;
  std::vector<usize> began;
  u32 started_at = 0;
  for (u32 i = 0; i < 20000 && flight.phase() == Phase::Fly; ++i) {
    w.advance();
    const Step s = flight.tick(true, now += 16'667, w);
    if (s.measure_began) {
      began.push_back(*s.measure_began);
      if (*s.measure_began == 1) started_at = i;
    }
    if (s.measure_began && *s.measure_began == 1) CHECK(near(w.at[0], 100.0f));
  }
  CHECK((began == std::vector<usize>{0, 1}));
  CHECK(started_at >= 295);
  CHECK(!flight.load_timed_out()[1]);
}

TEST(bench_flight_player_that_never_lands_is_reported) {
  Flight flight(parse_flight(kTwoAreas));
  FakeWorld w;
  u64 now = 0;
  to_flying(flight, w, now);
  w.lag = 100'000;
  const Seen seen = fly(flight, w, now, 20000);
  CHECK(flight.phase() == Phase::Done);
  CHECK((seen.began == std::vector<usize>{0, 1}));
  CHECK(flight.load_timed_out()[1]);
  CHECK(!flight.load_timed_out()[0]);
  CHECK(w.ended == 1);
  CHECK(!w.frozen);
}

TEST(bench_flight_measures_only_between_the_markers) {
  Flight flight(parse_flight(
      "player 0 0 0\na 0 0 0 0 0 0.5\nmeasured 1 0 0 0 0 1\nm 2 0 0 0 0 1\ncooldown 3 0 0 0 0 1\nz 4 0 0 0 0 1\n"));
  FakeWorld w;
  u64 now = 0;
  to_flying(flight, w, now);
  f32 began = -1, ended = -1;
  u32 ticks = 0;
  for (u32 i = 0; i < 2000 && flight.phase() == Phase::Fly; ++i) {
    w.advance();
    const Step s = flight.tick(true, now += 16'667, w);
    ++ticks;
    if (s.measure_began) began = static_cast<f32>(ticks) / 60.0f;
    if (s.measure_ended) ended = static_cast<f32>(ticks) / 60.0f;
  }
  CHECK(flight.phase() == Phase::Done);
  CHECK(near(ended - began, 2.0f, 0.02f));
  CHECK(near(began, 1.5f, 0.02f));
}

TEST(bench_flight_waits_for_collision_before_starting_camera) {
  Flight flight(parse_flight(kTwoAreas));
  FakeWorld w;
  w.collision = false;
  u64 now = 0;
  for (u32 i = 0; i < 700; ++i) {
    w.advance();
    (void)flight.tick(true, now += 16'667, w);
  }
  CHECK(flight.phase() == Phase::Load);
  CHECK(w.begun == 0);
  w.collision = true;
  (void)flight.tick(true, now += 16'667, w);
  CHECK(flight.phase() == Phase::Fly);
  CHECK(w.begun == 1);
  CHECK(!flight.load_timed_out()[0]);
}

TEST(bench_flight_load_wait_times_out_and_is_reported) {
  Flight flight(parse_flight(kTwoAreas));
  FakeWorld w;
  w.collision = false;
  u64 now = 0;
  const Seen seen = fly(flight, w, now, 20000);
  CHECK(flight.phase() == Phase::Done);
  CHECK(seen.finished);
  CHECK(flight.load_timed_out()[0]);
  CHECK(!flight.load_timed_out()[1]);
}

TEST(bench_flight_teleport_waits_while_active_even_at_destination) {
  Flight flight(parse_flight(kTwoAreas));
  FakeWorld w;
  // Already at the first area's player coordinates (0, 0, 0), but the engine teleport stays active for 20 ticks.
  w.at = {0, 0, 0};
  w.lag = 20;
  u64 now = 0;
  for (u32 i = 0; i < kReadyTicks + kAfterTicks + 10; ++i) {
    w.advance();
    (void)flight.tick(true, now += 16'667, w);
  }
  CHECK(flight.phase() == Phase::Teleport);
  CHECK(w.begun == 0);
  to_flying(flight, w, now);
  CHECK(flight.phase() == Phase::Fly);
  CHECK(w.begun == 1);
}
