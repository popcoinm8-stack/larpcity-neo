// The title's vignette left out (after larp-hle screenfx.rs of larp's main,
// its `vignette` row alone; build 1.0.2.1 only).
//
// Once a frame the title builds its post-processing settings from the
// frame's time-of-day values (one f32 a variable) and the vignettes asked
// for that frame. The one call that does it is redirected: before it the
// vignette's values are made the ones that do nothing, and when it returns
// the title's own are put back, so nothing else it does with them changes.
// No shader is touched.
#pragma once

#include <string_view>

#include "larp/core/base.h"

namespace larp::hle::screenfx {

// Whether `value` (LARP_VIGNETTE's) leaves the vignette out: off, 0, false
// or no. Anything else, unset included, is as the title draws it.
[[nodiscard]] bool vignette_off(std::string_view value) noexcept;

// Leaves the vignette out from now on, if the image is build 1.0.2.1.
// `base` is the mapped title image and no title thread runs yet.
void install(std::string_view blake3_hex, uptr base) noexcept;

}  // namespace larp::hle::screenfx
