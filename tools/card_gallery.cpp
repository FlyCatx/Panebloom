// 仅验收使用：固定时间、背景、数据和 DPI，在 WIC 目标复用桌面实际场景及遮罩。
#include "widget/scene_builder.h"
#include "widget/widget_ui.h"
#include "gfx/render_device.h"
#include "gfx/scene_painter.h"
#include "gfx/window_capture.h"
#include "i18n/localization.h"
#include "ui/tokens.h"
#include "window/card_material.h"
#include <ctime>
#include <iostream>
using namespace dw;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

// 每个目标限定在本次调用内。失败时向调用方返回错误，禁止读取真实用户数据。
bool Render(gfx::RenderDevice& device,const app::SceneContext& ctx,const fs::path& path,
            bool mono,int scale,std::string& error) {
  const auto& card = *ctx.widget;
  auto scene = app::BuildWidgetScene(ctx);
  if (mono) window::ApplyFocusGlass(scene,card.width,card.height,ctx.widget_light_mode,true);
  const float dpi = 96.f*scale/100;
  const UINT w = static_cast<UINT>(card.width*scale/100+.5);
  const UINT h = static_cast<UINT>(card.height*scale/100+.5);
  ComPtr<IWICBitmap> bitmap;
  if (FAILED(device.wic_factory()->CreateBitmap(w,h,GUID_WICPixelFormat32bppPBGRA,
      WICBitmapCacheOnLoad,&bitmap))) return false;
  ComPtr<ID2D1RenderTarget> target;
  const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),dpi,dpi);
  if (FAILED(device.d2d_factory()->CreateWicBitmapRenderTarget(bitmap.Get(),props,&target))) return false;
  gfx::ScenePainter painter(device,target.Get(),{},dpi);
  scene::Scene base;
  scene::Command bg;
  bg.width=card.width;
  bg.height=card.height;
  bg.color={.08f,.35f,.60f,1};
  base.commands.push_back(bg);
  target->BeginDraw();
  const bool ok=painter.DrawWithMaskedBackground(scene,base,static_cast<float>(card.width),
      static_cast<float>(card.height),26,&error);
  if (FAILED(target->EndDraw()) || !ok) return false;
  std::vector<uint8_t> pixels(w*h*4);
  if (FAILED(bitmap->CopyPixels(nullptr,w*4,w*h*4,pixels.data()))) return false;
  return gfx::EncodeBgraPng(pixels,w,h,path.wstring(),&error);
}

int wmain(int argc,wchar_t** argv) {
  if (argc!=3 || FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) return 1;
  gfx::RenderDevice device;
  std::string error;
  ui::Tokens tokens;
  if (!device.Initialize(&error) || !tokens.LoadFromFile(argv[1],&error)) {
    std::cerr<<error;
    return 2;
  }
  fs::create_directories(argv[2]);
  i18n::SetLocale(i18n::Locale::kZhCN);
  config::Theme theme;
  theme.padding=16;
  theme.font_family="Microsoft YaHei";
  content::Store store({},{{"work","提醒"}},{{"a","work","整理照片",false,0,"2026-12-09"},
      {"b","work","周末采购",false,1,""}});
  data::WeatherSnapshot weather;
  weather.status=data::WeatherStatus::kReady;
  weather.location="中国香港特别行政区";
  weather.temperature=22;
  weather.daily_minimum=17;
  weather.daily_maximum=24;
  weather.code=61;
  for (int i=0;i<6;++i) {
    data::WeatherDay day;
    day.minimum=17+i;
    day.maximum=24+i%2;
    day.code=i==2 ? 0 : 61;
    day.weekday=(5+i)%7;
    day.rain_chance=40+i*10;
    weather.daily.push_back(day);
    weather.hourly.push_back({std::to_string((21+i)%24)+":00",22.,day.code,40,0});
  }
  data::Snapshot sample;
  sample.values[data::Key::kCpuUsage]={true,42,"%",0,"ok"};
  sample.history[data::Key::kCpuUsage]={20,34,28,46,58,59,35,36,42};
  sample.values[data::Key::kMemoryUsage]={true,61,"%",0,"ok"};
  sample.history[data::Key::kMemoryUsage]={67,65,61,62,65,63,61};
  app::SceneContext ctx;
  ctx.data_snapshot=&sample;
  config::UserSettings settings;
  settings.week_start=calendar::WeekStart::kSunday;
  ctx.settings=&settings;
  ctx.content=&store;
  ctx.weather=&weather;
  ctx.theme=&theme;
  ctx.card_tokens=&tokens.widget_card;
  std::tm local{};
  local.tm_year=126;
  local.tm_mon=11;
  local.tm_mday=12;
  local.tm_hour=21;
  local.tm_min=17;
  local.tm_sec=53;
  local.tm_isdst=-1;
  ctx.now_unix_ms=static_cast<int64_t>(std::mktime(&local))*1000;
  using T=config::WidgetType;
  for (auto kind : {T::kCalendar,T::kNote,T::kWeather,T::kClock,T::kTodo,T::kData,
                    T::kAnalogClock,T::kDate,T::kSchedule,T::kHabit,T::kQuote,T::kPomodoro}) {
    config::Widget card;
    card.type=kind;
    card.panel=true;
    card.list_id="work";
    card.weather_location=weather.location;
    card.clock_face="ticks";
    card.clock_show_seconds=false;
    card.settings_json=kind==T::kHabit ?
        R"({"items":[{"name":"阅读","dates":["2026-12-12"]},{"name":"散步"},{"name":"写作"},{"name":"早睡"}]})" : "{}";
    ctx.widget=&card;
    for (auto span : {22,42,44,24,11}) {
      if (kind==T::kAnalogClock) card.settings_json=span==42 ? R"({"world":true})" : "{}";
      card.span_columns=span/10;
      card.span_rows=span%10;
      card.width=card.span_columns*90-17;
      card.height=card.span_rows*90-17;
      for (auto scale : {100,125,150,200}) for (bool light : {false,true}) {
        ctx.widget_light_mode=light;
        for (int state=0;state<(scale==100 && !light ? 4 : 2);++state) {
          const bool mono=window::UseFocusGlass(state==1 || state==2,true,false,
                                                state==2 && kind==T::kNote,false);
          const auto file=std::string(config::WidgetTypeName(kind))+"-"+std::to_string(span)+"-"+
              std::to_string(scale)+(light?"-light-":"-dark-")+std::to_string(state)+".png";
          if (!Render(device,ctx,fs::path(argv[2])/file,mono,scale,error)) {
            std::cerr<<file<<": "<<error;
            return 3;
          }
        }
      }
    }
  }
  return 0;
}
