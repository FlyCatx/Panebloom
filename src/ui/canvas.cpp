/*
 * 功能：Direct2D/DirectWrite 基础绘制、圆角路径、文本布局与缓存。
 * 主要函数：Canvas 构造/析构、FillRoundRect、DrawText、PushRoundClip。
 * 生命周期：target/dwrite 借用；Canvas 短于目标和工厂，仅 UI 线程使用。
 */
#include "ui/canvas.h"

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

std::string StyleKey(const TextStyle& style, const RectF& rect) {
  char buffer[160] = {};
  std::snprintf(buffer, sizeof(buffer), "%.2f|%.2fx%.2f|%d|%d|%d|%d|%d",
                static_cast<double>(style.size), static_cast<double>(rect.Width()),
                static_cast<double>(rect.Height()), style.weight, static_cast<int>(style.align),
                static_cast<int>(style.valign), style.wrap ? 1 : 0,
                style.ellipsis ? 1 : 0);
  return std::string(buffer) + "|" + style.family;
}

}  // namespace

Canvas::Canvas(ID2D1RenderTarget* target, IDWriteFactory* dwrite, const Tokens& tokens)
    : target_(target), dwrite_(dwrite), tokens_(tokens), geometry_cache_(nullptr) {
  Microsoft::WRL::ComPtr<ID2D1Factory> factory;
  if (target_) {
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
  if (!geometry) {
    target_->FillRectangle(rect.ToD2D(), brush.Get());
    return;
  }
  target_->SetTransform(D2D1::Matrix3x2F::Translation(rect.left, rect.top));
  target_->FillGeometry(geometry.Get(), brush.Get());
  target_->SetTransform(D2D1::Matrix3x2F::Identity());
}

void Canvas::FillCircle(float center_x, float center_y, float radius, const Color& color) {
  if (!target_ || radius <= 0.0f || color.a <= 0.0f) return;
  auto brush = Brush(color);
  if (brush) {
    target_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(center_x, center_y), radius, radius),
                         brush.Get());
  }
}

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
  target_->SetTransform(D2D1::Matrix3x2F::Translation(inner.left, inner.top));
  target_->DrawGeometry(geometry.Get(), brush.Get(), width);
  target_->SetTransform(D2D1::Matrix3x2F::Identity());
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
  D2D1_MATRIX_3X2_F previous;
  target_->GetTransform(&previous);
  target_->SetTransform(D2D1::Matrix3x2F::Translation(rect.left, rect.top));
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
                                                         const TextStyle& style) {
  if (!dwrite_ || text.empty()) return nullptr;
  const std::wstring family = ResolveFamily(text, style);
  const std::string key = StyleKey(style, rect) + "|" + Utf16ToUtf8(family) + "|" +
                          Utf16ToUtf8(text);
  auto it = layouts_.find(key);
  if (it != layouts_.end()) return it->second;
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
  if (layouts_.size() > 768) layouts_.clear();
  layouts_[key] = layout;
  return layout;
}

void Canvas::DrawText(const std::wstring& text, const RectF& rect, const TextStyle& style,
                      const Color& color) {
  if (!target_ || text.empty() || color.a <= 0.0f || rect.Width() <= 0.0f) return;
  auto layout = Layout(text, rect, style);
  auto brush = Brush(color);
  if (!layout || !brush) return;
  target_->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), brush.Get(),
                          D2D1_DRAW_TEXT_OPTIONS_CLIP);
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
  if (!target_ || !dwrite_ || color.a <= 0.0f) return;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
  if (FAILED(dwrite_->CreateTextFormat(L"Segoe MDL2 Assets", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                                       L"en-us", &format))) {
    return;
  }
  format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
  format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  const wchar_t text[2] = {glyph, L'\0'};
  Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
  if (FAILED(dwrite_->CreateTextLayout(text, 1, format.Get(), rect.Width(), rect.Height(),
                                       &layout))) {
    return;
  }
  auto brush = Brush(color);
  if (brush) {
    target_->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), brush.Get(),
                            D2D1_DRAW_TEXT_OPTIONS_CLIP);
  }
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
  const RectF box = restore ? rect.Inset(rect.Width() * 0.28f)
                            : RectF{rect.left + rect.Width() * 0.28f, rect.top + rect.Height() * 0.28f,
                                    rect.right - rect.Width() * 0.28f,
                                    rect.bottom - rect.Height() * 0.28f};
  if (restore) {
    const float dx = rect.Width() * 0.12f;
    const float dy = rect.Height() * 0.10f;
    StrokeRoundRect(RectF{box.left + dx, box.top - dy, box.right + dx, box.bottom - dy}, 1.0f,
                    color, width);
    StrokeRoundRect(RectF{box.left - dx, box.top + dy, box.right - dx, box.bottom + dy}, 1.0f,
                    color, width);
  } else {
    StrokeRoundRect(box, 1.0f, color, width);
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
