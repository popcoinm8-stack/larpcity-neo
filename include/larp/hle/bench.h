// The in-game benchmark (LARP_BENCHMARK): a script hook calls the title's natives once a frame on its
// script thread and drives the route of bench/tour.h; every present is timed while a stop's camera turn is
// measured, and the result goes to `<title data>/benchmarks/<time>-<layer>.json` and the log.
//
// LARP_BENCHMARK=tour runs the built-in seven-stop tour; a path runs a route file
// (`name x y z [heading|- [dwell]]` per line). LARP_BENCHMARK_SPIN_MS sets each stop's turn (default 11300 ms, one full turn).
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
