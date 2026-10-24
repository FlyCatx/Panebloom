/*
 * 功能：天气详情面板的原生窗口适配。
 * 结构：绘制只读 WeatherProvider 快照；刷新/编辑通过 provider 请求或宿主回调。
 * 生命周期：PanelService 拥有；关闭后窗口销毁，实例保留到下一次替换。
 * 线程：只在 UI 线程调用；网络在 provider 工作线程。
 */
#include "app/weather_panel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "app/input_dialog.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "i18n/localization.h"
#include "ui/controls.h"

namespace dw::app {
namespace {

std::wstring W(const char* text) { return Utf8ToUtf16(std::string(text)); }

bool ParseCoordinate(const std::wstring& text, double minimum, double maximum,
                     double* value) {
  wchar_t* end = nullptr;
  const double parsed = std::wcstod(text.c_str(), &end);
  if (!end || *end != L'\0' || !std::isfinite(parsed) || parsed < minimum ||
      parsed > maximum) {
    return false;
  }
  *value = parsed;
  return true;
}

}  // namespace

WeatherPanel::WeatherPanel(data::WeatherProvider* provider, data::WeatherRequest request,
                           ui::ThemePreference theme, std::string accent,
                           std::function<void(const data::WeatherRequest&)> on_save)
    : provider_(provider),
      request_(std::move(request)),
      theme_(theme),
      accent_(std::move(accent)),
      on_save_(std::move(on_save)) {}

WeatherPanel::~WeatherPanel() = default;

bool WeatherPanel::Open(const runtime::PanelSpec& spec, std::function<void()> on_closed,
                        std::string* error) {
  if (!provider_) {
    if (error) *error = "weather panel requires a provider";
    return false;
  }
  const UINT dpi = spec.dpi == 0 ? 96 : spec.dpi;
  const int width_px = spec.width_px > 0 ? spec.width_px : 460;
  const int height_px = spec.height_px > 0 ? spec.height_px : 560;
  const RECT rect = runtime::ComputePanelRect(spec.anchor, spec.work_area, width_px,
                                              height_px);
  window_ = std::make_unique<ui::SecondaryPanelWindow>();
  ui::SecondaryPanelWindow::Content content;
  content.paint = [this](ui::Canvas& canvas, const ui::RectF& area) { Draw(canvas, area); };
  content.click = [this](float x, float y) { return Click(x, y); };
  if (!window_->Show(spec.owner_hwnd, Utf8ToUtf16(request_.location), rect, dpi, theme_,
                     accent_, std::move(content), std::move(on_closed), error)) {
    window_.reset();
    return false;
  }
  provider_->Request(request_);
  return true;
}

void WeatherPanel::Close() {
  if (window_) window_->ClosePanel();
}

void WeatherPanel::Reposition(const runtime::PanelSpec& spec) {
  if (!window_) return;
  const RECT rect = runtime::ComputePanelRect(
      spec.anchor, spec.work_area, spec.width_px > 0 ? spec.width_px : 460,
      spec.height_px > 0 ? spec.height_px : 560);
  window_->Reposition(rect, spec.dpi == 0 ? 96 : spec.dpi);
}

void WeatherPanel::Refresh() {
  if (window_) window_->Refresh();
}

bool WeatherPanel::open() const { return window_ && window_->panel_open(); }

HWND WeatherPanel::hwnd() const { return window_ ? window_->hwnd() : nullptr; }

void WeatherPanel::RequestRefresh() {
  request_.force = true;
  if (provider_) provider_->Request(request_);
  request_.force = false;
  status_.clear();
  status_error_ = false;
  Refresh();
}

void WeatherPanel::Draw(ui::Canvas& canvas, const ui::RectF& content) {
  hits_.clear();
  if (!window_) return;
  const ui::Palette& palette = window_->theme().palette;
  const ui::Tokens& tokens = window_->tokens();
  ui::TextStyle section = ui::SectionStyle(tokens);
  ui::TextStyle body = ui::BodyStyle(tokens);
  ui::TextStyle caption = ui::CaptionStyle(tokens);
  const std::string key = data::WeatherProvider::MakeKey(
      request_.latitude, request_.longitude, request_.unit);
  const std::shared_ptr<const data::WeatherSnapshot> snapshot =
      provider_ ? provider_->Get(key) : nullptr;
  const bool chinese = i18n::CurrentLocale() == i18n::Locale::kZhCN;
  canvas.DrawText(Utf8ToUtf16(request_.location),
                  ui::RectF{content.left, content.top, content.right - 210.0f,
                            content.top + 30.0f},
                  section, palette.text);
  const float button_width = 88.0f;
  const ui::RectF refresh{content.right - button_width * 2 - 8.0f, content.top,
                          content.right - button_width - 8.0f, content.top + 30.0f};
  const ui::RectF location{content.right - button_width, content.top, content.right,
                           content.top + 30.0f};
  ui::DrawButton(canvas, palette, refresh, W(i18n::T(i18n::S::kWeatherRefresh)),
                 ui::ControlState{}, ui::ButtonKind::kSecondary, tokens.radii.control);
  ui::DrawButton(canvas, palette, location, W(i18n::T(i18n::S::kWeatherLocation)),
                 ui::ControlState{}, ui::ButtonKind::kSecondary, tokens.radii.control);
  hits_.push_back({1, refresh});
  hits_.push_back({2, location});

  float y = content.top + 42.0f;
  if (!snapshot) {
    canvas.DrawText(W(i18n::T(i18n::S::kWeatherLoading)),
                    ui::RectF{content.left, y, content.right, y + 30.0f}, body,
                    palette.secondary);
    return;
  }
  if (snapshot->status == data::WeatherStatus::kError) {
    canvas.DrawText(W(i18n::T(i18n::S::kWeatherUnavailable)),
                    ui::RectF{content.left, y, content.right, y + 30.0f}, body,
                    palette.error);
    if (!snapshot->error.empty()) {
      canvas.DrawText(Utf8ToUtf16(snapshot->error),
                      ui::RectF{content.left, y + 30.0f, content.right, y + 56.0f},
                      caption, palette.secondary);
    }
    return;
  }
  char current[64] = {};
  std::snprintf(current, sizeof(current), "%.1f°%s",
                snapshot->temperature,
                snapshot->unit == "fahrenheit" ? "F" : "C");
  canvas.DrawText(Utf8ToUtf16(current),
                  ui::RectF{content.left, y, content.left + 150.0f, y + 44.0f},
                  ui::TitleStyle(tokens), palette.text);
  canvas.DrawText(
      Utf8ToUtf16(data::WeatherProvider::CodeText(snapshot->code, chinese)),
      ui::RectF{content.left + 160.0f, y + 8.0f, content.right, y + 36.0f}, body,
      palette.text);
  char range[64] = {};
  std::snprintf(range, sizeof(range), "H %.0f°  L %.0f°", snapshot->daily_maximum,
                snapshot->daily_minimum);
  canvas.DrawText(Utf8ToUtf16(range),
                  ui::RectF{content.left, y + 44.0f, content.right, y + 66.0f}, caption,
                  palette.secondary);
  y += 76.0f;
  if (snapshot->status == data::WeatherStatus::kStale) {
    canvas.DrawText(
        Utf8ToUtf16(i18n::F(i18n::S::kWeatherStale,
                            FormatLocalDateTimeMs(snapshot->fetched_at_unix_ms, false))),
        ui::RectF{content.left, y, content.right, y + 20.0f}, caption, palette.warning);
    y += 24.0f;
  }
  if (!snapshot->hourly.empty()) {
    canvas.DrawText(chinese ? L"逐小时" : L"Hourly",
                    ui::RectF{content.left, y, content.right, y + 20.0f}, caption,
                    palette.secondary);
    y += 22.0f;
    const int columns = std::min<int>(6, static_cast<int>(snapshot->hourly.size()));
    const float width = (content.Width()) / columns;
    for (int i = 0; i < columns; ++i) {
      const auto& hour = snapshot->hourly[static_cast<size_t>(i)];
      const float left = content.left + width * i;
      canvas.DrawText(Utf8ToUtf16(hour.time),
                      ui::RectF{left, y, left + width, y + 16.0f}, caption,
                      palette.secondary);
      char temp[32] = {};
      std::snprintf(temp, sizeof(temp), "%.0f°", hour.temperature);
      canvas.DrawText(Utf8ToUtf16(temp),
                      ui::RectF{left, y + 16.0f, left + width, y + 38.0f}, body,
                      palette.text);
    }
    y += 48.0f;
  }
  if (!snapshot->daily.empty()) {
    canvas.DrawText(chinese ? L"未来 7 天" : L"7 days",
                    ui::RectF{content.left, y, content.right, y + 20.0f}, caption,
                    palette.secondary);
    y += 22.0f;
    for (const auto& day : snapshot->daily) {
      if (y + 26.0f > content.bottom) break;
      canvas.DrawText(Utf8ToUtf16(day.date),
                      ui::RectF{content.left, y, content.left + 80.0f, y + 24.0f},
                      body, palette.text);
      canvas.DrawText(
          Utf8ToUtf16(data::WeatherProvider::CodeText(day.code, chinese)),
          ui::RectF{content.left + 84.0f, y, content.left + 200.0f, y + 24.0f},
          caption, palette.secondary);
      char range_text[64] = {};
      std::snprintf(range_text, sizeof(range_text), "%.0f° / %.0f°", day.maximum,
                    day.minimum);
      canvas.DrawText(Utf8ToUtf16(range_text),
                      ui::RectF{content.left + 210.0f, y, content.right, y + 24.0f},
                      body, palette.text);
      y += 26.0f;
    }
  }
  if (!status_.empty()) {
    canvas.DrawText(Utf8ToUtf16(status_),
                    ui::RectF{content.left, content.bottom - 18.0f, content.right,
                              content.bottom},
                    caption, status_error_ ? palette.error : palette.secondary);
  }
}

bool WeatherPanel::Click(float x, float y) {
  for (const auto& hit : hits_) {
    if (!hit.rect.Contains(x, y)) continue;
    if (hit.id == 1) {
      RequestRefresh();
    } else if (hit.id == 2) {
      EditLocation();
    }
    return true;
  }
  return false;
}

void WeatherPanel::EditLocation() {
  if (!window_) return;
  std::vector<InputField> fields;
  fields.push_back({W(i18n::T(i18n::S::kWeatherLocation)),
                    Utf8ToUtf16(request_.location), false});
  fields.push_back({W(i18n::T(i18n::S::kWeatherLatitude)),
                    Utf8ToUtf16(FormatDouble(request_.latitude, 4)), false});
  fields.push_back({W(i18n::T(i18n::S::kWeatherLongitude)),
                    Utf8ToUtf16(FormatDouble(request_.longitude, 4)), false});
  fields.push_back({W(i18n::T(i18n::S::kWeatherUnit)),
                    request_.unit == "fahrenheit" ? W(i18n::T(i18n::S::kWeatherUnitFahrenheit))
                                                  : W(i18n::T(i18n::S::kWeatherUnitCelsius)),
                    false,
                    {W(i18n::T(i18n::S::kWeatherUnitCelsius)),
                     W(i18n::T(i18n::S::kWeatherUnitFahrenheit))}});
  fields.push_back({W(i18n::T(i18n::S::kWeatherRefreshMinutes)),
                    std::to_wstring(request_.refresh_minutes), false});
  window_->SetAutoCloseEnabled(false);
  const bool submitted =
      ShowInputDialog(window_->hwnd(), W(i18n::T(i18n::S::kWeatherLocation)), &fields);
  window_->SetAutoCloseEnabled(true);
  if (!submitted) return;
  double latitude = request_.latitude;
  double longitude = request_.longitude;
  if (!ParseCoordinate(fields[1].value, -90.0, 90.0, &latitude) ||
      !ParseCoordinate(fields[2].value, -180.0, 180.0, &longitude)) {
    status_ = "invalid coordinates";
    status_error_ = true;
    Refresh();
    return;
  }
  const std::string location_text = Utf16ToUtf8(fields[0].value);
  if (location_text.empty() || location_text.size() > 96) {
    status_ = "invalid location";
    status_error_ = true;
    Refresh();
    return;
  }
  wchar_t* end = nullptr;
  const long refresh = std::wcstol(fields[4].value.c_str(), &end, 10);
  if (!end || *end != L'\0' || refresh < 5 || refresh > 120) {
    status_ = "refresh must be 5..120 minutes";
    status_error_ = true;
    Refresh();
    return;
  }
  request_.location = location_text;
  request_.latitude = latitude;
  request_.longitude = longitude;
  request_.unit = fields[3].value == W(i18n::T(i18n::S::kWeatherUnitFahrenheit))
                      ? "fahrenheit"
                      : "celsius";
  request_.refresh_minutes = static_cast<int>(refresh);
  request_.force = true;
  if (provider_) provider_->Request(request_);
  request_.force = false;
  if (on_save_) on_save_(request_);
  status_.clear();
  status_error_ = false;
  if (window_) window_->SetTitle(Utf8ToUtf16(request_.location));
  Refresh();
}

}  // namespace dw::app
