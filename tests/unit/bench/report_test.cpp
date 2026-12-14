// bench/report.h: intervals per stop, hitches, and the JSON document.
#include <cmath>
#include <string>
#include <vector>

#include "check.h"
#include "larp/bench/report.h"

using namespace larp;
using namespace larp::bench;

namespace {
StopFrames steady(std::string name, u64 from, u64 step_ns, usize presents) {
  StopFrames s;
  s.name = std::move(name);
  for (usize i = 0; i < presents; ++i) s.present_ns.push_back(from + i * step_ns);
  return s;
}
}  // namespace

TEST(bench_report_intervals_stay_inside_a_stop) {
  const StopFrames s = steady("a", 1000, 16'000'000, 4);
  const auto iv = stop_intervals(s);
  REQUIRE(iv.size() == 3);
  CHECK(iv[0] == 16'000'000);
  StopFrames none;
  none.present_ns = {5};
  CHECK(stop_intervals(none).empty());
}

TEST(bench_report_hitches_over_twice_the_median_or_median_plus_8ms) {
  // Median 10 ms: the threshold is max(20, 18) = 20 ms; 20 ms itself is not a hitch.
  std::vector<u64> iv(100, 10'000'000);
  iv.push_back(20'000'000);
  iv.push_back(20'000'001);
  iv.push_back(50'000'000);
  CHECK(hitch_count(iv) == 2);
  // Median 4 ms: the threshold is max(8, 12) = 12 ms.
  std::vector<u64> fast(100, 4'000'000);
  fast.push_back(11'000'000);
  fast.push_back(13'000'000);
  CHECK(hitch_count(fast) == 1);
  CHECK(hitch_count({}) == 0);
}

TEST(bench_report_evaluates_each_stop_and_all_together) {
  // 60 fps at one stop, 30 fps at the other: the overall mean is the harmonic one.
  const std::vector<StopFrames> stops = {steady("a", 0, 16'666'667, 601), steady("b", 50'000'000'000, 33'333'333, 301)};
  const RunResult r = evaluate(stops);
  REQUIRE(r.stops.size() == 2);
  REQUIRE(r.stops[0].summary.has_value());
  CHECK(std::fabs(r.stops[0].summary->mean_fps - 60.0) < 0.01);
  CHECK(std::fabs(r.stops[1].summary->mean_fps - 30.0) < 0.01);
  REQUIRE(r.overall.has_value());
  CHECK(r.overall->interval_count == 900);
  CHECK(std::fabs(r.overall->mean_fps - 900.0 / 20.0) < 0.01);
  CHECK(r.hitches == 0);
}

TEST(bench_report_json_has_the_fields) {
  RunInfo info;
  info.layer = "cpp";
  info.started = "2026-12-13T04:00:00Z";
  info.route = "tour";
  info.kind = "flight";
  info.build = "larp-neo test";
  info.settings = "resolution=2560x1440 \"quoted\"";
  const RunResult r = evaluate({steady("a", 0, 16'666'667, 200)});
  const std::string j = report_json(info, r);
  CHECK(j.find("\"schema\": \"larp-neo-bench-1\"") != std::string::npos);
  CHECK(j.find("\"layer\": \"cpp\"") != std::string::npos);
  CHECK(j.find("\"route_kind\": \"flight\"") != std::string::npos);
  CHECK(j.find("\"complete\": true") != std::string::npos);
  CHECK(j.find("\\\"quoted\\\"") != std::string::npos);
  CHECK(j.find("\"name\": \"a\"") != std::string::npos);
  CHECK(j.find("\"mean_fps\": 60.000") != std::string::npos);
  // 199 intervals: a 1% low, no 0.1% low.
  CHECK(j.find("\"low_0_1_percent_fps\": null") != std::string::npos);
  info.lost = "stop 2 not reached";
  CHECK(report_json(info, r).find("\"complete\": false") != std::string::npos);
  CHECK(summary_line(r).find("60.0 fps mean") != std::string::npos);
  CHECK(summary_line(RunResult{}) == "no frames measured");
}
