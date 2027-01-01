// Direct2D 绘图与文字布局。主要接口为 Clear、FillRect、FillRoundRect。
#pragma once

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "geometry/geometry.h"
#include "geometry/text_cache.h"
#include "geometry/svg_icons.h"
#include "ui/tokens.h"
#include "ui/types.h"

namespace dw::scene { struct HostImage; }
namespace dw::ui {

enum class TextAlign { kLeft, kCenter, kRight };
enum class TextVAlign { kTop, kCenter, kBottom };

struct TextStyle {
  std::string family;
  float size = 14.0f;
  int weight = 400;
  TextAlign align = TextAlign::kLeft;
  TextVAlign valign = TextVAlign::kCenter;
  bool wrap = false;
  bool ellipsis = true;
  float line_spacing = 1.0f;
};

// 功能：封装 Direct2D/DirectWrite 的基础绘制与缓存。
// 生命周期：target 和 dwrite 由宿主借用，Canvas 必须短于二者。
// 线程：只在创建 target 的 UI 线程使用。
class Canvas {
 public:
  Canvas(ID2D1RenderTarget* target, IDWriteFactory* dwrite, const Tokens& tokens);
  ~Canvas();
  Canvas(const Canvas&) = delete;
  Canvas& operator=(const Canvas&) = delete;

  void Clear(const Color& color);
  void FillRect(const RectF& rect, const Color& color);
  void FillRoundRect(const RectF& rect, float radius, const Color& color);
  void FillCircle(float center_x, float center_y, float radius, const Color& color);
  void StrokeRoundRect(const RectF& rect, float radius, const Color& color, float width);
  void DrawLine(float x1, float y1, float x2, float y2, const Color& color, float width);
  void DrawFocusRing(const RectF& rect, float radius, const Color& color, float width = 2.0f);

  // 功能：按矩形裁剪后续绘制；必须与 PopClip 成对调用。
  void PushClip(const RectF& rect);
  void PopClip();

  // 功能：按约定贝塞尔圆角形状裁剪窗口内容；用于透明窗角。
  void PushRoundClip(const RectF& rect, float radius);
  void PopRoundClip();

  // 功能：绘制单行或多行文本。
  // 参数：rect 是布局区域；超出区域时按 style.ellipsis 截断。
  void DrawText(const std::wstring& text, const RectF& rect, const TextStyle& style,
                const Color& color);
  void DrawTextUtf8(const std::string& text, const RectF& rect, const TextStyle& style,
                    const Color& color);
  D2D1_SIZE_F MeasureText(const std::wstring& text, const TextStyle& style, float max_width);

  // 功能：绘制已准备好的位图，使用与场景绘制相同的 fit 规则。
  // 参数：fit 支持 stretch/contain/none；opacity 为 0..1。
  // 线程：只在拥有 target 的 UI 线程；不读文件、不解码、不等待。
  // 图标随画布的渲染目标缓存，设备重建时一并释放。
  bool DrawUsageIcon(const scene::HostImage& image,const RectF& rect);
  void DrawBrand(const RectF& rect);
  bool DrawBitmap(ID2D1Bitmap* bitmap, const RectF& rect, const std::string& fit,
                  float opacity);

  // 云朵在单条闭合路径内填充，避免半透明时重复叠色。
  void DrawWeatherCloud(const RectF& rect, const Color& color) {
    svg_icons_.Draw(target_,"weather-cloud",rect.ToD2D(),Brush(color).Get());
  }
  void DrawGlyph(wchar_t glyph, const RectF& rect, float size, const Color& color);

  // 功能：绘制勾选、箭头、加减号和窗口按钮符号，全部为几何路径。
  void DrawCheck(const RectF& rect, const Color& color, float width);
  void DrawChevron(const RectF& rect, bool point_right, const Color& color, float width);
  void DrawCloseMark(const RectF& rect, const Color& color, float width);
  void DrawMinusMark(const RectF& rect, const Color& color, float width);
  void DrawMaximizeMark(const RectF& rect, const Color& color, float width, bool restore);

  GeometryCache& geometry_cache() { return geometry_cache_; }
  // 仅合成窗口借用同一设备已完成的高斯壁纸纹理。
  bool (*draw_wallpaper)(ID2D1RenderTarget*,HWND,float)=nullptr;
  // 拖动时将侧栏的壁纸留给逐帧合成，缓存中只保留半透明底色及控件。
  struct RailBackdrop { RectF rect{}; float radius=0; };
  RailBackdrop* deferred_rail=nullptr;
  HWND window=nullptr;
  float window_dpi=96;
  ID2D1RenderTarget* target() const { return target_; }
  const Tokens& tokens() const { return tokens_; }

 private:
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> Brush(const Color& color);
  Microsoft::WRL::ComPtr<IDWriteTextLayout> Layout(const std::wstring& text, const RectF& rect,
                                                  const TextStyle& style);
  std::wstring ResolveFamily(const std::wstring& text, const TextStyle& style) const;
  static uint32_t ColorKey(const Color& color);

  std::map<uint64_t,Microsoft::WRL::ComPtr<ID2D1Bitmap>> usage_icons_;
  Microsoft::WRL::ComPtr<ID2D1Bitmap> brand_;
  ID2D1RenderTarget* target_ = nullptr;
  IDWriteFactory* dwrite_ = nullptr;
  const Tokens& tokens_;
  GeometryCache geometry_cache_;
  SvgIconCache svg_icons_;
  std::map<uint32_t, Microsoft::WRL::ComPtr<ID2D1SolidColorBrush>> brushes_;
  using LayoutKey = std::tuple<float, float, float, float, int, TextAlign, TextVAlign,
                               bool, bool, std::string, std::wstring>;
  TextCache<LayoutKey, 384> layouts_;
  // 功能：每个活动深度独占图层；失败的圆角压栈用空裁剪保持配对且不泄漏内容。
  std::vector<Microsoft::WRL::ComPtr<ID2D1Layer>> round_layers_;
  std::vector<bool> round_clip_stack_;
  int clip_depth_ = 0;
  int layer_depth_ = 0;
};

// 功能：创建常用的文本样式，字号与字重来自 token。
TextStyle BodyStyle(const Tokens& tokens);
TextStyle CaptionStyle(const Tokens& tokens);
TextStyle SectionStyle(const Tokens& tokens);
TextStyle TitleStyle(const Tokens& tokens);

}  // namespace dw::ui
