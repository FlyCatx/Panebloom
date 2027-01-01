#pragma once

#include <d2d1.h>
#include <wrl/client.h>

#include <cstdint>
#include <map>
#include <tuple>
#include <vector>

namespace dw::ui {

inline constexpr float kWidgetCornerRadius = 26.0f;

// 功能：按用户约定的三次贝塞尔控制点创建圆角矩形几何。
// 参数：factory 为借用引用；bounds 使用 DIP；radius 为请求半径，内部限制为短边一半。
// 返回：成功时 *out_geometry 归调用方所有；失败时置空并返回 HRESULT。
// 线程：遵循 factory 的线程模型。
HRESULT CreateBezierRoundedRect(ID2D1Factory* factory, const D2D1_RECT_F& bounds, float radius,
                                ID2D1PathGeometry** out_geometry) noexcept;

// 用相同的三次曲线创建 Win32 掩码和绘制 GDI 控件。区域所有权交给调用方。
// 右、下边界不含在内。合成窗口保留与曲线相交的像素，由 D2D 决定覆盖率。
HRGN BezierRegion(int left,int top,int right,int bottom,int dx,int dy,
                  bool preserve_coverage = false);
void DrawEllipse(HDC dc,int l,int t,int r,int b);
void DrawBezierBox(HDC dc,int left,int top,int right,int bottom,int dx,int dy);

// 功能：判断 DIP 点是否落在圆角矩形可见区域内，供窗口形状命中使用。
// 说明：只用于输入命中，不替代绘制的贝塞尔几何；角部沿三次曲线反求边界。
bool ContainsRoundedRect(float width, float height, float radius, float x, float y);

// UI 线程对自上而下、每行 width 个像素的不透明 BGRA 缓冲区应用圆角。
class CornerMask {
 public:
  void Apply(uint32_t* pixels, int width, int height, int diameter);
 private:
  int diameter_ = 0;
  std::vector<uint8_t> coverage_;
};

// 功能：按宽高和半径缓存位于原点的圆角矩形几何。
// 生命周期：GeometryCache 必须短于 factory；缓存条目随对象销毁释放。
// 线程：非线程安全，仅限拥有该 factory 的 UI 线程使用。
class GeometryCache {
 public:
  explicit GeometryCache(ID2D1Factory* factory) : factory_(factory) {}

  // 功能：取得宽高为 width/height、半径为 radius 的几何。
  // 失败：参数非法或分配失败时返回空指针；不会缓存失败结果。
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> Get(float width, float height, float radius);

  void Clear() { geometries_.clear(); }

 private:
  ID2D1Factory* factory_ = nullptr;
  std::map<std::tuple<float,float,float>, Microsoft::WRL::ComPtr<ID2D1PathGeometry>> geometries_;
};

}  // namespace dw::ui
