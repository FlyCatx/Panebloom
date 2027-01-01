// 管理中心绘制与事件处理共享同一套命中 ID 和选项定义。
#pragma once
#include "i18n/localization.h"
#include "common/strings.h"
#include "ui/canvas.h"

namespace dw::app::management_detail {
using i18n::S;
using i18n::T;
using ui::RectF;

inline constexpr wchar_t kWindowClass[] = L"DesktopWidget.ManagementCenter.UI";
inline constexpr UINT kMsgSyncEdits = WM_APP + 60;
inline constexpr UINT kMsgEditTab = WM_APP + 61;
inline constexpr UINT kMsgEditEscape = WM_APP + 62;
inline constexpr UINT kMsgEditEnter = WM_APP + 63;

inline constexpr int kPopupTrack=9405;
inline constexpr int kBack=9401,kForward=9402,kNavSearch=9403,kSidebarTrack=9404;

inline constexpr int kNavBase = 100;
inline constexpr int kOpenEditor = 110;
inline constexpr int kAddWidget = 200;
inline constexpr int kOpenEditorHeader = 201;
inline constexpr int kBtnShow = 210;
inline constexpr int kBtnHide = 211;
inline constexpr int kBtnLocate = 212;
inline constexpr int kBtnRename = 213;
inline constexpr int kBtnDuplicate = 214;
inline constexpr int kBtnRemove = 215;

inline constexpr int kPropTabBase = 300;
inline constexpr int kApplyProps = 310;
inline constexpr int kNoteEdit = 311;
inline constexpr int kNoteDelete = 312;
inline constexpr int kTodoNew = 313;
inline constexpr int kTodoRename = 314;
inline constexpr int kTodoDelete = 315;
inline constexpr int kTodoHideDone = 316;
inline constexpr int kLocateProp = 317;

inline constexpr int kDraggable = 320;
inline constexpr int kReadOnly = 321;

inline constexpr int kMonitorSelect = 330;
inline constexpr int kGridSpanSelect = 331;
inline constexpr int kTodoSelect = 332;
inline constexpr int kDataLayoutSelect = 333;
inline constexpr int kClockFaceSelect = 334;
inline constexpr int kDataMetricSelect = 335;
inline constexpr int kShowcaseDefaults = 336;
inline constexpr int kStyleToggle = 3391;
inline constexpr int kClockNumbersToggle = 337;
inline constexpr int kDataRowUpBase = 13000;
inline constexpr int kDataRowDownBase = 13020;
inline constexpr int kDataRowRemoveBase = 13040;
inline constexpr int kMaxMetricRows = 12;

struct DisplayChoice {
  const char* value;
  S name;
};
inline constexpr DisplayChoice kClockFaces[] = {
    {"auto", S::kClockFaceAuto}, {"digital", S::kClockFaceDigital},
    {"analog", S::kTypeAnalogClock},
    {"ticks", S::kClockFaceTicks}, {"split", S::kClockFaceSplit}};
inline constexpr DisplayChoice kPrimaryMetrics[] = {
    {"cpu.usage", S::kDataCpu}, {"gpu.usage", S::kMonitorWindowGpuEngine}, {"disk.read", S::kMonitorWindowDiskRead}, {"memory.usage", S::kDataRam},
    {"memory.used", S::kDataUsed},
    {"net.rx", S::kDataDownload}, {"net.tx", S::kDataUpload},
    {"battery.percent", S::kDataBattery}};

inline std::wstring MetricLabel(const DisplayChoice& choice){
  const std::string key=choice.value;
  if(key=="gpu.usage")return L"GPU  ·  % / °C";
  if(key=="cpu.usage")return L"CPU  ·  % / °C";
  if(key=="disk.read")return i18n::TW(i18n::S::kUiDiskRate);
  if(key=="net.rx")return i18n::TW(i18n::S::kUiNetRate);
  return i18n::TW(choice.name);
}
inline constexpr int kNameEdit = 400;
inline constexpr int kFontFamilyEdit = 401;
inline constexpr int kFontSizeEdit = 402;
inline constexpr int kTextColorEdit = 403;
inline constexpr int kBgColorEdit = 404;
inline constexpr int kBgOpacityEdit = 405;
inline constexpr int kGridColumnEdit = 407;
inline constexpr int kGridRowEdit = 408;
inline constexpr int kContentTextEdit = 411;
inline constexpr int kImagePathEdit = 412;
inline constexpr int kDataTitleEdit = 413;
inline constexpr int kHotkeyEdit = 414;

inline constexpr int kAddTypeBase = 500;
inline constexpr int kWidgetScaleBase=9650;
inline constexpr double kWidgetScales[]={.8,.9,1.,1.1,1.25};
inline constexpr int kTaskStyleBase = 607;
inline constexpr int kMenuMaterialBase = 620;
inline constexpr int kSheetBase = 604;
inline constexpr int kThemeBase = 600;
inline constexpr int kAccentBase = 610;
inline constexpr int kOpacitySlider = 630;
inline constexpr int kLocalStyleBase = 952;
inline constexpr int kAppearanceApply = 650;
inline constexpr int kAppearanceReset = 651;
inline constexpr int kEditMode = 652;
inline constexpr int kShowAll = 653;
inline constexpr int kHideAll = 654;

inline constexpr int kDraftCancel = 660;
inline constexpr int kDraftApply = 661;
inline constexpr int kDraftSave = 662;
inline constexpr int kDraftScaleBase = 670;
inline constexpr int kCardStyleBase = 944;
inline constexpr int kGlassModeBase = 940;
inline constexpr int kGlassBlurSlider = 950;
inline constexpr int kGlassTransparencySlider = 951;
inline constexpr int kGlassBandSlider = 956;
inline constexpr int kGlassPatternBase = 957;
inline constexpr int kDraftAnchorBase = 680;
inline constexpr int kLaunchItemBase = 800;
inline constexpr int kLaunchAddItem = 790;
inline constexpr int kLaunchEditBase = 820;
inline constexpr int kLaunchDeleteBase = 840;
inline constexpr int kLaunchUpBase = 860;
inline constexpr int kLaunchDownBase = 880;
inline constexpr int kCountdownTargetEdit = 900;
inline constexpr int kCountdownRemindToggle = 901;
inline constexpr int kCountdownReset = 902;
inline constexpr int kPomodoroFocusEdit = 910;
inline constexpr int kPomodoroShortEdit = 911;
inline constexpr int kPomodoroLongEdit = 912;
inline constexpr int kPomodoroRoundsEdit = 913;
inline constexpr int kPomodoroAutoToggle = 914;
inline constexpr int kPomodoroToggle = 915;
inline constexpr int kPomodoroSkip = 916;
inline constexpr int kPomodoroReset = 917;
inline constexpr int kNoteFix = 920;
inline constexpr int kTodoFix = 921;
inline constexpr int kPageScrollTrack = 930;
inline constexpr int kListScrollTrack = 931;
inline constexpr int kPropertyScrollTrack = 932;

inline constexpr int kExtReset = 700;
inline constexpr int kExtOpen = 701;

inline constexpr int kLangBase = 710;
inline constexpr int kWeekBase = 712;
inline constexpr int kOpenManagerToggle = 714;
inline constexpr int kAutostartToggle = 715;
inline constexpr int kImportProfile = 729;
inline constexpr int kStartupMethod = 7801;
inline constexpr int kHotkeyApply = 716;
inline constexpr int kFindOffscreen = 718;
inline constexpr int kOpenData = 719;
inline constexpr int kSettingsOpenAppearance = 724;
inline constexpr int kSettingsOpenExtensions = 725;
inline constexpr int kSettingsOpenAbout = 726;

inline constexpr int kReleaseCheck=727, kReleaseNotes=728;
inline constexpr UINT_PTR kReleaseTimer=0x5024;
inline constexpr int kCopyDiag = 720;
inline constexpr int kExportDiag = 721;
inline constexpr int kOpenConfig = 722;
inline constexpr int kTrashEmpty = 723;

inline constexpr int kPopupItemBase = 4000;
inline constexpr int kWidgetRowBase = 2000;
inline constexpr int kTrashRowBase = 3000;
inline constexpr int kAccessibleTrafficBase = 9001;

inline constexpr float kRowGap = 8.0f;

inline std::wstring W(const char* text) { return Utf8ToUtf16(std::string(text ? text : "")); }
inline std::wstring WF(S id) { return W(T(id)); }
}  // namespace dw::app::management_detail
