# Plugin SDK and worker contract (ABI 1.0)

The authoritative header is
[`include/desktop_widget/plugin/widget_plugin.h`](../include/desktop_widget/plugin/widget_plugin.h).
It is valid C17 and C++17 and is installed under `sdk/include/...`.

## Process boundary

The host process never calls `LoadLibrary` on a plugin DLL. It reads
`plugin.json`, validates the package, spawns `plugin_worker.exe`, and lets the
worker call `LoadLibraryExW`. The worker is placed in a Job object with
kill-on-close, one active process and a 512 MiB process memory limit.

The worker is a fault-isolation boundary. It is **not** a security sandbox in
this build; compatibility limits are recorded outside the source repository.

## ABI rules

- x64 Windows only, default structure alignment. Do not use `#pragma pack(1)`.
- `struct_size` is a byte count. The host checks the minimum prefix before
  reading fields. ABI major must be 1; minor versions append fields.
- Required callbacks (`create`, `destroy`, `render`, `resize`) must be non-null
  and `struct_size` must cover the full ABI 1.0 table (80 bytes).
- Never pass STL types, exceptions, virtual interfaces or COM pointers across
  the boundary. The worker catches C++ exceptions and terminates on structured
  exceptions; it does not continue after a process-corrupting fault.
- Strings are UTF-8, NUL-terminated and borrowed for the call. The plugin owns
  memory it allocates; `destroy` releases the instance.
- Draw commands are DIP coordinates and straight (non-premultiplied) RGBA.
  The host validates coordinates, colors, paths and command counts again.

## ABI 1.0 structures (x64)

| Type | Size | Notes |
|---|---:|---|
| `WRect` | 16 | x, y, width, height (float) |
| `WColor` | 16 | r, g, b, a in 0..1 (straight alpha) |
| `WTextStyle` | 48 | borrowed font name, size, weight, alignment, color |
| `WHostAPI` | 88 | host context, generation and 7 draw callbacks |
| `WCreateInfo` | 40 | size, DPI, instance ID, settings JSON |
| `WFrame` | 32 | sequence, size, DPI |
| `WDataValue` | 40 | kind, validity, value, unit, sample time |
| `WEvent` | 24 | pointer/key/wheel/action event |
| `WPluginAPI` | 80 | `create`, `destroy`, `render`, `resize`, plus appended `update_data`, `on_event`, `configure` |

`WPluginAPI` fields through `resize` are at offsets 24/32/40/48. Appended
fields are at 56/64/72. The public tests compile and assert these layouts.

## Entry point

```c
WResult WIDGET_PLUGIN_CALL widget_get_plugin(
    uint32_t abi_major, uint32_t host_minor,
    uint32_t capacity, WPluginAPI* out_api);
```

Return `W_E_ABI` for a major mismatch, `W_E_ARGUMENT` for a null/too-small
output, and `W_OK` with a complete table otherwise. `plugin_id` must match the
package manifest ID exactly; the worker rejects a mismatch.

## Draw callbacks

`WHostAPI` callbacks append immutable scene commands; they do not draw directly
and never receive a COM pointer:

- `fill_rect`, `draw_round_rect`
- `draw_text` (UTF-8, DirectWrite style)
- `draw_image` (safe path relative to the config asset root, opacity 0..1)
- `draw_line`, `draw_circle`
- `set_clear_color`

Each call returns `W_E_ARGUMENT` for invalid input and `W_E_MEMORY` when the
per-render 4096-command limit is reached. The worker serializes the result as a
validated scene and the host validates it again.

## Data and events

`update_data` receives `WDataValue` snapshots for CPU/memory/network/battery
values when the host has them. `on_event` receives pointer down/up/move, wheel,
key and action events serialized by the host. Both are optional appended
callbacks in ABI 1.0.

## Package manifest

`plugin.json` is validated against `schemas/plugin.schema.json`:

```json
{
  "schema_version": 1,
  "id": "org.example.rect",
  "name": "Rectangle sample",
  "version": "1.0.0",
  "kind": "native",
  "abi": { "major": 1, "min_host_minor": 0 },
  "entry": { "windows-x64": "sample_rect.dll" },
  "settings_schema": "settings.schema.json",
  "capabilities": []
}
```

`entry` and `settings_schema` must be safe relative paths that stay inside the
package directory. Capabilities are requests metadata only; this build does not
grant network/filesystem privileges. `trusted`, `elevated`, `host-process` and
`system` capabilities are rejected.

## Samples

- `plugins/sample_rect` — C sample using rounded panel, text, line/circle.
- `plugins/sample_cpp` — C++ sample with RAII and exception-to-error-code
  conversion at the C ABI.
- `plugins/bad_major`, `bad_size`, `crash_dllmain`, `hang_dllmain`,
  `crash_render`, `bad_scene`, `flood` — test fixtures. They are built for tests
  and are not installed by the release packaging whitelist.
