#pragma once

#include <windows.h>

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
  WeatherPanel(data::WeatherProvider* provider, data::WeatherRequest request,
               ui::ThemePreference theme, std::string accent,
               std::function<void(const data::WeatherRequest&)> on_save);
  ~WeatherPanel() override;

  bool Open(const runtime::PanelSpec& spec, std::function<void()> on_closed,
            std::string* error) override;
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

  data::WeatherProvider* provider_ = nullptr;
  data::WeatherRequest request_;
  ui::ThemePreference theme_;
  std::string accent_;
  std::function<void(const data::WeatherRequest&)> on_save_;
  std::unique_ptr<ui::SecondaryPanelWindow> window_;
  std::vector<Hit> hits_;
  std::string status_;
  bool status_error_ = false;
};

}  // namespace dw::app
