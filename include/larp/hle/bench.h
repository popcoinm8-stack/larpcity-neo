// The in-game benchmark (LARP_BENCHMARK): a script hook calls the title's natives once a frame on its
// script thread and drives the route of bench/tour.h or bench/flight.h; every present is timed while a stop's
// camera turn (or a flight's area) is measured, and the result goes to
// `<title data>/benchmarks/<time>-<layer>.json` and the log.
//
// LARP_BENCHMARK=tour runs the built-in seven-stop tour; a path runs a route file. A file of
// `name x y z [heading|- [dwell]]` lines is a tour (LARP_BENCHMARK_SPIN_MS sets each stop's turn, default
// 11300 ms, one full turn). A file with `area NAME` lines is a flight: a script camera flies the streets
// without a stop (the format is in bench/flight.h), the player stands at each area's place, and each area is
// measured. No flight route is shipped: make one from your own copy of the title and point
// LARP_BENCHMARK at it. The report's `route_kind` says which ran.
// The title 1.0.2.1 only (PE timestamp 1794606036): another build is refused and the game runs as usual.
// Derived from PengVIn (GPL-3.0-or-later).
#pragma once

#include "larp/core/base.h"
#include "larp/core/platform.h"

namespace larp::hle::bench {

enum class Layer : u8 { Cpp, Rust };

// Before any title thread runs: reads LARP_BENCHMARK and, when asked, places the script hook.
// `results` is the title's data folder (its benchmarks/ is made at the end of a run).
void install(uptr base, const Path& results) noexcept;

// Every presented frame, from the GPU layer that presents it.
void presented(Layer layer) noexcept;

}  // namespace larp::hle::bench
