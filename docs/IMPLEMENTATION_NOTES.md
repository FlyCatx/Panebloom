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
solid brushes by 8-bit RGBA key, `ui::GeometryCache` entries by width/height/
radius, DirectWrite formats/layouts by text/style/size, and WIC-decoded D2D
bitmaps by relative path + mtime. Both widget scenes and management surfaces use
the same user bezier path (`0.675` handle, `0.000155` epsilon). Text uses
grayscale antialiasing so transparent panels do not produce ClearType fringes.

## Management and editor rendering

`ui::Window` owns an optional `Surface` (DirectComposition) or a D2D HWND target
fallback. The composition path uses `WS_EX_NOREDIRECTIONBITMAP`, requests a DWM
system backdrop only when Windows 11 + transparency are available, and clips
content to the 16 DIP bezier window path. On Windows 10 or failed DWM calls the
management and editor backgrounds are solid; desktop widgets draw a cached wallpaper blur.

Management text fields are owner-toolwindow `EDIT` windows. DirectComposition
content covers child HWNDs, so child EDITs would be invisible; top-level owned
EDITs preserve native IME/selection/undo/clipboard while the D2D canvas draws the
rounded frame. Edits are repositioned on paint, move, DPI and size changes, and
hidden on minimize/close.

`WM_GETOBJECT` returns an `IAccessible` provider over the current hit map and the
three traffic controls. It exposes child names, roles, states, screen rectangles,
focus and default actions. `NotifyWinEvent` is emitted on focus/page changes.

## Frame policy

`WidgetWindow` owns a timer and a dirty/posted-render flag. Content changes call
`RequestRender`; a zero delay posts `WM_APP+41`, otherwise a one-shot timer is
set. `RenderNow` builds a scene from immutable snapshots only. Static widgets
render once and schedule no further timer. Clock widgets schedule the next
second/minute boundary. Data widgets are marked dirty only when a new snapshot
arrives. `Present`/`DComp Commit` happen only for a frame that was actually
drawn.

`runtime::Evaluate` separates render, poll and deadline state. Hidden,
minimized, session-locked or offline-monitor windows stop continuous drawing;
countdown and pomodoro deadlines are evaluated from absolute UTC times by the
host's independent one-second timer. A missed countdown notification older than
five minutes only updates the fired marker, and a resumed pomodoro ends the
current phase once rather than replaying rounds.

## Image assets

`gfx::ImageAssetService` owns a single background decode thread and an
owner-held `ImageAsset` CPU snapshot. The editor requests an asset when a node
path/epoch changes; the 50 ms UI timer polls state. `Canvas::DrawBitmap` only
draws an already-uploaded `ID2D1Bitmap`; `AcquireBitmap` uploads from CPU on the
target-owning thread and caches per target. Missing files and decode failures
carry a two-second retry TTL and never trigger file I/O from paint.

## Data activity

`data::Service` tracks owner leases. Zero owners parks the sampling thread on a
condition variable; resuming calls `Sampler::ResetDeltas` so the first CPU/network
sample is unavailable rather than a fabricated rate. App acquires a lease for
visible data/plugin widgets and releases on hide, owner removal, and session
lock. Deadlines remain on the independent absolute-time timer.

## Secondary panels

`runtime::PanelService` owns one instance per `(ownerInstanceId, panelKey)` with
a 250 ms reopen cooldown. `ui::SecondaryPanelWindow` reuses the native window
shell; Esc, deactivation and the close button all call one close path, and a
modal input suspends deactivation-close. `app::TodoPanel` reads the single
`ContentStore` and commits task changes through it; no second task store exists.

## Weather

`data::WeatherProvider` performs WinHTTP HTTPS requests on a worker thread with
an 8 s timeout and a 512 KiB response cap. Requests are shared by normalized
(latitude, longitude, unit) key with a single-flight queue, 10-minute TTL and an
8-entry cache. Failures keep the previous snapshot and mark it stale with the old
timestamp. The card and detail panel consume immutable snapshots; the listener
only posts a merged UI notification, and the panel refreshes the key on demand.

## Wallpaper pipeline

`WallpaperSourceWorker` queries `IDesktopWallpaper` and decodes wallpapers with
WIC on a dedicated MTA thread. Decoding is clamped to 2048 px / 4 MP with the
WIC scaler, so a 4K or larger wallpaper is downsampled before upload. Requests
coalesce to the newest id and a single result slot is published back.

The UI thread calls `WallpaperBackdrop::Prepare` from the desktop timer (and a
short 200 ms timer until the first result settles). Prepare uploads the CPU
bitmap on the device-owning thread, composes it per monitor using the existing
FILL/FIT/STRETCH/TILE/SPAN/CENTER rules, applies GaussianBlur, reads back and
writes the PNG cache. `GetSlices` is read-only: it intersects the window with
already-built monitor textures and never queries, decodes, blurs, waits, or
writes files. `Invalidate`/device-generation changes request a rebuild; the
textures belong to the current `RenderDevice` generation.

The background worker is a bounded decode path, not a hard timeout: an
external codec can still block one call, and shutdown waits for that call.

## Glass material

`GlassRenderer` v5 now crops the card neighborhood, applies the separable
Gaussian first, and only then performs thickness/IOR displacement, RGB
dispersion, Fresnel rim and directional glare. `Finish` adds tint, Fresnel,
glare, exposure and the background-opacity premultiply at physical resolution.
The old “refract then blur” order was removed because it erased edge deformation.
`PrepareGlass` caches the result by source stamp, window pixel rect, radius, every
optical parameter, light mode and device generation; dynamic frames update the
same bitmap. `settings.json` stores global `glass` defaults; the glass preview
widget keeps its own mode key. `RenderGlassPreview` builds the management page’s
deterministic gradient sample without touching the desktop wallpaper. The native
D2D single-input `GlassEffect` chain is now the default; C# NativeAOT remains the
fallback. See `docs/GLASS_MATERIAL.md` for the pipeline and provenance.

## Window corner coverage

The window no longer installs a row-built HRGN for visual corners. `window_shape_`
is still built from the shared Bezier path and used by `WM_NCHITTEST`; outside
points return `HTTRANSPARENT`. The D2D masked background owns the anti-aliased
coverage, so the full rectangular window can retain partial-alpha corner pixels
without fighting a binary region.

## Dynamic wallpaper

`FindWallpaperHosts` enumerates desktop windows and looks for the window a
wallpaper program (Wallpaper Engine, Lively and similar) renders the desktop
background into. A candidate must be visible, at least about half the size of a
monitor and must have a top-level ancestor whose subtree does not contain
`SHELLDLL_DefView` / `SysListView32`; otherwise the capture would include
desktop icons. Only the desktop background window is captured, never the whole
screen. `WallpaperCaptureCandidates` returns the content window and each parent
up to the top level, because `Windows.Graphics.Capture` may reject child or
shell windows; `QueryGraphicsCaptureSupported` checks the system capability
before attempting a session.

`WallpaperFrameCapturer` owns one free-threaded `Windows.Graphics.Capture`
session with a two-buffer frame pool. `Poll` copies the newest frame into its own
texture and closes nothing; a size change, host destruction, device change or
capture error closes the session and lets the next update re-detect. Capture is
driven from the host's `kTimerWallpaper` at about 8 frames per second, only on
the UI thread, and is skipped while no desktop widget is visible.

`WallpaperFrameDownsampler` copies a frame into a reusable staging texture,
maps it once and box-averages it to at most 960x600 BGRA. `FrameFingerprint`
samples a 32x32 lattice; identical frames do not trigger redraws or C# material
recomputation. The C# glass renderer samples these CPU pixels with the monitor
rectangle as its draw transform, so a static widget over a moving wallpaper
keeps updating and a dragged widget keeps following its screen position. When
no host exists, the session fails, or the option is disabled, the static
wallpaper blur path is used unchanged and diagnostics report `live_status` and
`live_error`.

Windows 10 22H2 refuses `GraphicsCaptureItem.CreateForWindow` for the Wallpaper
Engine `WPEDesktopDX11Window` (a child of `WorkerW`) and for the `WorkerW` /
`Progman` shell windows with `E_INVALIDARG`; the probe tool shows the same error
even for an ordinary top-level window in a separate process on this machine.
The production code therefore treats every failure as "static fallback" and
logs the HRESULT. `InjectLiveFrameForTesting` feeds synthetic BGRA frames through
the same live-frame store, which the gfx test uses to verify that changing the
source frame changes the rendered glass pixels (render-chain verification only).

## Compact legacy widget cards

`src/app/widget_metrics.*` owns shape selection (`CompactShapeFor`), text width
estimation and font fitting. The estimator is an approximation for layout
decisions only; DirectWrite still performs final typesetting. `scene_builder`
uses it to draw the 1x1/1x2/2x1/2x2 cards for legacy content widgets and for
functional registered widgets, so a card never contains the old full layout.
Image, text and the 2x2 liquid-glass preview keep their own scene paths; the
glass preview therefore still shows its real material status instead of a type
glyph.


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
compatibility records outside the source repository.

## Desktop layer

`desktop::DesktopLayer` probes Progman/WorkerW, binds child HWNDs, verifies the
parent periodically and rebinds after loss. Failure falls back to overlay and
updates the reported mode. The technique is undocumented and only tested on
Windows 10 in this delivery.
