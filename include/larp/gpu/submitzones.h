// The submit path's zones in the profiler (port of larp-gpu submitzones.rs;
// builds that are its client, LARP_TRACY; nothing otherwise): the title's
// queue calls and present, the frame event wait, the layer's places around a
// submission (enter), the stages of a submission one after another inside it
// (submission, to), and the waits and host calls inside those (within, host).
//
// A place entered is a zone until its guard goes; a stage is a zone from its
// `to` until the next one or the end of the place it is in. A place entered
// inside a stage is a zone inside the stage's, its own stages end with it,
// and the stage goes on after it: zones end in the order they began.
// A reader of the trace finds the frames by "the title's present".
//
// The same hooks sum the time by place for the perf log (times; LARP_PERF_LOG,
// nothing otherwise, in every build): where the submitting thread's time
// goes, stage by stage, without a profiler.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <utility>

#include "larp/core/base.h"

namespace larp::gpu::submitzones {

// A place or stage that has a zone.
enum class Place : u8 {
  // Host::submit, stage by stage.
  Lock,        // Waiting for the submission lock.
  Plan,        // plan_card_order.
  Blocked,     // late_blocked and the settle or wait it asks for.
  Sweep,       // The sweep, with the settle made for it.
  Begin,       // make_waiting, shadow::preparing.
  AskOnce,     // The one write-watch asking, its rechecks and the settles they ask for.
  Steps,       // run_deferred of each list (with its planned fills' wait).
  Preludes,    // prelude of each list.
  Flush,       // Batch::flush.
  Snapshots,   // ask_once_end, take_snapshots, the settle for card results.
  PiecesSend,
  TextureSend,
  SmallSend,
  CardBefore,
  Execute,     // The host's ExecuteCommandLists of the lists, its Signal, the card clock's signal.
  After,       // After the send: the ranges the flight declares, until the return.
  Sync,        // A submission that is waited for: from its execute to the return.
  // Outside Host::submit.
  Queue,       // The title's ExecuteCommandLists, outside what is below.
  Join,        // execute_late around its submission: joining the line of flights.
  Most,        // execute_late after the join: the settle or wait it asks for.
  Land,        // land: landed flights' lists reset and kept.
  Release,     // queue::release_held, outside the submissions it makes.
  Present,     // The title's present, outside the above.
  Signal,      // The title's queue Signal.
  Wait,        // The title's queue Wait.
  FrameWait,   // The frame event wait (frame::wait, sleeping to the tick).
};

// A wait or host call inside a place (within).
enum class Kind : u8 {
  Landings,  // Waiting for flights to land, or for the card.
  Lock,      // Waiting for the submission lock outside a submission.
  Host,      // A host call of the layer's own: list resets and closes, ExecuteCommandLists, UpdateTileMappings, signals.
};

// The zone's name in the trace.
[[nodiscard]] const char* name(Place place) noexcept;
[[nodiscard]] const char* name(Kind kind) noexcept;

// Whether this build is the profiler's client (larp_tracy::ON).
#if defined(LARP_TRACY)
inline constexpr bool kOn = true;
#else
inline constexpr bool kOn = false;
#endif

// A zone of the profiler, ended when it goes (larp_tracy::Zone); nothing in
// a build that is not its client, and nothing where no profiler listens.
class Zone {
 public:
  Zone() noexcept = default;  // Zone::off()
  Zone(Zone&& other) noexcept
      : open_(std::exchange(other.open_, false)),
        id_(other.id_),
        kind_(other.kind_),
        since_(std::exchange(other.since_, 0)) {}
  Zone& operator=(Zone&& other) noexcept {
    if (this != &other) {
      end();
      open_ = std::exchange(other.open_, false);
      id_ = other.id_;
      kind_ = other.kind_;
      since_ = std::exchange(other.since_, 0);
    }
    return *this;
  }
  ~Zone() { end(); }
  // A zone named `name` (a string that lives for the process), begun now.
  [[nodiscard]] static Zone at(const char* name) noexcept;
  [[nodiscard]] bool open() const noexcept { return open_; }

 private:
  friend Zone within(Kind kind);
  void end() noexcept;
  bool open_ = false;
  u32 id_ = 0;
  // The perf log's time of a wait or host call (times): its kind, and since when in thread::ticks (0: not timed).
  Kind kind_ = Kind::Host;
  u64 since_ = 0;
};

// A place's zone and the stage it interrupts, until the guard goes.
class [[nodiscard]] Opened {
 public:
  Opened() noexcept = default;
  Opened(Opened&& other) noexcept
      : live_(std::exchange(other.live_, false)),
        zone_(std::move(other.zone_)),
        outer_(std::move(other.outer_)),
        timed_(std::exchange(other.timed_, false)),
        outer_in_(other.outer_in_),
        outer_at_(other.outer_at_) {}
  Opened& operator=(Opened&&) = delete;
  ~Opened();

 private:
  friend Opened enter(Place place);
  friend Opened submission();
  void time_begin(Place place) noexcept;
  void time_end() noexcept;
  bool live_ = false;
  Zone zone_;
  Zone outer_;
  // The perf log's time by place (times): whether this guard began one, and the place it interrupted, if any.
  bool timed_ = false;
  bool outer_in_ = false;
  Place outer_at_ = Place::Lock;
};

// In `place` until the guard goes.
Opened enter(Place place);
// Host::submit until the guard goes: its first stage is the lock.
Opened submission();
// The next stage of a submission (or the next part of a place).
void to(Place place);
// A wait or host call, a zone until it goes.
[[nodiscard]] Zone within(Kind kind);
// `f`, a host call of the layer's own (Kind::Host).
template <class F>
decltype(auto) host(F&& f) {
  const Zone host_zone = within(Kind::Host);
  return std::forward<F>(f)();
}

// The time by place for the perf log. A thread's time is its place's from the place's begin (enter, submission, to)
// until the next stage, a place entered inside it, or its end; a place entered inside another interrupts it, so no
// time is counted twice. The waits and host calls (within) are summed apart: they lie inside the places' time.
// Off (the default), a hook is one load and a branch; on, it reads the clock once and adds to a sum.
namespace times {

inline constexpr usize kPlaces = static_cast<usize>(Place::FrameWait) + 1;
inline constexpr usize kKinds = static_cast<usize>(Kind::Host) + 1;

void set_on(bool on) noexcept;
[[nodiscard]] bool on() noexcept;

// What was summed since the last take, in thread::ticks, and how often each place began and each kind was made.
struct Sums {
  std::array<u64, kPlaces> place_ticks{};
  std::array<u64, kPlaces> place_begun{};
  std::array<u64, kKinds> kind_ticks{};
  std::array<u64, kKinds> kind_made{};
};
[[nodiscard]] Sums take() noexcept;

// The line of `sums` per frame over `frames`, `ns_per_tick` nanoseconds a tick (none: nothing was summed).
[[nodiscard]] std::optional<std::string> line(const Sums& sums, f64 frames, f64 ns_per_tick);

}  // namespace times

}  // namespace larp::gpu::submitzones
