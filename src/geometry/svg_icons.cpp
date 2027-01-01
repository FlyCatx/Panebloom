// 功能：绘制产品内置 SVG 图标。路径采用 24×24 viewBox、圆端描边；不引用图片或字体。
#include "geometry/svg_icons.h"

#include <algorithm>
#include <iterator>
#include <locale>
#include <sstream>

namespace dw::ui {
namespace {

struct IconPath {
  std::string_view name;
  const char* path;
};

constexpr IconPath kPaths[] = {
    {"clock", "M 12 3 C 7 3 3 7 3 12 C 3 17 7 21 12 21 C 17 21 21 17 21 12 C 21 7 17 3 12 3 Z M 12 7 L 12 12 L 16 14"},
    {"calendar", "M 4 6 L 20 6 L 20 21 L 4 21 Z M 4 10 L 20 10 M 8 3 L 8 7 M 16 3 L 16 7 M 8 15 L 10 15 M 14 15 L 16 15"},
    {"sun", "M 12 8 C 6 8 6 16 12 16 C 18 16 18 8 12 8 Z M 12 2 L 12 5 M 12 19 L 12 22 M 2 12 L 5 12 M 19 12 L 22 12 M 5 5 L 7 7 M 17 17 L 19 19 M 5 19 L 7 17 M 17 7 L 19 5"},
    {"weather-cloud", "M 6 17 C 0 17 0 8 6 8 C 8 0 20 2 19 10 C 24 10 24 17 19 17 Z"},
    {"moon", "M 20 15 C 17 21 9 22 5 17 C 1 12 4 5 10 4 C 7 11 13 17 20 15 Z"},
    {"chip", "M 7 7 L 17 7 L 17 17 L 7 17 Z M 10 10 L 14 10 L 14 14 L 10 14 Z M 9 7 L 9 4 M 15 7 L 15 4 M 9 20 L 9 17 M 15 20 L 15 17 M 4 9 L 7 9 M 4 15 L 7 15 M 17 9 L 20 9 M 17 15 L 20 15"},
    {"note", "M 20 5 L 17 2 L 6 13 L 4 19 L 10 17 Z M 13 6 L 17 10 M 5 22 L 20 22"},
    {"check", "M 5 12 L 10 17 L 20 6"},
    {"circle", "M 12 4 C 2 4 2 20 12 20 C 22 20 22 4 12 4 Z"},
    {"search", "M 10 4 C 2 4 2 16 10 16 C 18 16 18 4 10 4 Z M 14 14 L 21 21"},
    {"swap", "M 3 12 L 21 12 M 8 7 L 3 12 L 8 17 M 16 7 L 21 12 L 16 17"},
    {"flag", "M 5 21 L 5 4 L 19 4 L 16 8 L 19 12 L 5 12"},
    {"mine", "M 12 6 C 4 6 4 18 12 18 C 20 18 20 6 12 6 Z M 12 3 L 12 6 M 12 18 L 12 21 M 3 12 L 6 12 M 18 12 L 21 12 M 6 6 L 8 8 M 16 16 L 18 18 M 6 18 L 8 16 M 16 8 L 18 6"},
    {"refresh", "M 20 9 C 17 3 8 2 5 9 C 1 17 10 23 17 18 M 20 4 L 20 10 L 14 10"},
    {"picture", "M 3 5 L 21 5 L 21 19 L 3 19 Z M 3 16 L 9 10 L 14 15 L 17 12 L 21 16 M 16 9 L 17 9"},
    {"music", "M 9 17 L 9 6 L 20 3 L 20 14 M 9 17 C 9 13 3 14 3 17 C 3 20 9 20 9 17 Z M 20 14 C 20 10 14 11 14 14 C 14 17 20 17 20 14 Z"},
    {"launch", "M 13 5 L 20 5 L 20 12 M 20 5 L 10 15 M 10 5 L 4 5 L 4 20 L 19 20 L 19 14"},
    {"timer", "M 9 3 L 15 3 M 12 3 L 12 6 M 19 7 L 21 5 M 12 7 C 8 7 5 10 5 14 C 5 18 8 21 12 21 C 16 21 19 18 19 14 C 19 10 16 7 12 7 Z M 12 10 L 12 14 L 15 14"},
    {"battery", "M 3 7 L 19 7 L 19 17 L 3 17 Z M 21 10 L 21 14 M 6 12 L 16 12"},
    {"bolt", "M 13 2 L 5 13 L 11 13 L 10 22 L 19 10 L 13 10 Z"},
    {"controls", "M 4 6 L 20 6 M 4 12 L 20 12 M 4 18 L 20 18 M 8 4 L 8 8 M 16 10 L 16 14 M 10 16 L 10 20"},
    {"plain", "M 4 7 L 20 7 M 5 12 L 19 12 M 7 17 L 17 17"},
    {"glass", "M 12 3 L 21 9 L 12 21 L 3 9 Z M 3 9 L 21 9 M 8 9 L 12 21 L 16 9 M 8 9 L 12 3 L 16 9"},
    {"wifi", "M 3 9 C 8 4 16 4 21 9 M 6 12 C 9 9 15 9 18 12 M 9 15 C 11 13 13 13 15 15 M 12 18 L 12 19"},
    {"bluetooth", "M 12 3 L 18 8 L 6 17 M 12 3 L 12 21 L 18 16 L 6 7"},
    {"speaker", "M 4 9 L 8 9 L 13 5 L 13 19 L 8 15 L 4 15 Z M 16 9 C 18 11 18 13 16 15 M 18 6 C 22 9 22 15 18 18"},
    {"muted", "M 4 9 L 7 9 L 12 5 L 12 19 L 7 15 L 4 15 Z M 16 9 L 21 15 M 21 9 L 16 15"},
    {"mic", "M 9 6 C 9 2 15 2 15 6 L 15 12 C 15 16 9 16 9 12 Z M 6 11 L 6 12 C 6 20 18 20 18 12 L 18 11 M 12 18 L 12 22 M 9 22 L 15 22"},
    {"monitor", "M 3 5 L 21 5 L 21 17 L 3 17 Z M 12 17 L 12 21 M 8 21 L 16 21"},
    {"play", "M 8 4 L 20 12 L 8 20 Z"},
    {"pause", "M 9 5 L 9 19 M 15 5 L 15 19"},
    {"previous", "M 6 5 L 6 19 M 18 5 L 8 12 L 18 19 Z"},
    {"next", "M 18 5 L 18 19 M 6 5 L 16 12 L 6 19 Z"},
    {"folder", "M 3 5 L 9 5 L 11 8 L 21 8 L 21 19 L 3 19 Z"},
    {"file", "M 6 3 L 14 3 L 19 8 L 19 21 L 6 21 Z M 14 3 L 14 8 L 19 8 M 9 13 L 16 13 M 9 17 L 16 17"},
    {"globe", "M 12 3 C 7 3 3 7 3 12 C 3 17 7 21 12 21 C 17 21 21 17 21 12 C 21 7 17 3 12 3 Z M 12 3 C 7 7 7 17 12 21 C 17 17 17 7 12 3 M 3 12 L 21 12"},
    {"star", "M 12 3 L 15 9 L 21 10 L 17 15 L 18 21 L 12 18 L 6 21 L 7 15 L 3 10 L 9 9 Z"},
    {"displays", "M 2 4 L 16 4 L 16 9 M 8 15 L 2 15 L 2 4 M 6 15 L 6 19 M 3 19 L 8 19 M 10 10 L 22 10 L 22 19 L 10 19 Z M 16 19 L 16 22 M 13 22 L 19 22"},
    {"grid", "M 3 3 L 10 3 L 10 10 L 3 10 Z M 14 3 L 21 3 L 21 10 L 14 10 Z M 3 14 L 10 14 L 10 21 L 3 21 Z M 14 14 L 21 14 L 21 21 L 14 21 Z"},
    {"info", "M 12 3 C 7 3 3 7 3 12 C 3 17 7 21 12 21 C 17 21 21 17 21 12 C 21 7 17 3 12 3 Z M 12 8 L 12 9 M 12 12 L 12 16"},
    {"shield", "M 12 3 L 20 6 L 20 12 C 20 17 16 20 12 22 C 8 20 4 17 4 12 L 4 6 Z M 8 12 L 11 15 L 16 9"},
    {"download", "M 12 3 L 12 15 M 7 10 L 12 15 L 17 10 M 4 15 L 4 21 L 20 21 L 20 15"},
    {"upload", "M 12 16 L 12 4 M 7 9 L 12 4 L 17 9 M 4 15 L 4 21 L 20 21 L 20 15"},
};

Microsoft::WRL::ComPtr<ID2D1PathGeometry> CreateIcon(ID2D1Factory* factory,
                                                      const char* svg_path, bool filled) {
  Microsoft::WRL::ComPtr<ID2D1PathGeometry> geometry;
  Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(factory->CreatePathGeometry(&geometry)) || FAILED(geometry->Open(&sink))) {
    return nullptr;
  }

  // 内置路径只使用显式的绝对 M、L、C 和 Z 命令。
  std::istringstream input(svg_path);
  input.imbue(std::locale::classic());
  char command{};
  bool open = false;
  while (input >> command) {
    D2D1_POINT_2F point{}, control1{}, control2{};
    switch (command) {
      case 'M':
        if (!(input >> point.x >> point.y)) return nullptr;
        if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->BeginFigure(point, filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        open = true;
        break;
      case 'L':
        if (!open || !(input >> point.x >> point.y)) return nullptr;
        sink->AddLine(point);
        break;
      case 'C':
        if (!open || !(input >> control1.x >> control1.y >> control2.x >>
                       control2.y >> point.x >> point.y)) return nullptr;
        sink->AddBezier(D2D1::BezierSegment(control1, control2, point));
        break;
      case 'Z':
        if (!open) return nullptr;
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        open = false;
        break;
      default:
        return nullptr;
    }
  }
  if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
  if (FAILED(sink->Close())) return nullptr;
  return geometry;
}

}  // namespace

void SvgIconCache::Draw(ID2D1RenderTarget* target, std::string_view icon, D2D1_RECT_F rect,
                        ID2D1Brush* brush) {
  const float side = std::min(rect.right - rect.left, rect.bottom - rect.top);
  if (!target || !brush || side <= 0) return;
  const auto path = std::find_if(std::begin(kPaths), std::end(kPaths),
                                [icon](const IconPath& item) { return item.name == icon; });
  if (path == std::end(kPaths)) return;
  auto& geometry = paths_[path->name];
  Microsoft::WRL::ComPtr<ID2D1Factory> factory;
  target->GetFactory(&factory);
  const bool filled = icon == "weather-cloud";
  if (!geometry) geometry = CreateIcon(factory.Get(), path->path, filled);
  if (!geometry) return;
  if (!stroke_) {
    const auto caps = D2D1_CAP_STYLE_ROUND;
    const auto props = D2D1::StrokeStyleProperties(caps, caps, caps, D2D1_LINE_JOIN_ROUND);
    factory->CreateStrokeStyle(props, nullptr, 0, &stroke_);
  }

  D2D1_MATRIX_3X2_F old{};
  target->GetTransform(&old);
  const float scale = side / 24.0f;
  target->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
      D2D1::Matrix3x2F::Translation((rect.left + rect.right - side) / 2,
                                   (rect.top + rect.bottom - side) / 2) * D2D1::Matrix3x2F(old._11, old._12, old._21, old._22, old._31, old._32));
  if (filled) target->FillGeometry(geometry.Get(), brush);
  else target->DrawGeometry(geometry.Get(), brush, 1.8f, stroke_.Get());
  target->SetTransform(old);
}

std::string_view SvgIconForLegacyGlyph(wchar_t glyph) {
  switch (glyph) {
    case 0xE701: return "wifi";
    case 0xE702: return "bluetooth";
    case 0xE706:
    case 0xE753: return "sun";
    case 0xE708: return "moon";
    case 0xE70F: return "note";
    case 0xE713: return "controls";
    case 0xE720: return "mic";
    case 0xE73A: return "check";
    case 0xE74C: return "download";
    case 0xE74E: return "upload";
    case 0xE74F: return "muted";
    case 0xE767: return "speaker";
    case 0xE768: return "play";
    case 0xE769: return "pause";
    case 0xE774: return "globe";
    case 0xE787: return "calendar";
    case 0xE790: return "shield";
    case 0xE7F4: return "monitor";
    case 0xE7F8: return "displays";
    case 0xE8F1: return "grid";
    case 0xE823: return "clock";
    case 0xE916: return "timer";
    case 0xE9D9: return "chip";
    default: return "info";
  }
}

}  // namespace dw::ui
