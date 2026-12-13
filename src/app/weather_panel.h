#pragma once

#include <windows.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "data/weather.h"
#include "runtime/panel_service.h"
#include "ui/secondary_panel_window.h"

namespace dw::app {

// 功能：天气详情面板。读取共享 WeatherProvider 快照，展示逐小时/多日预报；
// 支持手动刷新和经纬度/地点/单位编辑，编辑结果交回宿主写配置。
// 生命周期：PanelService 拥有；窗口关闭后实例由服务在下一次切换时替换。
class WeatherPanel final : public runtime::PanelInstance {
 public:
  WeatherPanel(data::WeatherProvider* provider, data::WeatherRequest request, ui::ThemePreference theme,
               std::string accent, std::filesystem::path cities,
               std::function<bool(const data::WeatherRequest&)> on_save);
  std::function<bool(const data::WeatherRequest&, POINT)> create_card;
  bool CaptureLayouts(IDWriteFactory* factory, const std::filesystem::path& directory,
                      std::string* error);
  ~WeatherPanel() override;

  bool Open(const runtime::PanelSpec& spec, std::function<void()> on_closed, std::string* error) override;
  void Close() override;
  void Reposition(const runtime::PanelSpec& spec) override;
  void Refresh() override;
  bool open() const override;
  HWND hwnd() const override;

 private:
  struct Hit {
    int id = 0;
    ui::RectF rect;
  };
  void Draw(ui::Canvas& canvas, const ui::RectF& content);
  bool Click(float x, float y);
  void EditLocation();
  void RequestRefresh();
  void Select(data::WeatherRequest city);
  void ReadCities();
  void ChangeFavorite(int action);
  void Action(int id);
  void Poll();
  std::filesystem::path file_;
  data::WeatherRequest bound_;
  std::vector<data::WeatherRequest> cities_;
  std::vector<data::CityResult> results_;
  uint64_t search_id_ = 0;
  uint64_t next_check_ = 0;
  int start_hour_ = 0;
  void Scroll(float delta, bool sidebar);
  void Menu();
  void ToggleSidebar();
  int last_hour_ = 0, focus_ = 0, drag_id_ = 0;
  float scroll_ = 0, cities_scroll_ = 0, cities_max_ = 0, pan_ = 0, drag_y_ = 0, drag_start_ = 0;
  bool sidebar_ = true, overlay_ = false;
  ui::RectF hourly_{}, thumb_{};
  std::optional<data::WeatherRequest> dragging_;
  bool animate_ = true;
  uint64_t phase_ = 0, tick_ = 0;
  bool motion_ = true;
  bool searching_ = false;
  bool storage_error_ = false;

  data::WeatherProvider* provider_ = nullptr;
  data::WeatherRequest request_;
  ui::ThemePreference theme_;
  std::string accent_;
  std::function<bool(const data::WeatherRequest&)> on_save_;
  std::unique_ptr<ui::SecondaryPanelWindow> window_;
  std::vector<Hit> hits_;
  std::string status_;
  bool status_error_ = false;
};

}  // namespace dw::app
