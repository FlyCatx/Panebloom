// 天气预报、城市选择与图表。主要接口为 CaptureLayouts、Saved、Open。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#pragma once

#include <windows.h>
#include "ui/ui_standard.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <map>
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
  std::vector<data::WeatherRequest> cards;
  int origin = 0, active = 0;
  bool CaptureLayouts(IDWriteFactory* factory, const std::filesystem::path& directory,
                      std::string* error);
  static std::vector<data::WeatherRequest> Saved(const std::filesystem::path& file,
                                                 const data::WeatherRequest& city);
  ~WeatherPanel() override;

  bool Open(const runtime::PanelSpec& spec, std::function<void()> on_closed, std::string* error) override;
  void Close() override;
  void Reposition(const runtime::PanelSpec& spec) override;
  void Refresh() override;
  void RequestAir();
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
  void WriteCities(std::vector<data::WeatherRequest> list);
  void Remember(const data::WeatherRequest& city);
  void BeginSearch();
  void EndSearch();
  HWND edit_=nullptr;
  HFONT font_=nullptr;
  std::wstring query_;
  uint64_t search_after_=0;
  int drop_=-1;
  bool last_domestic_=false;
  int air_zoom_=9;
  std::vector<int> cloud_samples_;
  Microsoft::WRL::ComPtr<ID2D1Bitmap> cloud_;

  Microsoft::WRL::ComPtr<ID2D1RenderTarget> air_target_;
  std::map<uint64_t,Microsoft::WRL::ComPtr<ID2D1Bitmap>> air_tiles_;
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
  ui_standard::SidebarMotion slide_;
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
