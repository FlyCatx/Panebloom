# Desktop Widget 0.3.1

Desktop widgets use an actual window reduced to two fifths of the old edge length. All 1×1, 1×2, 2×1 and 2×2 widgets use bounded icon cards, with a clock, date, weather or system value when space permits. The shared corner radius is larger, the context menu can select any supported size, and snapping follows the current display work area and DPI.

Widgets attach above Explorer's desktop icon ListView so they receive desktop pointer events. They remain children of the Explorer desktop window and therefore stay behind ordinary application windows. Dark and light palettes use more transparent blue glass. The C# NativeAOT module directly draws the wallpaper refraction, chromatic shift, softened sampling, tint and directional rim light into BGRA pixels. The native renderer uploads and caches the result, and falls back to the ordinary wallpaper blur if needed. The packaged app has no .NET runtime dependency.

The management surface exposes category filters as direct selection buttons. Native host and input remain C++; C# is limited to the glass material and does not host windows.

See the external 0.3.1 acceptance record for build results and platform coverage.
