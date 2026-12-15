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
   the slow frames longer.** Over 15 warm runs of `saturate` against 12 runs with the switch unset: the median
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
   `DISABLE_BACKGROUND_WORK` once every queued pipeline is made. Two runs of `saturate` with it:

   | | default, 12 runs | `saturate`, 15 runs | `saturate` + `LARP_NEO_BACKGROUND_WORK=off`, 2 runs |
   |---|---|---|---|
   | Median frame, whole route | 24.28 to 24.54 ms | 23.96 to 24.26 ms | 23.57, 23.65 ms (-3.3%) |
   | 99th percentile | 34.6 to 37.3 ms | 34.5 to 38.0 ms | 31.5, 31.9 ms (-12%) |
   | Hitches a run | 0 to 2 | 0 to 15 | 0, 0 |
   | 1% low, frames a second | 26.1 (mean) | 23.4 | 30.2 |
   | Process, cores | 7.6 | 11.4 | 7.8 |
   | Driver thread the busiest, of 58 windows | 0 to 6 | 51 to 56 | 0 |

   By area, `saturate` with the background work off against the default: median -5.2% busybeach, -2.3%
   clothingstore, -5.9% roadconstructionsite, -5.6% yhotelentrance, -7.1% fast, +1.0% golfisland, +4.9%
   busydowntown; 99th percentile -5 to -15% in all seven.
5. **Windows takes the call only with Developer Mode on.** With it off the call returned `0x887A002D`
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

- A launcher or settings toggle for the two together, and for Developer Mode: the registry value
  `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\AppModelUnlock\AllowDevelopmentWithoutDevLicense` (DWORD 1; it
  needs Administrator, and it is the same value Settings > System > For developers sets). It should be the
  player's choice and say what Developer Mode is.
- Better: find why the driver does the work again at every start with these translations and not with the
  default, so that no call and no Developer Mode is needed.
- `=noprofile` (`DISABLE_PROFILING_BY_SYSTEM`) is there to compare; it has not been run.

## What is not known

- The default translation with `LARP_NEO_BACKGROUND_WORK=off`: not run yet. Its driver threads are already quiet.
- The picture of `saturate`: nobody watched these runs. The benchmark's numbers cannot say whether it is right.
- Only two runs have the background work off. The default's 12 runs span 1.1% in the median.
- What stopping the background work costs over a long session (the driver may make better code with it).
- Other cards, other drivers, a processor with fewer cores (where the contention would be worse).
- This pull request's own tree was built and unit-tested; the runs above were on the local tree named at the top.
