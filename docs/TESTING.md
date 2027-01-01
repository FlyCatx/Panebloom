# Testing and evidence

## Running

```powershell
.\scripts\test.ps1 -Configuration Debug
.\scripts\test.ps1 -Configuration Release
```

The script resolves the repository from its own location, builds unless
`-SkipBuild` is given, creates a unique `test-runs/<run-id>` and
`runtime/acceptance/<run-id>`, runs CTest, copies every `*-results.json`, and
writes `test-summary.json` with the exact command, toolchain, git status before
and after, and the exit code. A test run that changes tracked repository files
fails the run and keeps the evidence. Failed test directories are not deleted.

Raw logs remain under `Desktop-widget-local/test-runs/<run-id>/test.log`; CTest
also keeps `build/<preset>/test-work/<Config>/`.

## Suites

| CTest name | Binary | Covers |
|---|---|---|
| `unit` | `dw_unit_tests` | strict JSON, schema subset, config serialization/round-trip/new types, calendar (leap years, grids, week start, cross-year, injected dates), content store (CRUD, revision conflict, trash restore, limits, write-failure draft, corrupt/backup/unsupported version), localization table/format/switch, settings and shortcut parsing, scene, ABI layout, path safety, runtime-state CAS, IPC codec, pipe limits, data rates |
| `supervisor` | `dw_supervisor_tests` | C/C++ sample plugins, module isolation, wrong ABI/struct size, DllMain crash/hang, render crash, bad scene, flood/backpressure, restart/circuit, worker cleanup |
| `gfx` | `dw_gfx_tests` | transparent corner, premultiplied alpha, resize/zero size, layered alpha, image alpha, text pixels, controlled device rebuild, 100-cycle surface stress |
| `input` | `dw_input_tests` | cross-process click/wheel click-through, local hit-region isolation, drag movement |
| `ui` | `dw_ui_tests` | user bezier geometry and invalid inputs, geometry cache, token curve enforcement, palette contrast, traffic hit layout, MSAA names/roles/states/actions |
| `app` | `dw_app_tests` | static widget presents once, hot reload accepted/rejected transactionally, controlled GPU rebuild, desktop WorkerW binding, management/editor/page/DPI capture, `--validate` exit codes |
| `organizer` | `dw_organizer_smoke` | Isolated desktop file and folder recovery, duplicate names, interrupted restores, journal write failures, exit and restart, visible item order and resize geometry. |

### Packaging checks

The packaging script separately runs staging configuration validation, a staging launch, an unpacked ZIP launch with a plugin worker, and offline translation IPC. These checks are outside CTest. With `-SkipTests`, the script skips both CTest and these runtime checks. The release metadata records the skip.

The tests use unique data directories. Input and GUI tests launch real windows
and a separate `input_probe.exe` process; they require an interactive desktop
session. They do not read or write the real user configuration.

## Interpreting results

The only valid statuses are:

- **PASS**: executed on this machine and met the stated condition.
- **FAIL**: executed and did not meet it.
- **BLOCKED**: required environment/hardware is unavailable.
- **NOT_IMPLEMENTED**: no implementation exists.

Compilation success is not a PASS for runtime behavior. A resolved test result
does not make an untested platform PASS. The acceptance report maps every
matrix item to its evidence path.

## Manual checks

Useful manual runs:

```powershell
.\Desktop-widget-local\build\dev-debug\bin\Debug\panebloom.exe `
  --config .\config --schemas .\schemas `
  --plugins .\Desktop-widget-local\build\dev-debug\bin\Debug\plugins `
  --worker .\Desktop-widget-local\build\dev-debug\bin\Debug\plugin_worker.exe `
  --data-dir .\Desktop-widget-local\runtime\manual --diagnostics .\Desktop-widget-local\runtime\manual\diag.json

.\Desktop-widget-local\build\dev-debug\bin\Debug\panebloom.exe --validate `
  --config .\config --schemas .\schemas
```

`--diagnostics` writes window backends, rectangles, visible state, present counts,
plugin worker state, data values, content revision and the device generation.

Widget and wallpaper diagnostics (development evidence, not part of the release
UI):

- `--capture-widgets <dir>`: composed window/screen PNG per widget; falls back to
  an offscreen scene readback when window capture is unavailable.
- `--capture-widget-scenes <dir>`: scene-only PNG per widget. Useful to verify
  compact card layout when windows are covered or the system refuses
  `Windows.Graphics.Capture` for the target window.
- `--capture-live-wallpaper <dir>`: enumerates dynamic wallpaper hosts, attempts
  a short `Windows.Graphics.Capture` session and writes `live-wallpaper.json`
  plus any captured frame PNG. `--no-live-wallpaper` disables the live path so a
  run can be compared against the static wallpaper path.
- `dw_live_wallpaper_probe.exe` (`tools/live_wallpaper_probe.cpp`, not installed
  into the release package): creates a full-screen top-level window with moving
  stripes and a frame counter for the same host-discovery/capture entry;
  `--seconds N` bounds the run, `--capture-self PATH` performs an independent
  `CaptureWindowBgra` self-test to separate "system capture unavailable" from
  "target window type rejected".

For UI acceptance, use a copied configuration and an isolated data
directory (never the repository `config/`), then open the management center.
The final evidence is stored under the unique `test-runs/<run-id>/` together
with the raw logs and screenshot directory:

- `--capture-ui <dir>`: 24 management page images, 4 editor-shell images and 30
  responsive 800×560 DIP images at 96/120/144/168/192 DPI;
- `dw_ui_gallery`: dark/light control-state sheets;
- live window screenshots for the solid management background, widget wallpaper blur, titlebar, focus and
  traffic actions;
- actual keyboard/IME, high-contrast and physical monitor-DPI runs are recorded
  separately or marked `BLOCKED`.
