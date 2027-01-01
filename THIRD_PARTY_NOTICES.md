# Third-party notices

## PaneGlass and historical GlassClone files

PaneBloom builds PaneGlass from `src/gfx/liquid_glass.hlsl` with the Windows SDK and embeds the compiled shader in the application. The historical GlassClone experiment from a local clone project used `third_party/liquidglass_clone/shader_00.cso`. That binary is excluded from this package. No upstream license or redistribution grant for the historical binary is documented. The project license does not grant rights to that binary.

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

## Build 021 Lite translation
- ECDICT by Linwei, MIT. The distribution includes 80,000 selected English headwords and Chinese definitions. See offline/ECDICT-LICENSE.txt and https://github.com/skywind3000/ECDICT.
- Bergamot Translator 0.4.9 by BrowserMT, MPL-2.0. Source at https://github.com/browsermt/bergamot-translator and https://registry.npmjs.org/@browsermt/bergamot-translator/-/bergamot-translator-0.4.9.tgz. The included worker uses Windows file URL conversions and a CommonJS package marker. License at https://mozilla.org/MPL/2.0/.
- Optional Mozilla Firefox Translations model files are downloaded from Mozilla Remote Settings. Their names, locations and SHA-256 hashes are recorded in offline/packs.json. Optional Node.js v22.16.0 for Windows x64 comes from nodejs.org. See https://github.com/nodejs/node/blob/v22.16.0/LICENSE.

## Administrative divisions of China

City code lookup derived from https://github.com/modood/Administrative-divisions-of-China (dist/pca-code.json), WTFPL 2.0.

        DO WHAT THE FUCK YOU WANT TO PUBLIC LICENSE
                    Version 2, December 2004

 Copyright (C) 2004 Sam Hocevar <sam@hocevar.net>

 Everyone is permitted to copy and distribute verbatim or modified
 copies of this license document, and changing it is allowed as long
 as the name is changed.

            DO WHAT THE FUCK YOU WANT TO PUBLIC LICENSE
   TERMS AND CONDITIONS FOR COPYING, DISTRIBUTION AND MODIFICATION

  0. You just DO WHAT THE FUCK YOU WANT TO.
