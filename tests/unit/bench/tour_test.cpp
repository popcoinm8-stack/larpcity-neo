// bench/tour.h: the route parser, the pan, and the machine on a fake world.
#include <cmath>
#include <numbers>
#include <string>
#include <vector>

#include "check.h"
#include "larp/bench/tour.h"

using namespace larp;
using namespace larp::bench;

namespace {

// A world where a teleport lands `lag` ticks after it is asked, and collision loads `load` ticks after arrival.
struct FakeWorld final : World {
  std::array<f32, 3> at{0, 0, 0};
  std::optional<std::array<f32, 3>> going;
  u32 lag = 5;
  u32 since_ask = 0;
  u32 since_arrive = 0;
  u32 load = 10;
  bool collision = true;
  std::vector<std::string> calls;
  std::vector<std::pair<f32, f32>> cams;

  void advance() {
    if (going) {
      if (++since_ask >= lag) {
        at = *going;
        going.reset();
        since_arrive = 0;
      }
    } else {
      ++since_arrive;
    }
  }
  Ped player() override { return {1, 2}; }
  std::array<f32, 3> coords(Ped) override { return at; }
  void request_collision(std::array<f32, 3>) override {}
  bool collision_loaded() override { return collision && !going && since_arrive >= load; }
  void max_wanted_level(i32 l) override { calls.push_back("wanted " + std::to_string(l)); }
  void invincible(Ped, bool on) override { calls.push_back(on ? "invincible" : "mortal"); }
  void start_teleport(std::array<f32, 3> to, f32) override {
    going = to;
    since_ask = 0;
    calls.push_back("teleport");
  }
  bool teleport_active() override { return going.has_value(); }
  void stop_teleport() override { calls.push_back("stop"); }
  void set_clock(u32 h, u32 m) override { calls.push_back("clock " + std::to_string(h) + ":" + std::to_string(m)); }
  void set_weather(u32 w) override { calls.push_back(w == joaat("sunny") ? "weather sunny" : "weather ?"); }
  void cam_relative(f32 h, f32 p) override { cams.emplace_back(h, p); }
};

// Ticks at 60 Hz until `stop` returns true or `most` ticks; the steps seen.
std::vector<Step> run(Tour& tour, FakeWorld& w, u64& now_us, u32 most) {
  std::vector<Step> steps;
  for (u32 i = 0; i < most && tour.phase() != Phase::Done && tour.phase() != Phase::Lost; ++i) {
    w.advance();
    now_us += 16'667;
    const Step s = tour.tick(true, now_us, w);
    if (s.measure_began || s.measure_ended || s.finished) steps.push_back(s);
  }
  return steps;
}

}  // namespace

TEST(bench_tour_builtin_route_parses) {
  std::string why;
  const auto stops = parse_route(builtin_tour(), &why);
  REQUIRE(stops.size() == 7);
  CHECK(why.empty());
  CHECK(stops[0].name == "busydowntown");
  CHECK(std::fabs(stops[0].at[0] - -652.87f) < 1e-3f);
  CHECK(std::fabs(stops[6].at[1] - 1533.61f) < 1e-3f);
  CHECK(!stops[3].heading.has_value());
  CHECK(stops[5].dwell == 150);
}

TEST(bench_tour_parse_rejects_bad_lines) {
  std::string why;
  CHECK(parse_route("a 1 2", &why).empty());
  CHECK(why.find("line 1") != std::string::npos);
  CHECK(parse_route("a 1 x 3", &why).empty());
  CHECK(parse_route("# only a comment\n\n", &why).empty());
  CHECK(why == "no stops");
  const auto one = parse_route("spot 1 2 3  # comment\n", &why);
  REQUIRE(one.size() == 1);
  CHECK(one[0].dwell == 600);
  const auto headed = parse_route("spot 1 2 3 1.5 20", &why);
  REQUIRE(headed.size() == 1);
  CHECK((headed[0].heading == std::optional<f32>(1.5f)));
  CHECK(headed[0].dwell == 20);
}

TEST(bench_tour_joaat) {
  // The title's string hash: case-folded, so names hash alike in any case.
  CHECK(joaat("sunny") == joaat("SUNNY"));
  CHECK(joaat("") == 0);
  CHECK(joaat("a") != joaat("b"));
}

TEST(bench_tour_pan_turns_once_and_survives_stalls) {
  Pan p = Pan::turn(kSpinTurnMs, 0);
  CHECK(std::fabs(p.goal - 2.0 * std::numbers::pi) < 1e-9);
  // A 1 s stall moves the pan no further than 50 ms would.
  p.step(1'000'000);
  CHECK(std::fabs(p.turned - p.rate * 50'000.0) < 1e-9);
  // The heading turns clockwise (negative) and stays in (-pi, pi].
  CHECK(p.heading() < 0.0f);
  u64 t = 1'000'000;
  while (!p.done()) {
    t += 16'667;
    const f32 h = p.step(t);
    CHECK(h > -std::numbers::pi_v<f32> - 1e-4f && h <= std::numbers::pi_v<f32> + 1e-4f);
  }
  CHECK(p.turned == p.goal);
  CHECK(std::fabs(p.heading()) < 1e-4f);
}

TEST(bench_tour_runs_every_stop_and_measures_each_turn) {
  auto stops = parse_route("a 100 0 1 - 10\nb 0 100 1 - 10\n");
  Tour tour(std::move(stops), 1'000);
  FakeWorld w;
  u64 now = 0;
  const auto steps = run(tour, w, now, 20'000);
  CHECK(tour.phase() == Phase::Done);
  // Each turn begins once its stop has loaded and ends before the next teleport.
  REQUIRE(steps.size() == 4);
  CHECK((steps[0].measure_began == std::optional<usize>(0)));
  CHECK((steps[1].measure_ended == std::optional<usize>(0)));
  CHECK((steps[1].measure_began == std::nullopt));
  CHECK(!steps[1].finished);
  CHECK((steps[2].measure_began == std::optional<usize>(1)));
  CHECK((steps[3].measure_ended == std::optional<usize>(1)));
  CHECK(steps[3].finished);
  // The fixed conditions once, before the first teleport.
  REQUIRE(w.calls.size() >= 4);
  CHECK(w.calls[0] == "wanted 0");
  CHECK(w.calls[1] == "clock 12:0");
  CHECK(w.calls[2] == "weather sunny");
  CHECK(w.calls[3] == "invincible");
  // The camera ends level-headed at the aim pitch.
  REQUIRE(!w.cams.empty());
  CHECK((w.cams.back() == std::pair<f32, f32>(0.0f, kAimPitch)));
  CHECK(tour.load_timed_out().size() == 2);
  CHECK(!tour.load_timed_out()[0]);
}

TEST(bench_tour_waits_for_the_player_first) {
  Tour tour(parse_route("a 1 0 1 - 10\n"));
  FakeWorld w;
  for (u32 i = 0; i < 1000; ++i) tour.tick(false, i * 16'667ull, w);
  CHECK(tour.phase() == Phase::Ready);
  CHECK(w.calls.empty());
}

TEST(bench_tour_load_wait_runs_out_and_is_reported) {
  Tour tour(parse_route("a 100 0 1 - 10\n"), 1'000);
  FakeWorld w;
  w.collision = false;
  u64 now = 0;
  run(tour, w, now, 20'000);
  CHECK(tour.phase() == Phase::Done);
  REQUIRE(tour.load_timed_out().size() == 1);
  CHECK(tour.load_timed_out()[0]);
}

TEST(bench_tour_lost_when_the_teleport_never_lands) {
  Tour tour(parse_route("a 100 0 1 - 10\n"), 1'000);
  FakeWorld w;
  w.lag = 1'000'000;
  u64 now = 0;
  const auto steps = run(tour, w, now, 20'000);
  CHECK(tour.phase() == Phase::Lost);
  CHECK(tour.lost_why().find("not reached") != std::string::npos);
  REQUIRE(!steps.empty());
  CHECK(steps.back().finished);
}
