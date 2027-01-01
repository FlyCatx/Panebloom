#pragma once
// 地图、空气质量与股票的共享模型。UI 线程持有状态，后台只发布解码结果。
#include "i18n/localization.h"
#include <functional>
#include <map>
#include <set>
#include <optional>

#include "config/config.h"
#include "scene/scene.h"
#include "ui/window.h"
#include "ui/ui_standard.h"

namespace dw::app::atlas {
constexpr UINT ready = WM_APP + 42;
struct Place {
  std::string name, address;
  double lat = 0, lon = 0;
  std::string website, phone;
};
// 只翻译内置坐标和名称均匹配的样例，保留搜索结果和自定义标注。
inline void LocalizeSample(Place& place) {
  using i18n::S;
  auto replace = [&](S name, S address) {
    for(auto locale : {i18n::Locale::kZhCN, i18n::Locale::kEnUS}) {
      if(place.name == i18n::Raw(name, locale) && place.address == i18n::Raw(address, locale)) {
        place.name = i18n::T(name);
        place.address = i18n::T(address);
        return;
      }
    }
  };
  if (place.lat == 39.9042 && place.lon == 116.4074) replace(S::kAtlasBeijing, S::kAtlasChinaCapital);
  if (place.lat == 22.50 && place.lon == 114.2) replace(S::kAtlasPanelHongKong, S::kAtlasPanelHongKongSarChina);
}

struct View {
  Place place{i18n::T(i18n::S::kAtlasBeijing), i18n::T(i18n::S::kAtlasChinaCapital), 39.9042, 116.4074};
  int zoom = 14, mode = 0;
};
struct Quote {
  std::string name, currency, date;
  double price = 0, base = 0, open = 0, high = 0, low = 0, volume = 0,
         yearHigh = 0, yearLow = 0;
  std::vector<double> prices, volumes;
  std::vector<std::string> times;
  bool stale = false;
  double sessionStart=0,sessionEnd=0;
  unsigned failures=0;
};
// 生成与底图等比例的预乘 BGRA 数据，缺失网格留空。
inline constexpr int cloudWidth=142, cloudHeight=129;
inline constexpr ui::Color airColors[]={{.12f,.76f,.32f,1},{.95f,.8f,.05f,1},{1,.51f,.09f,1},
                                       {.95f,.2f,.16f,1},{.61f,.22f,.7f,1},{.47f,.04f,.21f,1}};
std::vector<unsigned char> AirCloud(const std::vector<int>& samples);
// 国标城市实况与美标网格分开保存，不在不同标准间插值。
struct CityAir {
  int aqi=-1;
  std::string quality, time;
  std::optional<double> pm25, pm10, so2, no2, o3, co;
};
std::string CityCode(const Place& place);
bool ParseCityAir(const std::string& body,const std::string& code,CityAir* result);
struct Air {
  CityAir city;
  std::vector<unsigned char> cloud;
  std::vector<int> samples;
  std::string time;
  uint64_t next=0;
};
struct AirLegend {
  enum class Kind { kLoading, kNoData, kCnAqi, kUsAqi };
  Kind kind;
  int centerAqi = -1;
  std::string time;
};
// 仅读取当前视图的快照，不保存引用。中心点缺测时仍可显示周边网格的图例。
AirLegend ResolveAirLegend(const Air& air);
const Air& AirAt(const View& v,bool request);
struct State {
  bool amap = false, cnStocks=false, cnWeather=false;
  int forecastDays=10;
  uint64_t routeId=0;
  Place routeDestination;
  std::string routeStatus;
  std::vector<Place> route;
  std::vector<std::string> instructions;
  std::map<std::string, View> maps;
  std::map<std::string, std::string> stocks;
  std::map<std::string, std::vector<std::string>> lists;
  std::string list = i18n::Raw(i18n::S::kAtlasWatchlist,i18n::Locale::kZhCN);
  std::map<std::string, Quote> quotes;
  std::map<std::string, std::vector<Place>> places;
  std::map<std::string, Place> favorites;
  std::vector<Place> results;
  std::string query, status;
  std::vector<std::string>& Watch() { return lists[list]; }
  std::string Symbol(const std::string& id);
};
State& Model();
Place ProjectForAmap(Place p);
std::string Number(double v, int decimals = 2, bool sign = false);
std::string Name(const std::string& code);
std::string Encode(const std::string& s);
void Start(HWND receiver, const std::filesystem::path& dir);
void Stop();
void Save(bool providerChanged=false);
void Drain();
void Request(const config::Widget& card, bool force = false);
void Prices(std::string code, int period = 0, bool force = false);
void Search(std::string query);
bool HasMapKey();
bool StoreKey(const std::string& key);
void PlanRoute(std::string origin,Place destination);
std::pair<double,double> ProjectOffset(const View& view,const Place& p);
Quote ParseTencentQuote(const std::string& data,const std::string& symbol,bool intraday);
void Tiles(const View& view, double w, double h);
using Image = std::shared_ptr<const scene::HostImage>;
void Visit(const View& view, double w, double h,
           const std::function<void(double, double, Image)>& fn);
Place Shift(Place p, int z, double dx, double dy);
void Change(View& view, const std::string& action);
class Panel final : public ui::Window {
 public:
  explicit Panel(bool map) : map_(map) {}
  void Open(std::string id, std::string code, ui::ThemePreference theme,
            const std::string& accent);
  void Refresh();
  void ReloadPrices() {if(hwnd() && visible() && !code_.empty()) Prices(code_,period_,true);}
  void ReloadTiles() { if (hwnd() && visible()) OnResize(); }

 private:
  struct Hit {
    ui::RectF r;
    std::function<void()> fn;
  };
  std::vector<Hit> hits_;
  bool map_, rail_ = true, edit_ = false, drag_ = false, percent_ = false;
  ui_standard::SidebarMotion slide_;
  void ExpandRail(bool expanded);
  float x_ = 0, y_ = 0, cursor_ = -1;
  int period_ = 0, scroll_ = 0;
  std::string id_, code_, page_, menu_, input_, slot_;
  View view_;
  bool fitting_=false;
  ui::RectF plot_{};
  std::map<uint64_t, Microsoft::WRL::ComPtr<ID2D1Bitmap>> images_;
  Microsoft::WRL::ComPtr<ID2D1RenderTarget> target_;
  void Map(ui::Canvas& c);
  void Stocks(ui::Canvas& c);
  void Select(Place p);
  void Lookup();
  void FinishGuide();
  void OnDestroyed() override {
    images_.clear();
    target_.Reset();
    hits_.clear();
  }
  void Commit();
  void OnPaint(ui::Canvas& c) override;
  void OnLocaleChanged() override {
    SetTitle(i18n::TW(map_?i18n::S::kTypeMap:i18n::S::kTypeStocks));OnResize();
  }
  bool web_key_=false;
  void OnResize() override;
  bool HeaderControl(float x, float y) const override;
  bool WantsHandCursor(float x, float y) override {
    return HeaderControl(x, y);
  }
  bool OnMouseDown(float, float, int) override;
  void OnMouseMove(float, float, bool) override;
  void OnMouseUp(float, float, int) override;
  void OnMouseWheel(float, float, int) override;
  bool OnKeyDown(UINT, UINT, UINT) override;
  LRESULT OnMessage(UINT, WPARAM, LPARAM) override;
};
}  // namespace dw::app::atlas
