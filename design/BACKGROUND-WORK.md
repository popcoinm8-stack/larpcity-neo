# The driver's background shader work: what it costs in play, and a switch that stops it

Measured 2026-12-14 and 15 on one PC. Every figure is from that PC.

## Summary

- On an RTX 5080 at 3840x2160 the slow frames and hitches of a run are, to a large part, the graphics driver's own
  background work on shaders ("D3D Background Thread"s). While it runs, the process takes about 11.3 cores where
  it otherwise takes about 7.3, and the title's submit path gets slower because both want the same cores.
- A 27-line opt-in switch, `LARP_NEO_BACKGROUND_WORK=off` (or `=noprofile`), asks Direct3D to stop that work once
  loading is done (`ID3D12Device6::SetBackgroundProcessingMode`). With it, on every tree and both translations
  tested: no change to the picture, the 99th-percentile frame 9 to 14% shorter, hitches from 5–17 a run to 0–4.
- With the switch on, the translation `LARP_SHADER_OPT=saturate` is a clear gain as well (about 2 ms of a 27 ms
  frame on plain main); without the switch its gain is hidden behind worse slow frames.
- **Windows takes the call only with Developer Mode on.** With it off the call is refused, the refusal is logged,
  and the run is the run without the switch (measured). Every figure "with the switch" was measured with Developer
  Mode on. It is an administrator's setting with wider effects; nothing here asks a player to turn it on.
- One 49-minute play session: the switch held throughout (the driver never the busiest thread) and nothing
  broke, but the frame rate fell over the session for a reason not found. See section 5.

## The PC and the method

- RTX 5080 16 GB (driver 621.47), Ryzen 7 9800X3D, Windows 11 26300, 3840x2160 borderless, DLSS balanced
  (preset K), DLSS frame generation 2x through Streamline, Reflex boost, 60 frame cap. Frame times below are the
  title's own frames, before frame generation.
- The in-game benchmark of pull request 340 (PengVIn's `streets` flight route: 7 areas, about 5 minutes, 8,600 to
  8,800 frames a run). A hitch is a frame longer than max(2 x median, median + 8 ms) of its area.
- Runs were unattended: a script waits for the log's "every queued one is made, the title gets its input", presses
  the confirm key, and closes the title after "benchmark: run over". Saves are copied before each run and checked
  byte for byte after it. About 90 runs in all.
- "Driver busiest" counts the five-second windows of a flight (58) in which a `D3D Background Thread` is the
  busiest thread of the process, from the perf log's `cpu: process N cores, busiest threads:` line.
- The settings switches in use throughout: `LARP_DLSS_PRESET=K`, `LARP_FG_BACKEND=streamline`, `LARP_VIGNETTE=off`,
  `LARP_IEEE_MUL=1`, `LARP_NATIVE_F16=1`, `LARP_MESH_ONE_WAVE=1`, `LARP_OPT_RECORD_PRIORITY=1`,
  `LARP_NEO_GEOMETRY_WHOLE=1`, `LARP_NEO_RT_COUNTS_ON_CARD=1`, `LARP_NEO_KEEP_WORLD_LOAD=1`,
  `LARP_NEO_CARD_RESERVE=1`, `LARP_NEO_CARD_TRIM=1`, `LARP_MINIDUMP=1`, `LARP_PERF_LOG=1`. On plain main those it
  does not know are ignored.

## 1. Validation on the pull request's own code

Tree: Test 13's main + the switch + the benchmark of pull request 340, and nothing else (the switch's tree cannot
fly the route without the benchmark). A fresh copy of the install: empty title caches, and the title's driver
caches moved aside (NVIDIA's `DXCache` file for the executable and its `D3DSCache` folder), so the first run made
everything. One run a cell.

| Translation | Switch | Median frame | 99th percentile | 1% low | Hitches | Process cores | Driver busiest |
|---|---|---|---|---|---|---|---|
| default | unset | 27.88 ms | 39.5 ms | 19.5 fps | 13 | 11.2 | 58 of 58 |
| default | `noprofile` | 27.66 ms | 35.4 ms | 24.3 fps | 4 | 7.0 | 0 of 58 |
| default | `off` | 27.39 ms | 36.5 ms | 26.3 fps | 0 | 6.9 | 0 of 58 |
| `saturate` | unset | 26.33 ms | 39.9 ms | 20.9 fps | 5 | 11.4 | 57 of 58 |
| `saturate` | `noprofile` | 25.47 ms | 33.9 ms | 25.7 fps | 2 | 7.3 | 0 of 58 |
| `saturate` | `off` | 25.34 ms | 34.2 ms | 28.1 fps | 0 | 7.3 | 0 of 58 |
| `saturate` | `off`, Developer Mode **off** | 26.63 ms | 38.0 ms | 21.3 fps | 4 | 11.3 | 56 of 58 |

The busy city area's 99th percentile: default 60.1 ms unset, 40.1 `noprofile`, 38.0 `off`; `saturate` 56.1 unset,
34.5 `noprofile`, 36.0 `off`.

**First runs with nothing cached** (the same copy):

| | Start to the menu | Median | 99th percentile | Hitches | Driver busiest |
|---|---|---|---|---|---|
| default, `off`, title and driver caches empty | 632 s, 58,711 pipelines made | 27.59 ms | 38.6 ms | 9 | 0 of 58 |
| `saturate`, unset, its translations not yet made | 1,088 s, 74,553 made | 26.36 ms | 38.2 ms | 17 | 58 of 58 |

**The call and where it lands.** The switch logs one line, immediately before the line that ends the warmup hold:

```
16:21:51.300952Z gpu: background work (LARP_NEO_BACKGROUND_WORK): Direct3D's background processing mode set asked=off hr=0
16:21:51.301225Z gpu: pipelines: every queued one is made, the title gets its input made=83811
16:22:01.542089Z bench: benchmark: first script tick frame=1308

16:27:38.677280Z gpu: background work (LARP_NEO_BACKGROUND_WORK): ... asked=noprofile hr=0
16:27:38.677683Z gpu: pipelines: every queued one is made, the title gets its input made=83813

Developer Mode off:
16:39:20.821124Z gpu: background work (LARP_NEO_BACKGROUND_WORK): ... asked=off hr=2289696813
16:39:20.821449Z gpu: pipelines: every queued one is made, the title gets its input made=83818
```

`hr=2289696813` is `0x887A002D`, `DXGI_ERROR_SDK_COMPONENT_MISSING`. That run then behaves as the unset run does
(the last row of the table): the failure path leaves normal behaviour intact.

**The picture.** The PC's owner watched the validation build with the default translation and with `saturate`
(the `saturate`, unset run) and saw nothing wrong with the image; the unset runs visibly hitched, which the
numbers agree with.

## 2. The same on the tree the work was found on

Tree: Test 13 with this author's open pull requests (376 shader passes, 442 submit path), the benchmark (340) and
its camera fix (456), and eleven other open pull requests merged locally. A long-used install: its driver caches
had many hours of play behind them.

| | default, 14 runs | `saturate`, 15 runs | default + `off`, 2 runs | `saturate` + `off`, 5 runs |
|---|---|---|---|---|
| Median frame, whole route | 24.28 to 24.54 ms | 23.96 to 24.26 ms | 23.91, 24.09 ms | 23.33 to 23.65 ms (-3.7%) |
| 99th percentile | 34.6 to 37.3 ms | 34.5 to 38.0 ms | 32.2, 33.1 ms (-9%) | 31.0 to 31.9 ms (-13%) |
| Hitches a run | 0 to 2 | 0 to 15 | 0, 1 | 0, 0, 0, 2, 0 |
| 1% low (mean) | 26.1 fps | 23.4 fps | 29.0 fps | 30.2 fps |
| Process cores | 7.6 | 11.4 | 7.5 | 7.7 |
| Driver busiest, of 58 | 0 to 6 | 51 to 56 | 0 | 0 |

- By area, `saturate` + `off` against the default: median -5.9% busybeach, -3.1% clothingstore, -7.0%
  roadconstructionsite, -5.9% yhotelentrance, -7.6% fast, +0.5% golfisland, **+4.3% busydowntown**; 99th
  percentile -7 to -16% in all seven.
- The busydowntown cost is the switch's, not the translation's: +4.7% with the default translation and the
  switch. The driver's background work seems to be worth that much to the usual frame there.
- `saturate` + `noprofile`, one run: 23.43 ms, 99th percentile 31.8 ms, no hitch. The same as `off`.
- Here the default translation's driver threads were quiet without the switch (0 to 6 windows), where on the fresh
  copy of section 1 they were busy for the whole flight. A long-used install has had this work done for the
  default translation; a new install, or a translation the driver has not seen, has not.
- It does not settle within a session or over sessions: ten `saturate` runs one after another without the switch
  had the driver busy in 51 to 56 windows in every one.

## 3. A new install with the switch on from the first start

A fresh copy of the tree of section 2, empty title caches, driver caches moved aside, `saturate` + `off`:

| | 1, cold | 2 | 3 | the long-used install |
|---|---|---|---|---|
| Start to the menu | 551 s, 58,586 made | 14 s | 10 s | |
| Median frame | 23.84 ms | 23.76 ms | 23.76 ms | 23.33 to 23.65 ms |
| 99th percentile | 33.2 ms | 34.0 ms | 31.8 ms | 31.0 to 31.9 ms |
| Hitches | 8 | 2 | 0 | 0 to 2 |
| 1% low | 25.1 fps | 27.4 fps | 30.1 fps | 28.9 to 31.1 fps |

Nothing breaks. By the third run the slow frames are those of the long-used install; the median stays about 1%
behind it.

**Does letting the driver work first close that 1%?** On the same copy, two more runs with the switch unset (the
driver busy throughout; its `D3DSCache` folder grew from 1,494 to 1,854 MB; 24.52 ms / 13 hitches, then 24.12 / 5),
then two with `off`: 23.67 ms / 99th 32.1 / 0 hitches and 23.90 / 31.5 / 0. The median did not move. The 99th
percentile after is at the long-used install's level, but it had already reached 31.8 ms in run 3 before any of
this, so two warming runs are not shown to help. A two-copy comparison from the same cold start would settle it;
not run.

## 4. What did nothing on this PC

On the tree of section 2, each within the default's own spread (about 1.1% of the median) in one to three runs:
`LARP_OPT_EARLY_HEAP_SEND`, `LARP_OPT_EARLY_COPY_SIGNAL`, `LARP_OPT_FEED_CURSOR`, `LARP_ONE_QUEUE=1`, the three send
switches together, `LARP_SUBMIT_AHEAD` (it ran with frame generation: no lost or black frames),
`LARP_AUDIO_DECODE_THREAD` with `LARP_DSTORAGE_WORKER_HANDLES`. That is what a PC limited by its card should show.
`LARP_SHADER_RELMASK=1`: +1.6% in two warm runs, measured without the switch. `LARP_SHADER_OPT=cswords`, `csbias`,
`combined`, `dense`, `livemesh` were set aside for slow frames **before** the cause was known; all of them
deserve a second look with the switch on.

Also ruled out: DirectStorage 1.4 as a source of frames (the title's storage is not a limit here: 116 MB/s in
flight, queued median 0.21 ms), and the size of NVIDIA's cache file (16 GiB allocated, 10.5 GiB used).

## 5. A 49-minute play session with the switch on

2026-12-15, the PC's owner, ordinary play with missions, **in-game night** (every benchmark flight above is in
daylight). Tree: Test 13's main with only this author's pull requests' content (this switch, the shader passes,
the submit-path fixes, the benchmark). `LARP_SHADER_OPT=saturate`, `LARP_NEO_BACKGROUND_WORK=off`, Developer Mode
on, the perf log on. 579 five-second windows, 119,384 frames, from one minute after the menu to the title's end.

- **The call was accepted** (`hr=0`), once, as the hold ended.
- **The driver's background threads were the busiest thread in 0 of 579 windows.** The process took 8.2 cores on
  average. So what the switch does in a five-minute flight it does for 49 minutes.
- **Nothing broke:** no crash, no error line, no frame dropped for want of a pipeline. Six pipelines were made
  during play, all in the first five minutes; the start loaded 89,486 from the cache and made none.
- **The frame rate fell as the session went on**, and this is not explained:

  | Minutes | Usual frame | Windows (of ~59) whose 99th percentile is over 33.3 ms | 1% low, median of windows | Card busy | Draws a frame | Preparing a frame |
  |---|---|---|---|---|---|---|
  | 0-5 | 18.9 ms | 11 | 36.7 fps | 55% | 2,338 | 1.3 ms |
  | 5-10 | 23.1 ms | 15 | 36.7 fps | 81% | 1,620 | 1.8 ms |
  | 10-15 | 25.2 ms | 30 | 29.8 fps | 84% | 3,964 | 2.6 ms |
  | 15-20 | 27.3 ms | 21 | 31.8 fps | 92% | 8,065 | 3.1 ms |
  | 20-25 | 27.3 ms | 8 | 34.1 fps | 91% | 5,505 | 2.0 ms |
  | 25-30 | 25.2 ms | 11 | 34.1 fps | 86% | 5,202 | 2.5 ms |
  | 30-35 | 27.3 ms | 33 | 29.8 fps | 84% | 5,790 | 4.1 ms |
  | 35-40 | 25.2 ms | 35 | 29.8 fps | 81% | 5,176 | 4.5 ms |
  | 40-45 | 27.3 ms | 37 | 26.5 fps | 73% | 6,334 | 4.7 ms |
  | 45-50 | 29.4 ms | 38 | 23.8 fps | 77% | 6,948 | 4.7 ms |

  In the last twenty minutes the card is less busy while the frames get longer, and the submit path's preparing
  time has gone from about 2 to about 4.7 ms a frame: the processor's side has become the limit. Whether that is
  what was on screen (missions, more draws) or something that grows with the length of a session is not known,
  and one session cannot say. Nor can it say whether the switch has any part in it: there is no session without
  the switch to set beside it. That comparison is the next thing owed.
- 239 of the 579 windows have a 99th percentile over 33.3 ms, 34 over 50 ms. The longest single frames: 940 ms
  twice (in the first minute after loading, and at minute 48), 403, 268, 252, 235 ms.
- **What the slow frames of this session went with** (567 windows): loading from disk. A window's 99th
  percentile follows the megabytes the title read in it (r = 0.72) more closely than anything else in the log. In
  the quarter of windows that read the most (1,268 MB in five seconds, median) 134 of 141 have a 99th percentile
  over 33.3 ms and 30 have a frame over 50 ms; in the quarter that read the least (37 MB), 6 of 141 and none. Of
  the 87 windows with a frame over 50 ms, 54 are heavy reading, 6 are at a switch of frame generation (the two
  longest frames, 940 and 403 ms, are both there), 27 are neither. 189 of the 237 windows under 30 frames a
  second are simply heavy scenes (usual frame 27 ms or more). The owner's account of the last twenty minutes:
  missions and driving in the city at night. So the fall in the table above is most likely what was on screen,
  but that is not shown. None of it is the driver's background work (0 of 579), pipelines (6 made) or card
  memory.
- **Followed up on a fast sweep through the city** (the benchmark's `stress` route, 3.5 minutes, four runs:
  27.7 to 27.9 ms, 99th percentile 37.6 to 38.7 ms). The slow frames follow reading there too (r = 0.67 to 0.77)
  and go with the card being *less* busy (r = -0.86) and with requests waiting longer for a worker (r = +0.87).
  It is not the cost of unpacking: of the process's 9.7 cores the title's own threads take 8.3 and the storage
  workers 0.8 (1.45 at most). Nor is it the workers' priority or the staging buffer: workers at normal priority
  (two runs), above normal, and a 512 MB staging buffer all land inside the four plain runs' spread.
- **Twenty-three more flights of that sweep, none of which moves the 99th percentile** (controls: 27.45 to
  27.94 ms, 37.4 to 38.9 ms, 0 to 5 hitches). Settings, one flight each: the title's `Sleep(2)` polls on a timer
  of 1 ms and 0.5 ms (a local switch; the median follows the count of those polls, r = 0.96, as an effect and not
  a cause), `LARP_NEO_SLEEP1_US=1`, `LARP_DSTORAGE_WORKERS=32`, `LARP_OPT_EARLY_COPY_SIGNAL=1`,
  `LARP_OPT_FEED_CURSOR=1`, `LARP_TEXTURE_AT_CACHE=1`, `LARP_WAIT_SPIN_US=100` (a core more, 0.8 ms slower),
  `LARP_NEO_GEOMETRY_WHOLE=0`. Open pull requests merged in: #33 (once), #43 (three times), #44 (once), #58
  (once), all four (three times: 0.4 ms off the median, nothing off the 99th percentile); the figures are in a
  comment on each.
- **One thing does move it, the wrong way:** `LARP_DSTORAGE_WORKERS=4` gives 45.4 ms, 17 hitches and requests
  waiting 176 ms at the 99th percentile for a worker (19 to 21 ms otherwise). So reading that falls behind does
  make long frames; with the default number of workers it does not fall behind on this route. What ties a
  frame's length to reading at the default is still open.
- Card memory: the game's share was lowered by Windows from 15,209 MB to 14,762 MB after seven minutes and to
  14,420 MB at the end (other programs on the card); the game used 12,580 MB at most. Headroom never under 1.8 GB.
- Streamline frame generation was switched off and on 15 times by the title (menus, cutscenes) without a fault.

## 6. In place of Developer Mode: four things tried, none works

Asked: can the same be had where Developer Mode is off? Microsoft's specification of this call says only the two
disabling modes and `COMMIT_RESULTS_HIGH_PRIORITY` need it; `COMMIT_RESULTS` and `DISCARD_PREVIOUS` do not, and
the "D3D Background Thread"s are the runtime's own, at idle priority. Local test switches (not in this pull
request), **Developer Mode off**, `saturate`, the long-used install, the tree of section 5, one run each but one:

| | Median | 99th percentile | Hitches | Process cores | Driver busiest, of 58 |
|---|---|---|---|---|---|
| nothing set | 24.26 ms | 36.6 ms | 5 | 11.4 | 53 |
| the background threads kept to one core (CPU sets), two runs | 24.00, 23.89 ms | 38.2, 36.0 ms | 23, 9 | 9.8 | 40, 42 |
| kept to two cores | 24.45 ms | 38.7 ms | 12 | 11.1 | 53 |
| `COMMIT_RESULTS` with an event, as the hold ends | 24.18 ms | 36.2 ms | 3 | 11.6 | 52 |
| `DISCARD_PREVIOUS`, as the hold ends | 24.32 ms | 38.8 ms | 10 | 11.4 | 55 |
| for comparison, `off` with Developer Mode on (section 2) | 23.33 to 23.65 ms | 31.0 to 31.9 ms | 0 to 2 | 7.7 | 0 |

- Both calls were taken (`hr=0`) with Developer Mode off, and neither changed anything: the commit's event was
  signalled at once (nothing to commit before a frame is drawn), and the work went on as before.
- Keeping the eight background threads (priority -15, as the specification says) to one core took 1.6 cores off
  the process and made the slow frames no better and the hitches worse. They do not hurt by taking processor
  time from the title's threads in any simple way; holding them back seems to make the title wait on them.
- Not tried: `COMMIT_RESULTS` after real frames have been drawn, and NVIDIA's profile settings.

So Developer Mode is, for now, the only way this switch does anything.

## 7. What is not known

- **A long session, still.** Section 5 is one session: the switch holds for 49 minutes, and the frame rate
  falls over those 49 minutes for a reason not found. A session of the same play without the switch is needed.
- Why the driver does this work again at every start for a translation it has seen in earlier sessions. Finding
  that would be the fix for everyone, with no call and no Developer Mode.
- Other cards and drivers (nothing from AMD or Intel), a card with less memory, a processor with fewer cores
  (where the contention should be worse and the switch worth more).
- `off` against `noprofile`: one or two runs each; they are not told apart by these numbers.
- The validation of section 1 is one run a cell.

## 8. The code

`background_work_after_hold()` in `src/gpu/pipeline_make_win.cpp` is called first in `end_hold()`. Unset, it
returns before touching Direct3D. The `LARP_NEO_` prefix keeps the switch out of the warm manifest's identity.
