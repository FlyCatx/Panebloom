// 股票与地图的原生工作区。UI 线程处理命中、视口和 GPU 资源。
// 点击回调只捕获值或窗口本身，避免重绘改变列表时引用失效。
#include <windows.h>
#include <shellapi.h>

#include <numbers>

#include "widget/atlas/atlas.h"
#include "ui/menu.h"
#include "i18n/localization.h"
#include "gfx/chart.h"
#include "workspace/shared/input_dialog.h"
#include "workspace/shared/workspace_rail.h"
#include "common/strings.h"

namespace dw::app::atlas {
namespace {
using R = ui::RectF;
using C = ui::Color;
constexpr C blue{.015f, .52f, 1, 1}, white{1, 1, 1, 1}, red{1, .22f, .2f, 1},
    green{.16f, .78f, .34f, 1};
struct Paint {
  ui::Canvas& c;
  bool dark, high_contrast;
  C border, ink, dim, line, soft, bg;
  Paint(ui::Canvas& canvas, const ui::EffectiveTheme& t)
      : c(canvas),
        dark(t.dark),
        high_contrast(t.high_contrast),
        border(t.palette.border),
        ink(t.palette.text),
        dim(t.palette.secondary),
        line(ui::WithAlpha(ink, .14f)),
        soft(ui::WithAlpha(ink, .053f)),
        bg(t.dark ? C{.15f, .16f, .17f, 1} : C{.937f, .94f, .945f, 1}) {}
  void text(std::string s, R r, float size, C color, int weight = 500,
            int align = 0, bool wrap = false) {
    ui::TextStyle st;
    st.size = size;
    st.weight = weight;
    st.align = align == 0   ? ui::TextAlign::kLeft
               : align == 1 ? ui::TextAlign::kCenter
                            : ui::TextAlign::kRight;
    st.wrap = wrap;
    c.DrawTextUtf8(s, r, st, color);
  }
  void icon(int glyph, R r, C color, float size = 16) {
    ToolIcon(c, r, static_cast<wchar_t>(glyph), color, size);
  }
  void pill(R r) { ToolSurface(c, r, dark); }
  void sheet(R r, float radius = 18) {
    for (int i = 1; i < 12; i++)
      c.FillRoundRect(r.Offset(0, 4).Inset(-i * .85f), radius + i * .85f,
                      {0, 0, 0, .012f});
    const C fill = dark ? C{.115f, .15f, .17f, .97f} : C{.93f, .98f, .99f, .97f};
    c.FillRoundRect(r, radius, fill);
    ui::DrawPopupEdge(c, r, radius, fill, high_contrast, border);
  }
};
void Copy(HWND h, std::string s) {
  auto value = Utf8ToUtf16(s);
  if (!OpenClipboard(h)) return;
  auto n = (value.size() + 1) * sizeof(wchar_t);
  auto mem = GlobalAlloc(GMEM_MOVEABLE, n);
  if (auto dst = GlobalLock(mem)) {
    memcpy(dst, value.c_str(), n);
    GlobalUnlock(mem);
    EmptyClipboard();
    if (SetClipboardData(CF_UNICODETEXT, mem)) mem = nullptr;
  }
  if (mem) GlobalFree(mem);
  CloseClipboard();
}
// 收藏和历史使用旧版存储键，显示名称随语言变化。
std::string MapLabel(const std::string& key) {
  for(auto id:{i18n::S::kAtlasHome,i18n::S::kAtlasPanelWork,i18n::S::kAtlasPanelPinned,i18n::S::kAtlasPanelSavedPlaces,i18n::S::kAtlasPanelGuides,i18n::S::kAtlasPanelDirections,i18n::S::kWeatherDetails,i18n::S::kAtlasRecentSearches,i18n::S::kAtlasPanelGuide})
    if(key==i18n::Raw(id,i18n::Locale::kZhCN)) return i18n::T(id);
  const std::string prefix=i18n::Raw(i18n::S::kAtlasPanelGuide,i18n::Locale::kZhCN);
  if(key.starts_with(prefix)) return i18n::T(i18n::S::kAtlasPanelGuide)+key.substr(prefix.size());
  return key;
}
void Browse(HWND h, const std::string& url) {
  ShellExecuteW(h, L"open", Utf8ToUtf16(url).c_str(), nullptr, nullptr,
                SW_SHOWNORMAL);
}
std::string Ask(HWND h, const wchar_t* title, const wchar_t* label) {
  std::vector<InputField> fields{{label, L"", false, {}}};
  if (!ShowInputDialog(h, title, &fields)) return {};
  auto s = TrimAscii(Utf16ToUtf8(fields[0].value));
  return s.size() <= 96 && s.find_first_of("\r\n") == s.npos ? s : "";
}
std::string Coords(Place p) {
  return Number(p.lat, 5) + ", " + Number(p.lon, 5);
}
bool Same(const Place& a, const Place& b) {
  return abs(a.lat - b.lat) < .000001 && abs(a.lon - b.lon) < .000001;
}
void Remember(std::string key, Place p, bool toggle = false) {
  auto& v = Model().places[key];
  bool found = std::erase_if(v, [&](auto& a) { return Same(a, p); }) > 0;
  if (!toggle || !found) v.insert(v.begin(), p);
  if (v.size() > (key == i18n::Raw(i18n::S::kAtlasRecentSearches,i18n::Locale::kZhCN) ? 16u : 100u)) v.pop_back();
  Save();
}
float Left(bool rail, const std::string& page) {
  return (rail ? 216.f : 0) + (page.empty() ? 0 : 290.f);
}
View Center(View v, float offset) {
  v.place = Shift(v.place, v.zoom, -offset * .5, 0);
  return v;
}
void Graph(ui::Canvas& c, R r, const Quote& q, C color, bool fill) {
  if (q.prices.size() < 2) return;
  auto [lo, hi] = std::minmax_element(q.prices.begin(), q.prices.end());
  auto y = [&](double v) {
    return r.bottom - r.Height() * float((v - *lo) / std::max(.001, *hi - *lo));
  };
  if (q.base >= *lo && q.base <= *hi)
    for (float x = r.left; x < r.right - 2; x += 4)
      c.DrawLine(x, y(q.base), x + 2, y(q.base), ui::WithAlpha(color, .6f), 1);
  int n = int(q.prices.size()) - 1;
  float prev = y(q.prices.front()), dx = r.Width() / n;
  if (fill) {
    std::vector<float> points;
    for (int i=0;i<=n;++i) {
      points.push_back(r.left+dx*i);
      points.push_back(y(q.prices[i]));
    }
    gfx::FillChart(c.target(),points,r.top,r.bottom,{color.r,color.g,color.b,.32f});
  }
  for (int i = 1; i <= n; i++) {
    float x = r.left + dx * i, t = y(q.prices[i]);
    c.DrawLine(x - dx, prev, x, t, color, 1.55f);
    prev = t;
  }
}
}  // namespace
void Panel::Open(std::string id, std::string code, ui::ThemePreference pref,
                 const std::string& accent) {
  id_ = id;
  page_ = menu_ = input_ = slot_ = "";
  edit_ = false;
  scroll_ = period_ = 0;
  rail_ = true;
  slide_ = {};
  if (hwnd()) KillTimer(hwnd(), ui_standard::SidebarMotion::timer);
  auto& m = Model();
  web_key_=HasMapKey();
  if (map_) {
    view_ = m.maps[id_];

    if (id.empty() && !m.maps.contains("last"))
      view_ = {{i18n::T(i18n::S::kAtlasPanelHongKong), i18n::T(i18n::S::kAtlasPanelHongKongSarChina), 22.50, 114.2}, 9, 0};
    if (id.empty() && m.maps.contains("last")) view_ = m.maps["last"];
  } else {
    code_ = code.empty() ? m.Symbol(id) : code;
    Prices(code_);
    for (auto& s : m.Watch()) Prices(s);
  }
  if (!hwnd()) {
    Options opt;
    opt.class_name =
        map_ ? L"DesktopWidgetMapWindow" : L"DesktopWidgetStocksWindow";
    opt.title = map_ ? i18n::TW(i18n::S::kTypeMap) : i18n::TW(i18n::S::kTypeStocks);
    opt.width_dip = 1024;
    opt.height_dip = 768;
    opt.min_width_dip = 800;
    opt.min_height_dip = 530;
    opt.inset_sidebar = true;
    std::string error;
    if (!Create(nullptr, opt, &error)) {
      ShowAlert(nullptr, Utf8ToUtf16(error).c_str(), opt.title.c_str(), MB_OK);
      return;
    }
  }
  SetTheme(pref, accent);
  ShowWindow(hwnd(), IsIconic(hwnd()) ? SW_RESTORE : SW_SHOW);
  SetForegroundWindow(hwnd());
  OnResize();
  Invalidate();
  SetTimer(hwnd(), 71, map_?60000:30000, nullptr);
}
void Panel::Refresh() {
  auto& state=Model();
  if (map_ && hwnd() && fitting_ && page_==i18n::Raw(i18n::S::kAtlasPanelDirections,i18n::Locale::kZhCN) && state.route.size()>1) {
    fitting_=false;
    const auto r=body_rect();
    double minLat=90,maxLat=-90,minLon=180,maxLon=-180;
    for(auto& p:state.route) {
      minLat=std::min(minLat,p.lat);maxLat=std::max(maxLat,p.lat);
      minLon=std::min(minLon,p.lon);maxLon=std::max(maxLon,p.lon);
    }
    view_.place={"","",(minLat+maxLat)/2,(minLon+maxLon)/2};
    auto shift=ProjectForAmap(view_.place);
    view_.place.lat+=view_.place.lat-shift.lat;view_.place.lon+=view_.place.lon-shift.lon;
    for(view_.zoom=17;view_.zoom>2;--view_.zoom) {
      auto [dx,dy]=ProjectOffset(view_,{"","",maxLat,maxLon});
      if(abs(dx)*2<r.Width()-Left(rail_,page_)-68 && abs(dy)*2<r.Height()-92) break;
    }
    OnResize();
  }
  if (hwnd() && visible() && !IsIconic(hwnd())) Invalidate();
}
void Panel::OnResize() {
  auto r = body_rect();
  if (map_ && r.Width() > 0 && r.Height() > 0)
    Tiles(Center(view_, Left(rail_, page_)), r.Width(), r.Height());
}
void Panel::Commit() {
  auto& m = Model();
  if (map_) {
    m.maps[id_.empty() ? "last" : id_] = view_;
    OnResize();
  } else
    m.stocks[id_] = code_;
  Save();
  Refresh();
}
void Panel::Select(Place p) {
  if (!slot_.empty()) {
    if (slot_ == i18n::Raw(i18n::S::kAtlasHome,i18n::Locale::kZhCN) || slot_ == i18n::Raw(i18n::S::kAtlasPanelWork,i18n::Locale::kZhCN))
      Model().favorites[slot_] = p;
    else
      Remember(slot_, p);
    slot_.clear();
  }
  ++Model().routeId;Model().route.clear();Model().instructions.clear();Model().routeStatus.clear();
  view_.place = p;
  view_.zoom = 15;
  page_ = i18n::Raw(i18n::S::kWeatherDetails,i18n::Locale::kZhCN);
  input_.clear();
  menu_.clear();
  edit_ = false;
  scroll_ = 0;
  Remember(i18n::Raw(i18n::S::kAtlasRecentSearches,i18n::Locale::kZhCN), p);
  Commit();
}
void Panel::FinishGuide() {
  auto title = TrimAscii(input_);
  if (title.empty() || title.size() > 96 ||
      title.find_first_of("\r\n") != title.npos)
    return;
  auto key = std::string(i18n::Raw(i18n::S::kAtlasPanelGuide,i18n::Locale::kZhCN)) + title;
  if (page_ == i18n::Raw(i18n::S::kWeatherDetails,i18n::Locale::kZhCN)) Remember(key, view_.place);
  Model().places[key];
  page_ = key;
  scroll_ = 0;
  input_ = menu_ = "";
  edit_ = false;
  Save();
  OnResize();
  Invalidate();
}
void Panel::Lookup() {
  if (menu_ == "newGuide") return FinishGuide();
  auto q = TrimAscii(input_);
  if (q.empty()) return;
  if (map_) {
    web_key_=HasMapKey();
    double lat = 0, lon = 0;
    if (sscanf_s(q.c_str(), "%lf, %lf", &lat, &lon) == 2 && abs(lat) <= 85 &&
        abs(lon) <= 180) {
      Select({i18n::T(i18n::S::kAtlasPanelCoordinates), q, lat, lon});
      return;
    }
    if (Model().amap && !web_key_) {
      Browse(hwnd(),"https://uri.amap.com/search?keyword="+Encode(q)+"&view=map&src=DesktopWidget");
      return;
    }
    Search(q);
    menu_ = "results";
  } else {
    for (auto& ch : q)
      if (ch >= 'a' && ch <= 'z') ch = char(ch - 'a' + 'A');
    if (q.size() == 6 && q.find_first_not_of("0123456789") == q.npos)
      q += q.front() == '6' ? ".SS" : ".SZ";
    if (q.size() == 5 && q.find_first_not_of("0123456789") == q.npos)
      q = q.substr(1) + ".HK";
    if (q == "DOW") q = "^DJI";
    for (auto& sym : Model().Watch())
      if (q.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789^.-=")!=q.npos &&
          ToLowerAscii(Model().quotes[sym].name).find(ToLowerAscii(q)) != q.npos) {
        q = sym;
        break;
      }
    if (q.size() > 24 ||
        q.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789^.-=") !=
            q.npos) {
      menu_ = "invalid";
      Invalidate();
      return;
    }
    code_ = q;
    period_ = 0;
    Prices(code_, 0, true);
    edit_ = false;
    menu_ = "";
    input_.clear();
  }
  Invalidate();
}
bool Panel::HeaderControl(float x, float y) const {
  for (auto& hit : hits_)
    if (hit.r.Contains(x, y)) return true;
  return false;
}
bool Panel::OnMouseDown(float x, float y, int) {
  for (auto it = hits_.rbegin(); it != hits_.rend(); ++it)
    if (it->r.Contains(x, y)) {
      auto fn = it->fn;
      fn();
      OnResize();
      Invalidate();
      return true;
    }
  if (!menu_.empty() || edit_) {
    menu_ = "";
    edit_ = false;
    Invalidate();
    return true;
  }
  if (!slot_.empty()) return true;
  if (map_ && x > Left(rail_, page_)) {
    drag_ = true;
    x_ = x;
    y_ = y;
    SetCapture(hwnd());
  }
  return true;
}
void Panel::OnMouseMove(float x, float y, bool down) {
  if (map_ && drag_ && down) {
    view_.place = Shift(view_.place, view_.zoom, x_ - x, y_ - y);
    view_.place.website.clear();
    view_.place.phone.clear();
    view_.place.name.clear();
    if (page_==i18n::Raw(i18n::S::kWeatherDetails,i18n::Locale::kZhCN)) {
      page_.clear();
      view_.place=Shift(view_.place,view_.zoom,-145,0);
    }
    view_.place.address = Coords(view_.place);
    x_ = x;
    y_ = y;
    Invalidate();
  } else if (!map_) {
    float next = plot_.Contains(x, y) ? x : -1;
    if (cursor_ != next) {
      cursor_ = next;
      Invalidate();
    }
  }
}
void Panel::OnMouseUp(float, float, int) {
  if (drag_) {
    drag_ = false;
    ReleaseCapture();
    Commit();
  }
}
void Panel::OnMouseWheel(float x, float, int delta) {
  if (!slot_.empty()) return;
  if (map_ && x > Left(rail_, page_)) {
    Change(view_, delta > 0 ? "atlas.plus" : "atlas.minus");
    Commit();
  } else {
    scroll_ = std::clamp(scroll_ + (delta > 0 ? -1 : 1), 0,
                         std::max(0, int(map_ && page_==i18n::Raw(i18n::S::kAtlasPanelDirections,i18n::Locale::kZhCN)? Model().instructions.size():map_ ? Model().places[page_].size()
                                              : Model().Watch().size()) -
                                         1));
    Invalidate();
  }
}
bool Panel::OnKeyDown(UINT k, UINT, UINT) {
  if (k == VK_ESCAPE) {
    menu_ = input_ = slot_ = "";
    edit_ = false;
    Invalidate();
    return true;
  }
  if (k == VK_RETURN && edit_) {
    Lookup();
    return true;
  }
  if (k == VK_BACK && edit_) {
    auto s = Utf8ToUtf16(input_);
    if (!s.empty()) s.pop_back();
    input_ = Utf16ToUtf8(s);
    if (menu_ != "newGuide") menu_.clear();
    Invalidate();
    return true;
  }
  if (k == 'V' && (GetKeyState(VK_CONTROL) & 0x8000) && OpenClipboard(hwnd())) {
    auto mem = GetClipboardData(CF_UNICODETEXT);
    if (auto t = static_cast<wchar_t*>(GlobalLock(mem))) {
      input_ = Utf16ToUtf8(std::wstring(t, wcsnlen(t, 90)));
      GlobalUnlock(mem);
      edit_ = true;
    }
    CloseClipboard();
    Invalidate();
    return true;
  }
  return false;
}
// 按经过时间插值。连续点击从当前宽度反向播放，避免重置地图中心。
void Panel::ExpandRail(bool expanded) {
  if (rail_ == expanded) return;
  rail_ = expanded;
  slide_.Begin(hwnd(), expanded, tokens().motion.toggle_ms);
}
LRESULT Panel::OnMessage(UINT msg, WPARAM w, LPARAM) {
  if (msg == WM_TIMER && w == ui_standard::SidebarMotion::timer) {
    slide_.Tick(hwnd());
    Invalidate();
    return 1;
  }
  if (msg==WM_TIMER && w==71 && map_) { if (!IsIconic(hwnd())) OnResize(); return 1; }
  if (msg == WM_TIMER && w == 71 && !map_) {
    if (!visible() || IsIconic(hwnd())) return 1;
    Prices(code_, period_);
    for (auto& s : Model().Watch()) Prices(s);
    return 1;
  }
  if (msg == WM_CHAR && w >= 32 && w != 127 && input_.size() < 160) {
    input_ += Utf16ToUtf8(std::wstring(1, wchar_t(w)));
    edit_ = true; ExpandRail(true);
    if (menu_ != "newGuide") menu_.clear();
    Invalidate();
    return 1;
  }
  return 0;
}
void Panel::OnPaint(ui::Canvas& c) {
  hits_.clear();
  if (map_)
    Map(c);
  else
    Stocks(c);
}

void Panel::Map(ui::Canvas& c) {
  Paint d(c, theme());
  auto& m = Model();
  const auto r = body_rect();
  float w = r.right, h = r.bottom;
  auto hit = [&](R rect, std::function<void()> fn) {
    hits_.push_back({rect, std::move(fn)});
  };
  const float progress = slide_.Value();
  float left = Left(false, page_) + progress * 216, cx = (w + left) / 2, cy = h / 2;
  c.FillRect(r, {.86f, .91f, .92f, 1});
  if (target_.Get() != c.target() || images_.size() > 96) {
    images_.clear();
    target_ = c.target();
  }
  bool any = false;
  Visit(Center(view_, left), w, h, [&](double x, double y, Image im) {
    if (!im) return;
    auto& bitmap = images_[im->id];
    if (!bitmap) {
      auto props = D2D1::BitmapProperties(D2D1::PixelFormat(
          DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
      if (FAILED(c.target()->CreateBitmap(
              D2D1::SizeU(256, 256), im->bgra.data(), 1024, props, &bitmap)))
        return;
    }
    float a = float(round(x)), b = float(round(y));
    c.DrawBitmap(bitmap.Get(), {a, b, a + 256, b + 256}, "stretch", 1);
    any = true;
  });
  if (page_==i18n::Raw(i18n::S::kAtlasPanelDirections,i18n::Locale::kZhCN) && m.amap && m.route.size()>1) {
    float prevX=0,prevY=0;
    for(size_t i=0;i<m.route.size();++i) {
      auto [dx,dy]=ProjectOffset(view_,m.route[i]);
      float xx=cx+float(dx),yy=cy+float(dy);
      if(i) c.DrawLine(prevX,prevY,xx,yy,blue,5);
      if(!i || i+1==m.route.size()) {
        c.FillCircle(xx,yy,9,white);c.FillCircle(xx,yy,6,i?red:green);
      }
      prevX=xx;prevY=yy;
    }
  }
  auto p = page_==i18n::Raw(i18n::S::kAtlasPanelDirections,i18n::Locale::kZhCN) && m.amap && !m.routeStatus.empty() ? m.routeDestination : view_.place;
  LocalizeSample(p);
  auto coords = Coords(p);
  const bool site = p.website.starts_with("https://") &&
                    p.website.size() < 512 &&
                    p.website.find_first_of(" \t\r\n\\\"") == std::string::npos;
  const bool phone =
      !p.phone.empty() && p.phone.size() <= 32 &&
      p.phone.find_first_not_of("+ 0123456789()-") == std::string::npos;
  auto url = "https://www.openstreetmap.org/?mlat=" + Number(p.lat, 6) +
             "&mlon=" + Number(p.lon, 6) +
             "#map=" + std::to_string(view_.zoom) + "/" + Number(p.lat, 6) +
             "/" + Number(p.lon, 6);
  if (Model().amap) {
    const auto gcj=ProjectForAmap(p);
    url="https://uri.amap.com/marker?position="+Number(gcj.lon,6)+","+Number(gcj.lat,6)+
        "&name="+Encode(p.name)+"&coordinate=gaode&callnative=0";
  }
  if (!any)
    d.text(i18n::T(i18n::S::kAtlasPanelLoadingMapSavedPlacesAre), {left, cy + 50, w, cy + 80},
           13, {.2f, .26f, .3f, 1}, 500, 1);
  if (page_ == i18n::Raw(i18n::S::kWeatherDetails,i18n::Locale::kZhCN)) {
    bool school = p.name.find(i18n::T(i18n::S::kAtlasPanelUniversity)) != p.name.npos;
    C hue = school ? C{.59f, .39f, .28f, 1} : red;
    c.FillCircle(cx, cy - 39, 35, {0, 0, 0, .12f});
    for (int i = 1; i < 18; ++i) c.FillCircle(cx, cy - i - 6, i * .78f, white);
    c.FillCircle(cx, cy - 44, 34, white);
    c.FillCircle(cx, cy - 44, 29, hue);
    d.icon(school ? 0xE7BE : 0xE707, {cx - 28, cy - 72, cx + 28, cy - 16},
           white, 26);
    c.FillCircle(cx, cy, 6, white);
    c.FillCircle(cx, cy, 3, hue);
    c.FillRoundRect({cx - 88, cy + 7, cx + 88, cy + 28}, 10, {1, 1, 1, .85f});
    d.text(p.name, {cx - 84, cy + 7, cx + 84, cy + 28}, 12, {.12f, .1f, .1f, 1},
           700, 1);
    hit({cx - 40, cy - 80, cx + 40, cy + 26}, [this, p] { Select(p); });
  }
  float x = w - 45;
  R tool{x, 54, x + 36, 126};
  d.pill(tool);
  d.pill(tool.Offset(0, 82));
  d.icon(0xE8FD, {x, 54, x + 36, 90}, d.ink);
  d.icon(0xE80F, {x, 90, x + 36, 126}, blue);
  d.icon(0xE710, {x, 136, x + 36, 172}, d.ink, 13);
  d.icon(0xE738, {x, 172, x + 36, 208}, d.ink, 13);
  for (int i = 0; i < 4; i++) {
    float y = 54 + i * 36.f + (i >= 2 ? 10 : 0);
    hit({x, y, x + 36, y + 36}, [this, i] {
      if (i == 0) {
        menu_ = menu_ == "layers" ? "" : "layers";
        return;
      }
      if (i == 1) {
        auto& fav = Model().favorites;
        if (fav.contains(i18n::Raw(i18n::S::kAtlasHome,i18n::Locale::kZhCN)))
          Select(fav[i18n::Raw(i18n::S::kAtlasHome,i18n::Locale::kZhCN)]);
        else {
          page_ = i18n::Raw(i18n::S::kAtlasPanelPinned,i18n::Locale::kZhCN);
          slot_ = i18n::Raw(i18n::S::kAtlasHome,i18n::Locale::kZhCN);
          menu_ = "add";
          edit_ = true; ExpandRail(true);
        }
        return;
      }
      Change(view_, i == 2 ? "atlas.plus" : "atlas.minus");
      Commit();
    });
  }
  d.pill({x, 218, x + 36, 254});
  d.text(i18n::T(i18n::S::kAtlasPanelN), {x, 220, x + 36, 254}, 12, d.ink, 700, 1);
  for (int i = 0; i < 24; i++) {
    float a = i * .261799f;
    c.FillCircle(x + 18 + 14 * sin(a), 236 - 14 * cos(a), i ? 1.f : 2.f,
                 i ? d.line : red);
  }
  double meter =
      156543.0339 * cos(p.lat * std::numbers::pi / 180) / (1 << view_.zoom);
  double step = pow(10., floor(log10(meter * 118)));
  if (step * 5 < 118 * meter)
    step *= 5;
  else if (step * 2 < 118 * meter)
    step *= 2;
  float length = float(step / meter);
  c.FillRoundRect({cx - length / 2 - 11, 6, cx + length / 2 + 42, 32}, 10,
                  {1, 1, 1, .8f});
  d.text("0             " + Number(step >= 1000 ? step / 1000 : step, 0) +
             (step >= 1000 ? i18n::T(i18n::S::kAtlasPanelKm) : i18n::T(i18n::S::kAtlasPanelM)),
         {cx - length / 2 - 2, 6, cx + length / 2 + 41, 23}, 10,
         {.17f, .18f, .2f, 1});
  c.FillRect({cx - length / 2, 23, cx + length / 2, 27}, {.2f, .2f, .2f, 1});
  c.FillRect({cx, 24, cx + length / 2 - 1, 26}, white);
  const char* credit[] = {
      "© OpenStreetMap contributors", "© CARTO · OpenStreetMap",
      "© MeMoMaps · OpenStreetMap", "© Esri · World Imagery"};
  R cr{w - 187, h - 26, w - 9, h - 6};
  c.FillRoundRect(cr, 8, {1, 1, 1, .9f});
  d.text(Model().amap?i18n::T(i18n::S::kAtlasCardsAmap):credit[view_.mode], cr, 10, {.2f, .22f, .25f, 1}, 500, 1);
  hit(cr,
      [this] { Browse(hwnd(), Model().amap?"https://www.amap.com/":"https://www.openstreetmap.org/copyright"); });
  auto row = [&](Place item, R box, int i) {
    C colors[] = {blue, green, {.93f, .36f, .62f, 1}, {.97f, .53f, .05f, 1}};
    const bool school = item.name.find(i18n::T(i18n::S::kAtlasPanelUniversity)) != item.name.npos;
    c.FillCircle(box.left + 15, box.Center().y, 12,
                 school ? C{.59f, .39f, .28f, 1} : colors[i % 4]);
    d.icon(
        school ? 0xE7BE : 0xE81D,
        {box.left + 3, box.Center().y - 12, box.left + 27, box.Center().y + 12},
        white, 13);
    d.text(item.name,
           {box.left + 33, box.Center().y - 16, box.right, box.Center().y + 1},
           13, d.ink, 650);
    d.text(item.address,
           {box.left + 33, box.Center().y, box.right, box.Center().y + 16}, 10,
           d.dim);
    hit(box, [this, item] { Select(item); });
  };
  if (progress > .01f) {
    const auto previous_hits = hits_.size();
    const R rail{8, 8, 8 + progress * 200, h - 8};
    PaintRail(c, rail, d.dark);
    c.PushRoundClip(rail, std::min(16.f,rail.Width()/2));
    R search{20, 46, 196, 82};
    c.FillRoundRect(search, 18, d.soft);
    d.icon(0xE721, {22, 46, 53, 82}, d.dim, 13);
    if (edit_ && menu_ != "add") c.StrokeRoundRect(search, 18, blue, 2);
    d.text(input_.empty() ? (edit_ ? i18n::T(i18n::S::kAtlasPanelPressEnterToConfirm) : i18n::T(m.amap && !web_key_?i18n::S::kSearchWeb:i18n::S::kAtlasPanelSearchMaps)) : input_,
           {52, 46, 177, 82}, 13, d.dim);
    hit(search, [this] {
      edit_ = true;
      menu_ = "";
    });
    if (!input_.empty()) {
      d.icon(0xE711, {166, 46, 196, 82}, d.ink, 11);
      hit({166, 46, 196, 82}, [this] {
        input_.clear();
        menu_.clear();
      });
    }
    d.text(i18n::T(i18n::S::kPlacesHeading), {24, 98, 180, 119}, 11, d.dim, 650);
    const char* names[] = {i18n::Raw(i18n::S::kAtlasPanelPinned,i18n::Locale::kZhCN), i18n::Raw(i18n::S::kAtlasPanelSavedPlaces,i18n::Locale::kZhCN), i18n::Raw(i18n::S::kAtlasPanelGuides,i18n::Locale::kZhCN), i18n::Raw(i18n::S::kAtlasPanelDirections,i18n::Locale::kZhCN)};
    int icons[] = {0xE718, 0xE81D, 0xE736, 0xE8AB};
    for (int i = 0; i < 4; i++) {
      float y = 124 + i * 32.f;
      std::string key = names[i];
      bool sel = page_ == key;
      if (sel) c.FillRoundRect({16, y, 200, y + 32}, 8, blue);
      d.icon(icons[i], {20, y, 52, y + 32}, sel ? white : blue, 17);
      d.text(MapLabel(key), {55, y, 197, y + 32}, 13, sel ? white : d.ink, 600);
      hit({16, y, 200, y + 32}, [this, key] {
        page_ = key;
        menu_ = slot_ = input_ = "";
        scroll_ = 0;
        edit_ = false;
      });
    }
    d.text(i18n::T(i18n::S::kAtlasRecentSearches), {24, 262, 188, 284}, 11, d.dim, 650);
    float y = 288;
    int i = 0;
    for (auto& item : m.places[i18n::Raw(i18n::S::kAtlasRecentSearches,i18n::Locale::kZhCN)]) {
      if (y > h - 93) break;
      row(item, {20, y, 193, y + 34}, i++);
      y += 34;
    }
    if (i) {
      d.text(i18n::T(i18n::S::kAtlasPanelClearRecentSearches), {24, y, 190, y + 28}, 11, blue);
      hit({20, y, 190, y + 28}, [] {
        Model().places[i18n::Raw(i18n::S::kAtlasRecentSearches,i18n::Locale::kZhCN)].clear();
        Save();
      });
    } else
      d.text(i18n::T(i18n::S::kAtlasPanelSearchOrEnterLatitudeLongitude), {24, y, 200, y + 26}, 11, d.dim);
    d.text(i18n::T(i18n::S::kAtlasPanelTermsAndConditions), {24, h - 41, 186, h - 13}, 10, d.dim);
    hit({20, h - 41, 186, h - 13},
        [this] { Browse(hwnd(), Model().amap?"https://www.amap.com/":"https://www.openstreetmap.org/copyright"); });
    c.PopRoundClip();
    if (progress < 1) hits_.resize(previous_hits);
  }
  const float toggle_x = 94 + 73 * progress;
  R toggle{toggle_x, 10, toggle_x + 38, 44};
  if (progress<1) c.FillRoundRect(toggle,16,ui::WithAlpha(theme().palette.card,1-progress));
  SidebarIcon(c, toggle, d.ink);
  hit(toggle, [this] {
    ExpandRail(!rail_);
    menu_ = "";
  });
  auto route = [this, p] {
    if (Model().amap) {
      if (!HasMapKey()) {
        auto coords=[](Place point) {
          auto g=ProjectForAmap(point);
          return Number(g.lon,6)+","+Number(g.lat,6);
        };
        auto origin=Ask(hwnd(),i18n::TW(i18n::S::kRouteWeb),i18n::TW(i18n::S::kRouteCoords));
        if(origin.empty()) return;
        Place from;
        if(sscanf_s(origin.c_str(),"%lf, %lf",&from.lat,&from.lon)!=2 ||
           !(abs(from.lat)<=85 && abs(from.lon)<=180)) {
          Browse(hwnd(),"https://uri.amap.com/search?keyword="+Encode(origin)+"&view=map&src=DesktopWidget");
          return;
        }
        Browse(hwnd(),"https://uri.amap.com/navigation?from="+coords(from)+"&to="+coords(p)+
            "&mode=car&coordinate=gaode&src=DesktopWidget");
        return;
      }
      auto start=Ask(hwnd(),i18n::TW(i18n::S::kAtlasPanelDrivingDirections),i18n::TW(i18n::S::kAtlasPanelStartNameOrLatitudeLongitude));
      if(start.empty()) return;
      page_=i18n::Raw(i18n::S::kAtlasPanelDirections,i18n::Locale::kZhCN);menu_.clear();scroll_=0;fitting_=true;
      PlanRoute(start,p);Invalidate();return;
    }
    Browse(hwnd(), "https://www.google.com/maps/dir/?api=1&destination=" +
                       Number(p.lat, 6) + "," + Number(p.lon, 6));
  };
  if (!page_.empty()) {
    float a = left - 277, b = left - 9;
    d.sheet({a - 7, 8, b, h - 8});
    if (!d.dark) {
      c.PushRoundClip({a - 7, 8, b, h - 8}, 18);
      for (int j = 0; j < 50; ++j) {
        float t = j / 50.f;
        c.FillRect(
            {a - 7, h * t, b, h * (t + .021f)},
            ui::WithAlpha({1, .966f, .91f, 1}, .69f * std::sin(3.14159f * t)));
      }
      c.PopRoundClip();
    }
    R close{b - 41, 16, b - 9, 48};
    CloseButton(c, close, d.soft, d.ink);
    hit(close, [this] {
      page_ = menu_ = slot_ = "";
      scroll_ = 0;
    });
    if (page_ == i18n::Raw(i18n::S::kWeatherDetails,i18n::Locale::kZhCN)) {
      d.icon(0xE72D, {a, 13, a + 36, 49}, d.ink);
      hit({a, 13, a + 36, 49}, [this, url] {
        Copy(hwnd(), url);
        menu_ = "copied";
      });
      d.text(p.name, {a + 8, 54, b - 14, 82}, 22, d.ink, 700, 1);
      d.text(p.name.find(i18n::T(i18n::S::kAtlasPanelUniversity)) != p.name.npos ? i18n::T(i18n::S::kAtlasPanelUniversity2) : i18n::T(i18n::S::kPlacesHeading),
             {a, 82, b, 100}, 10, d.dim, 500, 1);
      const char* labels[] = {i18n::T(i18n::S::kAtlasPanelDirections), phone ? i18n::T(i18n::S::kAtlasPanelCall) : i18n::T(i18n::S::kAtlasPanelCopyCoordinates),
                              m.amap?i18n::T(i18n::S::kAtlasPanelCopyLink):site ? i18n::T(i18n::S::kAtlasPanelWebsite) : i18n::T(i18n::S::kAtlasPanelWebMap)};
      int icons[] = {0xE8AB, phone ? 0xE717 : 0xE8C8, 0xE774};
      for (int i = 0; i < 3; i++) {
        float l = a + 8 + 86.f * i;
        R box{l, 115, l + 78, 161};
        c.FillRoundRect(box, 16, i ? ui::WithAlpha(blue, .11f) : blue);
        d.icon(icons[i], {l, 119, l + 78, 140}, i ? blue : white, 13);
        d.text(labels[i], {l, 140, l + 78, 158}, 10, i ? blue : white, 650, 1);
        hit(box, [this, i, route, coords, url, p, site, phone] {
          if (!i)
            route();
          else if (i == 1 && phone)
            Browse(hwnd(), "tel:" + p.phone);
          else if (i == 1) {
            Copy(hwnd(), coords);
            menu_ = "copied";
          } else if(Model().amap) Copy(hwnd(),url);
          else Browse(hwnd(), site ? p.website : url);
        });
      }
      d.text(i18n::T(i18n::S::kAtlasPanelDetails), {a + 12, 183, b, 218}, 16, d.ink, 700);
      d.text(phone ? i18n::T(i18n::S::kAtlasPanelPhone) : i18n::T(i18n::S::kAtlasPanelCoordinates2), {a + 12, 218, a + 50, 252}, 12, d.dim);
      hit({a + 52, 218, b - 14, 252}, [this, p, phone, coords] {
        Copy(hwnd(), phone ? p.phone : coords);
        menu_ = "copied";
      });
      d.text(phone ? p.phone : coords, {a + 52, 218, b - 12, 252}, 13, blue);
      c.DrawLine(a + 12, 255, b - 14, 255, d.line, 1);
      d.text(i18n::T(i18n::S::kAtlasPanelAddress), {a + 12, 264, a + 50, 299}, 12, d.dim);
      d.text(p.address, {a + 52, 261, b - 14, 342}, 13, d.ink, 500, 0, true);
      bool pin = std::ranges::any_of(m.places[i18n::Raw(i18n::S::kAtlasPanelPinned,i18n::Locale::kZhCN)],
                                     [&](auto& item) { return Same(item, p); });
      R btn{a + 8, 357, b - 16, 393};
      c.FillRoundRect(btn, 18, ui::WithAlpha(blue, .09f));
      d.icon(0xE718, {a + 12, 357, a + 50, 393}, blue);
      d.text(pin ? i18n::T(i18n::S::kAtlasPanelUnpin) : i18n::T(i18n::S::kAtlasPanelPin), btn, 13, blue, 650, 1);
      hit(btn, [p] { Remember(i18n::Raw(i18n::S::kAtlasPanelPinned,i18n::Locale::kZhCN), p, true); });
      if (menu_ == "copied")
        d.text(i18n::T(i18n::S::kAtlasPanelCopied), {a, 400, b, 428}, 12, blue, 600, 1);
    } else {
      d.text(MapLabel(page_), {a + 7, 16, b - 46, 52}, 22, d.ink, 700);
      float y = 61;
      if (page_ == i18n::Raw(i18n::S::kAtlasPanelPinned,i18n::Locale::kZhCN))
        for (std::string key : {i18n::Raw(i18n::S::kAtlasHome,i18n::Locale::kZhCN), i18n::Raw(i18n::S::kAtlasPanelWork,i18n::Locale::kZhCN)}) {
          R box{a + 6, y, b - 12, y + 48};
          c.FillRoundRect(box, 10, d.soft);
          auto item = m.favorites.contains(key) ? m.favorites[key] : Place{};
          row({MapLabel(key), item.name.empty() ? i18n::T(i18n::S::kCommonAdd) : item.name, item.lat, item.lon},
              box, 0);
          hit(box, [this, key, item] {
            if (!item.name.empty() && menu_ != "edit")
              Select(item);
            else {
              slot_ = key;
              menu_ = "add";
              edit_ = true;
              input_.clear();
            }
          });
          y += 49;
        }
      if (page_ == i18n::Raw(i18n::S::kAtlasPanelDirections,i18n::Locale::kZhCN)) {
        d.text(i18n::T(i18n::S::kAtlasPanelDestination), {a + 12, y, b, y + 31}, 12, d.dim);
        row(p, {a + 6, y + 36, b - 10, y + 84}, 0);
        d.text(m.amap?i18n::T(web_key_?i18n::S::kAtlasPanelChooseStartDrive:i18n::S::kRouteWeb):i18n::T(i18n::S::kAtlasPanelDirectionsInGoogleMaps), {a + 6, y + 106, b - 10, y + 148},
               13, blue, 600, 1);
        hit({a + 6, y + 106, b - 10, y + 148}, route);
        if(m.amap) {
          d.text(m.routeStatus,{a+10,y+154,b-8,y+188},12,blue,600);
          for(int j=scroll_;j<int(m.instructions.size()) && y<h-220;++j) {
            d.text(std::to_string(j+1)+"  "+m.instructions[j],{a+10,y+190,b-9,y+227},12,d.ink);
            y+=38;
          }
        }
      } else if (page_ == i18n::Raw(i18n::S::kAtlasPanelGuides,i18n::Locale::kZhCN)) {
        for (auto& [key, items] : m.places)
          if (key.starts_with(i18n::Raw(i18n::S::kAtlasPanelGuide,i18n::Locale::kZhCN))) {
            R box{a + 7, y, b - 12, y + 46};
            c.FillRoundRect(box, 10, d.soft);
            d.text(key.substr(std::string(i18n::Raw(i18n::S::kAtlasPanelGuide,i18n::Locale::kZhCN)).size()) + "   " +
                       std::to_string(items.size()),
                   box.Inset(8), 13, d.ink, 650);
            hit(box, [this, key] {
              page_ = key;
              scroll_ = 0;
            });
            y += 49;
          }
        if (y == 61)
          d.text(i18n::T(i18n::S::kAtlasPanelCreateAGuideForPlaces), {a, y + 76, b, y + 121}, 13, d.dim,
                 500, 1);
      } else {
        auto& items = m.places[page_];
        for (int i = scroll_; i < int(items.size()) && y < h - 102; ++i) {
          R box{a + 7, y, b - 12, y + 46};
          c.FillRoundRect(box, 10, d.soft);
          row(items[i], box, i);
          if (menu_ == "edit") {
            R remove{b - 51, y, b - 12, y + 46};
            d.icon(0xE74D, remove, red);
            hit(remove, [this, i] {
              auto& v = Model().places[page_];
              if (i < int(v.size())) v.erase(v.begin() + i);
              scroll_ = 0;
              Save();
            });
          }
          y += 48;
        }
        if (items.empty())
          d.text(i18n::T(i18n::S::kAtlasPanelTapBelowToAddA), {a, y + 70, b, y + 105}, 13, d.dim,
                 500, 1);
      }
    }
    if (page_ != i18n::Raw(i18n::S::kAtlasPanelDirections,i18n::Locale::kZhCN)) {
      float mid = (a + b) / 2;
      R strip{mid - 56, h - 54, mid + 56, h - 18};
      c.FillRoundRect(strip, 18, d.soft);
      bool detail = page_ == i18n::Raw(i18n::S::kWeatherDetails,i18n::Locale::kZhCN);
      for (int i = 0; i < 3; i++) {
        R btn{mid - 54 + i * 36.f, h - 54, mid - 18 + i * 36.f, h - 18};
        if (i == 1 && !detail && page_ == i18n::Raw(i18n::S::kAtlasPanelGuides,i18n::Locale::kZhCN)) continue;
        int glyph = i == 0    ? 0xE710
                    : i == 2  ? 0xE712
                    : !detail ? (menu_ == "edit" ? 0xE73E : 0xE70F)
                              : 0xE734;
        if (detail && i == 1 &&
            std::ranges::any_of(m.places[i18n::Raw(i18n::S::kAtlasPanelSavedPlaces,i18n::Locale::kZhCN)],
                                [&](auto& item) { return Same(item, p); }))
          glyph = 0xE735;
        d.icon(glyph, btn, d.ink);
        hit(btn, [this, i, detail, p] {
          if (i == 2) {
            menu_ = menu_ == "more" ? "" : "more";
            return;
          }
          if (detail) {
            if (i)
              Remember(i18n::Raw(i18n::S::kAtlasPanelSavedPlaces,i18n::Locale::kZhCN), p, true);
            else
              menu_ = "guide";
            return;
          }
          if (i == 1) {
            menu_ = menu_ == "edit" ? "" : "edit";
            return;
          }
          if (page_ == i18n::Raw(i18n::S::kAtlasPanelGuides,i18n::Locale::kZhCN)) {
            menu_ = "newGuide";
            edit_ = true;
            input_.clear();
          } else {
            menu_ = "add";
            slot_ = page_;
            input_.clear();
            edit_ = true;
          }
        });
      }
      if (menu_ == "more" || menu_ == "guide") {
        std::vector<std::string> names;
        if (menu_ == "more")
          names = {i18n::T(i18n::S::kAtlasPanelDirections), i18n::T(i18n::S::kAtlasPanelAddToSavedPlaces), i18n::T(i18n::S::kAtlasPanelAddToGuide), i18n::T(i18n::S::kAtlasPanelCopyLink),
                   i18n::T(i18n::S::kAtlasPanelCopyCoordinates)};
        else {
          names = {i18n::T(i18n::S::kAtlasPanelNewGuide)};
          for (auto& [k, v] : m.places)
            if (k.starts_with(i18n::Raw(i18n::S::kAtlasPanelGuide,i18n::Locale::kZhCN))) names.push_back(k);
        }
        float y = h - 66 - 32 * float(names.size());
        d.sheet({mid - 103, y - 6, mid + 103, h - 60});
        for (auto key : names) {
          R box{mid - 94, y, mid + 94, y + 32};
          d.text(MapLabel(key), box, 13, d.ink);
          hit(box, [this, key, p, route, url, coords] {
            menu_ = "";
            if (key == i18n::T(i18n::S::kAtlasPanelDirections))
              route();
            else if (key == i18n::T(i18n::S::kAtlasPanelAddToSavedPlaces))
              Remember(i18n::Raw(i18n::S::kAtlasPanelSavedPlaces,i18n::Locale::kZhCN), p);
            else if (key == i18n::T(i18n::S::kAtlasPanelAddToGuide))
              menu_ = "guide";
            else if (key.starts_with(i18n::T(i18n::S::kAtlasPanelCopy))) {
              Copy(hwnd(), key == i18n::T(i18n::S::kAtlasPanelCopyLink) ? url : coords);
              menu_ = "copied";
            } else {
              if (key == i18n::T(i18n::S::kAtlasPanelNewGuide)) {
                menu_ = "newGuide";
                edit_ = true;
                input_.clear();
              } else
                Remember(key, p);
            }
          });
          y += 32;
        }
      }
    }
  }
  if (menu_ == "layers") {
    const float start=w-(m.amap?228.f:380.f);
    d.sheet({start, 48, w - 55, 206});
    d.text(i18n::T(i18n::S::kAtlasPanelMapMode), {start, 56, w - 55, 85}, 16, d.ink, 700, 1);
    const char* titles[] = {i18n::T(i18n::S::kAtlasPanelExplore), i18n::T(i18n::S::kAtlasPanelDriving), i18n::T(i18n::S::kAtlasPanelTransit), i18n::T(i18n::S::kAtlasPanelSatellite)};
    for (int i = 0; i < 4; i++) {
      if (m.amap && i!=0 && i!=3) continue;
      float l = start+12+(m.amap && i==3?1:i)*76.f;
      R tile{l, 94, l + 64, 158};
      c.PushRoundClip(tile, 14);
      c.FillRect(tile, i == 3 ? C{.32f, .38f, .25f, 1} : C{.91f, .9f, .85f, 1});
      for (int j = 0; j < 4; j++)
        c.DrawLine(l + j * 21.f, 94, l + j * 21.f + 7, 158, white, 3);
      c.DrawLine(l, 101, l + 64, 150, white, 13);
      c.DrawLine(l, 101, l + 64, 150, i == 1 ? red : i == 2 ? blue : d.dim, 6);
      c.DrawLine(l + 20, 158, l + 52, 94, green, 2);
      c.PopRoundClip();
      if ((m.amap && view_.mode!=3?0:view_.mode) == i) c.StrokeRoundRect(tile, 14, blue, 3);
      d.text(titles[i], {l, 162, l + 64, 187}, 11, d.ink, 600, 1);
      hit({l, 91, l + 64, 189}, [this, i] {
        view_.mode = i;
        menu_ = "";
        Commit();
      });
    }
  }
  if (menu_ == "newGuide") {
    hits_.clear();
    c.FillRect(r, {0, 0, 0, .24f});
    float a = w / 2 - 310, t = std::max(24.f, (h - 680) / 2), b = a + 620;
    R sheet{a, t, b, h - t};
    d.sheet(sheet, 28);
    hit(sheet, [] {});
    R close{a + 10, t + 10, a + 46, t + 46}, ok{b - 46, t + 10, b - 10, t + 46};
    CloseButton(c, close, d.soft, d.ink);
    d.pill(ok);
    d.icon(0xE73E, ok, input_.empty() ? d.dim : blue);
    hit(close, [this] {
      menu_ = input_ = "";
      edit_ = false;
    });
    hit(ok, [this] { FinishGuide(); });
    d.text(i18n::T(i18n::S::kAtlasPanelNewGuide), {a + 52, t + 8, b - 52, t + 48}, 16, d.ink, 700, 1);
    R book{a + 16, t + 62, a + 88, t + 134};
    c.FillRoundRect(book, 22, d.dim);
    d.icon(0xE736, book, white, 34);
    d.text(input_.empty() ? i18n::T(i18n::S::kAtlasPanelListName) : input_ + "│",
           {a + 102, t + 62, b - 24, t + 134}, 16,
           input_.empty() ? d.dim : d.ink, 600);
  }
  if (!slot_.empty() || menu_ == "results") {
    bool add = !slot_.empty();
    float a = add ? w / 2 - 173 : 22, y = add ? h / 2 - 250 : 87,
          b = a + (add ? 346 : 290);
    if (add) {
      c.FillRect(r, {0, 0, 0, .25f});
      hits_.clear();
      hit(r, [this] {
        slot_ = menu_ = input_ = "";
        edit_ = false;
      });
    }
    auto items = menu_ == "results" ? m.results : m.places[i18n::Raw(i18n::S::kAtlasRecentSearches,i18n::Locale::kZhCN)];
    float end = add ? y + 500 : y + std::max(1, int(items.size())) * 47 + 26;
    d.sheet({a, y, b, end}, 22);
    hit({a, y, b, end}, [] {});
    if (add) {
      d.text(i18n::T(i18n::S::kAtlasPanelAddTo) + MapLabel(slot_), {a, y + 6, b, y + 46}, 16, d.ink, 650, 1);
      c.StrokeRoundRect({a + 17, y + 55, b - 17, y + 91}, 18, blue, 2);
      d.text(input_.empty() ? i18n::T(i18n::S::kAtlasPanelSearchPlacesAndPressEnter) : input_ + "│",
             {a + 33, y + 55, b - 28, y + 91}, 13, d.ink);
      c.FillRoundRect({b - 74, end - 42, b - 18, end - 16}, 6, blue);
      d.text(i18n::T(i18n::S::kAtlasPanelDone), {b - 74, end - 42, b - 18, end - 16}, 13, white, 600, 1);
      hit({b - 85, end - 44, b - 12, end - 9}, [this] {
        menu_ = slot_ = input_ = "";
        edit_ = false;
      });
      y += 95;
    }
    if (items.empty())
      d.text(menu_ == "results" ? m.status : i18n::T(i18n::S::kAtlasPanelNameOrCoordinates),
             {a, y + 10, b, y + 50}, 13, d.dim, 500, 1);
    int i = 0;
    for (auto item : items) {
      if (y > end - (add ? 91 : 48)) break;
      if (add) d.icon(0xE710, {b - 46, y + 9, b - 12, y + 54}, blue);
      row(item, {a + 15, y + 9, b - (add ? 48.f : 13.f), y + 54}, i++);
      if (add)
        hit({b - 48, y + 9, b - 8, y + 54}, [this, item] { Select(item); });
      y += 47;
    }
  }
}

void Panel::Stocks(ui::Canvas& c) {
  Paint d(c, theme());
  auto& m = Model();
  auto& list = m.Watch();
  float w = body_rect().right, h = body_rect().bottom,
        side = std::min(338.f, w * .333f), a = side + 40, b = w - 38;
  auto hit = [&](R box, std::function<void()> fn) {
    hits_.push_back({box, std::move(fn)});
  };
  c.FillRect(body_rect(), d.bg);
  PaintRail(c, {8, 8, side, h - 8}, d.dark);
  R menu{side - 45, 14, side - 5, 41};
  c.FillRoundRect(menu, 14, d.soft);
  d.icon(0xE712, menu, d.ink);
  hit(menu, [this] { menu_ = menu_.empty() ? "watch" : ""; });
  R search{18, 53, side - 10, 89};
  c.FillRoundRect(search, 18, d.soft);
  d.icon(0xE721, {22, 53, 54, 89}, d.dim, 14);
  if (edit_) c.StrokeRoundRect(search, 18, blue, 2);
  d.text(input_.empty() ? i18n::T(i18n::S::kAtlasPanelEnterASymbol) : input_ + "│",
         {54, 53, side - 16, 89}, 13, d.dim);
  hit(search, [this] {
    edit_ = true;
    menu_ = "";
  });
  d.text(m.list==i18n::Raw(i18n::S::kAtlasWatchlist,i18n::Locale::kZhCN)?i18n::T(i18n::S::kAtlasWatchlist):m.list, {28, 91, side - 25, 120}, 12, d.dim, 650);
  c.PushClip({14, 120, side - 3, h - 43});
  for (int i = scroll_; i < int(list.size()); i++) {
    auto code = list[i];
    auto& q = m.quotes[code];
    float y = 120 + (i - scroll_) * 61.f;
    if (y >= h - 43) break;
    R box{19, y, side - 10, y + 59};
    if (code == code_) {
      c.FillRoundRect(box, 12, ui::WithAlpha(d.ink, .105f));
      c.StrokeRoundRect(box, 12, blue, 2);
    } else
      c.DrawLine(28, y + 60, side - 20, y + 60, d.line, 1);
    float x = side - 105;
    d.text(Name(code), {34, y + 6, x - 59, y + 32}, 14, d.ink, 700);
    d.text(q.stale ? i18n::T(i18n::S::kAtlasPanelUnavailableStale) : q.name,
           {34, y + 28, x - 55, y + 52}, 11, d.dim);
    C color = q.price > q.base ? red : green;
    Graph(c, {x - 50, y + 17, x + 3, y + 42}, q, color, true);
    d.text(q.price ? Number(q.price) : "—", {x + 6, y + 6, side - 24, y + 31},
           14, d.ink, 700, 2);
    if (q.price) {
      R badge{x + 17, y + 30, side - 24, y + 49};
      c.FillRoundRect(badge, 4, color);
      d.text(percent_ ? Number((q.price / q.base - 1) * 100, 2, true) + "%"
                      : Number(q.price - q.base, 2, true),
             badge, 12, white, 700, 1);
    }
    box.bottom = std::min(box.bottom, h - 43);
    hit(box, [this, code] {
      code_ = code;
      Prices(code_, period_);
      Commit();
    });
    if (menu_ == "edit") {
      R remove{20, y + 11, 50, y + 45};
      c.FillRoundRect(remove, 15, red);
      d.icon(0xE738, remove, white);
      hit(remove, [this, code] {
        std::erase(Model().Watch(), code);
        scroll_ = 0;
        Save();
      });
    }
  }
  c.PopClip();
  d.text("Yahoo Finance", {28, h - 41, side - 119, h - 12}, 11, d.dim, 700);
  d.text(i18n::T(i18n::S::kAtlasPanelQuotesMayBeDelayed), {side - 111, h - 41, side - 19, h - 12}, 11, d.dim,
         600, 2);
  auto& q = m.quotes[period_ ? code_ + ":" + std::to_string(period_) : code_];
  const auto& today = m.quotes[code_];
  const auto& latest = today.price ? today : q;
  C trend = q.price > q.base ? red : green;
  R tools{w - 163, 9, w - 9, 45};
  d.pill(tools);
  bool followed = std::find(list.begin(), list.end(), code_) != list.end();
  for (int i = 0; i < 4; i++) {
    R btn{w - 160 + 38.f * i, 9, w - 122 + 38.f * i, 45};
    d.icon(i == 0   ? (followed ? 0xE735 : 0xE734)
           : i == 1 ? 0xE72C
           : i == 2 ? 0xE72D
                    : 0xE712,
           btn, i == 0 && followed ? blue : d.ink);
    hit(btn, [this, i, followed] {
      if (i == 0) {
        auto& v = Model().Watch();
        if (followed)
          std::erase(v, code_);
        else if (v.size() < 60 && Model().quotes[code_].price)
          v.insert(v.begin(), code_);
        else
          return;
        scroll_ = 0;
        Commit();
      } else if (i == 1) {
        Prices(code_, 0, true);
        if (period_) Prices(code_, period_, true);
      } else if (i == 2) {
        Copy(hwnd(), "https://finance.yahoo.com/quote/" + Encode(code_));
        menu_ = "copied";
      } else
        menu_ = menu_ == "stock" ? "" : "stock";
    });
  }
  const auto name = Name(code_);
  float titleWidth = std::min((b - a) * .46f, 21.f * float(name.size()) + 13);
  d.text(name, {a, 57, a + titleWidth, 101}, 32, d.ink, 750);
  d.text(q.name, {a + titleWidth, 65, b - 147, 103}, 16, d.dim, 600);
  d.text(q.currency + "   ·   " + (q.stale ? i18n::T(i18n::S::kAtlasPanelUpdateFailed) : "") + q.date +
             i18n::T(i18n::S::kAtlasPanelLocalTime),
         {a, 99, b, 127}, 12, d.dim);
  if (q.price) {
    d.text(Number(q.price), {b - 156, 56, b - 66, 90}, 14, d.ink, 700, 2);
    d.text(Number(q.price - q.base, 2, true), {b - 70, 56, b, 90}, 12, trend,
           700, 2);
    d.text(Number((q.price / q.base - 1) * 100, 2, true) + "%",
           {b - 100, 83, b, 104}, 12, trend, 600, 2);
  }
  c.DrawLine(a, 132, b, 132, d.line, 1);
  const char* labels[] = {i18n::T(i18n::S::kAtlasPanel1D), i18n::T(i18n::S::kAtlasPanel1W), i18n::T(i18n::S::kAtlasPanel1M), i18n::T(i18n::S::kAtlasPanel3M), i18n::T(i18n::S::kAtlasPanel6M), i18n::T(i18n::S::kAtlasPanelYtd),
                          i18n::T(i18n::S::kAtlasPanel1Y), i18n::T(i18n::S::kAtlasPanel2Y), i18n::T(i18n::S::kAtlasPanel5Y),   i18n::T(i18n::S::kAtlasPanel10Y),  i18n::T(i18n::S::kTodoAll)};
  float unit = (b - a) / 11.65f, l = a;
  for (int i = 0; i < 11; i++) {
    float width = i == 5 ? 1.65f * unit : unit;
    R btn{l, 138, l + width, 170};
    if (period_ == i) c.FillRoundRect(btn.Inset(1), 16, d.soft);
    d.text(labels[i], btn, unit < 45 ? 11.f : 13.f, d.ink, 650, 1);
    hit(btn, [this, i] {
      period_ = i;
      Prices(code_, i);
    });
    l += width;
  }
  plot_ = {a, 177, b - 58, h - 212};
  if (q.prices.empty()) {
    d.text(q.stale ? i18n::T(i18n::S::kAtlasPanelNoQuotesCheckTheSymbol) : i18n::T(i18n::S::kAtlasPanelFetchingQuotes), plot_,
           16, d.dim, 600, 1);
  } else {
    auto [lo, hi] = std::minmax_element(q.prices.begin(), q.prices.end());
    for (int i = 0; i < 5; i++) {
      float y = plot_.top + plot_.Height() * i / 4;
      c.DrawLine(a, y, b, y, d.line, 1);
      d.text(Number(*hi - (*hi - *lo) * i / 4, *hi > 10000 ? 0 : 2),
             {plot_.right + 2, y - 3, b + 9, y + 19}, 12, d.ink, 600, 2);
    }
    auto n = q.prices.size() - 1;
    for (int i = 0; i < 7; i++) {
      float x = a + plot_.Width() * i / 6;
      c.DrawLine(x, plot_.top, x, plot_.bottom, d.line, 1);
      d.text(q.times[n * i / 6],
             {x - 21, plot_.bottom, x + 21, plot_.bottom + 21}, 11, d.dim, 600,
             1);
    }
    Graph(c, plot_.Inset(2), q, trend, true);
    auto maxV =
        std::max(1., *std::max_element(q.volumes.begin(), q.volumes.end()));
    for (size_t i = 0; i <= n; i++) {
      float dx = plot_.Width() / float(n + 1), x = a + float(i) * dx,
            y = plot_.bottom + 37;
      c.FillRect({x, y - 14 * float(q.volumes[i] / maxV),
                  x + std::max(.6f, dx * .7f), y},
                 d.dim);
    }
    if (cursor_ >= a && cursor_ <= plot_.right) {
      auto i = size_t(round((cursor_ - a) / plot_.Width() * float(n)));
      float x = std::clamp(cursor_ - 72, a, b - 144);
      c.DrawLine(cursor_, 177, cursor_, plot_.bottom, d.dim, 1);
      R badge{x, 185, x + 144, 217};
      d.pill(badge);
      d.text(q.times[i] + "    " + Number(q.prices[i]), badge, 12, d.ink, 700,
             1);
    }
    const char* keys[] = {i18n::T(i18n::S::kAtlasPanelOpen),  i18n::T(i18n::S::kAtlasPanelHigh),  i18n::T(i18n::S::kAtlasPanelLow),
                          i18n::T(i18n::S::kAtlasCardsVolume),      i18n::T(i18n::S::kAtlasPanelPreviousClose),    i18n::T(i18n::S::kAtlasPanelCurrency),
                          i18n::T(i18n::S::kAtlasPanel52WeekHigh), i18n::T(i18n::S::kAtlasPanel52WeekLow), i18n::T(i18n::S::kAtlasPanelPeriodHigh),
                          i18n::T(i18n::S::kAtlasPanelPeriodLow),  i18n::T(i18n::S::kAtlasPanelChange),    i18n::T(i18n::S::kAtlasPanelChange2)};
    double values[] = {today.open,
                       latest.high,
                       latest.low,
                       latest.volume,
                       today.base,
                       0,
                       latest.yearHigh,
                       latest.yearLow,
                       *hi,
                       *lo,
                       q.price - q.base,
                       (q.price / q.base - 1) * 100};
    for (int i = 0; i < 12; i++) {
      float width = (b - a - 22) / 2, x = a + i / 6 * (width + 22),
            y = h - 166 + 25.f * (i % 6);
      c.DrawLine(x, y, x + width, y, d.line, .8f);
      d.text(keys[i], {x, y, x + width * .54f, y + 25}, 12, d.dim, 600);
      auto val = i == 5 ? q.currency
                 : i < 10 && !values[i]
                     ? "—"
                     : Number(values[i], i == 3 ? 0 : 2, i >= 10) +
                           (i == 11 ? "%" : "");
      d.text(val, {x + width * .38f, y, x + width, y + 25}, 12, d.ink, 650, 2);
    }
  }
  if (menu_ == "watch" || menu_ == "stock") {
    bool stock = menu_ == "stock";
    std::vector<std::string> items =
        stock ? std::vector<std::string>{i18n::T(i18n::S::kAtlasPanelShowInWidget), i18n::T(i18n::S::kAtlasPanelOpenInBrowser),
                                         i18n::T(i18n::S::kAtlasPanelCopySymbol)}
              : std::vector<std::string>{
                    i18n::T(i18n::S::kAtlasPanelEditWatchlist), i18n::T(i18n::S::kAtlasPanelNewWatchlist), i18n::T(i18n::S::kAtlasPanelSortBySymbol), i18n::T(i18n::S::kAtlasPanelSortByGain),
                    percent_ ? i18n::T(i18n::S::kAtlasPanelPriceChange) : i18n::T(i18n::S::kAtlasPanelPercentChange)};
    if (!stock)
      for (auto& [key, v] : m.lists) items.push_back(i18n::T(i18n::S::kAtlasPanelSwitch) + key);
    float x = stock ? w - 224 : side - 50, y = 44;
    d.sheet({x, y, x + 212, y + 14 + 32 * float(items.size())}, 14);
    y += 7;
    for (auto key : items) {
      R btn{x + 8, y, x + 204, y + 32};
      const auto watch=i18n::T(i18n::S::kAtlasPanelSwitch)+std::string(i18n::Raw(i18n::S::kAtlasWatchlist,i18n::Locale::kZhCN));
      d.text(key==watch?std::string(i18n::T(i18n::S::kAtlasPanelSwitch))+i18n::T(i18n::S::kAtlasWatchlist):key, btn.Inset(5), 13, d.ink, 550);
      hit(btn, [this, key] {
        menu_ = "";
        auto& model = Model();
        auto& v = model.Watch();
        if (key == i18n::T(i18n::S::kAtlasPanelEditWatchlist))
          menu_ = "edit";
        else if (key == i18n::T(i18n::S::kAtlasPanelNewWatchlist)) {
          auto title = Ask(hwnd(), i18n::TW(i18n::S::kAtlasPanelNewWatchlist), i18n::TW(i18n::S::kAtlasPanelListName2));
          if (!title.empty()) {
            model.list = title;
            model.Watch();
          }
        } else if (key == i18n::T(i18n::S::kAtlasPanelSortBySymbol))
          std::sort(v.begin(), v.end());
        else if (key == i18n::T(i18n::S::kAtlasPanelSortByGain)) {
          auto rate = [&](auto& s) {
            auto& item = model.quotes[s];
            return item.base ? item.price / item.base : 0;
          };
          std::stable_sort(v.begin(), v.end(),
                           [&](auto& u, auto& t) { return rate(u) > rate(t); });
        } else if (key == i18n::T(i18n::S::kAtlasPanelShowInWidget)) {
          if (model.quotes[code_].price) Commit();
        } else if (key == i18n::T(i18n::S::kAtlasPanelOpenInBrowser))
          Browse(hwnd(), "https://finance.yahoo.com/quote/" + Encode(code_));
        else if (key == i18n::T(i18n::S::kAtlasPanelCopySymbol)) {
          Copy(hwnd(), code_);
          menu_ = "copied";
        } else if (key.starts_with(i18n::T(i18n::S::kAtlasPanelSwitch))) {
          model.list = key.substr(std::string(i18n::T(i18n::S::kAtlasPanelSwitch)).size());
          for (auto& sym : model.Watch()) Prices(sym);
          if (!model.Watch().empty()) code_ = model.Watch().front();
          period_ = 0;
        } else
          percent_ = !percent_;
        scroll_ = 0;
        Save();
      });
      y += 32;
    }
  } else if (menu_ == "copied" || menu_ == "invalid")
    d.text(
        menu_ == "copied" ? i18n::T(i18n::S::kAtlasPanelCopied) : i18n::T(i18n::S::kAtlasPanelEnterASymbolEG),
        {a, 14, w - 168, 44}, 12, blue);
}
}  // namespace dw::app::atlas
