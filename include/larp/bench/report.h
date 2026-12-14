// A benchmark run's result: the presents measured at each stop of the route, their statistics (stats.h)
// and the JSON written to `<title data>/benchmarks/`.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "larp/bench/stats.h"
#include "larp/core/base.h"

namespace larp::bench {

// The presents of one stop's measured turn, in order (nanoseconds on one monotonic clock).
struct StopFrames {
  std::string name;
  std::vector<u64> present_ns;
  bool load_timed_out = false;
};

struct RunInfo {
  std::string layer;    // the GPU layer: "cpp" or "rust"
  std::string started;  // UTC, ISO 8601
  std::string route;    // "tour" or the route file
  std::string kind;     // "tour" (stops, one turn each) or "flight" (areas, a camera flown along the streets)
  std::string build;    // larp.exe's build line
  std::string settings; // the run's settings line, as the log has it
  std::optional<std::string> lost;  // why the route ended early, if it did
};

// The intervals of one stop: each present minus the one before it (none across stops).
[[nodiscard]] std::vector<u64> stop_intervals(const StopFrames& stop);

// Frames longer than max(2 x median, median + 8 ms).
[[nodiscard]] u64 hitch_count(std::span<const u64> intervals);

struct StopResult {
  std::string name;
  bool load_timed_out = false;
  std::optional<Summary> summary;
  u64 hitches = 0;
};

struct RunResult {
  std::vector<StopResult> stops;
  std::optional<Summary> overall;  // every stop's intervals together
  u64 hitches = 0;
};

[[nodiscard]] RunResult evaluate(const std::vector<StopFrames>& stops);

// The JSON document of a run (schema "larp-neo-bench-1").
[[nodiscard]] std::string report_json(const RunInfo& info, const RunResult& result);
// One line for the log: mean fps, 1% and 0.1% lows, median and p99 frame times, hitches.
[[nodiscard]] std::string summary_line(const RunResult& result);

}  // namespace larp::bench
