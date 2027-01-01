// 世界时钟、闹钟、秒表、计时器和专注页。主要接口为 Show、Refresh、LocalizeCities。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#pragma once
#include "i18n/localization.h"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "workspace/clock/clock_map.h"
#include "runtime/clock_rules.h"
#include "runtime/time_session.h"
#include "ui/canvas.h"
#include "ui/controls.h"
#include "ui/layout_snapshot.h"
#include "ui/theme.h"
#include "ui/workspace_layout.h"
#include "ui/workspace_tokens.h"
#include "workspace/shared/workspace_window.h"

namespace dw::app {

// 功能：时钟与专注完整应用窗口。
// 生命周期：App 持有一个实例；Show 创建原生窗口，关闭按钮隐藏窗口但不停止任何
//       计时（C1：关闭窗口、切页、移除卡片都不等于停止计时）。析构不触碰会话。
class ClockWindow final : public WorkspaceWindow {
  friend struct WorkspacePreview;
 public:
  ClockWindow(runtime::TimeSession* session, std::vector<runtime::CityEntry> cities,
              ui::WorkspaceTokens tokens, ui::ThemePreference theme, std::string accent,
              std::function<void()> on_session_changed);
  ~ClockWindow() override;
  ClockWindow(const ClockWindow&) = delete;
  ClockWindow& operator=(const ClockWindow&) = delete;

  // 功能：在指定物理矩形创建或前置窗口。
  // 参数：physical_rect 为屏幕物理像素；dpi 为目标显示器 DPI；dip 尺寸由两者换算。
  // 返回：创建失败返回 false 并写 *error；已创建时只前置并刷新。
  bool Show(HWND owner, const RECT& physical_rect, UINT dpi, std::string* error);
  // 功能：数据或到期状态变化后重绘；不读取到期队列、不写会话。
  void Refresh();
  void LocalizeCities(const std::vector<runtime::CityEntry>& cities);
  // 功能：切换页签并退出时间预览；索引夹取到 0..4。
  void SetTab(int index);
  int current_tab() const { return tab_; }
  // 功能：最近一次完成的布局快照。首帧绘制前为空。
  const ui::LayoutSnapshot& snapshot() const { return snapshot_; }

 protected:
  void OnPaint(ui::Canvas& canvas) override;
  void OnLocaleChanged() override { SetTitle(i18n::TW(i18n::S::kClockClockAndFocus)); OnResize(); }
  void OnResize() override;
  void OnMinimized() override;
  void OnRestored() override;
  void OnDpiChanged() override;
  void OnThemeChanged() override;
  bool HeaderControl(float x, float y) const override {
    const ui::SnapshotElement* item = nullptr;
    return ui::HitSnapshot(snapshot_, x, y, &item);
  }
  bool OnMouseDown(float x, float y, int button) override;
  void OnMouseMove(float x, float y, bool down) override;
  void OnMouseUp(float x, float y, int button) override;
  void OnMouseWheel(float x, float y, int delta) override;
  bool OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) override;
  bool WantsHandCursor(float x, float y) override;
  bool OnClose() override;
  void OnDestroyed() override;
  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override;
  int AccessibleChildCount() const override;
  bool AccessibleChild(int index, ui::AccessibleNode* node) const override;
  bool AccessibleHitTest(float x, float y, int* action_id) const override;
  void AccessibleInvoke(int action_id) override;
  void AccessibleFocus(int action_id) override;

 private:
  enum Tab { kWorld = 0, kAlarm, kStopwatch, kTimer, kFocus, kTabCount };
  struct SimpleRow {
    std::string id;
    ui::RectF rect;
  };
  struct WorldCardView {
    runtime::CityEntry city;
    runtime::CityTime time;
    runtime::SunTimes sun;
    ui::RectF rect;
  };
  struct TabStrip {
    std::vector<int> visible;
    std::vector<ui::RectF> rects;
    ui::RectF more;
    bool overflow = false;
  };

  void Layout(ui::Canvas* canvas);
  void BuildTabStrip(ui::SnapshotBuilder& builder);
  void BuildWorld(ui::SnapshotBuilder& builder, ui::Canvas* canvas, int64_t now_unix_ms);
  void BuildAlarm(ui::SnapshotBuilder& builder, int64_t now_unix_ms);
  void BuildStopwatch(ui::SnapshotBuilder& builder, int64_t now_unix_ms);
  void BuildTimer(ui::SnapshotBuilder& builder, int64_t now_unix_ms);
  void BuildFocus(ui::SnapshotBuilder& builder, int64_t now_unix_ms);
  void PaintTopBand(ui::Canvas& canvas);
  void PaintWorld(ui::Canvas& canvas, int64_t now_unix_ms);
  void PaintAlarm(ui::Canvas& canvas);
  void PaintStopwatch(ui::Canvas& canvas, int64_t now_unix_ms);
  void PaintTimer(ui::Canvas& canvas, int64_t now_unix_ms);
  void PaintFocus(ui::Canvas& canvas, int64_t now_unix_ms);
  void PaintStatus(ui::Canvas& canvas);

  void Activate(const ui::SnapshotElement& element);
  void ActivateCommand(const std::string& command);
  void ActivateTab(int tab);
  void ActivateFocused();
  void CycleFocus(bool reverse);
  void FocusId(const std::string& id);
  void SyncHover(float x, float y);
  void SetStatus(const std::string& text, bool error);
  void UpdateTickTimer();
  void ExitPreview();
  void AdjustPreview(int64_t delta_ms);
  int64_t DisplayNowMs() const;
  void ResetTimerInput();
  void AppendTimerDigit(int digit);
  void BackspaceTimerInput();
  void BumpTimerField(int delta);
  void AddCity(float x = -1, float y = -1);
  void AddAlarm(std::string id = {});
  void AddTimer();
  void ApplyFocusPreset(int command);
  bool RunSessionCommand(const std::string& id, const char* command);
  bool RunAlarmCommand(const std::string& id, const char* command);
  void ShowMoreMenu();
  void ShowCityMenu(const std::string& city_id);
  void ShowAlarmMenu(const std::string& alarm_id);
  void ShowFocusSettings();
  void ShowTimerCardMenu(const std::string& session_id);
  POINT ScreenPoint(float x, float y) const;

  runtime::TimerSession* EnsureStopwatch();
  runtime::TimerSession* EnsureFocus();
  const runtime::TimerSession* Stopwatch() const;
  const runtime::TimerSession* FocusSession() const;
  const ui::Palette& ThemePalette() const;
  const ui::WorkspaceTokens::Palette& WorkspaceColors() const;
  std::string TabLabel(int tab) const;
  std::string Tr(const char* zh, const char* en) const;
  std::wstring Wide(const std::string& text) const;
  ui::TextStyle Style(float size, int weight, ui::TextAlign align = ui::TextAlign::kLeft,
                      ui::TextVAlign valign = ui::TextVAlign::kCenter) const;
  ui::ControlState ControlStateFor(const std::string& id) const;
  void SetTickTimer(UINT interval);

  runtime::TimeSession* session_ = nullptr;
  std::vector<runtime::CityEntry> catalog_;
  std::vector<runtime::CityEntry> visible_;
  ui::WorkspaceTokens workspace_tokens_;
  ui::ThemePreference theme_preference_ = ui::ThemePreference::kSystem;
  std::string accent_;
  std::function<void()> on_session_changed_;

  int tab_ = kWorld;
  ui::WorkspaceLayout workspace_;
  ui::LayoutSnapshot snapshot_;
  uint64_t layout_generation_ = 0;
  int64_t now_unix_ms_ = 0;
  UINT layout_dpi_ = 96;
  RECT show_rect_{};

  TabStrip tabs_;
  ui::RectF plus_rect_;

  Microsoft::WRL::ComPtr<ID2D1PathGeometry> land_;
  MapViewport map_;
  void PaintLand(ui::Canvas& canvas, int64_t utc);
  void PersistCities();
  std::vector<WorldCardView> cards_;
  std::vector<CityMarker> markers_;
  ui::RectF map_area_;
  ui::RectF card_view_;
  ui::RectF card_track_;
  int card_columns_ = 1;
  int card_rows_ = 1;
  float city_label_width_ = 120.0f;
  int dropped_city_labels_ = 0;
  float page_scroll_ = 0.0f;
  float page_scroll_max_ = 0.0f;
  float card_scroll_ = 0.0f;
  float card_scroll_max_ = 0.0f;
  bool short_page_ = false;

  bool preview_active_ = false;
  bool preview_hover_ = false;
  int64_t preview_offset_ms_ = 0;
  ui::RectF preview_bar_;
  ui::RectF preview_now_;

  std::vector<SimpleRow> alarm_rows_;
  float alarm_scroll_ = 0.0f;
  float alarm_scroll_max_ = 0.0f;

  ui::RectF stopwatch_text_;
  std::vector<SimpleRow> timer_rows_;
  ui::RectF timer_cards_view_;
  float timer_scroll_ = 0.0f;
  float timer_scroll_max_ = 0.0f;
  ui::RectF lap_view_;
  float lap_scroll_ = 0.0f;
  float lap_scroll_max_ = 0.0f;

  int timer_field_ = 0;
  int timer_sound_ = 0;
  float recent_width_=0;
  std::string timer_fields_[3] = {"0", "15", "0"};
  ui::RectF timer_fields_rect_[3];
  ui::RectF timer_start_rect_;

  ui::RectF focus_ring_;
  float focus_radius_ = 90.0f;

  std::string status_;
  bool status_error_ = false;
  int64_t status_until_ms_ = 0;

  std::string hover_id_;
  std::string focused_id_;
  std::string pressed_id_;
  bool tracking_leave_ = false;
  UINT_PTR tick_timer_ = 0;
  UINT tick_interval_ = 0;
  std::vector<std::string> action_ids_;
};

}  // namespace dw::app
