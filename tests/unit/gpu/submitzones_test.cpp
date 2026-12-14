// The submit path's time by place for the perf log (submitzones::times): nothing summed while off, a place entered
// inside another interrupts it, the waits and host calls are summed apart, and the line.
#include <optional>
#include <string>

#include "check.h"
#include "larp/gpu/submitzones.h"

using namespace larp;
namespace sz = larp::gpu::submitzones;

namespace {
usize at(sz::Place place) { return static_cast<usize>(place); }
usize at(sz::Kind kind) { return static_cast<usize>(kind); }
}  // namespace

TEST(gpu_submitzones_times_off_sum_nothing) {
  sz::times::set_on(false);
  (void)sz::times::take();
  {
    const sz::Opened submission = sz::submission();
    sz::to(sz::Place::Plan);
    const sz::Opened land = sz::enter(sz::Place::Land);
    sz::host([] {});
  }
  const sz::times::Sums sums = sz::times::take();
  CHECK(sums.place_begun == (std::array<u64, sz::times::kPlaces>{}));
  CHECK(sums.place_ticks == (std::array<u64, sz::times::kPlaces>{}));
  CHECK(sums.kind_made == (std::array<u64, sz::times::kKinds>{}));
  CHECK(!sz::times::line(sums, 1.0, 100.0).has_value());
}

TEST(gpu_submitzones_times_by_place) {
  sz::times::set_on(true);
  (void)sz::times::take();
  // A stage outside any place is no one's.
  sz::to(sz::Place::Steps);
  for (int i = 0; i < 2; ++i) {
    const sz::Opened submission = sz::submission();
    sz::to(sz::Place::Plan);
    {
      // A place entered inside a stage: the stage goes on after it.
      const sz::Opened land = sz::enter(sz::Place::Land);
      sz::host([] {});
      const sz::Zone waiting = sz::within(sz::Kind::Landings);
    }
    sz::to(sz::Place::Steps);
    CHECK(sz::host([] { return 7; }) == 7);
  }
  // Turned off between a place's begin and its end: its guard still ends it, and later ones begin nothing.
  {
    const sz::Opened present = sz::enter(sz::Place::Present);
    sz::times::set_on(false);
  }
  {
    const sz::Opened present = sz::enter(sz::Place::Present);
    sz::to(sz::Place::Execute);
  }
  const sz::times::Sums sums = sz::times::take();
  CHECK(sums.place_begun[at(sz::Place::Lock)] == 2 && sums.place_begun[at(sz::Place::Plan)] == 2);
  CHECK(sums.place_begun[at(sz::Place::Steps)] == 2 && sums.place_begun[at(sz::Place::Land)] == 2);
  CHECK(sums.place_begun[at(sz::Place::Present)] == 1 && sums.place_begun[at(sz::Place::Execute)] == 0);
  CHECK(sums.kind_made[at(sz::Kind::Host)] == 4 && sums.kind_made[at(sz::Kind::Landings)] == 2);
  CHECK(sums.kind_made[at(sz::Kind::Lock)] == 0);
  // Taken: the next take has nothing.
  CHECK(sz::times::take().place_begun == (std::array<u64, sz::times::kPlaces>{}));
}

TEST(gpu_submitzones_times_line) {
  sz::times::Sums sums;
  // 10 MHz ticks: 100 ns each. Two frames.
  sums.place_begun[at(sz::Place::Lock)] = 24;
  sums.place_ticks[at(sz::Place::Lock)] = 2'000;      // 0.2 ms: 0.10 a frame
  sums.place_begun[at(sz::Place::Steps)] = 24;
  sums.place_ticks[at(sz::Place::Steps)] = 50'000;    // 5 ms: 2.50 a frame
  sums.place_begun[at(sz::Place::Present)] = 2;
  sums.place_ticks[at(sz::Place::Present)] = 8'000;   // 0.8 ms: 0.40 a frame
  sums.kind_made[at(sz::Kind::Host)] = 30;
  sums.kind_ticks[at(sz::Kind::Host)] = 20'000;       // 2 ms: 1.00 a frame
  const std::optional<std::string> line = sz::times::line(sums, 2.0, 100.0);
  REQUIRE(line.has_value());
  CHECK(*line ==
        "the submit path's time by place (LARP_PERF_LOG), ms a frame over 2 frames, threads added up: 12.0 submissions "
        "a frame, 2.60 ms in all of their stages: the submission lock 0.10; steps (copies, refreshes, fills) 2.50; "
        "outside a submission: the title's present 0.40; inside any of these, the layer's own host calls 1.00 (15.0 a "
        "frame), waits for landings or the card 0.00 (0.0 a frame), waits for the submission lock 0.00 (0.0 a frame)");
  CHECK(!sz::times::line(sz::times::Sums{}, 2.0, 100.0).has_value());
}
