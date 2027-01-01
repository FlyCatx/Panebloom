/*
 * 功能：Direct2D/DirectWrite 基础绘制、圆角路径、文本布局与缓存。
 * 主要函数：Canvas 构造/析构、FillRoundRect、DrawText、PushRoundClip。
 * 生命周期：target/dwrite 借用；Canvas 短于目标和工厂，仅 UI 线程使用。
 */
#include "ui/brand.h"
#include "ui/canvas.h"
#include "scene/scene.h"

#include <d2d1helper.h>
#include <dwrite.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>

#include "common/strings.h"
#include "gfx/image_decode.h"

namespace dw::ui {
namespace {

bool HasNonAscii(const std::wstring& text) {
  for (wchar_t c : text) {
    if (c > 0x7F) return true;
  }
  return false;
}

}  // namespace

Canvas::Canvas(ID2D1RenderTarget* target, IDWriteFactory* dwrite, const Tokens& tokens)
    : target_(target), dwrite_(dwrite), tokens_(tokens), geometry_cache_(nullptr) {
  Microsoft::WRL::ComPtr<ID2D1Factory> factory;
  if (target_) {
    // 菜单、弹窗和工作区共用几何抗锯齿；透明图层使用灰度文字抗锯齿。
    target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target_->GetFactory(&factory);
    geometry_cache_ = GeometryCache(factory.Get());
  }
}

Canvas::~Canvas() {
  while (!round_clip_stack_.empty()) PopRoundClip();
  while (clip_depth_ > 0) {
    target_->PopAxisAlignedClip();
    --clip_depth_;
  }
}

uint32_t Canvas::ColorKey(const Color& color) {
  const auto channel = [](float value) {
    return static_cast<uint32_t>(std::clamp(std::lround(value * 255.0f), 0L, 255L));
  };
  return (channel(color.r) << 24) | (channel(color.g) << 16) | (channel(color.b) << 8) |
         channel(color.a);
}

Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> Canvas::Brush(const Color& color) {
  if (!target_) return nullptr;
  const uint32_t key = ColorKey(color);
  auto it = brushes_.find(key);
  if (it != brushes_.end()) return it->second;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
  if (FAILED(target_->CreateSolidColorBrush(color.ToD2D(), &brush))) return nullptr;
  brushes_[key] = brush;
  return brush;
}

void Canvas::Clear(const Color& color) {
  if (!target_) return;
  const D2D1_COLOR_F clear = color.ToD2D();
  target_->Clear(&clear);
}

void Canvas::FillRect(const RectF& rect, const Color& color) {
  if (!target_ || rect.Width() <= 0.0f || rect.Height() <= 0.0f || color.a <= 0.0f) return;
  auto brush = Brush(color);
  if (brush) target_->FillRectangle(rect.ToD2D(), brush.Get());
}

void Canvas::FillRoundRect(const RectF& rect, float radius, const Color& color) {
  if (!target_ || rect.Width() <= 0.0f || rect.Height() <= 0.0f || color.a <= 0.0f) return;
  auto brush = Brush(color);
  if (!brush) return;
  if (radius <= 0.0f) {
    target_->FillRectangle(rect.ToD2D(), brush.Get());
    return;
  }
  auto geometry = geometry_cache_.Get(rect.Width(), rect.Height(), radius);
  // 圆角路径创建失败时跳过这次填充，避免把透明角画成方角。
  if (!geometry) return;
  D2D1::Matrix3x2F previous;
  target_->GetTransform(&previous);
  target_->SetTransform(D2D1::Matrix3x2F::Translation(rect.left, rect.top) * previous);
  target_->FillGeometry(geometry.Get(), brush.Get());
  target_->SetTransform(previous);
}

void Canvas::FillCircle(float center_x, float center_y, float radius, const Color& color) {
  if (!target_ || radius <= 0.0f || color.a <= 0.0f) return;
  auto brush = Brush(color);
  if (brush) {
    target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(center_x, center_y), radius, radius),
                         brush.Get());
  }
}

// 菜单与弹窗沿同一条连续贝塞尔轮廓绘制上下高光和两侧灰边。
void Canvas::StrokeRoundRect(const RectF& rect, float radius, const Color& color, float width) {
  if (!target_ || rect.Width() <= 0.0f || rect.Height() <= 0.0f || color.a <= 0.0f ||
      width <= 0.0f) {
    return;
  }
  auto brush = Brush(color);
  if (!brush) return;
  const RectF inner = rect.Inset(width * 0.5f);
  if (inner.Width() <= 0.0f || inner.Height() <= 0.0f) return;
  auto geometry = geometry_cache_.Get(inner.Width(), inner.Height(), std::max(0.0f, radius - width * 0.5f));
  if (!geometry) return;
  D2D1::Matrix3x2F previous;
  target_->GetTransform(&previous);
  target_->SetTransform(D2D1::Matrix3x2F::Translation(inner.left, inner.top) * previous);
  target_->DrawGeometry(geometry.Get(), brush.Get(), width);
  target_->SetTransform(previous);
}

void Canvas::DrawLine(float x1, float y1, float x2, float y2, const Color& color, float width) {
  if (!target_ || color.a <= 0.0f || width <= 0.0f) return;
  auto brush = Brush(color);
  if (!brush) return;
  target_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush.Get(), width);
}

void Canvas::DrawFocusRing(const RectF& rect, float radius, const Color& color, float width) {
  const RectF outer = rect.Inset(width * 0.75f);
  StrokeRoundRect(outer, radius + width * 0.5f, color, width);
}

void Canvas::PushClip(const RectF& rect) {
  if (!target_ || rect.Width() <= 0.0f || rect.Height() <= 0.0f) return;
  target_->PushAxisAlignedClip(rect.ToD2D(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  ++clip_depth_;
}

void Canvas::PopClip() {
  if (!target_ || clip_depth_ <= 0) return;
  target_->PopAxisAlignedClip();
  --clip_depth_;
}

void Canvas::PushRoundClip(const RectF& rect, float radius) {
  if (!target_) return;
  const auto push_empty = [this] {
    target_->PushAxisAlignedClip(D2D1::RectF(0, 0, 0, 0), D2D1_ANTIALIAS_MODE_ALIASED);
    round_clip_stack_.push_back(false);
  };
  if (!std::isfinite(rect.left) || !std::isfinite(rect.top) ||
      !std::isfinite(rect.right) || !std::isfinite(rect.bottom) ||
      rect.Width() <= 0.0f || rect.Height() <= 0.0f || !std::isfinite(radius)) {
    push_empty();
    return;
  }
  auto geometry = geometry_cache_.Get(rect.Width(), rect.Height(), radius);
  if (!geometry) { push_empty(); return; }
  const auto depth = static_cast<size_t>(layer_depth_);
  if (round_layers_.size() <= depth) round_layers_.resize(depth + 1);
  auto& layer = round_layers_[depth];
  if (!layer && FAILED(target_->CreateLayer(&layer))) { push_empty(); return; }
  D2D1::Matrix3x2F previous;
  target_->GetTransform(&previous);
  target_->SetTransform(D2D1::Matrix3x2F::Translation(rect.left, rect.top) * previous);
  const D2D1_LAYER_PARAMETERS parameters = D2D1::LayerParameters(
      D2D1::InfiniteRect(), geometry.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  target_->PushLayer(parameters, layer.Get());
  target_->SetTransform(previous);
  round_clip_stack_.push_back(true);
  ++layer_depth_;
}

void Canvas::PopRoundClip() {
  if (!target_ || round_clip_stack_.empty()) return;
  const bool is_layer = round_clip_stack_.back();
  round_clip_stack_.pop_back();
  if (is_layer) { target_->PopLayer(); --layer_depth_; }
  else target_->PopAxisAlignedClip();
}

std::wstring Canvas::ResolveFamily(const std::wstring& text, const TextStyle& style) const {
  if (!style.family.empty()) return Utf8ToUtf16(style.family);
  return HasNonAscii(text) ? Utf8ToUtf16(tokens_.typography.cjk_family)
                           : Utf8ToUtf16(tokens_.typography.latin_family);
}

Microsoft::WRL::ComPtr<IDWriteTextLayout> Canvas::Layout(const std::wstring& text,
                                                         const RectF& rect,
                                                         const TextStyle& requested) {
  if (!dwrite_ || text.empty()) return nullptr;
  auto style=requested;
  if (style.family.empty() || style.family==tokens_.typography.cjk_family ||
      style.family==tokens_.typography.latin_family) {
    style.size=tokens_.typography.Size(style.size);
    if (style.size<=35) style.weight=style.weight>=700 ? 700 : style.weight>=550 ? 600 : 400;
  }
  LayoutKey key{style.size, rect.Width(), rect.Height(), style.line_spacing, style.weight,
                style.align, style.valign, style.wrap, style.ellipsis, style.family, text};
  if (auto cached = layouts_.Find(key)) return cached;
  const std::wstring family = ResolveFamily(text, style);
  Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
  if (FAILED(dwrite_->CreateTextFormat(
          family.c_str(), nullptr, static_cast<DWRITE_FONT_WEIGHT>(style.weight),
          DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, style.size, L"zh-CN", &format))) {
    return nullptr;
  }
  format->SetTextAlignment(style.align == TextAlign::kCenter
                               ? DWRITE_TEXT_ALIGNMENT_CENTER
                               : (style.align == TextAlign::kRight ? DWRITE_TEXT_ALIGNMENT_TRAILING
                                                                  : DWRITE_TEXT_ALIGNMENT_LEADING));
  format->SetParagraphAlignment(style.valign == TextVAlign::kTop
                                    ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR
                                    : (style.valign == TextVAlign::kBottom
                                           ? DWRITE_PARAGRAPH_ALIGNMENT_FAR
                                           : DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
  format->SetWordWrapping(style.wrap ? DWRITE_WORD_WRAPPING_WRAP
                                     : DWRITE_WORD_WRAPPING_NO_WRAP);
  if (style.line_spacing > 0.01f && std::fabs(style.line_spacing - 1.0f) > 0.001f) {
    format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_PROPORTIONAL, style.size * style.line_spacing,
                           style.size * style.line_spacing * 0.8f);
  }
  Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
  if (FAILED(dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                       format.Get(), std::max(1.0f, rect.Width()),
                                       std::max(1.0f, rect.Height()), &layout))) {
    return nullptr;
  }
  if (!style.wrap && style.ellipsis) {
    DWRITE_TRIMMING trimming{};
    trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(format.Get(), &ellipsis))) {
      layout->SetTrimming(&trimming, ellipsis.Get());
    }
  }
  if (text.size() <= 4096) layouts_.Insert(std::move(key), layout);
  return layout;
}

void Canvas::DrawText(const std::wstring& text, const RectF& rect, const TextStyle& style,
                      const Color& color) {
  if (!target_ || text.empty() || color.a <= 0.0f || rect.Width() <= 0.0f) return;
  auto layout = Layout(text, rect, style);
  auto brush = Brush(color);
  if (!layout || !brush) return;
  target_->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), brush.Get(),
                          static_cast<D2D1_DRAW_TEXT_OPTIONS>(D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT));
}

void Canvas::DrawTextUtf8(const std::string& text, const RectF& rect, const TextStyle& style,
                          const Color& color) {
  DrawText(Utf8ToUtf16(text), rect, style, color);
}

D2D1_SIZE_F Canvas::MeasureText(const std::wstring& text, const TextStyle& style,
                                float max_width) {
  if (text.empty()) return D2D1::SizeF(0.0f, style.size);
  const RectF rect = MakeRect(0.0f, 0.0f, std::max(1.0f, max_width), style.size * 8.0f);
  auto layout = Layout(text, rect, style);
  if (!layout) return D2D1::SizeF(0.0f, style.size);
  DWRITE_TEXT_METRICS metrics{};
  if (FAILED(layout->GetMetrics(&metrics))) return D2D1::SizeF(0.0f, style.size);
  return D2D1::SizeF(metrics.widthIncludingTrailingWhitespace, metrics.height);
}

// 从嵌入资源创建预乘位图，随渲染目标一起失效。
// UI 线程仅上传已解码的预乘像素。缓存上限与使用时间快照一致。
bool Canvas::DrawUsageIcon(const scene::HostImage& image,const RectF& rect) {
  if (!target_ || !image.width || !image.height || image.width>128 || image.height>128 ||
      image.pitch!=4*image.width || image.bgra.size()!=image.pitch*image.height) return false;
  if (!usage_icons_.contains(image.id) && usage_icons_.size()>=128) usage_icons_.erase(usage_icons_.begin());
  auto& bitmap=usage_icons_[image.id];
  if (!bitmap && FAILED(target_->CreateBitmap(D2D1::SizeU(image.width,image.height),
        image.bgra.data(),image.pitch,D2D1::BitmapProperties(D2D1::PixelFormat(
        DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED)),bitmap.GetAddressOf()))) return false;
  return DrawBitmap(bitmap.Get(),rect,"contain",1.f);
}
void Canvas::DrawBrand(const RectF& rect) {
  if (!target_) return;
  if (!brand_) {
    constexpr int size = 128;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return;
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB};
    void* pixels = nullptr;
    HBITMAP image = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (image && pixels) {
      auto old = SelectObject(dc, image);
      ZeroMemory(pixels, size * size * 4);
      if (DrawIconEx(dc, 0, 0, BrandIcon(false, size), size, size, 0, nullptr, DI_NORMAL)) {
        GdiFlush();
        const D2D1_BITMAP_PROPERTIES props{{DXGI_FORMAT_B8G8R8A8_UNORM,
                                            D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
        target_->CreateBitmap({size, size}, pixels, size * 4, &props, brand_.GetAddressOf());
      }
      SelectObject(dc, old);
    }
    if (image) DeleteObject(image);
    DeleteDC(dc);
  }
  DrawBitmap(brand_.Get(), rect, "contain", 1.f);
}

bool Canvas::DrawBitmap(ID2D1Bitmap* bitmap, const RectF& rect, const std::string& fit,
                        float opacity) {
  if (!target_ || !bitmap || rect.Width() <= 0.0f || rect.Height() <= 0.0f ||
      opacity <= 0.0f) {
    return false;
  }
  const D2D1_SIZE_U pixel_size = bitmap->GetPixelSize();
  const D2D1_RECT_F destination = gfx::FitImageRect(
      rect.left, rect.top, rect.Width(), rect.Height(), fit, pixel_size.width,
      pixel_size.height);
  target_->DrawBitmap(bitmap, destination, std::clamp(opacity, 0.0f, 1.0f),
                      D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
  return true;
}

void Canvas::DrawGlyph(wchar_t glyph, const RectF& rect, float size, const Color& color) {
  if (!target_ || color.a <= 0.0f) return;
  const float side = std::min({rect.Width(), rect.Height(), size});
  const float x = rect.left + (rect.Width() - side) / 2;
  const float y = rect.top + (rect.Height() - side) / 2;
  auto brush = Brush(color);
  svg_icons_.Draw(target_, SvgIconForLegacyGlyph(glyph),
                  D2D1::RectF(x, y, x + side, y + side), brush.Get());
}

void Canvas::DrawCheck(const RectF& rect, const Color& color, float width) {
  const float x = rect.left;
  const float y = rect.top;
  const float w = rect.Width();
  const float h = rect.Height();
  DrawLine(x + w * 0.18f, y + h * 0.52f, x + w * 0.42f, y + h * 0.76f, color, width);
  DrawLine(x + w * 0.42f, y + h * 0.76f, x + w * 0.83f, y + h * 0.25f, color, width);
}

void Canvas::DrawChevron(const RectF& rect, bool point_right, const Color& color, float width) {
  const float x = rect.left + rect.Width() * 0.35f;
  const float y = rect.top + rect.Height() * 0.25f;
  const float right = rect.left + rect.Width() * 0.68f;
  const float bottom = rect.top + rect.Height() * 0.75f;
  if (point_right) {
    DrawLine(x, y, right, rect.Center().y, color, width);
    DrawLine(right, rect.Center().y, x, bottom, color, width);
  } else {
    DrawLine(right, y, x, rect.Center().y, color, width);
    DrawLine(x, rect.Center().y, right, bottom, color, width);
  }
}

void Canvas::DrawCloseMark(const RectF& rect, const Color& color, float width) {
  const float inset = rect.Width() * 0.28f;
  DrawLine(rect.left + inset, rect.top + inset, rect.right - inset, rect.bottom - inset, color,
           width);
  DrawLine(rect.right - inset, rect.top + inset, rect.left + inset, rect.bottom - inset, color,
           width);
}

void Canvas::DrawMinusMark(const RectF& rect, const Color& color, float width) {
  DrawLine(rect.left + rect.Width() * 0.24f, rect.Center().y, rect.right - rect.Width() * 0.24f,
           rect.Center().y, color, width);
}

void Canvas::DrawMaximizeMark(const RectF& rect, const Color& color, float width, bool restore) {
  const auto center=rect.Center();
  const float d=rect.Width()*.235f;
  for (float sign : {-1.f,1.f}) {
    const float step=d*sign;
    const float x=center.x+(restore ? .14f : 1.f)*step;
    const float y=center.y-(restore ? .14f : 1.f)*step;
    const float arm=(restore ? .9f : -.9f)*step;
    DrawLine(x,y,x+arm,y,color,width);
    DrawLine(x,y,x,y-arm,color,width);
    DrawLine(x,y,x+arm*.62f,y-arm*.62f,color,width);
  }
}

TextStyle BodyStyle(const Tokens& tokens) {
  TextStyle style;
  style.size = tokens.typography.body.size;
  style.weight = tokens.typography.body.weight;
  style.valign = TextVAlign::kCenter;
  return style;
}

TextStyle CaptionStyle(const Tokens& tokens) {
  TextStyle style;
  style.size = tokens.typography.caption.size;
  style.weight = tokens.typography.caption.weight;
  style.valign = TextVAlign::kCenter;
  return style;
}

TextStyle SectionStyle(const Tokens& tokens) {
  TextStyle style;
  style.size = tokens.typography.section.size;
  style.weight = tokens.typography.section.weight;
  style.valign = TextVAlign::kCenter;
  return style;
}

TextStyle TitleStyle(const Tokens& tokens) {
  TextStyle style;
  style.size = tokens.typography.title.size;
  style.weight = tokens.typography.title.weight;
  style.valign = TextVAlign::kCenter;
  return style;
}

}  // namespace dw::ui
