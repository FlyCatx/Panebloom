#include "ui/menu.h"
/*
 * 功能：天气详情面板的原生窗口适配。
 * 结构：绘制只读 WeatherProvider 快照；刷新/编辑通过 provider 请求或宿主回调。
 * 生命周期：PanelService 拥有；关闭后窗口销毁，实例保留到下一次替换。
 * 线程：只在 UI 线程调用；网络在 provider 工作线程。
 */
#include "workspace/weather/weather_panel.h"
#include "widget/atlas/atlas.h"
#include <commctrl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <wincodec.h>
#include "common/path.h"
#include "common/json.h"
#include "cJSON.h"

#include "workspace/shared/input_dialog.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "i18n/localization.h"
#include "ui/controls.h"

#include "workspace/shared/workspace_rail.h"
namespace dw::app {
namespace {

std::wstring W(const char* text) { return Utf8ToUtf16(std::string(text)); }

bool ParseCoordinate(const std::wstring& text, double minimum, double maximum, double* value) {
  wchar_t* end = nullptr;
  const double parsed = std::wcstod(text.c_str(), &end);
  if (!end || end == text.c_str() || *end != L'\0' || !std::isfinite(parsed) || parsed < minimum ||
      parsed > maximum) {
    return false;
  }
  *value = parsed;
  return true;
}

}  // namespace

WeatherPanel::WeatherPanel(data::WeatherProvider* provider, data::WeatherRequest request,
                           ui::ThemePreference theme, std::string accent, std::filesystem::path cities,
                           std::function<bool(const data::WeatherRequest&)> on_save)
    : file_(std::move(cities)),
      bound_(request),
      provider_(provider),
      request_(std::move(request)),
      theme_(theme),
      accent_(std::move(accent)),
      on_save_(std::move(on_save)) {}

WeatherPanel::~WeatherPanel() {
  if (edit_ && IsWindow(edit_) && GetParent(edit_)==hwnd()) DestroyWindow(edit_);
  if (font_) DeleteObject(font_);
}

std::vector<data::WeatherRequest> WeatherPanel::Saved(const std::filesystem::path& file,
                                                     const data::WeatherRequest& city) {
  WeatherPanel panel(nullptr,city,{},"",file,{});
  panel.ReadCities();
  return panel.cities_;
}

bool WeatherPanel::Open(const runtime::PanelSpec& spec, std::function<void()> on_closed,
                        std::string* error) {
  if (!provider_) {
    if (error) *error = "weather panel requires a provider";
    return false;
  }
  const UINT dpi = spec.dpi == 0 ? 96 : spec.dpi;
  const int width_px = std::min<int>(spec.work_area.right - spec.work_area.left,
                                     spec.width_px > 0 ? spec.width_px : MulDiv(1048, dpi, 96));
  const int height_px = std::min<int>(spec.work_area.bottom - spec.work_area.top,
                                      spec.height_px > 0 ? spec.height_px : MulDiv(760, dpi, 96));
  ReadCities();
  if (cities_.empty()) for (auto city:cards) {
    city.unit=request_.unit;
    Remember(city);
  }
  Remember(request_);
  const RECT rect = runtime::ComputePanelRect(spec.anchor, spec.work_area, width_px, height_px);
  window_ = std::make_unique<ui::SecondaryPanelWindow>();
  ui::SecondaryPanelWindow::Content content;
  content.full_bleed = true;
  const int available = MulDiv(spec.work_area.right - spec.work_area.left, 96, dpi);
  sidebar_ = available >= 952;
  slide_={}; slide_.target=sidebar_?1.f:0.f;
  content.minimum = std::min(available, sidebar_ ? 952 : 672);
  content.header = [this](float x, float y) {
    return (x >= (sidebar_ ? 142 : 80) && x <= (sidebar_ ? 280 : 128)) ||
           x > window_->body_rect().right - 48 || (sidebar_ && y > 40 && x < 280);
  };
  content.wheel = [this](float x, float y, int delta, bool horizontal) {
    if (sidebar_ && x < 280)
      Scroll(-delta * .5f, true);
    else if ((horizontal || GetKeyState(VK_SHIFT) < 0) && hourly_.Contains(x, y))
      Action((horizontal ? delta : -delta) > 0 ? 8 : 7);
    else if (horizontal || GetKeyState(VK_SHIFT) < 0) {
      pan_ += (horizontal ? delta : -delta) * .4f;
      Refresh();
    } else
      Scroll(-delta * .5f, false);
  };
  content.context_menu = [this](float x,float y) {
    if(searching_ || storage_error_ || y<96) return;
    for(const auto& hit:hits_) if(hit.id>=100 && hit.id<100+int(cities_.size()) && hit.rect.Contains(x,y)){
      auto cityKey=[](const auto& city){return data::WeatherProvider::MakeKey(city.latitude,city.longitude,city.unit);};
      const auto key=cityKey(cities_[hit.id-100]);
      POINT pt{}; GetCursorPos(&pt);
      ui::PopupMenu popup;
      if(popup.ShowContext(hwnd(),pt,{{i18n::TW(i18n::S::kCommonDelete),L"",1}})!=1) return;
      auto list=cities_;
      std::erase_if(list,[&](const auto& city){return cityKey(city)==key;});
      if(list.size()!=cities_.size()){
        const auto count=list.size();
        WriteCities(std::move(list));
        if(cities_.size()==count && !cities_.empty() && cityKey(request_)==key) Select(cities_.front());
        Refresh();
      }
      return;
    }
  };
  content.drag = [this](float, float y, bool down) {
    if (!down || GetCapture() != hwnd()) return;
    if (drag_id_ == 20) {
      const float h = window_->body_rect().bottom;
      scroll_ = drag_start_ + (y - drag_y_) * (1248 - h) / std::max(1.f, h - 64 - thumb_.Height());
      Scroll(0, false);
    } else if (dragging_) {
      SetCursor(LoadCursorW(nullptr, IDC_HAND));
      if (!searching_ && drag_id_>=100 && drag_id_<200 && std::abs(drag_y_-y)>=8) {
        if (y<106) Scroll(-12,true);
        if (y>window_->body_rect().bottom-22) Scroll(12,true);
        drop_=std::clamp(int((y-96+cities_scroll_)/107),0,std::max(0,int(cities_.size())-1));
        Refresh();
      }
    }
  };
  content.release = [this](float x, float y) {
    if (GetCapture() != hwnd()) return;
    ReleaseCapture();
    if (drag_id_ == 14) {
      drag_id_ = 0;
      if (x > window_->body_rect().right - 46 && y < 44) Menu();
      return;
    }
    if (dragging_) {
      auto city = *dragging_;
      dragging_.reset();
      const int dest=drop_;
      drop_=-1;
      Refresh();
      if (!window_->body_rect().Contains(x, y)) {
        POINT pt{};
        GetCursorPos(&pt);
        const bool success = create_card && create_card(city, pt);
        [[maybe_unused]] const bool zh = i18n::CurrentLocale() == i18n::Locale::kZhCN;
        status_ = success ? (i18n::T(i18n::S::kUiWidgetCreated))
                          : (i18n::T(i18n::S::kUiCouldNotCreateWidget));
        Refresh();
      } else if (x < 280 && std::abs(drag_y_ - y) < 8) {
        Select(city);
      } else if (x<280 && dest>=0 && dest<int(cities_.size()) &&
                 drag_id_>=100 && drag_id_<100+int(cities_.size())) {
        auto list=cities_;
        list.erase(list.begin()+drag_id_-100);
        list.insert(list.begin()+dest,city);
        WriteCities(std::move(list));
      }
    }
    drag_id_ = 0;
  };
  content.animate=[this]{slide_.Tick(hwnd()); Refresh();};
  content.tick = [this] { Poll(); };
  content.key = [this](UINT key) {
    if (key == VK_HOME || key == VK_END || key == VK_PRIOR || key == VK_NEXT) {
      const float page = window_->body_rect().Height() - 64;
      Scroll(key == VK_HOME ? -1248.f : key == VK_END ? 1248.f : key == VK_PRIOR ? -page : page, false);
    } else if (key == VK_TAB && !hits_.empty()) {
      const int count = static_cast<int>(hits_.size());
      int i = 0;
      while (i < count && hits_[i].id != focus_) ++i;
      focus_ = hits_[(i + (GetKeyState(VK_SHIFT) < 0 ? count - 1 : 1)) % count].id;
      Refresh();
    } else if ((key == VK_RETURN || key == VK_SPACE) && focus_) {
      for (const auto& h : hits_)
        if (h.id == focus_) {
          Action(focus_);
          break;
        }
    } else if (key == VK_F5)
      Action(1);
    else if (key == VK_LEFT)
      Action(7);
    else if (key == VK_RIGHT)
      Action(8);
    else if (key == VK_ESCAPE && searching_)
      Action(6);
    else if (key == 'F' && GetKeyState(VK_CONTROL) < 0)
      Action(3);
    else
      return false;
    return true;
  };
  window_->SetAutoCloseEnabled(false);
  content.paint = [this](ui::Canvas& canvas, const ui::RectF& area) { Draw(canvas, area); };
  content.click = [this](float x, float y) { return Click(x, y); };
  if (!window_->Show(spec.owner_hwnd, Utf8ToUtf16(request_.location), rect, dpi, theme_, accent_,
                     std::move(content), std::move(on_closed), error)) {
    window_.reset();
    return false;
  }
  RequestAir();
  provider_->Request(request_);
  for (const auto& city : cards) provider_->Request(city);
  for (const auto& city : cities_) provider_->Request(city);
  return true;
}

void WeatherPanel::Close() {
  if (window_) window_->ClosePanel();
}

void WeatherPanel::Reposition(const runtime::PanelSpec& spec) {
  if (!hwnd()) return;
  RECT current{};
  GetWindowRect(hwnd(), &current);
  const RECT rect = runtime::ComputePanelRect(spec.anchor, spec.work_area, current.right - current.left,
                                              current.bottom - current.top);
  window_->Reposition(rect, spec.dpi == 0 ? 96 : spec.dpi);
}

void WeatherPanel::Refresh() {
  if (window_) window_->Refresh();
}

bool WeatherPanel::open() const { return window_ && window_->panel_open(); }

HWND WeatherPanel::hwnd() const { return window_ ? window_->hwnd() : nullptr; }

void WeatherPanel::RequestAir() {
  last_domestic_=atlas::Model().cnWeather;
  atlas::View view{{request_.location,"",request_.latitude,request_.longitude},air_zoom_,0};
  atlas::AirAt(view,true);
  atlas::Tiles(view,284,258);
}

void WeatherPanel::RequestRefresh() {
  request_.force = true;
  if (provider_) provider_->Request(request_);
  request_.force = false;
  status_.clear();
  status_error_ = false;
  Refresh();
}

namespace {
using City = data::WeatherRequest;
using Snapshot = data::WeatherSnapshot;
using Box = ui::RectF;
using Color = ui::Color;
bool Chinese() { return i18n::CurrentLocale() == i18n::Locale::kZhCN; }
std::string Key(const City& c) { return data::WeatherProvider::MakeKey(c.latitude, c.longitude, c.unit); }
bool Available(const Snapshot* s) {
  return s && (s->status == data::WeatherStatus::kReady || s->status == data::WeatherStatus::kStale);
}
std::wstring Number(double value, const wchar_t* suffix = L"°") {
  return std::to_wstring(std::lround(value)) + suffix;
}
std::wstring Clock(const Snapshot& s) {
  if (!s.local_time_known) return {};
  const time_t t = std::time(nullptr) + s.utc_offset;
  std::tm local{};
  if (gmtime_s(&local, &t)) return {};
  wchar_t label[8]{};
  std::wcsftime(label, 8, L"%H:%M", &local);
  return label;
}
Color Sky(const Snapshot* s) {
  if (!Available(s)) return {.16f, .24f, .34f, 1};
  if (s->code >= 2 && s->daylight == 0) return {.205f, .22f, .23f, 1};
  if (s->daylight == 0) return {.075f, .13f, .26f, 1};
  if (s->code >= 45) return {.20f, .29f, .39f, 1};
  if (s->code >= 2) return {.25f, .39f, .51f, 1};
  return {.055f, .37f, .67f, 1};
}
void Symbol(ui::Canvas& canvas, float x, float y, int code, bool night = false) {
  const Color snow{1, 1, 1, 1}, gold{1, .82f, .28f, 1}, ice{.48f, .87f, 1, 1};
  if (code <= 2) {
    canvas.FillCircle(x + (code ? 4 : 0), y - (code ? 4 : 0), 5, night ? ice : gold);
    if (night && !code) canvas.FillCircle(x + 2, y - 2, 4, Color{.11f, .2f, .34f, 1});
    if (!night && !code)
      for (int i = 0; i < 8; ++i) {
        const float u = std::cos(i * .785398f), v = std::sin(i * .785398f);
        canvas.DrawLine(x + u * 7, y + v * 7, x + u * 9, y + v * 9, gold, 1.4f);
      }
  }
  if (!code) return;
  canvas.DrawWeatherCloud({x-10,y-10,x+10,y+10},snow);
  if (code >= 51)
    for (int i = -1; i <= 1; ++i) {
      if ((code >= 71 && code <= 77) || code == 85 || code == 86)
        canvas.FillCircle(x + i * 4, y + 7, 1.3f, snow);
      else
        canvas.DrawLine(x + i * 4, y + 5, x + i * 4 - 1.5f, y + 8, ice, 1.5f);
    }
}
}  // namespace

void WeatherPanel::ReadCities() {
  std::string body;
  json::Document doc;
  if (!path::ReadFileToString(file_, 65536, &body, nullptr)) {
    std::error_code error;
    storage_error_ = std::filesystem::exists(file_, error) || static_cast<bool>(error);
    return;
  }
  storage_error_ =
      !json::Document::Parse(body, json::Limits{}, &doc, nullptr) || !cJSON_IsArray(doc.root());
  if (storage_error_) return;
  cities_.clear();
  const cJSON* item = nullptr;
  cJSON_ArrayForEach(item, doc.root()) {
    auto* name = cJSON_GetObjectItemCaseSensitive(item, "name");
    auto* lat = cJSON_GetObjectItemCaseSensitive(item, "lat");
    auto* lon = cJSON_GetObjectItemCaseSensitive(item, "lon");
    if (!cJSON_IsString(name) || !name->valuestring || !cJSON_IsNumber(lat) || !cJSON_IsNumber(lon) ||
        std::abs(lat->valuedouble) > 90 || std::abs(lon->valuedouble) > 180) {
      storage_error_ = true;
      return;
    }
    City c = request_;
    c.location = name->valuestring;
    c.latitude = lat->valuedouble;
    c.longitude = lon->valuedouble;
    c.force = false;
    if (cities_.size() >= 48 || c.location.empty() || c.location.size() > 96) {
      storage_error_ = true;
      return;
    }
    cities_.push_back(c);
  }
}

void WeatherPanel::ChangeFavorite(int action) {
  ReadCities();
  if (storage_error_) {
    status_ = i18n::T(i18n::S::kWeatherPanelCouldNotReadFavorites);
    return;
  }
  auto list = cities_;
  auto item =
      std::find_if(list.begin(), list.end(), [this](const City& c) { return Key(c) == Key(request_); });
  if (action == 4) {
    if (item != list.end())
      list.erase(item);
    else if (list.size() < 48)
      list.push_back(request_);
    else {
      status_ = i18n::T(i18n::S::kWeatherPanelSaveUpTo48Locations);
      return;
    }
  } else if (item != list.end()) {
    if (action == 9 && item != list.begin()) std::iter_swap(item, item - 1);
    if (action == 10 && item + 1 != list.end()) std::iter_swap(item, item + 1);
  }
  WriteCities(std::move(list));
}

void WeatherPanel::Remember(const City& city) {
  if (storage_error_ || city.location.empty() || city.location.size()>96) return;
  for (const auto& existing:cities_) if (Key(existing)==Key(city)) return;
  if (cities_.size()>=48) {status_=i18n::T(i18n::S::kWeatherPanelLocationsFull);return;}
  auto list=cities_;
  list.push_back(city);
  WriteCities(std::move(list));
}

void WeatherPanel::WriteCities(std::vector<City> list) {
  if (storage_error_) return;
  std::string body = "[";
  for (const auto& c : list) {
    if (body.size() > 1) body += ",";
    body += "{\"name\":\"" + JsonEscape(c.location) + "\",\"lat\":" + FormatDouble(c.latitude, 6) +
            ",\"lon\":" + FormatDouble(c.longitude, 6) + "}";
  }
  if (path::WriteFileAtomic(file_, body + "]", nullptr)) {
    cities_ = std::move(list);
    hits_.clear();
  } else
    status_ = i18n::T(i18n::S::kNoteSaveFailedTitle);
}

void WeatherPanel::Select(City city) {
  EndSearch();
  request_ = std::move(city);
  request_.force = false;
  start_hour_ = 0;
  hits_.clear();
  focus_ = 0;
  searching_ = false;
  search_id_ = 0;
  status_.clear();
  Remember(request_);
  RequestAir();
  if (window_) window_->SetTitle(Utf8ToUtf16(request_.location));
  provider_->Request(request_);
  for (auto& c : cities_) {
    c.unit = request_.unit;
    provider_->Request(c);
  }
  Refresh();
}

void WeatherPanel::Poll() {
  const auto now = GetTickCount64();
  if (last_domestic_!=atlas::Model().cnWeather && now<next_check_) {
    RequestAir();
    Refresh();
  }
  if (now >= next_check_) {
    next_check_ = now + 60000;
    RequestAir();
    provider_->Request(request_);
    for (const auto& c : cards) provider_->Request(c);
    for (const auto& c : cities_) provider_->Request(c);
    Refresh();
  }
  BOOL allowed = TRUE;
  SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &allowed, 0);
  animate_ = motion_ && allowed && window_ && GetForegroundWindow() == hwnd() && IsWindowVisible(hwnd());
  if (animate_ && tick_) phase_ += std::min<uint64_t>(now - tick_, 250);
  tick_ = now;
  if (searching_ && edit_) {
    wchar_t buf[97]{};
    GetWindowTextW(edit_,buf,97);
    if (query_!=buf) {
      query_=buf;
      results_.clear(); hits_.clear(); focus_=0; status_.clear();
      cities_scroll_=0;
      search_id_=0;
      search_after_=now+260;
      Refresh();
    }
    if (!query_.empty() && search_after_ && now>=search_after_) {
      search_after_=0;
      search_id_=provider_->SearchCities(Utf16ToUtf8(query_),Chinese());
      if (!search_id_) status_=i18n::T(i18n::S::kWeatherPanelUseAShorterSearch);
      Refresh();
    }
  }
  if (searching_ && search_id_ && results_.empty() && status_.empty() && provider_->SearchState().done) Refresh();
  if (animate_ && scroll_ < 290) {
    const auto s = provider_->Get(Key(request_));
    if (Available(s.get()) && s->code >= 2) Refresh();
  }
}

void WeatherPanel::EndSearch() {
  if (!searching_) return;
  searching_=false;
  if (edit_) {
    ShowWindow(edit_,SW_HIDE);
    SetFocus(hwnd());
  }
  query_.clear(); status_.clear(); results_.clear(); hits_.clear();
  focus_=0; cities_scroll_=0; search_id_=search_after_=0;
}

void WeatherPanel::BeginSearch() {
  if (!edit_) {
    auto px=[this](int n){return MulDiv(n,GetDpiForWindow(hwnd()),96);};
    edit_=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|ES_AUTOHSCROLL,px(51),px(60),px(178),px(22),
                          hwnd(),nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!edit_) return;
    font_=CreateFontW(-px(14),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
    SendMessageW(edit_,WM_SETFONT,reinterpret_cast<WPARAM>(font_),TRUE);
    SendMessageW(edit_,EM_SETLIMITTEXT,96,0);
    SetWindowSubclass(edit_,[](HWND control,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR ref)->LRESULT {
      auto self=reinterpret_cast<WeatherPanel*>(ref);
      if (msg==WM_KEYDOWN) {
        if (w==VK_ESCAPE) {self->Action(6);return 0;}
        int count=int(self->results_.size());
        if (count && (w==VK_UP || w==VK_DOWN)) {
          self->focus_=200+std::clamp(self->focus_<200?0:self->focus_-200+(w==VK_UP?-1:1),0,count-1);
          self->Refresh();return 0;
        }
        if (w==VK_RETURN && count) {self->Action(std::max(200,self->focus_));return 0;}
      }
      if (msg==WM_CHAR && (w==VK_RETURN || w==VK_ESCAPE)) return 0;
      return DefSubclassProc(control,msg,w,l);
    },1,reinterpret_cast<DWORD_PTR>(this));
  }
  if (!searching_) SetWindowTextW(edit_,L"");
  searching_=true;
  ShowWindow(edit_,SW_SHOW);
  SetFocus(edit_);
  hits_.clear();
}

void WeatherPanel::Action(int id) {
  status_.clear();
  if (id == 13)
    ToggleSidebar();
  else if (id == 14)
    Menu();
  else if (id == 15)
    Select(request_);
  else if (id == 1)
    RequestRefresh();
  else if (id == 2)
    EditLocation();
  else if (id == 3) {
    if (!sidebar_) ToggleSidebar();
    cities_scroll_ = 0;
    BeginSearch();
  } else if (id == 4 || id == 9 || id == 10)
    ChangeFavorite(id);
  else if (id == 5 && on_save_) {
    if (on_save_(request_)) {
      bound_ = request_;
      if (!cards.empty()) cards[origin] = bound_;
      active = origin;
      status_ = i18n::T(i18n::S::kWeatherPanelLinkedToWidget);
    } else {
      status_ = i18n::T(i18n::S::kWeatherPanelCouldNotSaveWidgetSettings);
    }
  } else if (id == 6)
    EndSearch();
  else if (id==21) {
    air_zoom_=air_zoom_==9?10:air_zoom_==10?8:9;
    RequestAir();
  }
  else if (id == 7)
    start_hour_ = std::max(0, start_hour_ - 1);
  else if (id == 8) {
    start_hour_ = std::min(last_hour_, start_hour_ + 1);
  } else if (id == 11) {
    active = origin;
    Select(bound_);
  } else if (id >= 300 && id < 300 + static_cast<int>(cards.size())) {
    active = id - 300;
    Select(cards[active]);
  }
  else if (id == 12)
    motion_ = !motion_;
  else if (id >= 100 && id < 100 + static_cast<int>(cities_.size()))
    Select(cities_[static_cast<size_t>(id - 100)]);
  else if (id >= 200 && id < 200 + static_cast<int>(results_.size())) {
    auto c = results_[static_cast<size_t>(id - 200)].city;
    c.unit = request_.unit;
    c.refresh_minutes = request_.refresh_minutes;
    Select(c);
  }
  Refresh();
}

bool WeatherPanel::Click(float x, float y) {
  for (const auto& hit : hits_) {
    if (!hit.rect.Contains(x, y)) continue;
    focus_ = 0;
    if (hit.id == 14 || hit.id == 15 || hit.id >= 100 || hit.id == 20) {
      drop_=-1;
      drag_id_ = hit.id;
      drag_y_ = y;
      drag_start_ = scroll_;
      dragging_.reset();
      if (hit.id == 15)
        dragging_ = request_;
      else if (hit.id >= 300)
        dragging_ = cards[hit.id - 300];
      else if (hit.id >= 200)
        dragging_ = results_[hit.id - 200].city;
      else if (hit.id >= 100)
        dragging_ = cities_[hit.id - 100];
      if (dragging_) {
        dragging_->unit = request_.unit;
        dragging_->refresh_minutes = request_.refresh_minutes;
      }
      SetCapture(hwnd());
    } else
      Action(hit.id);
    return true;
  }
  return false;
}

// 两个视口独立夹紧偏移，尺寸变化时不触发数据请求。
void WeatherPanel::Scroll(float delta, bool sidebar) {
  float& value = sidebar ? cities_scroll_ : scroll_;
  value = std::clamp(value + delta, 0.f,
                     sidebar ? cities_max_ : std::max(0.f, 1248 - window_->body_rect().bottom));
  hits_.clear();
  Refresh();
}

void WeatherPanel::ToggleSidebar() {
  if (searching_) EndSearch();
  sidebar_ = !sidebar_;
  slide_.Begin(hwnd(),sidebar_,window_->tokens().motion.toggle_ms);
  MONITORINFO info{};
  info.cbSize = sizeof(info);
  GetMonitorInfoW(MonitorFromWindow(hwnd(), MONITOR_DEFAULTTONEAREST), &info);
  const int available = MulDiv(info.rcWork.right - info.rcWork.left, 96, GetDpiForWindow(hwnd()));
  overlay_ = available < 952 && (sidebar_ || slide_.duration);
  const int minimum = std::min(available, sidebar_ && !overlay_ ? 952 : 672);
  window_->SetPanelMinimum(minimum);
  RECT frame{};
  GetWindowRect(hwnd(), &frame);
  const int width = MulDiv(minimum, GetDpiForWindow(hwnd()), 96);
  if (frame.right - frame.left < width && !IsZoomed(hwnd()))
    SetWindowPos(hwnd(), nullptr, std::min<LONG>(frame.left, info.rcWork.right - width), frame.top, width,
                 frame.bottom - frame.top, SWP_NOACTIVATE | SWP_NOZORDER);
  hits_.clear();
  Refresh();
}

// 共用圆角菜单处理键盘导航和取消，只有绑定命令才修改原组件。
void WeatherPanel::Menu() {
  [[maybe_unused]] const bool zh = Chinese();
  ui::PopupMenu menu;
  RECT bounds{};
  GetWindowRect(hwnd(), &bounds);
  const int id = menu.Show(hwnd(), {bounds.right - MulDiv(215, GetDpiForWindow(hwnd()), 96),
      bounds.top + MulDiv(42, GetDpiForWindow(hwnd()), 96)}, {
      {i18n::TW(i18n::S::kUiRefresh), L"F5", 1},
      {motion_ ? (i18n::TW(i18n::S::kUiPauseAnimation)) : (i18n::TW(i18n::S::kUiResumeAnimation)), L"", 12},
      {i18n::TW(i18n::S::kUiLocationUnits), L"", 2},
      {L"",L"",0,false,false,true},
      {i18n::TW(i18n::S::kUiBindToWidget), L"", 5},
      {(i18n::TW(i18n::S::kUiWidgetCity)) + Utf8ToUtf16(bound_.location), L"", 11}
    }, window_->theme().dark);
  if (id) Action(id);
}

void WeatherPanel::Draw(ui::Canvas& canvas, const Box& area) {
  hits_.clear();
  [[maybe_unused]] const bool zh = Chinese();
  const auto snapshot = provider_->Get(Key(request_));
  const auto* wx = snapshot.get();
  const auto& style = window_->tokens().weather;
  const Color white{.96f, .97f, .98f, 1}, secondary{.78f, .81f, .83f, 1}, soft{1, 1, 1, .15f};
  const Color muted{.62f, .66f, .69f, 1}, ice = style.accent;
  constexpr auto center = ui::TextAlign::kCenter;
  constexpr auto right = ui::TextAlign::kRight;
  constexpr auto left = ui::TextAlign::kLeft;
  auto text = [&](const std::wstring& value, Box box, float size, Color color,
                  ui::TextAlign align = ui::TextAlign::kLeft, int weight = 500) {
    auto font = ui::BodyStyle(window_->tokens());
    font.size = size;
    font.weight = weight;
    font.align = align;
    canvas.DrawText(value, box, font, color);
  };
  const float w = area.right, h = area.bottom;
  const float reveal=slide_.Value();
  const float side = overlay_?0.f:280.f*reveal;
  scroll_ = std::clamp(scroll_, 0.f, std::max(0.f, 1248 - h));
  pan_ = std::clamp(pan_, 0.f, std::max(0.f, side + 672 - w));
  const float x = side + std::max(24.f, (w - side - 624) * .5f) - pan_, r = x + 624;
  const float t = -scroll_, width = 624, b = t + 400;
  const Box sky{0, 0, w, h};
  window_->controls.clear();
  auto hit = [&](int id, Box rect, const std::wstring& label) {
    rect.top = std::max(scroll_ > 0 && (id == 7 || id == 8) ? 48.f : 0.f, rect.top);
    rect.bottom = std::min(h, rect.bottom);
    if (overlay_ && reveal>0 && (id == 21 || id == 7 || id == 8 || id == 1)) rect.left = std::max(280.f, rect.left);
    if (rect.bottom <= rect.top || rect.right <= rect.left) return;
    hits_.push_back({id, rect});
    ui::AccessibleNode node;
    node.rect = rect;
    node.child_id = static_cast<int>(hits_.size());
    node.action_id = id;
    node.name = label;
    node.role = L"button";
    node.focused = id == focus_;
    window_->controls.push_back(node);
    if (node.focused) canvas.DrawFocusRing(rect.Inset(1), 8, ice);
  };
  // 天气专用图标以矢量线条绘制，避免未注册字形退化为统一信息图标。
  auto icon = [&](wchar_t code, Box rect, float size, Color color) {
    const auto c = rect.Center();
    const float scale = size / 12;
    auto line = [&](float x0, float y0, float x1, float y1) {
      canvas.DrawLine(c.x + x0 * scale, c.y + y0 * scale, c.x + x1 * scale, c.y + y1 * scale, color,
                      scale);
    };
    auto ring = [&](float dx, float dy, float radius) {
      for (int j = 0; j < 24; ++j) {
        const float u = j * .2617994f, v = u + .2617994f;
        line(dx + radius * std::cos(u), dy + radius * std::sin(u), dx + radius * std::cos(v),
             dy + radius * std::sin(v));
      }
    };
    switch (code) {
      case 0xE711:
        ring(0,0,6);
        line(-2,-2,2,2); line(-2,2,2,-2);
        break;
      case 0xE721:
        ring(-1, -1, 4);
        line(2, 2, 5, 5);
        break;
      case 0xE734:
      case 0xE735:
        for (int j = 0; j < 10; ++j) {
          const float u = j * .6283185f, v = u + .6283185f;
          const float p = j % 2 ? 2.5f : 5.5f, q = 8 - p;
          line(p * std::sin(u), -p * std::cos(u), q * std::sin(v), -q * std::cos(v));
        }
        if (code == 0xE735) canvas.FillCircle(c.x, c.y, 2.3f * scale, color);
        break;
      case 0xE74A:
      case 0xE74B: {
        const float dy = code == 0xE74A ? -5.f : 5.f;
        line(0, -dy, 0, dy);
        line(-4, 0, 0, dy);
        line(4, 0, 0, dy);
        break;
      }
      case 0xE72B:
        line(-5, 0, 5, 0);
        line(-5, 0, -1, -4);
        line(-5, 0, -1, 4);
        break;
      case 0xE9CA:
        line(-6, 0, 5, 0);
        line(-4, -3, 2, -3);
        line(-4, 3, 3, 3);
        ring(3, -4, 1);
        ring(4, 4, 1);
        break;
      case 0xE9DE:
      case 0xE7A3:
        ring(0, 2, 3);
        line(-3, 1, 0, -5);
        line(3, 1, 0, -5);
        if (code == 0xE7A3) line(-1, 3, 1, 1);
        break;
      case 0xE9BD:
        ring(0, 0, 3);
        line(-6, 3, 6, 3);
        line(-4, 5, 4, 5);
        line(0, -6, 0, -4);
        break;
      case 0xE7B3:
        ring(0, 0, 2);
        line(-6, 0, 0, -4);
        line(0, -4, 6, 0);
        line(6, 0, 0, 4);
        line(0, 4, -6, 0);
        break;
      case 0xE9D9:
        ring(0, 0, 5);
        line(0, 1, 3, -3);
        break;
      case 0xE9D2:
        line(-5, -5, -5, 5);
        line(-5, 5, 5, 5);
        line(-4, 1, 0, -2);
        line(0, -2, 2, 0);
        line(2, 0, 5, -4);
        break;
      default:
        canvas.DrawGlyph(code, rect, size, color);
        break;
    }
  };
  auto card = [&](Box box) {
    canvas.FillRoundRect(box, style.radius, style.panel);
    canvas.StrokeRoundRect(box.Inset(.5f), style.radius, Color{1, 1, 1, .065f}, 1);
  };
  auto extremes = [&](const Snapshot& s, float cx, float cy, float size) {
    if (s.daily.empty() || s.daily.front().slot != 0) return;
    const float tag = size * .41f;
    auto font = ui::BodyStyle(window_->tokens());
    font.size = size;
    const auto hi = Number(s.daily_maximum), lo = Number(s.daily_minimum);
    const float a = canvas.MeasureText(hi, font, 150).width, d = canvas.MeasureText(lo, font, 150).width;
    float pos = cx - (a + d + tag * 2 + 10) / 2;
    for (int i = 0; i < 2; ++i) {
      const float len = i ? d : a;
      if (zh) {
        text(i18n::TW(i18n::S::kWeatherPanelMax), {pos, cy - tag - 1, pos + tag + 1, cy + 1}, tag, secondary, center, 700);
        text(i ? i18n::TW(i18n::S::kUiLow2) : i18n::TW(i18n::S::kUiHigh2), {pos, cy - 1, pos + tag + 1, cy + tag + 1}, tag, secondary, center, 700);
      } else
        text(i ? L"L" : L"H", {pos, cy - tag, pos + tag, cy + tag}, tag, secondary, center, 700);
      pos += tag + 2;
      text(i ? lo : hi, {pos, cy - size, pos + len + 4, cy + size}, size, white);
      pos += len + 6;
    }
  };
  const auto base = Sky(wx);
  canvas.FillRect(sky, base);
  auto* target = canvas.target();
  Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stops;
  const D2D1_GRADIENT_STOP fade[] = {{0.f, D2D1::ColorF(.03f, .12f, .27f, .06f)},
                                     {1.f, D2D1::ColorF(.112f, .122f, .13f, 1.f)}};
  if (SUCCEEDED(target->CreateGradientStopCollection(fade, 2, &stops))) {
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brush;
    if (SUCCEEDED(target->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, t), D2D1::Point2F(x, b)), stops.Get(),
            &brush)))
      target->FillRectangle(sky.ToD2D(), brush.Get());
  }
  const auto phase = phase_;
  canvas.PushClip(sky);
  if (Available(wx)) {
    if (wx->daylight == 0 && wx->code < 2) {
      for (int i = 0; i < 48; ++i)
        if (std::abs(std::fmod(i * 127.f, width) - 312) > 116)
          canvas.FillCircle(x + std::fmod(i * 127.f, width), t + static_cast<float>((i * 53) % 166),
                            i % 3 == 0 ? 1.3f : .7f, Color{1, 1, 1, .38f});
    }
    if (wx->code <= 1 && wx->daylight != 0) {
      for (int i = 1; i <= 16; ++i)
        canvas.FillCircle(r - 83, t + 74, 10.f + i * 6.f, Color{1, .91f, .56f, .026f});
    } else if (wx->code >= 2) {
      const float drift = static_cast<float>(phase % 120000) / 120000.f;
      const D2D1_GRADIENT_STOP haze[] = {{0.f, D2D1::ColorF(.94f, .97f, 1.f, .065f)},
                                         {1.f, D2D1::ColorF(.94f, .97f, 1.f, 0.f)}};
      Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> mist;
      Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> cloud;
      if (SUCCEEDED(target->CreateGradientStopCollection(haze, 2, &mist)))
        target->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(D2D1::Point2F(), D2D1::Point2F(), 176, 70), mist.Get(),
            &cloud);
      // 不同大小的云层以相同周期平移，边缘在视区外接续。
      for (int i = 0; cloud && i < 46; ++i) {
        const float dx = std::fmod(i * .373f + drift, 1.f) * (width + 340) - 170;
        auto pt = D2D1::Point2F(x + dx, t + static_cast<float>((i * 83) % 267 - 22));
        const float rx = 44.f + (i * 53) % 130, ry = 22.f + (i * 37) % 64;
        cloud->SetRadiusX(rx);
        cloud->SetRadiusY(ry);
        cloud->SetOpacity(.48f + .16f * (i % 4));
        cloud->SetCenter(pt);
        target->FillEllipse(D2D1::Ellipse(pt, rx, ry), cloud.Get());
      }
      if (wx->code >= 51)
        for (int i = 0; i < 72; ++i) {
          const float dx = x + std::fmod(73.f * i, width);
          if (std::abs(dx - x - 312) < 116) continue;
          const float dy = t + std::fmod(93.f * i + static_cast<float>(phase % 4000) * .05f, 200.f);
          if ((wx->code >= 71 && wx->code <= 77) || wx->code == 85 || wx->code == 86)
            canvas.FillCircle(dx, dy, 1.7f, soft);
          else
            canvas.DrawLine(dx, dy, dx - 2, dy + 8, soft, 1);
        }
    }
  }
  canvas.PopClip();
  canvas.PushClip({side, scroll_>0 ? 48.f : 0.f, w, h});
  auto title = [&](float a, float y, wchar_t glyph, const std::wstring& name) {
    icon(glyph, {a + 9, y + 8, a + 25, y + 28}, 11, muted);
    text(name, {a + 29, y + 4, a + 142, y + 32}, 10, muted, left, 600);
  };
  const bool ready = Available(wx);
  if (!ready) {
    hourly_ = {};
    last_hour_ = 0;
  }
  const auto condition = [&](const Snapshot& s) {
    return Utf8ToUtf16(data::WeatherProvider::CodeText(s.code, zh));
  };
  text(Utf8ToUtf16(request_.location), {x, t + 70, r, t + 106}, style.city, secondary, center, 600);
  if (!ready) {
    const bool failed = wx && wx->status == data::WeatherStatus::kError;
    text(W(i18n::T(failed ? i18n::S::kWeatherUnavailable : i18n::S::kWeatherLoading)),
         {x, t + 115, r, t + 161}, 20, white, center);
    if (failed) {
      text(Utf8ToUtf16(wx->error), {x, t + 166, r, t + 203}, 13, secondary, center);
      const Box retry{x + 240, t + 218, x + 384, t + 254};
      card(retry);
      text(i18n::TW(i18n::S::kUiRetry), retry, 14, white, center);
      hit(1, retry, i18n::TW(i18n::S::kUiRetry));
    }
  } else {
    text(Number(wx->temperature), {x, t + 94, r, t + 166}, style.temperature, white, center, 300);
    extremes(*wx, x + 312, t + 181, style.extremes);
    text(condition(*wx), {x, t + 197, r, t + 222}, 15, secondary, center, 600);
    if (wx->status == data::WeatherStatus::kStale)
      text((i18n::TW(i18n::S::kUiCached2)) +
               Utf8ToUtf16(FormatLocalDateTimeMs(wx->fetched_at_unix_ms, false) + "  " + wx->error),
           {x, t + 222, r, t + 245}, 12, secondary, center);

    // 以服务返回的城市当地日期和时间合并日出日落，跨午夜仍按绝对日期排序。
    struct Slot {
      std::string stamp;
      const data::WeatherHour* hour;
      bool rise;
    };
    std::vector<Slot> slots;
    for (const auto& hour : wx->hourly) slots.push_back({hour.local_stamp, &hour, false});
    if (!slots.empty()) {
      const auto end = slots.back().stamp;
      const auto start = std::max(slots.front().stamp, wx->observed);
      for (const auto& day : wx->daily)
        for (bool rise : {true, false}) {
          auto time = rise ? day.sunrise : day.sunset;
          const auto stamp = day.local_date + "T" + time;
          if (time.size() == 5 && stamp >= start && stamp <= end) slots.push_back({stamp, nullptr, rise});
        }
      std::stable_sort(slots.begin(), slots.end(),
                       [](const Slot& a, const Slot& d) { return a.stamp < d.stamp; });
    }
    last_hour_ = std::max(0, static_cast<int>(slots.size()) - 12);
    start_hour_ = std::min(last_hour_, start_hour_);
    const float f = t + 290;
    hourly_ = {x, f, r, f + 144};
    card(hourly_);
    std::wstring summary = condition(*wx);
    if (wx->gust)
      summary += (i18n::TW(i18n::S::kUiGustsUpTo)) +
                 Number(*wx->gust / 3.6, i18n::TW(i18n::S::kUiMS));
    text(summary, {x + 10, f, r - 10, f + 32}, 11, white, left, 600);
    canvas.DrawLine(x + 1, f + 32, r - 1, f + 32, soft, 1);
    if (slots.empty())
      text(i18n::TW(i18n::S::kUiNoHourlyForecast), {x, f + 38, r, f + 144}, 13, secondary, center);
    for (int i = 0; i < 12 && start_hour_ + i < static_cast<int>(slots.size()); ++i) {
      const auto& slot = slots[start_hour_ + i];
      const float a = x + 26 + 52 * i, cy = f + 90;
      auto label = Utf8ToUtf16(slot.stamp.substr(std::min<size_t>(11, slot.stamp.size()), 5));
      std::wstring value;
      if (slot.hour) {
        const bool now = slot.stamp.substr(0, 13) == wx->observed.substr(0, 13);
        if (now)
          label = i18n::TW(i18n::S::kUiNow);
        else if (zh && label.size() == 5)
          label = label.substr(label[0] == L'0' ? 1 : 0, label[0] == L'0' ? 1 : 2) + i18n::TW(i18n::S::kWeatherPanelH);
        Symbol(canvas, a, cy, now ? wx->code : slot.hour->code, slot.hour->daylight == 0);
        value = Number(now ? wx->temperature : slot.hour->temperature);
      } else {
        Symbol(canvas, a, cy + 1, 0);
        canvas.FillRect({a - 11, cy + 1, a + 11, cy + 12}, Color{.14f, .16f, .18f, 1});
        canvas.DrawLine(a - 10, cy + 2, a + 10, cy + 2, white, 1);
        value = slot.rise ? (i18n::TW(i18n::S::kUiRise)) : (i18n::TW(i18n::S::kUiSet));
      }
      text(label, {a - 26, f + 40, a + 26, f + 68}, 13, white, center, 700);
      text(value, {a - 26, f + 109, a + 26, f + 139}, 14, white, center, 700);
    }
    for (int dir : {-1, 1}) {
      if (dir < 0 ? start_hour_ == 0 : start_hour_ == last_hour_) continue;
      const float a = dir < 0 ? x - 12 : r + 12;
      canvas.DrawLine(a - 2 * dir, f + 80, a + 2 * dir, f + 90, secondary, 2);
      canvas.DrawLine(a + 2 * dir, f + 90, a - 2 * dir, f + 100, secondary, 2);
      hit(dir < 0 ? 7 : 8, {a - 11, f + 54, a + 11, f + 124},
          dir < 0 ? (i18n::TW(i18n::S::kUiPreviousHour)) : (i18n::TW(i18n::S::kUiNextHour)));
    }

    const float lower = t + 450;
    card({x, lower, x + 304, lower + 464});
    const int range=atlas::Model().forecastDays;
    const auto daily=wx->Forecast(range);
    const int days=static_cast<int>(daily.size());
    const bool today=days && !daily.front().slot;
    title(x, lower, 0xE787,
          days ? std::to_wstring(days) + (i18n::TW(i18n::S::kUiDayForecast))
               : (i18n::TW(i18n::S::kUiNoForecast)));
    double low = 1000, high = -1000, mean = 0;
    for (const auto& d : daily) {
      low = std::min(low, d.minimum);
      high = std::max(high, d.maximum);
      mean += d.maximum;
    }
    const wchar_t* cn[] = {i18n::TW(i18n::S::kSettingsMonday), i18n::TW(i18n::S::kWeatherPanelTue), i18n::TW(i18n::S::kWeatherPanelWed), i18n::TW(i18n::S::kWeatherPanelThu), i18n::TW(i18n::S::kWeatherPanelFri), i18n::TW(i18n::S::kWeatherPanelSat), i18n::TW(i18n::S::kSettingsSunday)};
    for (const auto& d : daily) {
      const float row=424.f/range;
      const float y = lower + 36 + row*d.slot, cy = y + row*.5f;
      canvas.DrawLine(x + 10, y, x + 294, y, soft, 1);
      const auto name = !d.slot          ? (i18n::TW(i18n::S::kUiToday))
                        : d.weekday >= 0 ? cn[d.weekday]
                                         : L"—";
      text(d.slot>=7?Utf8ToUtf16(d.date):std::wstring(name), {x+10,y,x+66,y+row},13,white,left,600);
      Symbol(canvas,x+77,cy,d.code);
      if (d.rain_chance>0 && d.code>=51)
        text(std::to_wstring(d.rain_chance)+L"%",{x+87,y,x+119,y+row},10,ice,center,700);
      text(Number(d.minimum),{x+119,y,x+155,y+row},13,muted,right,600);
      text(Number(d.maximum),{x+260,y,x+299,y+row},13,white,center,600);
      auto axis = [&](double v) {
        return x + 162 + 96 * float(std::clamp((v - low) / std::max(.1, high - low), 0., 1.));
      };
      canvas.FillRoundRect({x + 160, cy - 2, x + 260, cy + 2}, 2, {0, 0, 0, .20f});
      canvas.FillRoundRect({axis(d.minimum) - 2, cy - 2, axis(d.maximum) + 2, cy + 2}, 2, ice);
      if (!d.slot) {
        canvas.FillCircle(axis(wx->temperature), cy, 3, {.1f, .12f, .14f, 1});
        canvas.FillCircle(axis(wx->temperature), cy, 2, white);
      }
    }
    const wchar_t* zh_names[] = {i18n::TW(i18n::S::kWeatherPanelUvIndex), i18n::TW(i18n::S::kUiRise),   i18n::TW(i18n::S::kWeatherPanelWind),   i18n::TW(i18n::S::kManagementPagesRain), i18n::TW(i18n::S::kWeatherPanelFeelsLike),
                                 i18n::TW(i18n::S::kWeatherPanelMoonPhase),       i18n::TW(i18n::S::kWeatherPanelVisibility), i18n::TW(i18n::S::kWeatherPanelHumidity), i18n::TW(i18n::S::kWeatherPanelPressure), i18n::TW(i18n::S::kWeatherPanelAvgDifference)};
    const wchar_t glyphs[] = {0xE706, 0xE9BD, 0xE9CA, 0xE9DE, 0xE7A3,
                              0xE708, 0xE7B3, 0xE9DE, 0xE9D9, 0xE9D2};
    for (int i = 0; i < 10; ++i) {
      const float a = x + 160 * ((i + 2) % 4), y = t + 770 + 160 * ((i + 2) / 4), cx = a + 72,
                  cy = y + 79;
      card({a, y, a + 144, y + 144});
      title(a, y, glyphs[i], zh_names[i]);
      std::wstring value = L"—", note;
      auto detail = [&](const std::wstring& label) {
        text(label, {a + 10, y + 61, a + 136, y + 82}, 13, white, left, 600);
      };
      if (i == 0 && wx->uv) {
        const double uv = *wx->uv;
        value = Number(uv, L"");
        detail(uv < 3    ? (i18n::TW(i18n::S::kUiLow2))
               : uv < 6  ? (i18n::TW(i18n::S::kUiModerate))
               : uv < 8  ? (i18n::TW(i18n::S::kUiHigh2))
               : uv < 11 ? (i18n::TW(i18n::S::kUiVeryHigh))
                         : (i18n::TW(i18n::S::kUiExtreme)));
        const Color hues[] = {{.4f, .85f, .24f, 1},
                              {1, .85f, .05f, 1},
                              {1, .54f, .1f, 1},
                              {1, .2f, .3f, 1},
                              {.8f, .2f, .9f, 1}};
        for (int j = 0; j < 5; ++j)
          canvas.FillRect({a + 10 + 25 * j, y + 101, a + 35 + 25 * j, y + 105}, hues[j]);
        const float u = a + 11 + 122 * float(std::min(1., uv / 11));
        canvas.FillCircle(u, y + 103, 3.5f, {.1f, .12f, .14f, 1});
        canvas.FillCircle(u, y + 103, 2, white);
        note = i18n::TW(i18n::S::kUiCurrentUvLevel);
      } else if (i == 1 && today) {
        const auto& day = daily.front();
        if (!day.sunrise.empty()) value = Utf8ToUtf16(day.sunrise);
        if (!day.sunset.empty()) note = (i18n::TW(i18n::S::kUiSunset)) + Utf8ToUtf16(day.sunset);
        auto minutes = [](const std::string& time) {
          int hour = 0, m = 0;
          return std::sscanf(time.c_str(), "%2d:%2d", &hour, &m) == 2 && hour >= 0 && hour < 24 &&
                         m >= 0 && m < 60
                     ? hour * 60 + m
                     : -1;
        };
        int rise = minutes(day.sunrise), set = minutes(day.sunset);
        const int now = minutes(Utf16ToUtf8(Clock(*wx)));
        if (rise >= 0 && set > rise && now >= 0) {
          auto curve = [&](float m) {
            const float angle = (m - rise) * 3.14159f / (set - rise);
            return y + 90 - 16 * std::sin(std::clamp(angle, -1.57f, 4.71f));
          };
          canvas.DrawLine(a + 1, y + 90, a + 143, y + 90, soft, 1);
          for (int j = 1; j < 72; ++j)
            canvas.DrawLine(a + 2 * j - 1, curve((j - 1) * 20.f), a + 2 * j + 1, curve(j * 20.f), soft,
                            3);
          canvas.FillCircle(a + now * .1f, curve(float(now)), 4, white);
        }
      } else if (i == 2 || i == 8) {
        const bool wind = i == 2;
        const bool valid = wind ? wx->wind_speed >= 0 : wx->pressure.has_value();
        if (valid) {
          value.clear();
          auto point = [&](float angle, float radius) {
            return D2D1::Point2F(cx + std::sin(angle) * radius, cy - std::cos(angle) * radius);
          };
          for (int j = 0; j < 72; ++j) {
            if (!wind && j > 26 && j < 46) continue;
            const auto from = point(j * .08726646f, wind ? 31.f : 36.f),
                       to = point(j * .08726646f, j % 3 ? 39.f : 42.f);
            canvas.DrawLine(from.x, from.y, to.x, to.y, soft, 1.6f);
          }
          if (wind) {
            const wchar_t* dirs[] = {i18n::TW(i18n::S::kAtlasPanelN), i18n::TW(i18n::S::kWeatherPanelE), i18n::TW(i18n::S::kWeatherPanelS), i18n::TW(i18n::S::kWeatherPanelW)};
                    for (int j = 0; j < 4; ++j) {
              auto p = point(j * 1.570796f, 33);
              text(dirs[j], {p.x - 9, p.y - 9, p.x + 9, p.y + 9}, 10, white, center);
            }
            if (wx->gust)
              note = (i18n::TW(i18n::S::kUiGusts)) + Number(*wx->gust / 3.6, i18n::TW(i18n::S::kUiMS2));
          } else
            note = i18n::TW(i18n::S::kUiLowHigh);
          if (!wind || wx->direction) {
            const float angle = wind ? float(*wx->direction) * .017453293f
                                     : float(std::clamp((*wx->pressure - 1010) / 60, -1., 1.)) * 2.26f;
            auto p = point(angle, wind ? 37.f : 44.f), q = point(angle, 21);
            canvas.DrawLine(p.x, p.y, q.x, q.y, white, 2.5f);
            if (wind) {
              canvas.FillCircle(p.x, p.y, 3.5f, white);
              auto tip = point(angle, -38), shaft = point(angle, -21);
              canvas.DrawLine(tip.x, tip.y, shaft.x, shaft.y, white, 2);
              for (float offset : {-.15f, .15f}) {
                auto wing = point(angle + offset, -31);
                canvas.DrawLine(wing.x, wing.y, tip.x, tip.y, white, 2);
              }
            }
          }
          text(Number(wind ? wx->wind_speed / 3.6 : *wx->pressure, L""), {a, cy - 19, a + 144, cy + 4},
               15, white, center, 700);
          text(wind ? (i18n::TW(i18n::S::kUiMS3)) : (i18n::TW(i18n::S::kUiHpa)), {a, cy, a + 144, cy + 19}, 10,
               white, center);
        }
      } else if (i == 3 && today && daily.front().precipitation) {
        auto amount = [&](double v) {
          return Utf8ToUtf16(FormatDouble(v, v == std::round(v) ? 0 : 1)) + (i18n::TW(i18n::S::kUiMm));
        };
        value = amount(*daily.front().precipitation);
        detail(i18n::TW(i18n::S::kUiToday));
        if (days > 1 && daily[1].slot == 1 && daily[1].precipitation)
          note = (i18n::TW(i18n::S::kUiTomorrow)) + amount(*daily[1].precipitation);
      } else if (i == 4 && wx->apparent) {
        value = Number(*wx->apparent);
        note = (i18n::TW(i18n::S::kUiAirTemperature)) + Number(wx->temperature);
      } else if (i == 5 && wx->local_time_known) {
        // 以 2000 年 1 月 6 日新月为近似历元，用当地公历日的正午估算月相。
        const double local_day = std::floor((std::time(nullptr) + wx->utc_offset) / 86400.) + .5;
        double lunar = (local_day - 10962.76) / 29.530588853;
        lunar -= std::floor(lunar);
        if(today && daily.front().moon_phase) lunar=*daily.front().moon_phase;
        const wchar_t* names[] = {i18n::TW(i18n::S::kWeatherPanelNewMoon), i18n::TW(i18n::S::kWeatherPanelWaxingCrescent), i18n::TW(i18n::S::kWeatherPanelFirstQuarter), i18n::TW(i18n::S::kWeatherPanelWaxingGibbous),
                                  i18n::TW(i18n::S::kWeatherPanelFullMoon), i18n::TW(i18n::S::kWeatherPanelWaningGibbous), i18n::TW(i18n::S::kWeatherPanelLastQuarter), i18n::TW(i18n::S::kWeatherPanelWaningCrescent)};
        value.clear();
        note = names[int(lunar * 8 + .5) % 8];
        const float cosine = float(std::cos(lunar * 6.2831853));
        canvas.FillCircle(cx, cy - 3, 39, {.21f, .23f, .25f, 1});
        for (int j = -38; j <= 38; ++j) {
          float chord = std::sqrt(39.f * 39 - j * j);
          canvas.DrawLine(cx + (lunar < .5 ? cosine * chord : -chord), cy + j - 3,
                          cx + (lunar < .5 ? chord : -cosine * chord), cy + j - 3, {.84f, .85f, .82f, 1},
                          1.2f);
        }
        note += L"  " + Number((1 - cosine) * 50, L"%");
      } else if (i == 6 && wx->visibility) {
        value = Number(*wx->visibility / 1000, i18n::TW(i18n::S::kUiKm));
        note = *wx->visibility >= 10000 ? (i18n::TW(i18n::S::kUiClearView))
                                        : (i18n::TW(i18n::S::kUiHorizontalRange));
      } else if (i == 7 && wx->humidity) {
        value = Number(*wx->humidity, L"%");
        if (wx->dew) note = (i18n::TW(i18n::S::kUiDewPoint)) + Number(*wx->dew);
      } else if (i == 9 && today && days > 1) {
        const double delta = daily.front().maximum - mean / days;
        value = (std::lround(delta) > 0 ? L"+" : L"") + Number(delta);
        detail((i18n::TW(i18n::S::kUiHigh3)) + Number(daily.front().maximum));
        note =
            std::to_wstring(days) + (i18n::TW(i18n::S::kUiDayAvgHigh)) + Number(mean / days);
      }
      if (!value.empty())
        text(value, {a + 10, y + 30, a + 138, y + 68}, value.size() > 6 ? 20.f : 25.f, white, left, 600);
      text(note, {a + 10, y + 113, a + 136, y + 141}, 11, secondary);
    }
  }
  // 空气质量独立加载。天气预报暂不可用时仍显示已发布的城市实况。
  {
    const float lower=t+(ready?450.f:280.f);
    const float map=x+(ready?320.f:160.f);
    const float mapRight=map+304;
    card({map, lower, mapRight, lower + 304});
    title(map, lower, 0xE774, i18n::TW(i18n::S::kUiAirQualityMap));
    const Box region{map+10,lower+36,mapRight-10,lower+294};
    const atlas::View view{{request_.location,"",request_.latitude,request_.longitude},air_zoom_,0};
    const auto& air=atlas::AirAt(view,false);
    canvas.PushRoundClip(region,15);
    canvas.FillRect(region,{.23f,.29f,.34f,1});
    if (air_target_.Get()!=canvas.target() || air_tiles_.size()>28) {
      air_target_=canvas.target(); air_tiles_.clear(); cloud_.Reset();
    }
    atlas::Visit(view,284,258,[&](double dx,double dy,atlas::Image im) {
      if (!im) return;
      auto& bmp=air_tiles_[im->id];
      auto props=D2D1::BitmapProperties(D2D1::PixelFormat(
          DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
      if (!bmp && FAILED(canvas.target()->CreateBitmap(D2D1::SizeU(256,256),im->bgra.data(),
                                                      1024,props,&bmp))) return;
      const float a=region.left+float(round(dx)),d=region.top+float(round(dy));
      canvas.DrawBitmap(bmp.Get(),{a,d,a+256,d+256},"stretch",1);
    });
    using Kind = atlas::AirLegend::Kind;
    const auto legend = atlas::ResolveAirLegend(air);
    const bool domestic = legend.kind == Kind::kCnAqi;
    const bool global = legend.kind == Kind::kUsAqi;
    constexpr int cw=atlas::cloudWidth,ch=atlas::cloudHeight;
    const bool showCloud = global && air.cloud.size() == cw * ch * 4;
    if (showCloud && (!cloud_ || cloud_samples_!=air.samples)) {
      cloud_.Reset();
      cloud_samples_=air.samples;
      auto props=D2D1::BitmapProperties(D2D1::PixelFormat(
          DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
      canvas.target()->CreateBitmap(D2D1::SizeU(cw,ch),air.cloud.data(),cw*4,props,&cloud_);
    }
    if (showCloud && cloud_) canvas.DrawBitmap(cloud_.Get(),region,"stretch",1);
    if (legend.centerAqi >= 0) {
      const auto point=region.Center();
      canvas.FillCircle(point.x,point.y,18,{.04f,.07f,.12f,.78f});
      text(std::to_wstring(legend.centerAqi),{point.x-23,point.y-15,point.x+23,point.y+15},14,white,center,700);
    }
    const Color strip{.04f,.07f,.12f,.79f};
    if(domestic){
      const auto& city=air.city;
      std::wstring label=Utf8ToUtf16(city.quality);
      if(city.pm25) label+=L"  PM2.5 "+std::to_wstring(std::lround(*city.pm25))+L" µg/m³";
      if(city.pm10) label+=L"  PM10 "+std::to_wstring(std::lround(*city.pm10))+L" µg/m³";
      if(!label.empty()){
        canvas.FillRoundRect({region.left+6,region.bottom-58,region.right-6,region.bottom-32},9,strip);
        text(label,{region.left+9,region.bottom-58,region.right-9,region.bottom-32},11,white,center);
      }
    } else if (!global) {
      canvas.FillRoundRect(region.Inset(48),14,strip);
      text(i18n::TW(legend.kind == Kind::kLoading ? i18n::S::kAtlasCardsLoading : i18n::S::kUiNoAqiData),
           region,13,white,center);
    }
    const float a=region.left,d=region.bottom;
    canvas.FillRect({a,d-28,mapRight-10,d},strip);
    const bool amap = atlas::Model().amap;
    std::wstring source = amap ? i18n::TW(i18n::S::kAtlasCardsAmap) : L"© OSM";
    if (domestic || global) {
      text(domestic?L"CN AQI":L"US AQI",{a+7,d-28,a+56,d},10,white);
      for (int k=0;k<6;++k) canvas.FillRect({a+54+k*15,d-16,a+69+k*15,d-11},atlas::airColors[k]);
      if (domestic) source = L"CNEMC · " + source;
      else source = amap ? i18n::TW(i18n::S::kWeatherPanelOpenMeteoAmap) : L"Open-Meteo · © OSM";
    }
    text(source,{a+144,d-28,mapRight-16,d},10,white,right);
    canvas.FillRoundRect({a+6,region.top+5,a+131,region.top+27},9,strip);
    text(Utf8ToUtf16(legend.time.empty() ? request_.location : legend.time),
         {a+6,region.top+5,a+131,region.top+27},11,white,center);
    canvas.PopRoundClip();
    hit(21,region,i18n::TW(i18n::S::kUiChangeZoom));
  }
  canvas.PopClip();
  if (scroll_ > 0 && h < 1248) {
    const float start = 280.f*reveal;
    const float mid = (start + w) * .5f;
    canvas.FillRoundRect({mid - 74, 9, mid + 74, 40}, 11, {.1f, .12f, .14f, .94f});
    text(Utf8ToUtf16(request_.location), {mid - 68, 9, mid + 68, 40}, 15, white, center, 600);
  }
  if (h < 1248) {
    const float track = h - 64, height = std::max(32.f, track * h / 1248);
    const float top = 54 + scroll_ * (track - height) / (1248 - h);
    thumb_ = {w - 9, top, w - 3, top + height};
    canvas.FillRoundRect(thumb_, 3, {1, 1, 1, .32f});
    hit(20, {w - 10, top, w, top + height}, i18n::TW(i18n::S::kUiScroll));
  }
  if (reveal>0) {
    canvas.PushClip({0,0,280*reveal,h});
    const Box rail{8, 8, 280, h - 8};
    PaintRail(canvas,rail,true);
    const Box search{18, 53, 270, 88};
    canvas.FillRoundRect(search,17,{22.f/255,36.f/255,45.f/255,1});
    icon(0xE721, {26, 56, 50, 85}, 13, secondary);
    if (searching_) {
      canvas.StrokeRoundRect(search,17,{.1f,.53f,1,.85f},2);
      icon(0xE711,{235,57,265,84},11,white);
      hit(6,{232,53,270,88},i18n::TW(i18n::S::kUiCancel));
    } else text(i18n::TW(i18n::S::kUiSearch), {52, 53, 228, 88}, 12, secondary);
    hit(3, search, i18n::TW(i18n::S::kUiFindCity));
    const auto current = std::find_if(cities_.begin(), cities_.end(),
                                      [this](const City& city) { return Key(city) == Key(request_); });
    auto tool = [&](int id, float pos, wchar_t mark, const wchar_t* name) {
      const Box rect{pos, 12, pos + 28, 43};
      icon(mark, rect, 14, secondary);
      hit(id, rect, name);
    };
    if (searching_) {

      const auto search_state = provider_->SearchState();
      if (search_id_ && search_state.id == search_id_ && search_state.done) {
        results_ = search_state.results;
        if (search_state.failed)
          status_ = i18n::T(i18n::S::kUiSearchFailed);
        else if (results_.empty())
          status_ = i18n::T(i18n::S::kUiNoMatches);
      }
      if (results_.empty())
        text(query_.empty() ? (i18n::TW(i18n::S::kUiTypeALocation)) : status_.empty() ? (i18n::TW(i18n::S::kUiSearching)) : Utf8ToUtf16(status_),
             {18, 103, 268, 149}, 13, secondary, center);
    } else {
      tool(4, 208, current == cities_.end() ? 0xE734 : 0xE735,
           current == cities_.end() ? (i18n::TW(i18n::S::kUiSave)) : (i18n::TW(i18n::S::kUiUnsave)));
      if (current != cities_.end()) {
        if (current != cities_.begin()) tool(9, 146, 0xE74A, i18n::TW(i18n::S::kUiMoveUp));
        if (current + 1 != cities_.end()) tool(10, 177, 0xE74B, i18n::TW(i18n::S::kUiMoveDown));
      }
    }
    std::vector<int> rows;
    for (int k=0;k<int(cities_.size());++k) rows.push_back(100+k);
    if (current==cities_.end()) rows.push_back(15);
    const int count = static_cast<int>(searching_ ? results_.size() : rows.size());
    const float stride=searching_?35.f:107.f;
    cities_max_ = std::max(0.f, 105 + stride * count - h);
    cities_scroll_ = std::min(cities_max_, cities_scroll_);
    canvas.PushClip({14, 96, 274, h - 14});
    for (int i = 0; i < count; ++i) {
      const float y = 96 + i * stride - cities_scroll_;
      if (y + 99 <= 96 || y >= h - 14) continue;
      const int row = searching_ ? 200 + i : rows[i];
      const auto& city = searching_ ? results_[i].city : row >= 300 ? cards[row-300] :
                         row == 15 ? request_ : cities_[row-100];
      if (searching_) {
        const Box line{17,y,271,y+34};
        if (focus_==row) canvas.FillRoundRect(line,8,{.15f,.55f,1,.4f});
        const auto name=Utf8ToUtf16(city.location);
        text(name+L"  "+Utf8ToUtf16(results_[i].region),{24,y,265,y+34},12,
             name.find(query_)!=std::wstring::npos?white:secondary,left,600);
        if (y+34>96) hit(row,{17,std::max(96.f,y),271,std::min(h-14,y+34)},name);
        continue;
      }
      const auto local = provider_->Get(Key(city));
      const Box box{16, y, 272, y + 99};
      canvas.FillRoundRect(box, 14, Sky(local.get()));
      canvas.PushRoundClip(box, 14);
      for (int n = 1; n <= 30; ++n)
        canvas.FillRect({16, y + 3.3f * (n - 1), 272, y + 3.3f * n}, {0, 0, 0, .012f * n});
      canvas.PopRoundClip();
      if (drop_==i) {
        const float pos=y+(drag_id_-100<i?102.f:-3.f);
        canvas.DrawLine(20,pos,268,pos,{.1f,.55f,1,1},3);
      }
      if (Key(city) == Key(request_) && (row < 300 || active == row-300)) canvas.StrokeRoundRect(box.Inset(1.5f), 13, {1, 1, 1, .32f}, 3);
      text(Utf8ToUtf16(city.location), {27, y + 6, 185, y + 33}, 16, white, left, 700);
      if (searching_)
        text(Utf8ToUtf16(results_[i].region), {27, y + 42, 260, y + 78}, 12, secondary);
      else if (Available(local.get())) {
        text(Clock(*local), {27, y + 30, 158, y + 49}, 11, secondary);
        text(Number(local->temperature), {173, y + 1, 262, y + 45}, 31, white, right);
        text(condition(*local), {27, y + 67, 118, y + 93}, 11, secondary);
        extremes(*local, 207, y + 79, 20);
      } else
        text(local ? L"—" : L"…", {180, y + 5, 260, y + 46}, 21, white, right);
      hit(row,
          {16, std::max(96.f, y), 272, std::min(h - 14, y + 99)}, Utf8ToUtf16(city.location));
    }
    canvas.PopClip();
    if (cities_max_ > 0) {
      float pos = 97 + (h - 145) * cities_scroll_ / cities_max_;
      canvas.FillRoundRect({274, pos, 277, pos + 30}, 1.5f, soft);
    }
    canvas.PopClip();
  }
  const float tx = 88.f+148.f*reveal;
  const Box toggle{tx, 12, tx + 34, 43};
  canvas.StrokeRoundRect({tx + 8, 20, tx + 26, 34}, 3, secondary, 1.3f);
  canvas.DrawLine(tx + 14, 20, tx + 14, 34, secondary, 1);
  hit(13, toggle, i18n::TW(i18n::S::kUiToggleSidebar));
  const Box more{w - 46, 10, w - 10, 44};
  for (int i = -1; i <= 1; ++i) canvas.FillCircle(w - 28 + i * 6, 27, 1.7f, white);
  hit(14, more, i18n::TW(i18n::S::kUiMoreBindToWidget));
  if (!status_.empty() && !searching_) {
    const float mid = (side + w) / 2;
    canvas.FillRoundRect({mid - 144, 12, mid + 144, 42}, 14, {0, 0, 0, .75f});
    text(Utf8ToUtf16(status_), {mid - 140, 12, mid + 140, 42}, 12, white, center);
  }
}

// 仅供 --test-weather 使用。对同一快照复用正式绘制和命中计算，记录实际逐时卡边界。
bool WeatherPanel::CaptureLayouts(IDWriteFactory* factory, const std::filesystem::path& directory,
                                  std::string* error) {
  if (!window_ || !factory) return false;
  sidebar_ = true;
  overlay_ = false;
  std::string measurements = "width,height,dpi,left,top,right,bottom\n";
  auto capture = [&](float width_dip, float height_dip, float dpi, const std::filesystem::path& path) {
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    HRESULT hr =
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (FAILED(hr)) {
      if (error) *error = "WIC factory creation failed";
      return false;
    }
    const UINT pixel_width = static_cast<UINT>(std::lround(width_dip * dpi / 96.0f));
    const UINT pixel_height = static_cast<UINT>(std::lround(height_dip * dpi / 96.0f));
    Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
    hr = wic->CreateBitmap(pixel_width, pixel_height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad,
                           &bitmap);
    if (FAILED(hr)) {
      if (error) *error = "WIC bitmap creation failed";
      return false;
    }
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_factory;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_factory.GetAddressOf()))) {
      if (error) *error = "D2D factory creation failed";
      return false;
    }
    const D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
    Microsoft::WRL::ComPtr<ID2D1RenderTarget> target;
    hr = d2d_factory->CreateWicBitmapRenderTarget(bitmap.Get(), properties, &target);
    if (FAILED(hr)) {
      if (error) *error = "WIC render target creation failed";
      return false;
    }

    ui::Canvas canvas(target.Get(), factory, window_->tokens());
    target->BeginDraw();
    canvas.Clear({0, 0, 0, 0});
    const Box bounds{0, 0, width_dip, height_dip};
    canvas.PushRoundClip(bounds, window_->tokens().radii.window);
    Draw(canvas, bounds);
    ui::DrawChrome(canvas, window_->theme().palette, window_->tokens(),
                   ui::LayoutChrome(width_dip, window_->tokens(), true), L"", true, false, false,
                   ui::ChromeAction::kNone, ui::ChromeAction::kNone);
    canvas.StrokeRoundRect(bounds.Inset(.5f), window_->tokens().radii.window, {0, 0, 0, .72f}, 1);
    canvas.StrokeRoundRect(bounds.Inset(1.5f), window_->tokens().radii.window - 1, {1, 1, 1, .13f}, 1);
    canvas.PopRoundClip();
    if (FAILED(target->EndDraw())) return false;
    for (float v :
         {width_dip, height_dip, dpi, hourly_.left, hourly_.top, hourly_.right, hourly_.bottom}) {
      if (measurements.back() != '\n') measurements += ',';
      measurements += std::to_string(std::lround(v));
    }
    measurements += '\n';
    if (hourly_.Width() != 624 || hourly_.Height() != 144 || hourly_.left != (width_dip - 344) / 2 ||
        hourly_.top != 290 - scroll_)
      return false;
    Microsoft::WRL::ComPtr<IWICStream> stream;
    hr = wic->CreateStream(&stream);
    if (FAILED(hr)) {
      if (error) *error = "WIC stream creation failed";
      return false;
    }
    hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    if (FAILED(hr)) {
      if (error) *error = "cannot open capture output";
      return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
    hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (FAILED(hr)) {
      if (error) *error = "PNG encoder creation failed";
      return false;
    }
    hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (FAILED(hr)) {
      if (error) *error = "PNG encoder initialization failed";
      return false;
    }
    Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
    hr = encoder->CreateNewFrame(&frame, nullptr);
    if (FAILED(hr)) {
      if (error) *error = "PNG frame creation failed";
      return false;
    }
    hr = frame->Initialize(nullptr);
    if (FAILED(hr) || FAILED(frame->SetSize(pixel_width, pixel_height)) ||
        FAILED(frame->WriteSource(bitmap.Get(), nullptr)) || FAILED(frame->Commit()) ||
        FAILED(encoder->Commit())) {
      if (error) *error = "PNG commit failed";
      return false;
    }
    return true;
  };
  for (float dpi : {96.f, 120.f, 144.f, 192.f}) {
    if (!capture(1048, 1248, dpi, directory / ("full-" + std::to_string(int(dpi)) + ".png")))
      return false;
  }
  for (float width : {952.f, 1048.f, 1248.f}) {
    if (!capture(width, 760, 96, directory / ("short-" + std::to_string(int(width)) + ".png")))
      return false;
  }
  scroll_ = 488;
  if (!capture(1048, 760, 96, directory / "bottom.png") ||
      !capture(1048, 1248, 96, directory / "restored.png") || scroll_ != 0)
    return false;
  return path::WriteFileAtomic(directory / "bounds.csv", measurements, error);
}

void WeatherPanel::EditLocation() {
  if (!window_) return;
  std::vector<InputField> fields;
  fields.push_back({W(i18n::T(i18n::S::kWeatherLocation)), Utf8ToUtf16(request_.location), false});
  fields.push_back(
      {W(i18n::T(i18n::S::kWeatherLatitude)), Utf8ToUtf16(FormatDouble(request_.latitude, 4)), false});
  fields.push_back(
      {W(i18n::T(i18n::S::kWeatherLongitude)), Utf8ToUtf16(FormatDouble(request_.longitude, 4)), false});
  fields.push_back(
      {W(i18n::T(i18n::S::kWeatherUnit)),
       request_.unit == "fahrenheit" ? W(i18n::T(i18n::S::kWeatherUnitFahrenheit))
                                     : W(i18n::T(i18n::S::kWeatherUnitCelsius)),
       false,
       {W(i18n::T(i18n::S::kWeatherUnitCelsius)), W(i18n::T(i18n::S::kWeatherUnitFahrenheit))}});
  fields.push_back(
      {W(i18n::T(i18n::S::kWeatherRefreshMinutes)), std::to_wstring(request_.refresh_minutes), false});
  window_->SetAutoCloseEnabled(false);
  const bool submitted = ShowInputDialog(window_->hwnd(), W(i18n::T(i18n::S::kWeatherLocation)), &fields);
  window_->SetAutoCloseEnabled(false);
  if (!submitted) return;
  double latitude = request_.latitude;
  double longitude = request_.longitude;
  if (!ParseCoordinate(fields[1].value, -90.0, 90.0, &latitude) ||
      !ParseCoordinate(fields[2].value, -180.0, 180.0, &longitude)) {
    status_ = i18n::T(i18n::S::kWeatherPanelInvalidCoordinates);
    status_error_ = true;
    Refresh();
    return;
  }
  const std::string location_text = Utf16ToUtf8(fields[0].value);
  if (location_text.empty() || location_text.size() > 96) {
    status_ = i18n::T(i18n::S::kWeatherPanelInvalidLocation);
    status_error_ = true;
    Refresh();
    return;
  }
  wchar_t* end = nullptr;
  const long refresh = std::wcstol(fields[4].value.c_str(), &end, 10);
  if (!end || *end != L'\0' || refresh < 5 || refresh > 120) {
    status_ = i18n::T(i18n::S::kWeatherPanelRefreshRange);
    status_error_ = true;
    Refresh();
    return;
  }
  request_.location = location_text;
  request_.latitude = latitude;
  request_.longitude = longitude;
  request_.unit =
      fields[3].value == W(i18n::T(i18n::S::kWeatherUnitFahrenheit)) ? "fahrenheit" : "celsius";
  request_.refresh_minutes = static_cast<int>(refresh);
  Select(request_);
}

}  // namespace dw::app
