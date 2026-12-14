#include "larp/bench/report.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace larp::bench {

namespace {

std::string escaped(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 2);
  out += '"';
  for (const char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (static_cast<u8>(c) < 0x20) {
          out += std::format("\\u{:04x}", static_cast<u8>(c));
        } else {
          out += c;
        }
    }
  }
  out += '"';
  return out;
}

std::string number(f64 v) { return std::isfinite(v) ? std::format("{:.3f}", v) : "null"; }
std::string number(const std::optional<f64>& v) { return v ? number(*v) : "null"; }

std::string summary_json(const std::optional<Summary>& s, u64 hitches, std::string_view indent) {
  if (!s) return "null";
  const std::string in = std::string(indent) + "  ";
  std::string out = "{\n";
  out += std::format("{}\"frames\": {},\n", in, s->interval_count);
  out += std::format("{}\"mean_fps\": {},\n", in, number(s->mean_fps));
  out += std::format("{}\"low_1_percent_fps\": {},\n", in, number(s->low_1_percent_fps));
  out += std::format("{}\"low_0_1_percent_fps\": {},\n", in, number(s->low_0_1_percent_fps));
  out += std::format("{}\"median_frame_ms\": {},\n", in, number(s->median_frame_ms));
  out += std::format("{}\"p99_frame_ms\": {},\n", in, number(s->p99_frame_ms));
  out += std::format("{}\"p999_frame_ms\": {},\n", in, number(s->p999_frame_ms));
  out += std::format("{}\"min_frame_ms\": {},\n", in, number(s->min_frame_ms));
  out += std::format("{}\"max_frame_ms\": {},\n", in, number(s->max_frame_ms));
  out += std::format("{}\"hitches\": {}\n", in, hitches);
  out += std::string(indent) + "}";
  return out;
}

}  // namespace

std::vector<u64> stop_intervals(const StopFrames& stop) {
  std::vector<u64> out;
  for (usize i = 1; i < stop.present_ns.size(); ++i) {
    const u64 a = stop.present_ns[i - 1];
    const u64 b = stop.present_ns[i];
    if (b > a) out.push_back(b - a);
  }
  return out;
}

u64 hitch_count(std::span<const u64> intervals) {
  std::vector<u64> sorted;
  for (const u64 v : intervals)
    if (v != 0) sorted.push_back(v);
  if (sorted.empty()) return 0;
  std::ranges::sort(sorted);
  const usize n = sorted.size();
  // The middle one, or the mean of the middle two.
  const f64 median =
      n % 2 == 1 ? static_cast<f64>(sorted[n / 2]) : (static_cast<f64>(sorted[n / 2 - 1]) + static_cast<f64>(sorted[n / 2])) / 2.0;
  const f64 threshold = std::max(2.0 * median, median + 8'000'000.0);
  return static_cast<u64>(std::ranges::count_if(sorted, [&](u64 v) { return static_cast<f64>(v) > threshold; }));
}

RunResult evaluate(const std::vector<StopFrames>& stops) {
  RunResult r;
  std::vector<u64> all;
  for (const StopFrames& s : stops) {
    const std::vector<u64> iv = stop_intervals(s);
    StopResult sr;
    sr.name = s.name;
    sr.load_timed_out = s.load_timed_out;
    sr.summary = summarize_intervals(iv);
    sr.hitches = hitch_count(iv);
    r.hitches += sr.hitches;
    all.insert(all.end(), iv.begin(), iv.end());
    r.stops.push_back(std::move(sr));
  }
  r.overall = summarize_intervals(all);
  return r;
}

std::string report_json(const RunInfo& info, const RunResult& result) {
  std::string out = "{\n";
  out += "  \"schema\": \"larp-neo-bench-1\",\n";
  out += std::format("  \"lows_definition\": {},\n", escaped(kLowsDefinition));
  out += std::format("  \"layer\": {},\n", escaped(info.layer));
  out += std::format("  \"started\": {},\n", escaped(info.started));
  out += std::format("  \"route\": {},\n", escaped(info.route));
  out += std::format("  \"route_kind\": {},\n", escaped(info.kind));
  out += std::format("  \"build\": {},\n", escaped(info.build));
  out += std::format("  \"settings\": {},\n", escaped(info.settings));
  out += std::format("  \"complete\": {},\n", info.lost ? "false" : "true");
  out += std::format("  \"lost\": {},\n", info.lost ? escaped(*info.lost) : "null");
  out += std::format("  \"overall\": {},\n", summary_json(result.overall, result.hitches, "  "));
  out += "  \"stops\": [";
  for (usize i = 0; i < result.stops.size(); ++i) {
    const StopResult& s = result.stops[i];
    out += i == 0 ? "\n" : ",\n";
    out += "    {\n";
    out += std::format("      \"name\": {},\n", escaped(s.name));
    out += std::format("      \"load_timed_out\": {},\n", s.load_timed_out ? "true" : "false");
    out += std::format("      \"stats\": {}\n", summary_json(s.summary, s.hitches, "      "));
    out += "    }";
  }
  out += result.stops.empty() ? "]\n" : "\n  ]\n";
  out += "}\n";
  return out;
}

std::string summary_line(const RunResult& result) {
  if (!result.overall) return "no frames measured";
  const Summary& s = *result.overall;
  const auto opt = [](const std::optional<f64>& v) { return v ? std::format("{:.1f}", *v) : std::string("-"); };
  return std::format("{} frames: {:.1f} fps mean, 1% low {}, 0.1% low {}, median {:.2f} ms, p99 {} ms, {} hitches",
                     s.interval_count, s.mean_fps, opt(s.low_1_percent_fps), opt(s.low_0_1_percent_fps),
                     s.median_frame_ms, opt(s.p99_frame_ms), result.hitches);
}

}  // namespace larp::bench
