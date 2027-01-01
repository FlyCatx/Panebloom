// 日历视图、日期导航与日程编辑。主要接口为 Show、Refresh、SetView。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#pragma once
#include "i18n/localization.h"

#include <windows.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "calendar/calendar_model.h"
#include "content/agenda_query.h"
#include "ui/layout_snapshot.h"
#include "ui/theme.h"
#include "workspace/shared/workspace_window.h"
#include "ui/workspace_layout.h"
#include "ui/workspace_tokens.h"

namespace dw::content {
class Store;
}
namespace dw::config {
struct UserSettings;
}

namespace dw::app {

// 功能：四种主视图。切换视图不丢选中日期，也不写对象历史。
enum class CalendarViewMode { kMonth, kWeek, kDay, kYear };

// 功能：窗口事件处理回调。
struct CalendarCallbacks {
  std::function<void()> on_changed;
  // 实例键来自 AgendaItem::instance_key；App 据此定位原对象或实例例外。
  std::function<void(const std::string& instance_key)> on_open_item;
  std::function<void(const calendar::Date& date, bool quick)> on_request_create;
  std::function<void(const std::string& message)> on_content_error;
};

class CalendarWindow final : public WorkspaceWindow {
 public:
  CalendarWindow(content::Store* store, const config::UserSettings* settings,
                 ui::WorkspaceTokens workspace_tokens, ui::ThemePreference theme,
                 std::string accent, CalendarCallbacks callbacks);
  ~CalendarWindow() override;
  CalendarWindow(const CalendarWindow&) = delete;
  CalendarWindow& operator=(const CalendarWindow&) = delete;

  // 功能：创建并显示窗口。physical_rect 为屏幕物理像素矩形。
  bool Show(HWND owner, const RECT& physical_rect, UINT dpi, std::string* error);
  void Refresh();
  void SetView(CalendarViewMode view);
  CalendarViewMode view() const { return view_; }
  void SetSelectedDate(const calendar::Date& date);
  const calendar::Date& selected_date() const { return selected_; }
  void SetModelMonth(int year, int month);
  // 功能：分类显隐只影响展示，不删除数据也不取消提醒。
  void SetCategoryVisible(const std::string& category_id, bool visible);
  bool CategoryVisible(const std::string& category_id) const;
  // 功能：注入农历/节气文本；为空时不显示，保留公历与已知数据。
  void SetLunarProvider(std::function<std::string(const calendar::Date&)> provider);
  const ui::LayoutSnapshot& snapshot() const { return snapshot_; }

  // AccessibleHost：自绘网格与行由同一份快照暴露，不与编辑子窗重复朗读。
  int AccessibleChildCount() const override;
  bool AccessibleChild(int index, ui::AccessibleNode* node) const override;
  bool AccessibleHitTest(float x, float y, int* action_id) const override;
  void AccessibleInvoke(int action_id) override;
  void AccessibleFocus(int action_id) override;

 protected:
  void OnPaint(ui::Canvas& canvas) override;
  void OnLocaleChanged() override { SetTitle(i18n::TW(i18n::S::kCalWindowTitle)); OnResize(); }
  void OnResize() override;
  void OnDpiChanged() override;
  void OnThemeChanged() override;
  bool OnMouseDown(float x, float y, int button) override;
  void OnMouseMove(float x, float y, bool down) override;
  void OnMouseUp(float x, float y, int button) override;
  void OnMouseDoubleClick(float x, float y) override;
  void OnMouseWheel(float x, float y, int delta) override;
  bool OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) override;
  bool WantsHandCursor(float x, float y) override;
  bool HeaderControl(float x, float y) const override;

 private:
  // 功能：重排一次。所有矩形、文本基线与动作都在这里产生，绘制与命中共用。
  void Rebuild();
  void QueryVisibleRange();
  void DrawTopBand(ui::Canvas& canvas);
  void DrawRail(ui::Canvas& canvas);
  void DrawTitleBand(ui::Canvas& canvas);
  void DrawMonth(ui::Canvas& canvas);
  void DrawTimeGrid(ui::Canvas& canvas);
  void DrawYear(ui::Canvas& canvas);
  void DrawCellContent(ui::Canvas& canvas, int cell_index);
  void Navigate(int months);
  void GoToday();
  void SelectDate(const calendar::Date& date);
  void Activate(const ui::SnapshotElement& element);
  void SetModelMonthFromDate(const calendar::Date& date);
  // 功能：取某天对当前分类显隐可见的议程条目。
  std::vector<const content::AgendaItem*> VisibleItemsForDay(const std::string& day) const;
  // 功能：一格能放几条事件条（已为“另 N 项”预留一行）。
  int EventBarCapacity(const ui::RectF& cell) const;
  // 功能：第 index 条事件条的矩形；绘制与命中共用同一函数。
  ui::RectF EventBarRect(const ui::RectF& cell, int index) const;
  std::string MonthTitleText() const;
  ui::TextStyle Style(float size, int weight) const;
  ui::RectF CellRect(int index) const;
  float Scale() const { return dpi() / 96.0f; }

  content::Store* store_ = nullptr;
  const config::UserSettings* settings_ = nullptr;
  ui::WorkspaceTokens workspace_tokens_;
  ui::ThemePreference theme_preference_ = ui::ThemePreference::kSystem;
  std::string accent_;
  CalendarCallbacks callbacks_;

  ui::WorkspaceLayout layout_;
  ui::LayoutSnapshot snapshot_;
  // 动作 ID 在刷新后保持不变；const 的可访问查询也会分配新 ID，故为 mutable。
  mutable ui::SnapshotActionIndex action_index_;
  content::AgendaResult agenda_;
  std::vector<calendar::Date> grid_dates_;
  std::vector<ui::RectF> category_rows_;
  // 分类按 sort 排序后的 ID 顺序；行、快照、显隐与绘制都按这一个顺序取数据。
  std::vector<std::string> category_ids_;
  std::vector<ui::RectF> mini_cells_;
  std::vector<ui::RectF> segment_items_;
  std::vector<ui::RectF> title_buttons_;
  std::map<std::string, bool> category_visible_;
  std::function<std::string(const calendar::Date&)> lunar_provider_;

  CalendarViewMode view_ = CalendarViewMode::kMonth;
  calendar::Date today_;
  calendar::Date selected_;
  int model_year_ = 0;
  int model_month_ = 1;
  float time_scroll_ = -392.0f;
  std::string drag_key_;
  float drag_x_ = 0, drag_y_ = 0;
  calendar::Date FirstDay() const;
  void BuildTimeline(ui::SnapshotBuilder& builder);
  void Search();
  // 用户拖动分隔条后的中栏宽度；0 表示沿用 token 默认值。
  float list_width_ = 0.0f;
  bool dragging_separator_ = false;
  int pressed_action_ = 0;
  int hover_action_ = 0;
  uint64_t generation_ = 1;
};

}  // namespace dw::app
