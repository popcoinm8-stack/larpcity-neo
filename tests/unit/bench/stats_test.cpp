// Derived from PengVIn (GPL-3.0-or-later).
#include <array>
#include <cmath>
#include <variant>
#include <vector>

#include "check.h"
#include "larp/bench/stats.h"

using namespace larp;
using namespace larp::bench;

namespace {

// The measured shape of a real export: a 26.6 ms median with four late presents immediately
// followed by a ~1.3 ms repeat present.
std::vector<u64> export_shape_intervals() {
  std::vector<u64> frames(1'000, 26'600'000);
  const std::array<std::array<u64, 3>, 4> pairs{{
      {100, 48'779'086, 1'940'664},
      {300, 42'783'409, 1'661'311},
      {500, 54'145'708, 1'242'627},
      {700, 51'822'868, 1'334'619},
  }};
  for (const auto& p : pairs) {
    const auto index = static_cast<usize>(p[0]);
    frames[index] = p[1];
    frames[index + 1] = p[2];
  }
  return frames;
}

// Builds a FrameSample whose at_ns and frame_ns are both `ms` milliseconds.
FrameSample sample_ms(u64 ms, Segment segment) {
  return FrameSample{ms * 1'000'000, ms * 1'000'000, std::nullopt, std::nullopt, segment, std::nullopt,
                     std::nullopt, std::nullopt};
}

}  // namespace

TEST(bench_stats_fractional_tail_counts_include_the_next_slowest_frame) {
  std::vector<u64> frames(1'001, 10'000'000);
  frames[1] = 40'000'000;
  frames[55] = 200'000'000;

  const auto summary = summarize_intervals(frames);
  REQUIRE(summary.has_value());

  CHECK(std::fabs(*summary->low_1_percent_fps - 33.333333333333336) < 1e-12);
  CHECK(std::fabs(*summary->low_0_1_percent_fps - 8.333333333333334) < 1e-12);
}

TEST(bench_stats_the_fastest_slice_averages_the_shortest_hundredth_instead_of_one_repeat_present) {
  const auto summary = summarize_intervals(export_shape_intervals());
  REQUIRE(summary.has_value());

  // Ten shortest of 1,000: the four repeat presents and six ordinary frames.
  CHECK(std::fabs(summary->fastest_1_percent_fps - 60.3212) < 1e-4);
  CHECK(std::fabs(summary->min_frame_ms - 1.242627) < 1e-12);
}

TEST(bench_stats_the_fastest_slice_is_one_interval_below_a_hundred_samples) {
  // (interval count, expected fastest FPS). Two shortest of the 101: the 16 ms frame and the first 20 ms frame.
  const std::array<std::pair<usize, f64>, 4> cases{{
      {1, 62.5},
      {99, 62.5},
      {100, 62.5},
      {101, 55.555555555555556},
  }};
  for (const auto& [count, expected_fps] : cases) {
    std::vector<u64> frames(count, 20'000'000);
    frames[0] = 16'000'000;
    const auto summary = summarize_intervals(frames);
    REQUIRE(summary.has_value());
    CHECK(std::fabs(summary->fastest_1_percent_fps - expected_fps) < 1e-6);
  }
}

TEST(bench_stats_interval_extraction_cuts_at_end_and_each_discontinuity) {
  const SegmentWindow window{Segment::Measured, 10, 40};
  // (id, at_ns, accepted)
  const std::array<Present, 9> presents{{
      {1, 9, true},
      {2, 10, true},
      {3, 14, true},
      {4, 17, false},
      {5, 20, true},
      {7, 24, true},
      {8, 24, true},
      {9, 28, true},
      {10, 40, true},
  }};
  std::vector<std::pair<Present, std::monostate>> input;
  for (const Present& p : presents) {
    input.emplace_back(p, std::monostate{});
  }
  const std::span<const std::pair<Present, std::monostate>> view(input);

  const auto intervals = frame_intervals(view, window);
  std::vector<std::pair<u64, u64>> frames;
  for (const auto& [frame, payload] : intervals) {
    (void)payload;
    frames.emplace_back(frame.present_id, frame.frame_ns);
  }
  CHECK((frames == std::vector<std::pair<u64, u64>>{{3, 4}, {9, 4}}));
}

TEST(bench_stats_hitches_are_strictly_over_the_measured_segment_threshold) {
  const std::array<FrameSample, 6> frames{{
      sample_ms(16, Segment::Measured),
      sample_ms(16, Segment::Measured),
      sample_ms(16, Segment::Measured),
      sample_ms(32, Segment::Measured),
      sample_ms(33, Segment::Measured),
      sample_ms(150, Segment::Cooldown),
  }};
  const auto stats = segment_stats(frames, Segment::Measured);
  REQUIRE(stats.has_value());
  CHECK(stats->summary.interval_count == 5);
  CHECK((stats->hitches == std::vector<Hitch>{Hitch{33'000'000, 33'000'000}}));
}
