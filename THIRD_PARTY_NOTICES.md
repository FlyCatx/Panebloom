# Third-party notices

## cJSON 1.7.19

The project vendors cJSON 1.7.19 under `third_party/cjson/`.

- Upstream: https://github.com/DaveGamble/cJSON/tree/v1.7.19
- License: MIT. The complete upstream license text is
  `third_party/cjson/LICENSE` and is installed at `licenses/cjson/LICENSE`.
- Use: strict-JSON DOM parsing only. Duplicate keys, UTF-8, number grammar,
  depth and size are validated by the project before cJSON is called.

## Windows SDK, MSVC, WRL

Windows SDK headers/libraries, the MSVC runtime and the Windows Runtime C++
Library are development/runtime OS components. They are not redistributed in
the release ZIP. The executables use the static MSVC runtime (`/MT`).

## QuickJS

Not included. The QuickJS script host is NOT_IMPLEMENTED in this release.

## Python / tkinter

The optional editor is source code (`editor/dw_editor.py`) and is not bundled
with a Python runtime. It requires the user's Python 3.10+ and tkinter.

## Test asset

`tests/fixtures/assets/pixel.png` is a generated 16×16 RGBA test pattern created
by the project; it contains no third-party artwork.

## Project license

New project code is MIT; see the root `LICENSE`.

## Natural Earth

World clock land outlines use Natural Earth 1:110m physical land polygons (public domain),
quantized to hundredths of a degree from
https://github.com/nvkelso/natural-earth-vector/blob/master/geojson/ne_110m_land.geojson .
https://www.naturalearthdata.com/about/terms-of-use/
