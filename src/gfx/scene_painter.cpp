/*
 * 功能：把经过校验的声明式场景绘制到 D2D 目标，并缓存画刷、文本和几何。
 * 主要函数：Draw、Brush、Format、Layout、Image。
 * 生命周期：target 由 Surface 借用；缓存随目标或设备代次重建。
 */
#include "gfx/scene_painter.h"
#include "gfx/chart.h"

#include <d2d1helper.h>
#include <d2d1_1.h>
#include <d2d1effects.h>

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
  if (wide.empty()) wide = L"Microsoft YaHei";
  return wide;
}

}  // namespace

ScenePainter::ScenePainter(RenderDevice& device, ID2D1RenderTarget* target,
                           std::filesystem::path asset_root, float dpi)
    : device_(device),
      target_(target),
      asset_root_(std::move(asset_root)),
      dpi_(dpi),
      geometry_cache_(nullptr) {
  if (target_) {
    Microsoft::WRL::ComPtr<ID2D1Factory> factory;
    target_->GetFactory(&factory);
    geometry_cache_ = ui::GeometryCache(factory.Get());
  }
}

ScenePainter::~ScenePainter() = default;

void ScenePainter::InvalidateCaches() {
  brushes_.clear();
  formats_.clear();
  layouts_.Clear();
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
  const FormatKey key{family, size, weight};
  auto it = formats_.find(key);
  if (it != formats_.end()) return it->second;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
  const std::wstring wide_family = FamilyWide(family);
  HRESULT hr = device_.dwrite_factory()->CreateTextFormat(
      wide_family.c_str(), nullptr, static_cast<DWRITE_FONT_WEIGHT>(weight),
      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &format);
  if (FAILED(hr)) return nullptr;
  format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
  if (formats_.size() >= 128) formats_.erase(formats_.begin());
  formats_[key] = format;
  return format;
}

Microsoft::WRL::ComPtr<IDWriteTextLayout> ScenePainter::Layout(const scene::Command& command) {
  LayoutKey key{FormatKey{command.font_family, static_cast<float>(command.font_size),
                          command.font_weight},
                command.width, command.height, command.align, command.wrap,
                command.top_aligned, command.fit_clock_line, command.text};
  if (auto cached = layouts_.Find(key)) return cached;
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
  layout->SetParagraphAlignment(command.top_aligned ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR :
                                                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  if (command.wrap) {
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    if (command.top_aligned) {
      // 只在创建缓存布局时测量完整行，避免便签底边露出半行。
      UINT32 count = 0;
      layout->GetLineMetrics(nullptr,0,&count);
      if (count && count<=4096) {
        std::vector<DWRITE_LINE_METRICS> lines(count);
        if (SUCCEEDED(layout->GetLineMetrics(lines.data(),count,&count))) {
          float height=0;
          for (const auto& line:lines) {
            if (height+line.height>command.height+.01) break;
            height+=line.height;
          }
          if (height>0) layout->SetMaxHeight(height);
        }
      }
    }
  } else {
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    // 时钟的数字、日期和星期按最终字体度量，避免自定义字号触发省略号。
    if (command.fit_clock_line || ((wide.size() == 5 || wide.size() == 8) && wide[2] == L':' &&
        wide.find_first_not_of(L"0123456789:") == std::wstring::npos)) {
      DWRITE_TEXT_METRICS metrics{};
      if (SUCCEEDED(layout->GetMetrics(&metrics)) && metrics.width>0 && metrics.height>0 &&
          command.width>0 && command.height>0) {
        const double factor=std::min(command.width/metrics.width,
            command.fit_clock_line?command.height/metrics.height:1.);
        if(factor<1){
          const float fit = static_cast<float>(command.font_size * factor * .98);
          layout->SetFontSize(fit, DWRITE_TEXT_RANGE{0, static_cast<UINT32>(wide.size())});
        }
      }
    }
    DWRITE_TRIMMING trimming{};
    trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(device_.dwrite_factory()->CreateEllipsisTrimmingSign(format.Get(),
                                                                      &ellipsis))) {
      layout->SetTrimming(&trimming, ellipsis.Get());
    }
  }
  if (command.text.size() <= 8192) layouts_.Insert(std::move(key), layout);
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
  return DrawWithMaskedBackground(
      [&](ID2D1RenderTarget*, std::string* draw_error) {
        return DrawCommands(background, draw_error);
      }, scene_value, width, height, radius, error);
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
  // 交换链外角必须保持预乘透明。清屏色、背景和前景只在同一遮罩内合成。
  target_->Clear(D2D1::ColorF(0, 0.0f));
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
  if (scene_value.clear.a > 0) {
    const D2D1_COLOR_F clear = ToD2D(scene_value.clear);
    target_->Clear(&clear);
  }
  const bool background_ok = !background || background(target_, error);
  target_->SetTransform(D2D1::IdentityMatrix());
  const bool drawn = background_ok && DrawCommands(scene_value, error);
  // 边光已由材质依据底色合成，内容上方不再覆盖固定白线。
  target_->PopLayer();
  return drawn;
}

bool ScenePainter::DrawCommands(const scene::Scene& scene_value, std::string* error) {
  struct TileLayer {
    ID2D1RenderTarget* target;
    scene::Command::Tile active;
    ~TileLayer(){ if(active.r>0) target->PopLayer(); }
  } layer{target_,{}};
  for (size_t index = 0; index < scene_value.commands.size(); ++index) {
    const scene::Command& command = scene_value.commands[index];
    const auto& tile=command.tile;
    auto& current=layer.active;
    if(tile.x!=current.x || tile.y!=current.y || tile.r!=current.r ||
       tile.w!=current.w || tile.h!=current.h){
      if(current.r>0) target_->PopLayer();
      current={};
      if(tile.r>0){
        auto mask=geometry_cache_.Get(float(tile.w),float(tile.h),float(tile.r));
        if(!mask) return false;
        target_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(),mask.Get(),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
            D2D1::Matrix3x2F::Translation(float(tile.x),float(tile.y))),nullptr);
        current=tile;
      }
    }
    switch (command.op) {
      case scene::Op::kRect: {
        if (!command.chart_points.empty()) {
          const auto box=ToRect(command);
          FillChart(target_,command.chart_points,box.top,box.bottom,ToD2D(command.color));
          break;
        }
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
        D2D1::Matrix3x2F transform;
        target_->GetTransform(&transform);
        target_->SetTransform(D2D1::Matrix3x2F::Translation(
            static_cast<float>(command.x), static_cast<float>(command.y)) * transform);
        // 渐变复用贝塞尔轮廓；创建失败退回首色。
        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> gradient;
        if (command.gradient) {
          D2D1_GRADIENT_STOP stops[] = {{0, ToD2D(command.color)}, {1, ToD2D(command.gradient_end)}};
          Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> collection;
          if (SUCCEEDED(target_->CreateGradientStopCollection(stops, 2, &collection))) {
            target_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(0, 0), D2D1::Point2F(0, static_cast<float>(command.height))),
                collection.Get(), &gradient);
          }
        }
        if (gradient) target_->FillGeometry(geometry.Get(), gradient.Get());
        else target_->FillGeometry(geometry.Get(), brush.Get());
        target_->SetTransform(transform);
        break;
      }
      case scene::Op::kSvgIcon: {
        auto brush = Brush(command.color);
        svg_icons_.Draw(target_, command.image, ToRect(command), brush.Get());
        break;
      }
      case scene::Op::kText: {
        auto layout = Layout(command);
        auto brush = Brush(command.color);
        if (!layout || !brush) {
          if (error) *error = "cannot create text layout or brush";
          return false;
        }
        D2D1::Matrix3x2F original;
        if (command.numeral_scale_y!=1) {
          target_->GetTransform(&original);
          const auto center=D2D1::Point2F(0,static_cast<float>(command.y+command.height*.5));
          target_->SetTransform(D2D1::Matrix3x2F::Scale(1,command.numeral_scale_y,center)*original);
        }
        target_->DrawTextLayout(D2D1::Point2F(static_cast<float>(command.x),
                                             static_cast<float>(command.y)),
                                layout.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        if (command.numeral_scale_y!=1) target_->SetTransform(original);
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
        // 封面在源图上居中裁切，目标坐标仍与组件和预览的变换一致。
        auto source = D2D1::RectF(0, 0, bitmap->GetSize().width, bitmap->GetSize().height);
        auto box = destination;
        if (command.fit == "cover") {
          box = ToRect(command);
          const double scale =
              std::min(source.right / command.width, source.bottom / command.height);
          source.left = static_cast<float>((source.right - command.width * scale) * 0.5);
          source.top = static_cast<float>((source.bottom - command.height * scale) * 0.5);
          source.right -= source.left;
          source.bottom -= source.top;
        }
        const bool mask = command.radius > 0;
        if (mask) {
          auto clip = geometry_cache_.Get(static_cast<float>(command.width),
                                          static_cast<float>(command.height),
                                          static_cast<float>(command.radius));
          if (!clip) return false;
          target_->PushLayer(
              D2D1::LayerParameters(D2D1::InfiniteRect(), clip.Get(),
                                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                    D2D1::Matrix3x2F::Translation(static_cast<float>(command.x),
                                                                  static_cast<float>(command.y))),
              nullptr);
        }
        if (command.monochrome) {
          Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc;
          Microsoft::WRL::ComPtr<ID2D1Effect> fx;
          if (SUCCEEDED(target_->QueryInterface(IID_PPV_ARGS(&dc))) &&
              SUCCEEDED(dc->CreateEffect(CLSID_D2D1ColorMatrix, &fx))) {
            fx->SetInput(0, bitmap.Get());
            const float tone = command.color.r;
            const float weight = static_cast<float>(command.opacity) * (tone > .5f ? 1.f : -1.f);
            D2D1_MATRIX_5X4_F m{};
            m._11 = m._12 = m._13 = .2126f * weight * tone;
            m._21 = m._22 = m._23 = .7152f * weight * tone;
            m._31 = m._32 = m._33 = .0722f * weight * tone;
            m._14 = .2126f * weight;
            m._24 = .7152f * weight;
            m._34 = .0722f * weight;
            if (weight < 0) {
              m._41 = m._42 = m._43 = -weight * tone;
              m._44 = -weight;
            }
            fx->SetValue(D2D1_COLORMATRIX_PROP_ALPHA_MODE, D2D1_COLORMATRIX_ALPHA_MODE_STRAIGHT);
            fx->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, m);
            D2D1_MATRIX_3X2_F old{};
            dc->GetTransform(&old);
            dc->SetTransform(D2D1::Matrix3x2F::Scale((box.right-box.left)/(source.right-source.left),
                (box.bottom-box.top)/(source.bottom-source.top)) *
                D2D1::Matrix3x2F::Translation(box.left,box.top) * old);
            dc->DrawImage(fx.Get(), D2D1::Point2F(), source);
            dc->SetTransform(old);
          }
        } else target_->DrawBitmap(bitmap.Get(), box,
                            static_cast<float>(std::clamp(command.opacity, 0.0, 1.0)),
                            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, source);
        if (mask) target_->PopLayer();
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
        if (command.ring_fraction >= 0) {
          const float x = static_cast<float>(command.center_x);
          const float y = static_cast<float>(command.center_y);
          const float r = static_cast<float>(command.radius);
          const float width = static_cast<float>(command.line_width);
          if (command.ring_fraction >= 1) {
            target_->DrawEllipse(D2D1::Ellipse({x, y}, r, r), brush.Get(), width);
          } else if (command.ring_fraction > 0) {
            Microsoft::WRL::ComPtr<ID2D1Factory> factory;
            Microsoft::WRL::ComPtr<ID2D1PathGeometry> path;
            Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
            target_->GetFactory(&factory);
            if (FAILED(factory->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) {
              if (error) *error = "cannot create progress arc";
              return false;
            }
            const double angle = command.ring_fraction * 6.283185307179586;
            const auto start = D2D1::Point2F(x, y-r);
            const auto end = D2D1::Point2F(x+r*static_cast<float>(std::sin(angle)),
                                            y-r*static_cast<float>(std::cos(angle)));
            sink->BeginFigure(start, D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddArc(D2D1::ArcSegment(end, D2D1::SizeF(r,r), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                command.ring_fraction > 0.5 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (FAILED(sink->Close())) {
              if (error) *error = "cannot close progress arc";
              return false;
            }
            target_->DrawGeometry(path.Get(), brush.Get(), width);
            for (const auto point : {start, end})
              target_->FillEllipse(D2D1::Ellipse(point,width/2,width/2),brush.Get());
          }
          break;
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
