#ifndef GFX_BRIDGE_H
#define GFX_BRIDGE_H
#include <windows.h>
#ifdef __cplusplus
#define GFX_NOEXCEPT noexcept
extern "C" {
#else
#define GFX_NOEXCEPT
#endif
typedef struct Gfx Gfx;
/* All calls on one owner thread. Caller owns HWND. Dimensions are pixels.
   A successful create returns one owned Gfx; destroy accepts NULL.
   This example is one surface per device, NOT the final multi-widget design. */
HRESULT gfx_create(HWND hwnd, UINT width_px, UINT height_px, float dpi,
                   Gfx **out) GFX_NOEXCEPT;
HRESULT gfx_resize(Gfx *g, UINT width_px, UINT height_px, float dpi) GFX_NOEXCEPT;
HRESULT gfx_draw_example(Gfx *g) GFX_NOEXCEPT;
void gfx_destroy(Gfx *g) GFX_NOEXCEPT;
#ifdef __cplusplus
}
#endif
#endif
