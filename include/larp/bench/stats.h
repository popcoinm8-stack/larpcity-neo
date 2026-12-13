// larp bench: frame-interval statistics for a benchmark run.
// Derived from PengVIn (GPL-3.0-or-later).
#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "larp/core/base.h"

namespace larp::bench {

inline constexpr std::string_view kLowsDefinition = "worst_frame_time_mean_v1";

struct ShaderObjectCache {
  std::string key;
  usize listed = 0;

  friend bool operator==(const ShaderObjectCache&, const ShaderObjectCache&) = default;
};

enum class Segment : u8 {
  Warmup,
  Measured,
  Cooldown,
};

struct SegmentBoundary {
  Segment segment = Segment::Warmup;
  u64 at_ns = 0;
  bool started = false;

  friend bool operator==(const SegmentBoundary&, const SegmentBoundary&) = default;
};

struct SegmentWindow {
  Segment segment = Segment::Warmup;
  u64 start_ns = 0;
  u64 end_ns = 0;

  [[nodiscard]] u64 duration_ns() const noexcept;
  // Start inclusive, end exclusive)
  [[nodiscard]] bool contains(u64 at_ns) const noexcept;

  friend bool operator==(const SegmentWindow&, const SegmentWindow&) = default;
};

// A segment exists when it has exactly one start and one later end.
[[nodiscard]] std::optional<SegmentWindow> segment_window(std::span<const SegmentBoundary> boundaries,
                                                          Segment segment);

struct Present {
  u64 id = 0;
  u64 at_ns = 0;
  bool accepted = false;

  friend bool operator==(const Present&, const Present&) = default;
};

struct FrameInterval {
  u64 present_id = 0;
  u64 at_ns = 0;
  u64 frame_ns = 0;

  friend bool operator==(const FrameInterval&, const FrameInterval&) = default;
};

// Both accepted presents must be inside the window, with adjacent IDs and increasing timestamps.
// The Rust version is a lazy iterator adapter; this port returns the same items eagerly, in order.
template <class T>
[[nodiscard]] std::vector<std::pair<FrameInterval, T>> frame_intervals(
    std::span<const std::pair<Present, T>> presents, SegmentWindow window) {
  std::vector<std::pair<FrameInterval, T>> out;
  std::optional<Present> previous;
  for (const auto& [present, payload] : presents) {
    const bool accepted = present.accepted && window.contains(present.at_ns);
    // mem::replace: the previous slot becomes this present only when it was accepted.
    const std::optional<Present> last = previous;
    previous = accepted ? std::optional<Present>(present) : std::nullopt;
    if (!last) {
      continue;
    }
    // checked_add(1) == Some(present.id): the last ID must not be u64 max.
    const bool adjacent = last->id != ~u64{0} && last->id + 1 == present.id;
    if (accepted && adjacent && last->at_ns < present.at_ns) {
      out.emplace_back(FrameInterval{present.id, present.at_ns, present.at_ns - last->at_ns}, payload);
    }
  }
  return out;
}

// An interval ending at `at_ns`, between two consecutive accepted presents.
struct FrameSample {
  u64 at_ns = 0;
  u64 frame_ns = 0;
  std::optional<u64> cpu_busy_ns;
  std::optional<u64> gpu_busy_ns;
  Segment segment = Segment::Warmup;
  std::optional<u64> compiles;
  std::optional<u64> links;
  std::optional<u64> hold_ns;

  friend bool operator==(const FrameSample&, const FrameSample&) = default;
};

struct Summary {
  u64 interval_count = 0;
  f64 mean_fps = 0.0;
  std::optional<f64> low_1_percent_fps;
  std::optional<f64> low_0_1_percent_fps;
  // The fastest 1%: `1000 / mean` of the shortest `ceil(N / 100)` intervals (see fastest_fps).
  f64 fastest_1_percent_fps = 0.0;
  f64 median_frame_ms = 0.0;
  std::optional<f64> p99_frame_ms;
  std::optional<f64> p999_frame_ms;
  // The raw shortest interval, kept for diagnosis rather than reported as a frame rate.
  f64 min_frame_ms = 0.0;
  f64 max_frame_ms = 0.0;

  [[nodiscard]] f64 min_fps() const noexcept;

  friend bool operator==(const Summary&, const Summary&) = default;
};

struct Hitch {
  u64 at_ns = 0;
  u64 frame_ns = 0;

  friend bool operator==(const Hitch&, const Hitch&) = default;
};

struct SegmentStats {
  Segment segment = Segment::Warmup;
  Summary summary;
  std::vector<Hitch> hitches;

  friend bool operator==(const SegmentStats&, const SegmentStats&) = default;
};

[[nodiscard]] std::optional<SegmentStats> segment_stats(std::span<const FrameSample> frames, Segment segment);

[[nodiscard]] std::optional<Summary> summarize_intervals(std::span<const u64> intervals);

// Returns (1% low, 0.1% low) for the ascending intervals.
[[nodiscard]] std::pair<std::optional<f64>, std::optional<f64>> lows_from_sorted_intervals(
    std::span<const u64> sorted);

}  // namespace larp::bench
