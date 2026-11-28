# NZL Studio — ROB RUN (Steam 4262460)

Clean-room rebuild of the NZL Studio bundle: kernel shared-memory driver
(kdmapper-mapped) + external GDI overlay with ESP/aim and a reference-style
menu. Protocol, class RVAs, chain offsets and settings format were recovered
from the original `driver.sys` / `nzl_overlay.exe` (see `tools/`).

## Layout
```
include/nzl/   config.h (all gated offsets), shared.h (protocol), math3d.h, memory.h, settings.h
src/driver/    driver.c — kernel worker (commands 1..10, incl. self-unload)
src/overlay/   main.cpp (overlay+ESP+aim), memory.cpp (DriverMemory client), menu.h/.cpp (GDI menu)
src/common/    math3d.cpp, settings.cpp (portable, tested)
tests/         test_math3d, test_settings (+ fixture.ini)
tools/         OFFSETS.md (offset provenance + recipes for gated values), dump_klasses.py
loader/        NZL-LoadDriver.ps1 (kdmapper wrapper, idempotent)
scripts/       build.sh (Linux tests + Win cross-check), build.bat (Windows)
```

## Iteration 2 highlights
- **Driver unloads with the overlay** (cmd 10): closing the overlay window
  stops the kernel worker, unmaps the shared section and deletes the
  registry key. `NZL-LoadDriver.ps1` detects a live transport and skips
  re-mapping, and cleans stale keys. **No reboot is needed to retest** —
  close the overlay, run the loader again if needed, relaunch.
- **Full per-frame game reading**: chain resolve + char list + camera +
  loot are read every frame through bulk (scatter) reads. ESP never
  depends on hovering or aiming at a player.
- **Functional features** (not just menu): boxes, labels, team colors,
  tracers, radar, loot ESP, smooth aim, FPS/stream-proof, save/load/reset.
- **Humanized smooth aim**: exponential approach with distance-scaled
  speed, sub-pixel creep, sticky target toggle, FOV circle, bone select.
- **Reference-style menu** (the provided screenshot): dark purple theme,
  tabs `Aimbot / Visuals / World / Misc / Settings`, left `Categories`
  sidebar (Loot, Bodybags, Vehicles, ...), checkbox lists with color
  swatches, `Rob Run` / `Menu: Insert` status bar.

## Build
Linux (portable tests + full Windows cross-check; needs `pip install ziglang`):
```bash
bash scripts/build.sh        # exit 0; test_math3d/test_settings + builds
                             # build/nzl_overlay.exe + build/driver_check.obj
```

Windows (Visual Studio + WDK):
```bat
scripts\build.bat            # cmake builds nzl_overlay.exe
rem driver: build src/driver/driver.c with the WDK (msbuild / WDK VS project)
```

## Run (no reboot between tests)
1. `loader\NZL-LoadDriver.ps1` (elevated) — maps `driver.sys` via kdmapper
   (skips if the transport is already live).
2. Launch ROB RUN (Steam 4262460), enter a match.
3. Run `nzl_overlay.exe`. `INSERT` = menu, `END` = exit, hold aim key (RMB
   default) to aim. Closing the overlay unloads the driver automatically;
   it also exits when the game does.
4. Settings persist to `nzl_settings.ini`.

## Gated offsets
`include/nzl/config.h` gates every value that depends on the game build.
Unknowns are `0`; the overlay prints a visible console message, the menu
shows the gate state, and the feature is skipped. Recovered values and
recipes for the rest (HP/armor, bones, cars, loot categories/value):
`tools/OFFSETS.md`.

## Recovery (provenance)
The embedded payloads in `NZL-Studio.bat` were extracted and disassembled
(capstone) — the annotated listings used to recover the protocol and
offsets: `/tmp/overlay_ann.txt`, `/tmp/driver_ann.txt`. Per-offset source
addresses are in `tools/OFFSETS.md`.

## Verification
- `bash scripts/build.sh` — portable unit tests (math3d W2S/basis, settings
  parse/save round-trip) **and** cross-compiled `nzl_overlay.exe` +
  driver object check, all from Linux.
- In-game behavior (ESP placement, aim feel, driver unload/reload cycle)
  requires Windows + a ROB RUN match — run the steps above; unload/reload
  must work without a reboot.
