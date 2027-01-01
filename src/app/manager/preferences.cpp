// 外观、扩展和常规设置。由管理窗口在 UI 线程绘制，控件与命中区域同帧更新。
#include "app/manager/management_window.h"
#include "app/manager/management_controls.h"
#include "ui/controls.h"
#include "widget/registry.h"
#include "widget/widget_settings.h"
#include "ui/menu.h"
#include "common/time_util.h"
#include "app/desktop/layout_service.h"
#include "ui/bitmap_transfer.h"
#include "gfx/scene_painter.h"
#include "widget/scene_builder.h"
#include "ui/calculator_icon.h"
#include <algorithm>
#include <cmath>

namespace dw::app {
using namespace management_detail;

namespace {
std::wstring WFmt(S id, const std::string& value) {
  return Utf8ToUtf16(i18n::F(id, value));
}
}

float ManagementWindow::RenderAddPage(ui::Canvas& canvas, const RectF& viewport, float scroll) {
  const ui::Palette& palette = theme().palette;
  const float width = viewport.Width();
  const float gap = 14.0f;
  const int columns = width >= 760.0f ? 3 : 2;
  const float card_width = (width - gap * (columns - 1)) / columns;
  const float card_height = 184.0f;
  const struct {
    S title;
    S description;
    config::WidgetType type;
    wchar_t glyph;
  } cards[] = {
      {S::kAddNoteTitle, S::kAddNoteDesc, config::WidgetType::kNote, 0xE70F},
      {S::kAddTodoTitle, S::kAddTodoDesc, config::WidgetType::kTodo, 0xE73A},
      {S::kAddCalendarTitle, S::kAddCalendarDesc, config::WidgetType::kCalendar, 0xE787},
      {S::kTypeClock, S::kAddClockDesc, config::WidgetType::kClock, 0xE823},
      {S::kTypeData, S::kAddDataDesc, config::WidgetType::kData, 0xE9D9},
      {S::kTypeCountdown, S::kAddCountdownDesc, config::WidgetType::kCountdown, 0xE916},
      {S::kTypePomodoro, S::kAddPomodoroDesc, config::WidgetType::kPomodoro, 0xE916},
      {S::kTypeQuickLaunch, S::kAddQuickLaunchDesc, config::WidgetType::kQuickLaunch,
       0xE774},
      {S::kAddWeatherTitle, S::kAddWeatherDesc, config::WidgetType::kWeather, 0xE753},
      {S::kTypeMap, S::kAddMapDesc, config::WidgetType::kMap, 0xE707},
      {S::kTypeStocks, S::kAddStocksDesc, config::WidgetType::kStocks, 0xE9D9},
      {S::kTypeScreenTime,S::kAddScreenTimeDesc,config::WidgetType::kScreenTime,0xE916},
  };
  float y = viewport.top - scroll;
  int index = 0;
  for (const auto& card : cards) {
    const int column = index % columns;
    const int row = index / columns;
    const RectF rect{viewport.left + column * (card_width + gap), y + row * (card_height + gap),
                     viewport.left + column * (card_width + gap) + card_width,
                     y + row * (card_height + gap) + card_height};
    ui::DrawCard(canvas, palette, rect, tokens().radii.card, false);
    const RectF icon{rect.left + 16.0f, rect.top + 16.0f, rect.left + 48.0f,
                     rect.top + 48.0f};
    canvas.FillRoundRect(icon, 10.0f, palette.selected);
    canvas.DrawGlyph(card.glyph, icon, 18.0f, palette.accent);
    ui::TextStyle title = ui::SectionStyle(tokens());
    canvas.DrawText(WF(card.title),
                    RectF{rect.left + 58.0f, rect.top + 16.0f, rect.right - 12.0f,
                          rect.top + 40.0f},
                    title, palette.text);
    ui::TextStyle desc = ui::CaptionStyle(tokens());
    desc.wrap = true;
    desc.valign = ui::TextVAlign::kTop;
    canvas.DrawText(WF(card.description),
                    RectF{rect.left + 16.0f, rect.top + 56.0f, rect.right - 16.0f,
                          rect.top + 118.0f},
                    desc, palette.secondary);
    DrawActionButton(canvas, kAddTypeBase + index,
                     RectF{rect.left + 16.0f, rect.bottom - 46.0f, rect.right - 16.0f,
                           rect.bottom - 16.0f},
                     L"+ " + WF(S::kAddToDesktop), ui::ButtonKind::kPrimary);
    ++index;
  }
  const int rows = (static_cast<int>(sizeof(cards) / sizeof(cards[0])) + columns - 1) / columns;
  y += rows * (card_height + gap) + 4.0f;
  const RectF hint{viewport.left, y, viewport.right, y + 84.0f};
  canvas.FillRoundRect(hint, 10.0f, palette.control);
  ui::TextStyle note = ui::BodyStyle(tokens());
  note.wrap = true;
  canvas.DrawText(WF(S::kAddDeferred),
                  RectF{hint.left + 14.0f, hint.top + 10.0f, hint.right - 14.0f,
                        hint.top + 36.0f},
                  note, palette.text);
  canvas.DrawText(WF(S::kAddCommunityHint),
                  RectF{hint.left + 14.0f, hint.top + 40.0f, hint.right - 14.0f,
                        hint.bottom - 8.0f},
                  ui::CaptionStyle(tokens()), palette.secondary);
  return (y + 84.0f) - viewport.top + scroll;
}

float ManagementWindow::RenderAppearancePage(ui::Canvas& canvas, const RectF& viewport,
                                             float scroll) {
  const ui::Palette& palette = theme().palette;
  float y = viewport.top - scroll;
  const float card_gap = 12.0f;
  ui::TextStyle caption = ui::CaptionStyle(tokens());
  caption.wrap = true;

  [[maybe_unused]] const bool en_style=i18n::CurrentLocale()==i18n::Locale::kEnUS;
  const auto& current_style=host_->Settings().glass.card_style;
  const RectF style_card{viewport.left,y,viewport.right,y+62};
  DrawCard(canvas,style_card);
  DrawChoiceRow(canvas,kCardStyleBase,{viewport.left+16,y+6,viewport.right-16,y+52},
      i18n::TW(i18n::S::kUiWidgets2),
      {i18n::TW(i18n::S::kUiAuto),i18n::TW(i18n::S::kUiColor),i18n::TW(i18n::S::kUiMono)},
      current_style=="color"?1:current_style=="mono"?2:0);

  y+=style_card.Height()+card_gap;
  // 窄窗把参数放到样张下方，切换样张不改变壁纸与用户设置。
  const auto& glass=host_->Settings().glass;
  const bool stacked = viewport.Width()<640.f;
  const float preview_w=stacked ? std::min(300.f,viewport.Width()-32.f) :
      std::clamp(viewport.Width()*.34f,214.f,282.f);
  const float panel_y=y+(stacked ? 284.f : 46.f);
  const RectF glass_card{viewport.left,y,viewport.right,panel_y+(stacked?206.f:236.f)};
  DrawCard(canvas,glass_card);
  DrawSectionTitle(canvas,{viewport.left+16,y+12,viewport.right-16,y+42},
                   WF(S::kGlassSettingsTitle),L"");
  const float left=stacked ? viewport.Center().x-preview_w/2 : viewport.left+16;
  const RectF preview_rect{left,y+50,left+preview_w,y+226};
  canvas.FillRoundRect(preview_rect,12,palette.control);
  if (glass.mode=="solid") {
    canvas.DrawText(i18n::TW(S::kUiSolid),preview_rect.Inset(20),caption,palette.text);
  } else if (render_device_ && preview_rect.bottom>viewport.top && preview_rect.top<viewport.bottom) {
    float dpi_x=96, dpi_y=96;
    canvas.target()->GetDpi(&dpi_x,&dpi_y);
    const auto sample=host_->BuildGlassPreview(static_cast<int>(std::lround(preview_w*dpi_x/96)),
        static_cast<int>(std::lround(preview_rect.Height()*dpi_y/96)),dpi_x,glass_pattern_);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> backdrop=sample.backdrop, glass_bitmap=sample.pane;
    // WIC 截图和 HWND 回退目标不属于合成设备。普通滑块拖动不回读 GPU。
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc;
    if (backdrop && glass_bitmap && (capture_mode_ ||
        FAILED(canvas.target()->QueryInterface(IID_PPV_ARGS(&dc))))) {
      dc.Reset();
      if (auto* device=render_device_->d2d_device())
        device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&dc);
      backdrop=ui::CopyBitmapToTarget(dc.Get(),sample.backdrop.Get(),canvas.target());
      glass_bitmap=ui::CopyBitmapToTarget(dc.Get(),sample.pane.Get(),canvas.target());
    }
    if (backdrop && glass_bitmap) {
      const auto& region=sample.rect;
      const RectF pane{left+region.left,preview_rect.top+region.top,left+region.right,preview_rect.top+region.bottom};
      canvas.PushRoundClip(preview_rect,12);
      canvas.target()->DrawBitmap(backdrop.Get(),D2D1::RectF(
          left,preview_rect.top,preview_rect.right,preview_rect.bottom));
      canvas.PushRoundClip(pane,sample.radius);
      canvas.target()->DrawBitmap(glass_bitmap.Get(),
          D2D1::RectF(pane.left,pane.top,pane.right,pane.bottom),sample.opacity);
      canvas.PopRoundClip();
      canvas.PopRoundClip();
    }
  }
  DrawChoiceRow(canvas,kGlassPatternBase,{left,y+234,left+preview_w,y+268},L"",
      {WF(S::kGlassPreviewText),WF(S::kGlassPreviewBars),WF(S::kGlassPreviewColor)},
      static_cast<int>(glass_pattern_),glass.mode=="solid");

  const float controls_left=stacked?viewport.left+16:preview_rect.right+22;
  const float controls_right=viewport.right-16;
  const int mode_index=glass.mode=="plain"?1:glass.mode=="auto"?2:glass.mode=="solid"?3:0;
  DrawChoiceRow(canvas,kGlassModeBase,{controls_left,panel_y,controls_right,panel_y+50},WF(S::kGlassMode),
      {WF(S::kGlassMaterial),WF(S::kGlassPlain),WF(S::kUiAuto),WF(S::kSheetSolid)},mode_index);
  if (glass.mode=="solid") {
    canvas.DrawText(i18n::TW(S::kUiBlurAndTransparencyAreDisabled),
        {controls_left,panel_y+65,controls_right,panel_y+160},caption,palette.secondary);
  } else {
    auto row=[&](float top,int id,S name,float fraction,const std::wstring& value) {
      const bool enabled=id!=kGlassBandSlider || glass.mode!="plain";
      const auto ink=enabled?palette.secondary:palette.disabled;
      auto number=caption;
      number.align=ui::TextAlign::kRight;
      canvas.DrawText(WF(name),{controls_left,top,controls_right-82,top+20},caption,ink);
      canvas.DrawText(value,{controls_right-80,top,controls_right,top+20},number,ink);
      const RectF track{controls_left+8,top+23,controls_right-8,top+35};
      if (enabled) DrawSlider(canvas,id,track,fraction,WF(name));
      else canvas.FillRoundRect({controls_left+8,top+27,controls_right-8,top+31},2,palette.control);
    };
    const auto dip=[](double v) {return std::to_wstring(std::lround(v))+L" DIP";};
    row(panel_y+56,kGlassBlurSlider,S::kGlassBlur,float(glass.blur/48.),dip(glass.blur));
    const float transparency=1.f-float(glass.background_opacity);
    row(panel_y+103,kGlassTransparencySlider,S::kGlassTransparency,transparency,
        std::to_wstring(std::lround(transparency*100))+L"%");
    row(panel_y+150,kGlassBandSlider,S::kGlassBand,float((glass.band_dip-16.)/4.),dip(glass.band_dip));
  }
  y += glass_card.Height() + card_gap;

  const RectF theme_card{viewport.left, y, viewport.right, y + 104.0f};
  DrawCard(canvas, theme_card);
  DrawSectionTitle(canvas,
                   RectF{theme_card.left + 16.0f, theme_card.top + 12.0f,
                         theme_card.right - 16.0f, theme_card.top + 56.0f},
                   WFmt(S::kAppearanceTheme, Utf16ToUtf8(ThemeLabel())), L"");
  const int theme_index = host_->Settings().ui_theme == "dark"
                              ? 1
                              : (host_->Settings().ui_theme == "light" ? 2 : 0);
  DrawChoiceRow(canvas, kThemeBase,
                RectF{theme_card.left + 16.0f, theme_card.top + 44.0f,
                      theme_card.right - 16.0f, theme_card.top + 94.0f},
                L"", {WF(S::kThemeSystem), WF(S::kThemeDark), WF(S::kThemeLight)}, theme_index);
  y += theme_card.Height() + card_gap;
  const auto materialRow=[&](int base,S title,const std::string& mode,bool allowGlass){
    const RectF card{viewport.left,y,viewport.right,y+104};
    DrawCard(canvas,card);
    DrawSectionTitle(canvas,{card.left+16,y+12,card.right-16,y+52},WF(title),L"");
    DrawChoiceRow(canvas,base,{card.left+16,y+44,card.right-16,y+94},L"",
        {WF(S::kGlassMaterial),WF(S::kSheetBlur),WF(S::kSheetSolid)},
        mode=="solid"?2:mode=="blur"?1:0,false,allowGlass?-1:0);
    y+=card.Height()+card_gap;
  };
  materialRow(kMenuMaterialBase,S::kMenuMaterial,host_->Settings().menu_material,true);
  materialRow(kSheetBase,S::kSheetMaterial,host_->Settings().ui_material,false);

  const RectF scaleCard{viewport.left,y,viewport.right,y+104};
  DrawCard(canvas,scaleCard);
  DrawSectionTitle(canvas,{scaleCard.left+16,y+12,scaleCard.right-16,y+52},
    i18n::TW(i18n::S::kUiScaleWidgets),L"");
  int scaleIndex=2;
  for(int i=0;i<5;++i) if(std::abs(host_->Settings().widget_scale-kWidgetScales[i])<.001) scaleIndex=i;
  DrawChoiceRow(canvas,kWidgetScaleBase,{scaleCard.left+16,y+44,scaleCard.right-16,y+94},L"",
    {L"80%",L"90%",L"100%",L"110%",L"125%"},scaleIndex);
  y+=scaleCard.Height()+card_gap;
  const RectF taskCard{viewport.left,y,viewport.right,y+104};
  DrawCard(canvas,taskCard);
  DrawSectionTitle(canvas,{taskCard.left+16,y+12,taskCard.right-16,y+52},i18n::TW(i18n::S::kUiMonitorStyle),L"");
  DrawChoiceRow(canvas,kTaskStyleBase,{taskCard.left+16,y+44,taskCard.right-16,y+94},L"",
      {i18n::TW(i18n::S::kUiActivity),i18n::TW(i18n::S::kUiClassic)},host_->Settings().task_style=="activity"?0:1);
  y+=taskCard.Height()+card_gap;
  const RectF accent_card{viewport.left, y, viewport.right, y + 110.0f};
  DrawCard(canvas, accent_card);
  ui::TextStyle section = ui::SectionStyle(tokens());
  canvas.DrawText(WF(S::kAppearanceAccent),
                  RectF{accent_card.left + 16.0f, accent_card.top + 12.0f,
                        accent_card.right - 16.0f, accent_card.top + 36.0f},
                  section, palette.text);
  const char* accents[] = {"", "#0A84FF", "#8E5CFF", "#FF4D8D", "#FF9F0A", "#30D158", "#8E8E93"};
  const float swatch_y = accent_card.top + 62.0f;
  for (int i = 0; i < 7; ++i) {
    const float center_x = accent_card.left + 34.0f + i * 38.0f;
    const RectF hit{center_x - 16.0f, swatch_y - 16.0f, center_x + 16.0f, swatch_y + 16.0f};
    ui::Color color;
    if (i == 0) {
      color = palette.secondary;
    } else {
      ui::ParseColor(accents[i], &color);
    }
    const bool selected = host_->Settings().ui_accent == accents[i];
    canvas.FillCircle(center_x, swatch_y, 13.0f, color);
    if (selected) {
      canvas.DrawFocusRing(RectF{center_x - 15.0f, swatch_y - 15.0f, center_x + 15.0f,
                                 swatch_y + 15.0f},
                           15.0f, palette.focus, 2.0f);
      canvas.DrawCheck(RectF{center_x - 5.0f, swatch_y - 5.0f, center_x + 5.0f,
                             swatch_y + 5.0f},
                       palette.white, 1.8f);
    }
    AddHit(kAccentBase + i, hit,
           i == 0 ? WF(S::kAccentSystem) : Utf8ToUtf16(accents[i]), L"radio");
    focus_order_.push_back(kAccentBase + i);
  }
  y += accent_card.Height() + card_gap;

  // 单卡设置留在属性栏，编辑、显示与隐藏由常规页统一提供。
  return y - viewport.top + scroll;
}

float ManagementWindow::RenderExtensionsPage(ui::Canvas& canvas, const RectF& viewport,
                                             float scroll) {
  const ui::Palette& palette = theme().palette;
  float y = viewport.top - scroll;
  const auto plugins = host_->Plugins();
  const float row_height = 44.0f;
  const float table_height = 44.0f + std::max(1, static_cast<int>(plugins.size())) * row_height;
  const RectF table{viewport.left, y, viewport.right, y + table_height};
  DrawCard(canvas, table);
  canvas.FillRoundRect(RectF{table.left, table.top, table.right, table.top + 36.0f}, 8.0f,
                       palette.control);
  const float columns[] = {0.36f, 0.16f, 0.20f, 0.28f};
  const S headers[] = {S::kExtColumnsName, S::kExtColumnsVersion, S::kExtColumnsStatus,
                       S::kExtColumnsCapability};
  float x = table.left + 14.0f;
  for (int i = 0; i < 4; ++i) {
    ui::TextStyle head = ui::CaptionStyle(tokens());
    head.weight = 600;
    canvas.DrawText(WF(headers[i]),
                    RectF{x, table.top + 8.0f, x + table.Width() * columns[i] - 8.0f,
                          table.top + 30.0f},
                    head, palette.secondary);
    x += table.Width() * columns[i];
  }
  if (plugins.empty()) {
    ui::TextStyle empty = ui::BodyStyle(tokens());
    empty.align = ui::TextAlign::kCenter;
    canvas.DrawText(WF(S::kExtNone),
                    RectF{table.left, table.top + 50.0f, table.right, table.bottom - 12.0f},
                    empty, palette.secondary);
  } else {
    float row_y = table.top + 38.0f;
    for (const auto& plugin : plugins) {
      ui::TextStyle body = ui::BodyStyle(tokens());
      canvas.DrawText(Utf8ToUtf16(plugin.id),
                      RectF{table.left + 14.0f, row_y + 6.0f,
                            table.left + 14.0f + table.Width() * columns[0] - 8.0f,
                            row_y + 32.0f},
                      body, palette.text);
      canvas.DrawText(Utf8ToUtf16(plugin.version),
                      RectF{table.left + 14.0f + table.Width() * columns[0], row_y + 6.0f,
                            table.left + 14.0f + table.Width() * (columns[0] + columns[1]) - 8.0f,
                            row_y + 32.0f},
                      ui::CaptionStyle(tokens()), palette.secondary);
      const bool ready = plugin.status.find(i18n::T(i18n::S::kExtStatusError)) == std::string::npos &&
                         plugin.status.find("Fault") == std::string::npos &&
                         plugin.status.find("error") == std::string::npos;
      canvas.FillCircle(table.left + 14.0f + table.Width() * (columns[0] + columns[1]) + 8.0f,
                        row_y + 20.0f, 3.5f, ready ? palette.success : palette.error);
      canvas.DrawText(Utf8ToUtf16(plugin.status),
                      RectF{table.left + 14.0f + table.Width() * (columns[0] + columns[1]) + 18.0f,
                            row_y + 6.0f,
                            table.left + 14.0f + table.Width() * (columns[0] + columns[1] + columns[2]) -
                                8.0f,
                            row_y + 32.0f},
                      ui::CaptionStyle(tokens()), palette.secondary);
      canvas.DrawText(Utf8ToUtf16(plugin.capability),
                      RectF{table.left + 14.0f + table.Width() * (columns[0] + columns[1] + columns[2]),
                            row_y + 6.0f, table.right - 14.0f, row_y + 32.0f},
                      ui::CaptionStyle(tokens()), palette.secondary);
      canvas.DrawLine(table.left + 14.0f, row_y + row_height - 1.0f, table.right - 14.0f,
                      row_y + row_height - 1.0f, palette.divider, 1.0f);
      row_y += row_height;
    }
  }
  y += table_height + 12.0f;
  DrawActionButton(canvas, kExtReset,
                   RectF{viewport.left, y, viewport.left + 150.0f, y + 30.0f},
                   WF(S::kExtReset), ui::ButtonKind::kSecondary);
  DrawActionButton(canvas, kExtOpen,
                   RectF{viewport.left + 158.0f, y, viewport.left + 316.0f, y + 30.0f},
                   WF(S::kExtOpenFolder), ui::ButtonKind::kSecondary);
  y += 38.0f;
  return y - viewport.top + scroll;
}

float ManagementWindow::RenderSettingsPage(ui::Canvas& canvas, const RectF& viewport,
                                           float scroll) {
  const ui::Palette& palette = theme().palette;
  float y = viewport.top - scroll;
  const float card_gap=10;
  auto caption=ui::CaptionStyle(tokens());
  caption.size=11.5f;
  caption.wrap=true;
  auto body=ui::BodyStyle(tokens());
  body.size=13;
  body.weight=600;
  const float x=viewport.left+12,right=viewport.right-12;
  const auto divider=[&](float line) { canvas.DrawLine(x,line,right,line,palette.divider,1); };
  constexpr float row_h=44;
  const auto& pref=host_->Settings();
  const float reveal=pref.autostart?44.f:0.f;
  DrawCard(canvas,{viewport.left,y,viewport.right,y+row_h+44+reveal});

  DrawToggleRow(canvas,kAutostartToggle,{x-8,y+2,right+4,y+row_h},
                WF(S::kSettingsAutostart),L"",host_->Settings().autostart);
  y+=row_h;
  divider(y);
  if(reveal>0){
    canvas.PushClip({viewport.left,y,viewport.right,y+reveal});
    canvas.DrawText(WF(S::kStartupChoice),{x,y+reveal-44,right-280,y+reveal},body,palette.text);
    DrawChoiceRow(canvas,kStartupMethod,{right-270,y+reveal-38,right,y+reveal-6},L"",{WF(S::kStartupRun),WF(S::kStartupTask),WF(S::kStartupSvc)},
      pref.startup_method=="task"?1:pref.startup_method=="service"?2:0,reveal<43.f);
    canvas.PopClip();y+=reveal;divider(y);
  }
  DrawToggleRow(canvas,kOpenManagerToggle,{x-8,y,right+4,y+44},
                WF(S::kSettingsOpenManager),L"",host_->Settings().open_manager_on_start);
  y+=44+card_gap;
  constexpr float language_h=44;
  DrawCard(canvas,{viewport.left,y,viewport.right,y+language_h+44});
  auto choices=[&](int id,const std::wstring& name,const std::vector<std::wstring>& values,int selected,float h) {
    const float end=right-198;
    canvas.DrawText(name,{x,y,end,y+(h==44 ? h : 27)},body,palette.text);
    DrawChoiceRow(canvas,id,{end+6,y+h/2-16,right,y+h/2+16},L"",values,selected);
  };
  choices(kLangBase,WF(S::kSettingsLanguage),{W(i18n::LocaleNativeName(i18n::Locale::kZhCN)),
          W(i18n::LocaleNativeName(i18n::Locale::kEnUS))},i18n::CurrentLocale()==i18n::Locale::kEnUS ? 1 : 0,language_h);
  y+=language_h;
  divider(y);
  choices(kWeekBase,WF(S::kSettingsWeekStart),{WF(S::kSettingsMonday),WF(S::kSettingsSunday)},
          host_->Settings().week_start==calendar::WeekStart::kSunday ? 1 : 0,44);
  y+=44+card_gap;
  DrawCard(canvas,{viewport.left,y,viewport.right,y+48});
  canvas.DrawText(WF(S::kSettingsSectionAppearance),{x,y,right-134,y+48},body,palette.text);
  DrawActionButton(canvas,kSettingsOpenAppearance,{right-124,y+12,right,y+36},WF(S::kNavAppearance),
                   ui::ButtonKind::kSecondary);
  y+=48+card_gap;

  // 共用操作列右边界，只有数据目录保留第二行。
  const float column=std::min(184.f,(right-x-16)/3);
  auto action=[&](int id,S title,int index) {
    const float end=right-(column+8)*index;
    DrawActionButton(canvas,id,{end-column,y+10,end,y+34},WF(title),ui::ButtonKind::kSecondary);
  };
  constexpr float edit_h=44;
  DrawCard(canvas,{viewport.left,y,viewport.right,y+edit_h+44});
  DrawToggleRow(canvas,kEditMode,{x-8,y,right+4,y+edit_h},
                WF(S::kAppearanceEditMode),L"",host_->IsEditMode());
  y+=edit_h;
  divider(y);
  action(kFindOffscreen,S::kSettingsFindOffscreen,2);
  action(kShowAll,S::kAppearanceShowAll,1);
  action(kHideAll,S::kAppearanceHideAll,0);
  y+=44+card_gap;

  auto group=[&](S title,const std::wstring& detail,bool path=false) {
    auto style=caption;
    style.wrap=!path;
    style.ellipsis=path;
    const float height=path ? 54.f : 40.f;
    DrawCard(canvas,{viewport.left,y,viewport.right,y+height+44});
    canvas.DrawText(WF(title),{x,y+4,right,y+(path?26:36)},body,palette.text);
    if (path) canvas.DrawText(detail,{x,y+24,right,y+height-5},style,palette.secondary);
    y+=height;
    divider(y);
  };
  group(S::kSettingsSectionShortcut,L"");
  canvas.DrawText(WF(S::kSettingsHotkey),{x,y,x+126,y+44},caption,palette.secondary);
  DrawTextInput(canvas,kHotkeyEdit,{x+130,y+7,right-134,y+37},
                pending_hotkey_.empty() ? host_->Settings().edit_shortcut : pending_hotkey_);
  DrawActionButton(canvas,kHotkeyApply,{right-126,y+10,right,y+34},
                   WF(S::kSettingsApplyHotkey),ui::ButtonKind::kPrimary);
  y+=44+card_gap;
  group(S::kSettingsDataDir,Utf8ToUtf16(host_->DataDir()),true);
  action(kImportProfile,S::kOldImport,2);
  action(kOpenData,S::kSettingsOpenData,1);
  action(kOpenConfig,S::kAboutOpenConfig,0);
  y+=44+card_gap;
  group(S::kSettingsSectionExtensionAbout,L"");
  action(kExtReset,S::kExtReset,2);
  action(kExtOpen,S::kExtOpenFolder,1);
  action(kSettingsOpenExtensions,S::kNavExtensions,0);
  y+=44+card_gap;
  group(S::kSettingsSectionAboutDiag,L"");
  action(kCopyDiag,S::kAboutCopyDiag,2);
  action(kExportDiag,S::kAboutExportDiag,1);
  action(kSettingsOpenAbout,S::kMenuAboutDiagnostics,0);
  y+=44;
  return y - viewport.top + scroll;
}

float ManagementWindow::RenderAboutPage(ui::Canvas& canvas, const RectF& viewport,
                                        float scroll) {
  const ui::Palette& palette = theme().palette;
  float y = viewport.top - scroll;
  // 展示项目自己的桌面图标，所有属性均来自当前宿主。
  const float center=viewport.Center().x;
  canvas.DrawBrand({center-48,y+4,center+48,y+100});
  auto heading=ui::TitleStyle(tokens());
  heading.align=ui::TextAlign::kCenter;
  heading.size=24;
  heading.weight=700;
  canvas.DrawText(WF(S::kBrandName),{viewport.left,y+104,viewport.right,y+144},heading,palette.text);
  y+=151;
  const RectF info{viewport.left,y,viewport.right,y+7*37};
  DrawCard(canvas,info);
  const struct {
    S label;
    std::string value;
  } rows[] = {
      {S::kAboutVersion, host_->Version()},
      {S::kAboutBuild, host_->BuildType()},
      {S::kAboutOs, host_->OsText()},
      {S::kAboutTheme, std::string(theme().id)},
      {S::kWallpaperStatus, host_->WallpaperStatus()},
      {S::kAboutDataDir, host_->DataDir()},
      {S::kAboutConfigDir, host_->ConfigDir()},
  };
  float row_y=info.top;
  auto label=ui::BodyStyle(tokens());
  label.size=13;
  auto value=label;
  value.align=ui::TextAlign::kRight;
  value.ellipsis=true;
  for (const auto& row : rows) {
    canvas.DrawText(WF(row.label),{info.left+12,row_y,info.left+158,row_y+37},label,palette.text);
    canvas.DrawText(Utf8ToUtf16(row.value),{info.left+162,row_y,info.right-12,row_y+37},value,palette.secondary);
    row_y+=37;
    canvas.DrawLine(info.left+12,row_y,info.right-12,row_y,palette.divider,1);
  }
  y += info.Height() + 12.0f;

  const auto& trash = host_->Content().trash();
  const float trash_height = 92.0f + static_cast<int>(trash.size()) * 42.0f;
  const RectF trash_card{viewport.left, y, viewport.right, y + trash_height};
  DrawCard(canvas, trash_card);
  DrawSectionTitle(canvas,
                   RectF{trash_card.left + 16.0f, trash_card.top + 10.0f,
                         trash_card.right - 16.0f, trash_card.top + 58.0f},
                   WF(S::kTrashTitle) + L"  " + std::to_wstring(trash.size()), L"");
  float trash_y = trash_card.top + 44.0f;
  if (!trash.empty()) {
    for (size_t i = 0; i < trash.size(); ++i) {
      const auto& entry = trash[i];
      std::wstring kind = entry.kind == "note" ? WF(S::kTypeNote) : WF(S::kTypeTodo);
      canvas.DrawText(L"[" + kind + L"] " + Utf8ToUtf16(entry.title),
                      RectF{trash_card.left + 16.0f, trash_y + 4.0f,
                            trash_card.right - 110.0f, trash_y + 30.0f},
                      ui::BodyStyle(tokens()), palette.text);
      const RectF restore{trash_card.right - 100.0f, trash_y + 2.0f, trash_card.right - 16.0f,
                          trash_y + 30.0f};
      DrawActionButton(canvas, kTrashRowBase + static_cast<int>(i), restore,
                       WF(S::kCommonRestore), ui::ButtonKind::kSecondary);
      canvas.DrawLine(trash_card.left + 16.0f, trash_y + 36.0f, trash_card.right - 16.0f,
                      trash_y + 36.0f, palette.divider, 1.0f);
      trash_y += 42.0f;
    }
  }
  DrawActionButton(canvas, kTrashEmpty,
                   RectF{trash_card.left + 16.0f, trash_card.bottom - 34.0f,
                         trash_card.left + 176.0f, trash_card.bottom - 8.0f},
                   WF(S::kTrashEmpty), ui::ButtonKind::kDanger);
  y += trash_card.Height();
  y+=12;
  {
      using release::Phase;
      auto phase=update_->phase.load();
      auto button=S::kUpdateCheck;
      std::wstring detail;
      if (phase==Phase::Checking || phase==Phase::Downloading || phase==Phase::Verifying) {
        button=S::kBtnCancel;
        if (phase==Phase::Downloading) detail=std::to_wstring(update_->percent.load())+L"%";
        else detail=WF(phase==Phase::Checking?S::kUpdateChecking:S::kUpdateVerify);
      } else if (phase==Phase::Available || phase==Phase::Ready || phase==Phase::Notes) {
        if (phase!=Phase::Notes) button=phase==Phase::Ready?S::kUpdateInstall:S::kUpdateDownload;
        detail=Utf8ToUtf16(update_->info.tag)+L"  "+
          (update_->info.summary.empty()?WF(S::kUpdateNoNotes):Utf8ToUtf16(update_->info.summary));
      } else if (phase==Phase::Latest) detail=WF(S::kUpdateLatest);
      else if (phase==Phase::Failed || phase==Phase::Invalid || phase==Phase::NoTag) {
        detail=WF(phase==Phase::NoTag?S::kUpdateNoTag:phase==Phase::Invalid?S::kUpdateInvalid:S::kUpdateFailure);
        button=S::kBtnRetry;
      }
      const int ids[]={kReleaseCheck,kReleaseNotes,kCopyDiag,kExportDiag,kOpenConfig};
      const S names[]={button,S::kUpdateLog,S::kAboutCopyDiag,S::kAboutExportDiag,S::kAboutOpenConfig};
      const bool wrap=viewport.Width()<730.f;
      const float stride=std::min(170.f,(viewport.Width()+8)/(wrap?3:5));
      for(int i=0;i<5;++i){
        const bool lower=wrap && i>=3;
        const float x=viewport.right+8-(wrap?(lower?5-i:3-i):5-i)*stride;
        const float top=y+(lower?38.f:0.f);
        DrawActionButton(canvas,ids[i],{x,top,x+stride-8,top+30},WF(names[i]),ui::ButtonKind::kSecondary);
      }
      y+=wrap?76.f:38.f;
      auto summary=label;
      summary.ellipsis=true;
      canvas.DrawText(detail,{viewport.left,y,viewport.right,y+30},summary,palette.secondary);
      y+=32;
  }
  return y - viewport.top + scroll;
}

}  // namespace dw::app
