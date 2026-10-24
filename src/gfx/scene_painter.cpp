/*
 * 功能：把经过校验的声明式场景绘制到 D2D 目标，并缓存画刷、文本和几何。
 * 主要函数：Draw、Brush、Format、Layout、Image。
 * 生命周期：target 由 Surface 借用；缓存随目标或设备代次重建。
 */
#include "gfx/scene_painter.h"

#include <d2d1helper.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "common/log.h"
#include "common/path.h"
#include "common/strings.h"
#include "gfx/image_decode.h"
#include "gfx/render_device.h"

namespace dw::gfx {
namespace {

D2D1_COLOR_F ToD2D(const scene::Color& color) {
  return D2D1::ColorF(color.r, color.g, color.b, color.a);
}

D2D1_RECT_F ToRect(const scene::Command& command) {
  return D2D1::RectF(static_cast<float>(command.x), static_cast<float>(command.y),
                     static_cast<float>(command.x + command.width),
                     static_cast<float>(command.y + command.height));
}

uint32_t ColorKey(const scene::Color& color) {
  const auto channel = [](float value) {
    return static_cast<uint32_t>(std::clamp(std::lround(value * 255.0f), 0L, 255L));
  };
  return (channel(color.r) << 24) | (channel(color.g) << 16) | (channel(color.b) << 8) |
         channel(color.a);
}

std::wstring FamilyWide(const std::string& family) {
  std::wstring wide = Utf8ToUtf16(family);
  if (wide.empty()) wide = L"Segoe UI";
  return wide;
}

}  // namespace

ScenePainter::ScenePainter(RenderDevice& device, ID2D1RenderTarget* target,
                           std::filesystem::path asset_root, float dpi)
    : device_(device),
      target_(target),
      asset_root_(std::move(asset_root)),
      dpi_(dpi),
      geometry_cache_(device.d2d_factory()) {}

ScenePainter::~ScenePainter() = default;

void ScenePainter::InvalidateCaches() {
  brushes_.clear();
  formats_.clear();
  layouts_.clear();
  images_.clear();
}

Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> ScenePainter::Brush(const scene::Color& color) {
  const uint32_t key = ColorKey(color);
  auto it = brushes_.find(key);
  if (it != brushes_.end()) return it->second;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
  const HRESULT hr = target_->CreateSolidColorBrush(ToD2D(color), &brush);
  if (FAILED(hr)) return nullptr;
  brushes_[key] = brush;
  return brush;
}

Microsoft::WRL::ComPtr<IDWriteTextFormat> ScenePainter::Format(const std::string& family,
                                                              float size, int weight) {
  const std::string key = (family.empty() ? std::string("Segoe UI") : family) + "|" +
                          FormatDouble(size, 3) + "|" + std::to_string(weight);
  auto it = formats_.find(key);
  if (it != formats_.end()) return it->second;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
  const std::wstring wide_family = FamilyWide(family);
  HRESULT hr = device_.dwrite_factory()->CreateTextFormat(
      wide_family.c_str(), nullptr, static_cast<DWRITE_FONT_WEIGHT>(weight),
      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &format);
  if (FAILED(hr)) return nullptr;
  format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
  formats_[key] = format;
  return format;
}

Microsoft::WRL::ComPtr<IDWriteTextLayout> ScenePainter::Layout(const scene::Command& command) {
  const std::string format_key =
      (command.font_family.empty() ? std::string("Segoe UI") : command.font_family) + "|" +
      FormatDouble(command.font_size, 3) + "|" + std::to_string(command.font_weight);
  const std::string key = format_key + "|" + FormatDouble(command.width, 2) + "x" +
                          FormatDouble(command.height, 2) + "|" + command.align + "|" +
                          (command.wrap ? "wrap" : "nowrap") + "|" + command.text;
  auto it = layouts_.find(key);
  if (it != layouts_.end()) return it->second;
  auto format = Format(command.font_family, static_cast<float>(command.font_size),
                       command.font_weight);
  if (!format) return nullptr;
  const std::wstring wide = Utf8ToUtf16(command.text);
  Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
  const HRESULT hr = device_.dwrite_factory()->CreateTextLayout(
      wide.c_str(), static_cast<UINT32>(wide.size()), format.Get(),
      static_cast<float>(std::max(0.0, command.width)),
      static_cast<float>(std::max(0.0, command.height)), &layout);
  if (FAILED(hr)) return nullptr;
  if (command.align == "center") {
    layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
  } else if (command.align == "right") {
    layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
  } else {
    layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
  }
  layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  if (command.wrap) {
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
  } else {
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TRIMMING trimming{};
    trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(device_.dwrite_factory()->CreateEllipsisTrimmingSign(format.Get(),
                                                                      &ellipsis))) {
      layout->SetTrimming(&trimming, ellipsis.Get());
    }
  }
  layouts_[key] = layout;
  if (layouts_.size() > 512) layouts_.clear();
  return layout;
}

Microsoft::WRL::ComPtr<ID2D1Bitmap> ScenePainter::Image(const scene::Command& command,
                                                        std::string* error) {
  if (command.image_data) return UploadHostImage(*command.image_data, error);
  const std::string& image_path = command.image;
  const bool system_path = command.system_path;
  std::filesystem::path full;
  std::string key;
  if (system_path) {
    // 用户显式选择的轮播图片：绝对路径只由宿主场景设置；限制大小与扩展名，
    // 按路径+修改时间缓存，后续帧只复用 GPU 位图。
    const std::filesystem::path absolute = path::FromUtf8(image_path);
    if (!absolute.is_absolute()) {
      if (error) *error = "system image path must be absolute";
      return nullptr;
    }
    if (!path::PathExists(absolute)) {
      if (error) *error = "system image does not exist";
      return nullptr;
    }
    if (path::FileSize(absolute) > 64ull * 1024ull * 1024ull) {
      if (error) *error = "system image is too large";
      return nullptr;
    }
    full = absolute;
    key = "system|" + full.string() + "|" + std::to_string(path::FileModifiedTime(full));
  } else {
    std::filesystem::path relative;
    std::string path_error;
    if (!path::SafeRelativePath(image_path, &relative, &path_error)) {
      if (error) *error = "image path rejected: " + path_error;
      return nullptr;
    }
    const bool cache_image = StartsWith(image_path, "wallpaper/");
    const std::filesystem::path base = cache_image ? device_.cache_root() : asset_root_;
    if (base.empty()) {
      if (error) *error = "image root is unavailable";
      return nullptr;
    }
    full = base / relative;
    if (!path::IsWithin(base, full)) {
      if (error) *error = "image path escapes its root";
      return nullptr;
    }
    if (!path::PathExists(full)) {
      if (error) *error = "image does not exist: " + image_path;
      return nullptr;
    }
    key = base.string() + "|" + image_path + "|" +
          std::to_string(path::FileModifiedTime(full));
  }
  auto it = images_.find(key);
  if (it != images_.end()) return it->second;

  Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
  std::string decode_error;
  if (!DecodeImageToBitmap(device_.wic_factory(), target_, full, &bitmap, &decode_error)) {
    if (error) *error = decode_error;
    return nullptr;
  }
  images_[key] = bitmap;
  return bitmap;
}

Microsoft::WRL::ComPtr<ID2D1Bitmap> ScenePainter::UploadHostImage(
    const scene::HostImage& image, std::string* error) {
  if (image.width == 0 || image.height == 0 || image.pitch < image.width * 4 ||
      image.bgra.size() < static_cast<size_t>(image.pitch) * image.height) {
    if (error) *error = "host image pixels are invalid";
    return nullptr;
  }
  const auto cached = host_images_.find(image.id);
  if (cached != host_images_.end()) return cached->second;
  const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
  const HRESULT hr = target_->CreateBitmap(
      D2D1::SizeU(image.width, image.height), image.bgra.data(), image.pitch, properties,
      bitmap.GetAddressOf());
  if (FAILED(hr) || !bitmap) {
    if (error) *error = "cannot upload host image";
    return nullptr;
  }
  if (host_images_.size() >= 8) host_images_.erase(host_images_.begin());
  host_images_[image.id] = bitmap;
  return bitmap;
}

bool ScenePainter::Draw(const scene::Scene& scene_value, std::string* error) {
  return DrawWithBackground(scene_value, BackgroundDraw(), error);
}

bool ScenePainter::DrawWithBackground(const scene::Scene& scene_value,
                                      const BackgroundDraw& background,
                                      std::string* error) {
  if (!target_) {
    if (error) *error = "painter has no target";
    return false;
  }
  target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  target_->SetTransform(D2D1::IdentityMatrix());
  const D2D1_COLOR_F clear = ToD2D(scene_value.clear);
  target_->Clear(&clear);
  if (background) {
    std::string background_error;
    if (!background(target_, &background_error)) {
      if (error && !background_error.empty()) *error = background_error;
    }
    target_->SetTransform(D2D1::IdentityMatrix());
  }
  return DrawCommands(scene_value, error);
}

bool ScenePainter::DrawWithMaskedBackground(const scene::Scene& scene_value,
                                            const scene::Scene& background, float width,
                                            float height, float radius, std::string* error) {
  if (!target_) {
    if (error) *error = "painter has no target";
    return false;
  }
  target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  target_->SetTransform(D2D1::IdentityMatrix());
  const D2D1_COLOR_F clear = ToD2D(scene_value.clear);
  target_->Clear(&clear);
  if (width <= 0.0f || height <= 0.0f) return true;
  const float clamped_radius = std::clamp(radius, 0.0f, std::min(width, height) * 0.5f);
  auto geometry = geometry_cache_.Get(width, height, clamped_radius);
  if (!geometry) {
    if (error) *error = "cannot create background mask geometry";
    return false;
  }
  if (!mask_layer_ && FAILED(target_->CreateLayer(&mask_layer_))) {
    if (error) *error = "cannot create background mask layer";
    return false;
  }
  const D2D1_LAYER_PARAMETERS parameters = D2D1::LayerParameters(
      D2D1::InfiniteRect(), geometry.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  target_->PushLayer(parameters, mask_layer_.Get());
  const bool background_ok = DrawCommands(background, error);
  target_->PopLayer();
  if (!background_ok) return false;
  return DrawCommands(scene_value, error);
}

bool ScenePainter::DrawWithMaskedBackground(const BackgroundDraw& background,
                                            const scene::Scene& scene_value, float width,
                                            float height, float radius,
                                            std::string* error) {
  if (!target_) {
    if (error) *error = "painter has no target";
    return false;
  }
  target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  target_->SetTransform(D2D1::IdentityMatrix());
  const D2D1_COLOR_F clear = ToD2D(scene_value.clear);
  target_->Clear(&clear);
  if (width <= 0.0f || height <= 0.0f) return true;
  const float clamped_radius = std::clamp(radius, 0.0f, std::min(width, height) * 0.5f);
  auto geometry = geometry_cache_.Get(width, height, clamped_radius);
  if (!geometry) {
    if (error) *error = "cannot create background mask geometry";
    return false;
  }
  if (!mask_layer_ && FAILED(target_->CreateLayer(&mask_layer_))) {
    if (error) *error = "cannot create background mask layer";
    return false;
  }
  const D2D1_LAYER_PARAMETERS parameters = D2D1::LayerParameters(
      D2D1::InfiniteRect(), geometry.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  target_->PushLayer(parameters, mask_layer_.Get());
  std::string background_error;
  const bool background_ok = background ? background(target_, &background_error) : false;
  target_->PopLayer();
  if (!background_ok) {
    if (error && !background_error.empty()) *error = background_error;
    return false;
  }
  return DrawCommands(scene_value, error);
}

bool ScenePainter::DrawCommands(const scene::Scene& scene_value, std::string* error) {
  for (size_t index = 0; index < scene_value.commands.size(); ++index) {
    const scene::Command& command = scene_value.commands[index];
    switch (command.op) {
      case scene::Op::kRect: {
        auto brush = Brush(command.color);
        if (!brush) {
          if (error) *error = "cannot create rect brush";
          return false;
        }
        target_->FillRectangle(ToRect(command), brush.Get());
        break;
      }
      case scene::Op::kRoundRect: {
        auto brush = Brush(command.color);
        if (!brush) {
          if (error) *error = "cannot create rounded-rect brush";
          return false;
        }
        const D2D1_RECT_F rect = ToRect(command);
        const float radius = static_cast<float>(std::clamp(
            command.radius, 0.0, std::min(command.width, command.height) / 2.0));
        auto geometry = geometry_cache_.Get(static_cast<float>(command.width),
                                            static_cast<float>(command.height), radius);
        if (!geometry) {
          if (error) *error = "cannot create bezier rounded-rect geometry";
          return false;
        }
        target_->SetTransform(D2D1::Matrix3x2F::Translation(
            static_cast<float>(command.x), static_cast<float>(command.y)));
        target_->FillGeometry(geometry.Get(), brush.Get());
        target_->SetTransform(D2D1::Matrix3x2F::Identity());
        break;
      }
      case scene::Op::kText: {
        auto layout = Layout(command);
        auto brush = Brush(command.color);
        if (!layout || !brush) {
          if (error) *error = "cannot create text layout or brush";
          return false;
        }
        target_->DrawTextLayout(D2D1::Point2F(static_cast<float>(command.x),
                                             static_cast<float>(command.y)),
                                layout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        break;
      }
      case scene::Op::kImage: {
        std::string image_error;
        auto bitmap = Image(command, &image_error);
        if (!bitmap) {
          if (error) *error = image_error;
          return false;
        }
        if (command.opacity <= 0 || command.width <= 0 || command.height <= 0) break;
        const D2D1_SIZE_U pixel_size = bitmap->GetPixelSize();
        const D2D1_RECT_F destination =
            FitImageRect(command.x, command.y, command.width, command.height, command.fit,
                         pixel_size.width, pixel_size.height);
        target_->DrawBitmap(bitmap.Get(), destination,
                            static_cast<float>(std::clamp(command.opacity, 0.0, 1.0)),
                            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        break;
      }
      case scene::Op::kLine: {
        auto brush = Brush(command.color);
        if (!brush) {
          if (error) *error = "cannot create line brush";
          return false;
        }
        target_->DrawLine(D2D1::Point2F(static_cast<float>(command.x),
                                       static_cast<float>(command.y)),
                          D2D1::Point2F(static_cast<float>(command.center_x),
                                        static_cast<float>(command.center_y)),
                          brush.Get(), static_cast<float>(command.line_width));
        break;
      }
      case scene::Op::kCircle: {
        auto brush = Brush(command.color);
        if (!brush) {
          if (error) *error = "cannot create circle brush";
          return false;
        }
        target_->FillEllipse(
            D2D1::Ellipse(D2D1::Point2F(static_cast<float>(command.center_x),
                                        static_cast<float>(command.center_y)),
                          static_cast<float>(command.radius),
                          static_cast<float>(command.radius)),
            brush.Get());
        break;
      }
    }
  }
  return true;
}

}  // namespace dw::gfx
