// Frame-interval statistics. See include/larp/bench/stats.h.
// Derived from PengVIn (GPL-3.0-or-later).
#include "larp/bench/stats.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <vector>

namespace larp::bench {
namespace {

constexpr f64 kHitchNs = 8'000'000.0;

// Exact sum of u64 values, held as two 64-bit halves. Stands in for Rust's u128 accumulator,
// since MSVC has no 128-bit integer type.
struct Wide {
  u64 hi = 0;
  u64 lo = 0;
};

// A 128-bit sum.
Wide sum_wide(std::span<const u64> values) {
  Wide w;
  for (const u64 v : values) {
    const u64 before = w.lo;
    w.lo += v;
    if (w.lo < before) {
      ++w.hi;  // carry; a sum of 2^64 values of 2^64 each is not reachable in practice
    }
  }
  return w;
}

// Rust `u128 as f64`: round to nearest, ties to even.
f64 wide_to_f64(const Wide& w) {
  if (w.hi == 0) {
    return static_cast<f64>(w.lo);  // a single u64 converts with correct rounding in hardware
  }
  const int bits = 128 - std::countl_zero(w.hi);
  const int shift = bits - 53;  // at least 12, since bits >= 65
  const auto bit = [&w](int i) -> bool {
    return i >= 64 ? ((w.hi >> (i - 64)) & 1u) != 0 : ((w.lo >> i) & 1u) != 0;
  };
  u64 mantissa = 0;
  for (int i = bits - 1; i >= shift; --i) {
    mantissa = (mantissa << 1) | (bit(i) ? 1u : 0u);
  }
  const bool half = bit(shift - 1);
  bool sticky = false;
  for (int i = 0; i < shift - 1 && !sticky; ++i) {
    sticky = bit(i);
  }
  if (half && (sticky || (mantissa & 1u) != 0)) {
    ++mantissa;  // may reach 2^53, which is still exact
  }
  return std::ldexp(static_cast<f64>(mantissa), shift);
}

// Drops zero-length intervals, sorts ascending.
std::vector<u64> sorted_intervals(std::span<const u64> intervals) {
  std::vector<u64> sorted;
  sorted.reserve(intervals.size());
  for (const u64 ns : intervals) {
    if (ns > 0) {
      sorted.push_back(ns);
    }
  }
  std::sort(sorted.begin(), sorted.end());
  return sorted;
}

f64 median_ns(std::span<const u64> sorted) {
  const usize middle = sorted.size() / 2;
  if (sorted.size() % 2 == 1) {
    return static_cast<f64>(sorted[middle]);
  }
  return (static_cast<f64>(sorted[middle - 1]) + static_cast<f64>(sorted[middle])) / 2.0;
}

f64 hitch_threshold(std::span<const u64> sorted) {
  const f64 median = median_ns(sorted);
  return std::max(median * 2.0, median + kHitchNs);
}

// The slowest `ceil(N / divisor)` intervals, averaged before inverting.
std::optional<f64> low_fps(std::span<const u64> sorted, usize divisor) {
  if (sorted.size() < divisor) {
    return std::nullopt;
  }
  const usize slowest = sorted.size() / divisor + (sorted.size() % divisor != 0 ? 1 : 0);
  const f64 mean_ns = wide_to_f64(sum_wide(sorted.last(slowest))) / static_cast<f64>(slowest);
  return 1e9 / mean_ns;
}

// The mirror of the 1% low: the shortest `ceil(N / 100)` intervals, averaged before inverting. With
// fewer than 100 intervals `ceil(N / 100)` is one, so the single fastest interval is the window.
f64 fastest_fps(std::span<const u64> sorted) {
  const usize fastest = sorted.size() / 100 + (sorted.size() % 100 != 0 ? 1 : 0);
  const f64 mean_ns = wide_to_f64(sum_wide(sorted.first(fastest))) / static_cast<f64>(fastest);
  return 1e9 / mean_ns;
}

// Nearest-rank quantile of the ascending intervals, from `minimum` intervals.
std::optional<f64> quantile_ms(std::span<const u64> sorted, f64 share, usize minimum) {
  if (sorted.size() < minimum) {
    return std::nullopt;
  }
  const f64 raw_rank = std::ceil(static_cast<f64>(sorted.size()) * share);
  usize rank = static_cast<usize>(raw_rank);
  if (rank < 1) {
    rank = 1;  // .max(1)
  }
  return static_cast<f64>(sorted[rank - 1]) * 1e-6;
}

std::optional<Summary> summarize_sorted(std::span<const u64> sorted) {
  if (sorted.empty()) {
    return std::nullopt;
  }
  const u64 min = sorted.front();
  const u64 max = sorted.back();
  const Wide total = sum_wide(sorted);
  const auto [low_1_percent_fps, low_0_1_percent_fps] = lows_from_sorted_intervals(sorted);
  Summary summary;
  summary.interval_count = static_cast<u64>(sorted.size());
  summary.mean_fps = static_cast<f64>(sorted.size()) * 1e9 / wide_to_f64(total);
  summary.low_1_percent_fps = low_1_percent_fps;
  summary.low_0_1_percent_fps = low_0_1_percent_fps;
  summary.fastest_1_percent_fps = fastest_fps(sorted);
  summary.median_frame_ms = median_ns(sorted) * 1e-6;
  summary.p99_frame_ms = quantile_ms(sorted, 0.99, 100);
  summary.p999_frame_ms = quantile_ms(sorted, 0.999, 1'000);
  summary.min_frame_ms = static_cast<f64>(min) * 1e-6;
  summary.max_frame_ms = static_cast<f64>(max) * 1e-6;
  return summary;
}

}  // namespace

u64 SegmentWindow::duration_ns() const noexcept {
  return end_ns > start_ns ? end_ns - start_ns : 0;
}

bool SegmentWindow::contains(u64 at) const noexcept {
  return start_ns <= at && at < end_ns;
}

std::optional<SegmentWindow> segment_window(std::span<const SegmentBoundary> boundaries, Segment segment) {
  std::optional<SegmentBoundary> start;
  std::optional<SegmentBoundary> end;
  usize matches = 0;
  for (const SegmentBoundary& boundary : boundaries) {
    if (boundary.segment != segment) {
      continue;
    }
    ++matches;
    if (matches == 1) {
      start = boundary;
    } else if (matches == 2) {
      end = boundary;
    }
  }
  // Exactly two matching boundaries: a third one makes the Rust `matching.next().is_none()` check fail.
  if (matches != 2) {
    return std::nullopt;
  }
  if (!(start->started && !end->started && start->at_ns < end->at_ns)) {
    return std::nullopt;
  }
  return SegmentWindow{segment, start->at_ns, end->at_ns};
}

f64 Summary::min_fps() const noexcept {
  return 1000.0 / max_frame_ms;
}

std::optional<SegmentStats> segment_stats(std::span<const FrameSample> frames, Segment segment) {
  std::vector<u64> intervals;
  for (const FrameSample& frame : frames) {
    if (frame.segment == segment) {
      intervals.push_back(frame.frame_ns);
    }
  }
  const std::vector<u64> sorted = sorted_intervals(intervals);
  std::optional<Summary> summary = summarize_sorted(sorted);
  if (!summary) {
    return std::nullopt;
  }
  const f64 threshold = hitch_threshold(sorted);
  SegmentStats stats;
  stats.segment = segment;
  stats.summary = *summary;
  for (const FrameSample& frame : frames) {
    if (frame.segment == segment && static_cast<f64>(frame.frame_ns) > threshold) {
      stats.hitches.push_back(Hitch{frame.at_ns, frame.frame_ns});
    }
  }
  return stats;
}

std::optional<Summary> summarize_intervals(std::span<const u64> intervals) {
  const std::vector<u64> sorted = sorted_intervals(intervals);
  return summarize_sorted(sorted);
}

std::pair<std::optional<f64>, std::optional<f64>> lows_from_sorted_intervals(std::span<const u64> sorted) {
  return {low_fps(sorted, 100), low_fps(sorted, 1'000)};
}

}  // namespace larp::bench
