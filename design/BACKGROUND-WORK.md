# The driver's background shader work, and what it costs in play

Measured 2026-12-14 and 15 on one PC with the in-game benchmark of #340 (PengVIn's `streets` flight route, 7 areas,
about 5 minutes, 8,600 to 8,800 frames a run). Every figure here is from that PC; nothing was measured on AMD or
Intel cards, or on a card with less memory.

- RTX 5080 16 GB (driver 621.47), Ryzen 7 9800X3D, Windows 11 26300, 3840x2160 borderless, DLSS balanced (preset K),
  DLSS frame generation 2x through Streamline, Reflex boost, 60 frame cap.
- Build: Test 13 with the open pull requests #376, #442, #340, #456, #433, #445, #446, #447, #407, #380, #329 and five
  small fixes merged locally, plus the switch this pull request adds. Not the tree of this pull request: see "What
  is not known".
- The card is the limit on this PC in all 7 areas (Reflex holds the title 14 to 17 ms of a 24 ms frame).

## What was found

1. **The translations `LARP_SHADER_OPT=dense`, `livemesh` and `saturate` make the usual frame shorter here, and
   the slow frames longer.** Over 15 warm runs of `saturate` against 14 runs with the switch unset: the median
   frame is 3.6 to 5.0% shorter in four areas (busybeach, clothingstore, yhotelentrance, fast), but the 99th
   percentile is 4 to 22% longer in every area and a run has 0 to 15 hitches where the default has 0 to 2.
   `dense` and `livemesh` (2 and 3 warm runs) agree area by area. `cswords`, `csbias` and `combined` were slower
   or hitched more and were dropped.
2. **The slow frames are not the translation. They are the driver's background work.** In every run with one of
   these translations the busiest threads of the process are the driver's "D3D Background Thread"s for the whole
   flight (the busiest thread in 51 to 56 of 58 five-second windows; the process takes 11.4 cores against 7.6).
   With the default translation they are the busiest in 0 to 6 windows. The submit path's stages get slower at
   the same time (the lists' reset +1.3 ms a frame, preparing +0.7 ms): the title's threads and the driver's
   want the same cores.
3. **It does not settle.** Ten runs of `saturate` one after another (an hour of play) had the same driver work
   in each. The driver's own cache file (`%LOCALAPPDATA%\NVIDIA\DXCache`) did not change over those runs; the
   system's (`%LOCALAPPDATA%\D3DSCache`, 17 GB for this title) is written at each run's end. Why the work is
   done again at every start is not known.
4. **With the background work stopped after loading, the hitches go and the gain grows.**
   `LARP_NEO_BACKGROUND_WORK=off` calls `ID3D12Device6::SetBackgroundProcessingMode` with
   `DISABLE_BACKGROUND_WORK` once every queued pipeline is made. Five runs of `saturate` with it, and two of the
   default translation with it, against 14 runs of the default:

   | | default, 14 runs | `saturate`, 15 runs | default + `=off`, 2 runs | `saturate` + `=off`, 5 runs |
   |---|---|---|---|---|
   | Median frame, whole route | 24.28 to 24.54 ms | 23.96 to 24.26 ms | 23.91, 24.09 ms (-1.7%) | 23.33 to 23.65 ms (-3.7%) |
   | 99th percentile | 34.6 to 37.3 ms | 34.5 to 38.0 ms | 32.2, 33.1 ms (-9%) | 31.0 to 31.9 ms (-13%) |
   | Hitches a run | 0 to 2 | 0 to 15 | 0, 1 | 0, 0, 0, 2, 0 |
   | 1% low, frames a second (mean) | 26.1 | 23.4 | 29.0 | 30.2 |
   | Process, cores | 7.6 | 11.4 | 7.5 | 7.7 |
   | Driver thread the busiest, of 58 windows | 0 to 6 | 51 to 56 | 0 | 0 |

   By area, `saturate` with the background work off against the default: median -5.9% busybeach, -3.1%
   clothingstore, -7.0% roadconstructionsite, -5.9% yhotelentrance, -7.6% fast, +0.5% golfisland, +4.3%
   busydowntown; 99th percentile -7 to -16% in all seven.

   **The switch helps the default translation too**, though its driver threads were never the busiest: the 99th
   percentile is 4 to 12% shorter in all seven areas and the median 2 to 4% shorter in five. **The cost is the
   switch's, not the translation's:** busydowntown's median is 4.7% longer with the default translation and the
   switch, the same as with `saturate` (+4.3%). The driver's background work seems to be worth that much there.

   `=noprofile` (`DISABLE_PROFILING_BY_SYSTEM`, the lighter setting: work already queued may finish, nothing new
   is measured) with `saturate`, one run: 23.43 ms, 99th percentile 31.8 ms, no hitch, the driver's thread the
   busiest in 0 of 58 windows. The same as `=off` in one run, busydowntown's +4.3% included.
5. **A first start with nothing cached is not broken by it.** A copy of the install with empty caches, and the
   title's driver caches moved aside (Direct3D made a new `D3DSCache` folder for it), `saturate` and `=off`, three
   runs one after another:

   | | 1, cold | 2 | 3 | the long-used install (5 runs) |
   |---|---|---|---|---|
   | Start to the menu | 551 s, 58,586 pipelines made | 14 s, none made | 10 s | |
   | Median frame, whole route | 23.84 ms | 23.76 ms | 23.76 ms | 23.33 to 23.65 ms |
   | 99th percentile | 33.2 ms | 34.0 ms | 31.8 ms | 31.0 to 31.9 ms |
   | Hitches | 8 | 2 | 0 | 0 to 2 |
   | 1% low, frames a second | 25.1 | 27.4 | 30.1 | 28.9 to 31.1 |

   By the third run the slow frames are those of the long-used install. The median stays about 1% behind it
   (and 2.6% ahead of the default's). That may be the driver's better code, which this copy never got; one copy
   and three runs cannot say.
6. **Windows takes the call only with Developer Mode on.** With it off the call returned `0x887A002D`
   (`DXGI_ERROR_SDK_COMPONENT_MISSING`) and nothing changed (11.5 cores, the driver's thread the busiest in 55 of
   58 windows); with it on it returned `S_OK`. The switch logs what Windows answered.

## What did nothing on this PC

Each within the default's own spread (about 1.2% of the median) in one or two runs: #407
`LARP_OPT_EARLY_HEAP_SEND` (3 runs), `LARP_OPT_EARLY_COPY_SIGNAL`, `LARP_OPT_FEED_CURSOR`, `LARP_ONE_QUEUE=1`,
the three send switches together, #380 `LARP_SUBMIT_AHEAD` (it ran with frame generation: no lost or black
frames), `LARP_AUDIO_DECODE_THREAD` with `LARP_DSTORAGE_WORKER_HANDLES`, and the draw-path changes of #433, #445,
#446, #447. That is what a card-limited PC should show: they are for PCs where the processor is the limit.
#329 `LARP_SHADER_RELMASK=1`: 25.08 and 24.55 ms in two warm runs (+1.6%), with the driver's threads busy in the
first and less so in the second; not measured with the background work off.

## What could be done with it

- The switch stays opt-in, and does nothing where Developer Mode is off: the call is refused, the refusal is
  logged, and the run is the run without the switch. Every figure above with the switch on was measured with
  Developer Mode on (Settings > System > For developers), which is the only way Windows takes the call. It is an
  administrator's setting that also turns on other things for developers; nothing here asks a player to turn it
  on, and the launcher is not changed.
- Better, and the fix for everyone: find why the driver does the work again at every start with these translations and not with the
  default, so that no call and no Developer Mode is needed.
- `=noprofile` may be the better default for such a toggle if more runs agree with its one.

## What is not known

- Why busydowntown's usual frame is longer with the switch, and whether that can be had back.
- Whether some runs with the background work on first (so the driver makes its better code), and the switch on
  after, give the fresh copy the long-used install's median. Not run yet.
- The picture of `saturate`: nobody watched these runs. The benchmark's numbers cannot say whether it is right.
- Eight runs have the switch on (five `saturate` + `=off`, two default + `=off`, one `=noprofile`). The default's
  14 runs span 1.1% in the median.
- What stopping the background work costs over a long session (the driver may make better code with it).
- Other cards, other drivers, a processor with fewer cores (where the contention would be worse).
- This pull request's own tree was built and unit-tested; the runs above were on the local tree named at the top.
