#include "larp/gpu/submitzones.h"

#include <atomic>
#include <format>
#include <string_view>

#include "larp/core/platform.h"

#if defined(LARP_TRACY)
#include <tracy/TracyC.h>
#endif

namespace larp::gpu::submitzones {

const char* name(Place place) noexcept {
  switch (place) {
    case Place::Lock: return "submit: the submission lock";
    case Place::Plan: return "submit: plan_card_order";
    case Place::Blocked: return "submit: late_blocked";
    case Place::Sweep: return "submit: sweep";
    case Place::Begin: return "submit: make_waiting";
    case Place::AskOnce: return "submit: the write-watch asking";
    case Place::Steps: return "submit: steps (copies, refreshes, fills)";
    case Place::Preludes: return "submit: preludes";
    case Place::Flush: return "submit: flushes";
    case Place::Snapshots: return "submit: snapshots";
    case Place::PiecesSend: return "submit: pieces_send";
    case Place::TextureSend: return "submit: texture_send";
    case Place::SmallSend: return "submit: small_send";
    case Place::CardBefore: return "submit: card_before";
    case Place::Execute: return "submit: execute and signal";
    case Place::After: return "submit: after the send";
    case Place::Sync: return "submit: waited-for submission";
    case Place::Queue: return "the title's ExecuteCommandLists";
    case Place::Join: return "execute_late: join the line";
    case Place::Most: return "execute_late: the wait under 256 lists";
    case Place::Land: return "land: lists reset";
    case Place::Release: return "release_held";
    case Place::Present: return "the title's present";
    case Place::Signal: return "the title's queue Signal";
    case Place::Wait: return "the title's queue Wait";
    case Place::FrameWait: break;
  }
  return "frame event wait";
}

const char* name(Kind kind) noexcept {
  switch (kind) {
    case Kind::Landings: return "wait: landings or the card";
    case Kind::Lock: return "wait: the submission lock";
    case Kind::Host: break;
  }
  return "host call";
}

// ---- The time by place (times) ----

namespace {

constexpr auto kRelaxed = std::memory_order_relaxed;

std::atomic<bool> g_timed{false};
std::array<std::atomic<u64>, times::kPlaces> g_place_ticks{};
std::array<std::atomic<u64>, times::kPlaces> g_place_begun{};
std::array<std::atomic<u64>, times::kKinds> g_kind_ticks{};
std::array<std::atomic<u64>, times::kKinds> g_kind_made{};

// The place this thread's time is counted under, and since when.
struct Timed {
  bool in = false;
  Place at = Place::Lock;
  u64 since = 0;
};
thread_local Timed t_timed;

// The clock's count, never the 0 that says "not timed".
u64 ticks_now() noexcept {
  const u64 t = thread::ticks();
  return t != 0 ? t : 1;
}

void spent(Place place, u64 from, u64 to) noexcept {
  if (to > from) g_place_ticks[static_cast<usize>(place)].fetch_add(to - from, kRelaxed);
}

// The next stage of the place this thread is in, if one is timed.
void time_to(Place place) noexcept {
  Timed& t = t_timed;
  if (!t.in) return;
  const u64 now = ticks_now();
  spent(t.at, t.since, now);
  t.at = place;
  t.since = now;
  g_place_begun[static_cast<usize>(place)].fetch_add(1, kRelaxed);
}

// A wait or host call that begins now, if the sums are on.
void time_within(Kind kind, Kind& zone_kind, u64& zone_since) noexcept {
  if (!g_timed.load(kRelaxed)) return;
  zone_kind = kind;
  zone_since = ticks_now();
}

void time_within_end(Kind kind, u64 since) noexcept {
  const u64 now = ticks_now();
  if (now > since) g_kind_ticks[static_cast<usize>(kind)].fetch_add(now - since, kRelaxed);
  g_kind_made[static_cast<usize>(kind)].fetch_add(1, kRelaxed);
}

}  // namespace

void Opened::time_begin(Place place) noexcept {
  if (!g_timed.load(kRelaxed)) return;
  Timed& t = t_timed;
  const u64 now = ticks_now();
  if (t.in) spent(t.at, t.since, now);
  timed_ = true;
  outer_in_ = t.in;
  outer_at_ = t.at;
  t = Timed{true, place, now};
  g_place_begun[static_cast<usize>(place)].fetch_add(1, kRelaxed);
}

void Opened::time_end() noexcept {
  if (!timed_) return;
  timed_ = false;
  Timed& t = t_timed;
  const u64 now = ticks_now();
  if (t.in) spent(t.at, t.since, now);
  // The place it interrupted goes on from here.
  t = Timed{outer_in_, outer_at_, now};
}

namespace times {

void set_on(bool on) noexcept { g_timed.store(on, kRelaxed); }
bool on() noexcept { return g_timed.load(kRelaxed); }

Sums take() noexcept {
  Sums s;
  for (usize i = 0; i < kPlaces; ++i) {
    s.place_ticks[i] = g_place_ticks[i].exchange(0, kRelaxed);
    s.place_begun[i] = g_place_begun[i].exchange(0, kRelaxed);
  }
  for (usize i = 0; i < kKinds; ++i) {
    s.kind_ticks[i] = g_kind_ticks[i].exchange(0, kRelaxed);
    s.kind_made[i] = g_kind_made[i].exchange(0, kRelaxed);
  }
  return s;
}

std::optional<std::string> line(const Sums& sums, f64 frames, f64 ns_per_tick) {
  u64 any = 0;
  for (const u64 n : sums.place_begun) any += n;
  for (const u64 n : sums.kind_made) any += n;
  if (any == 0) return std::nullopt;
  if (!(frames > 0)) frames = 1;
  const auto ms = [&](u64 ticks) { return static_cast<f64>(ticks) * ns_per_tick / 1e6 / frames; };
  const auto a_frame = [&](u64 n) { return static_cast<f64>(n) / frames; };
  // Host::submit's stages come first in Place, up to Sync.
  constexpr usize kStages = static_cast<usize>(Place::Sync) + 1;
  std::string stages, outside;
  u64 in_stages = 0;
  for (usize i = 0; i < kPlaces; ++i) {
    if (sums.place_ticks[i] == 0 && sums.place_begun[i] == 0) continue;
    const bool stage = i < kStages;
    std::string_view what = name(static_cast<Place>(i));
    if (constexpr std::string_view kSubmit = "submit: "; what.starts_with(kSubmit)) what.remove_prefix(kSubmit.size());
    std::string& to = stage ? stages : outside;
    if (!to.empty()) to += "; ";
    to += std::format("{} {:.2f}", what, ms(sums.place_ticks[i]));
    if (stage) in_stages += sums.place_ticks[i];
  }
  const auto kind = [&](Kind k) {
    const usize i = static_cast<usize>(k);
    return std::format("{:.2f} ({:.1f} a frame)", ms(sums.kind_ticks[i]), a_frame(sums.kind_made[i]));
  };
  return std::format(
      "the submit path's time by place (LARP_PERF_LOG), ms a frame over {:.0f} frames, threads added up: {:.1f} "
      "submissions a frame, {:.2f} ms in all of their stages: {}; outside a submission: {}; inside any of these, the "
      "layer's own host calls {}, waits for landings or the card {}, waits for the submission lock {}",
      frames, a_frame(sums.place_begun[static_cast<usize>(Place::Lock)]), ms(in_stages),
      stages.empty() ? std::string("none") : stages, outside.empty() ? std::string("none") : outside, kind(Kind::Host),
      kind(Kind::Landings), kind(Kind::Lock));
}

}  // namespace times

// ---- The profiler's zones ----

#if defined(LARP_TRACY)

namespace {

// The stage this thread is in.
thread_local Zone t_stage;

bool connected() noexcept { return TracyCIsConnected != 0; }

// A zone begun at a location allocated for it (the name is the zone's).
Zone of(Place place) noexcept { return connected() ? Zone::at(name(place)) : Zone(); }

}  // namespace

Zone Zone::at(const char* name) noexcept {
  Zone z;
  usize len = 0;
  while (name[len] != 0) ++len;
  const u64 location = ___tracy_alloc_srcloc_name(0, "", 0, "", 0, name, len, 0);
  const TracyCZoneCtx ctx = ___tracy_emit_zone_begin_alloc(location, 1);
  z.open_ = ctx.active != 0;
  z.id_ = ctx.id;
  return z;
}

void Zone::end() noexcept {
  if (since_ != 0) time_within_end(kind_, std::exchange(since_, 0));
  if (!open_) return;
  open_ = false;
  TracyCZoneCtx ctx;
  ctx.id = id_;
  ctx.active = 1;
  ___tracy_emit_zone_end(ctx);
}

Opened enter(Place place) {
  Opened o;
  o.live_ = true;
  o.zone_ = of(place);
  o.outer_ = std::move(t_stage);
  o.time_begin(place);
  return o;
}

Opened submission() {
  Opened o;
  o.live_ = true;
  o.zone_ = Zone::at("submission");
  o.outer_ = std::move(t_stage);
  t_stage = of(Place::Lock);
  o.time_begin(Place::Lock);
  return o;
}

Opened::~Opened() {
  time_end();
  if (!live_) return;
  // Its last stage, then itself, then the stage it interrupted goes on:
  // zones end in the order they began.
  t_stage = Zone();
  zone_ = Zone();
  t_stage = std::move(outer_);
}

void to(Place place) {
  t_stage = Zone();
  t_stage = of(place);
  time_to(place);
}

Zone within(Kind kind) {
  Zone z = connected() ? Zone::at(name(kind)) : Zone();
  time_within(kind, z.kind_, z.since_);
  return z;
}

#else

Zone Zone::at(const char*) noexcept { return Zone(); }
void Zone::end() noexcept {
  if (since_ != 0) time_within_end(kind_, std::exchange(since_, 0));
  open_ = false;
}
Opened enter(Place place) {
  Opened o;
  o.time_begin(place);
  return o;
}
Opened submission() {
  Opened o;
  o.time_begin(Place::Lock);
  return o;
}
Opened::~Opened() { time_end(); }
void to(Place place) { time_to(place); }
Zone within(Kind kind) {
  Zone z;
  time_within(kind, z.kind_, z.since_);
  return z;
}

#endif

}  // namespace larp::gpu::submitzones
