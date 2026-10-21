# Implementation notes

## Device and surface ownership

`gfx::RenderDevice` owns one D3D11 device (hardware, falling back to WARP),
one DXGI device, one D2D device, one DirectComposition device, one DirectWrite
factory and one WIC factory. `CreateSurface` creates either:

- `CompositionSurface`: swap chain for composition, D2D device context, target
  bitmap, DirectComposition target/visual. Interactive/drag widgets use this
  default path.
- `LayeredSurface`: D2D DC render target and a 32-bpp premultiplied DIB,
  presented with `UpdateLayeredWindow`. This is the limited auxiliary backend
  used only for click-through (`none`/`local`) modes.

Each surface owns a `ScenePainter` bound to its target. ScenePainter caches
solid brushes by 8-bit RGBA key, DirectWrite formats/layouts by text/style/size,
and WIC-decoded D2D bitmaps by relative path + mtime. Text uses grayscale
antialiasing so transparent panels do not produce ClearType color fringes.

## Frame policy

`WidgetWindow` owns a timer and a dirty/posted-render flag. Content changes call
`RequestRender`; a zero delay posts `WM_APP+41`, otherwise a one-shot timer is
set. `RenderNow` builds a scene from immutable snapshots only. Static widgets
render once and schedule no further timer. Clock widgets schedule the next
second/minute boundary. Data widgets are marked dirty only when a new snapshot
arrives. `Present`/`DComp Commit` happen only for a frame that was actually
drawn.

## Resize and device loss

`CompositionSurface::Resize` sets the D2D target to null, releases the target
bitmap, clears the immediate context, calls `ResizeBuffers`, recreates the
bitmap and painter. Zero-size/minimized windows skip drawing. `EndDraw` and
`Present` HRESULTs are recorded. `D2DERR_RECREATE_TARGET` recreates the surface;
`DXGI_ERROR_DEVICE_REMOVED/RESET` asks the app to destroy/recreate the device
domain and all windows. Images/text layouts are CPU descriptions and are
recreated on the new GPU generation. A `--simulate-device-rebuild` test hook
exercises the controlled path; it is not real driver removal.

## Input

Interactive/drag modes use the DirectComposition window and receive normal
mouse messages. Click-through and local modes use the layered auxiliary
surface with `WS_EX_LAYERED | WS_EX_TRANSPARENT`; local hit regions are separate
alpha-1 layered popup windows so the visible HUD is never clipped by
`SetWindowRgn`. The input test proves clicks and wheel reach a separate process
outside a hit region, and a click inside a hit region is consumed by the proxy.

## Configuration

`config::Load` pre-scans bytes with a strict JSON parser (duplicate keys,
embedded NUL, UTF-8, escapes, finite number grammar, depth/size), then parses
with cJSON and validates against a documented schema subset. Unknown schema
keywords are rejected rather than ignored. Semantic checks cover IDs, sizes,
anchors, input/layer modes, plugin IDs, hit regions, data keys, clock formats,
theme colors and safe relative paths. Writes use a same-directory temp file,
flush/commit and `MoveFileExW` replace. The watcher debounces content changes
and swaps in a new immutable `AppConfig` only after full validation; failure
keeps the previous windows/config.

Runtime positions use `runtime-state.json` with per-widget revisions. Each
update rereads the file under a named mutex and rejects a stale expected
revision; drag and editor updates cannot silently overwrite each other. The
host and editor use separate files/positions.

## System data

`data::Service` samples on a dedicated thread and posts an immutable snapshot.
PDH uses one query and an English counter path. Memory uses
`GlobalMemoryStatusEx`, process memory `GetProcessMemoryInfo`, IO
`GetProcessIoCounters`; network uses `GetIfTable2`; battery uses
`GetSystemPowerStatus`. Differential rates return `first-sample` or
`counter-reset` rather than zero. Rendering only reads the snapshot.

## Plugin isolation

The catalog validates package metadata without loading the DLL. The supervisor
creates one worker per package, with a private named pipe, Job object
(kill-on-close, one process, 512 MiB, UI restrictions), explicit session and
monotonic sequences. The worker loads the DLL only after HELLO/HELLO_ACK,
validates the ABI table and plugin ID, serializes draw callbacks into a bounded
scene and sends it back. The host parses/validates the scene and checks session,
instance and generation. Create/render timeouts kill the worker; failures use
backoff and a circuit breaker. `Supervisor::DiagnosticsJson` exposes worker
PIDs, readiness, failures and instance state.

The worker/Job pair is a fault-isolation boundary, not a security sandbox; see
[LIMITATIONS.md](LIMITATIONS.md).

## Desktop layer

`desktop::DesktopLayer` probes Progman/WorkerW, binds child HWNDs, verifies the
parent periodically and rebinds after loss. Failure falls back to overlay and
updates the reported mode. The technique is undocumented and only tested on
Windows 10 in this delivery.
