// 清单导航与任务编辑。主要接口为 Show、Refresh、SetSmartList。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#pragma once
#include "ui/ui_standard.h"
#include "i18n/localization.h"
#include "content/content_store.h"
#include <array>

#include <windows.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "calendar/calendar_model.h"
#include "ui/layout_snapshot.h"
#include "ui/theme.h"
#include "workspace/shared/workspace_window.h"
#include "ui/workspace_layout.h"
#include "ui/workspace_tokens.h"

namespace dw::content {
class Store;
struct Task;
}  // namespace dw::content

namespace dw::config {
struct UserSettings;
}

namespace dw::app {

// 功能：左栏内置清单。自定义清单用 kList 加 ID 表达。
enum class TodoSmartList { kToday, kPlanned, kAll, kFlagged, kUrgent, kDone, kList };

struct TodoCallbacks {
  std::function<void(const std::string&)> copy;
  std::function<void()> on_changed;
  std::function<void(const std::string& task_id)> on_open_task;
  std::function<void(const std::string& message)> on_error;
};

class TodoWindow final : public WorkspaceWindow {
 public:
  TodoWindow(content::Store* store, const config::UserSettings* settings,
             ui::WorkspaceTokens workspace_tokens, ui::ThemePreference theme, std::string accent,
             TodoCallbacks callbacks);
  ~TodoWindow() override;
  TodoWindow(const TodoWindow&) = delete;
  TodoWindow& operator=(const TodoWindow&) = delete;

  bool Show(HWND owner, const RECT& physical_rect, UINT dpi, std::string* error);
  void Refresh();
  void SetSmartList(TodoSmartList list, const std::string& list_id = std::string());
  void SetSelectedTask(const std::string& task_id);
  const ui::LayoutSnapshot& snapshot() const { return snapshot_; }

  int AccessibleChildCount() const override;
  bool AccessibleChild(int index, ui::AccessibleNode* node) const override;
  bool AccessibleHitTest(float x, float y, int* action_id) const override;
  void AccessibleInvoke(int action_id) override;
  void AccessibleFocus(int action_id) override;

 protected:
  void OnPaint(ui::Canvas& canvas) override;
  void OnLocaleChanged() override { SetTitle(i18n::TW(i18n::S::kTodoWindowTitle)); OnResize(); }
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
  void Rebuild();
  void CollectTasks();
  void ToggleTask(const std::string& task_id);
  void DeleteSelected();
  void DrawRail(ui::Canvas& canvas);
  void DrawList(ui::Canvas& canvas);
  void LayoutSheet(ui::SnapshotBuilder& builder);
  void DrawSheet(ui::Canvas& canvas);
  void EditControls();
  void BeginDraft(std::string date = {});
  bool SaveDraft();
  void CreateList();
  void Command(std::string id);
  LRESULT OnMessage(UINT message, WPARAM wp, LPARAM lp) override;
  bool OnClose() override;
  void OnDestroyed() override;
  void Activate(const ui::SnapshotElement& element);
  std::string SmartListTitle() const;

  content::Store* store_ = nullptr;
  const config::UserSettings* settings_ = nullptr;
  ui::WorkspaceTokens workspace_tokens_;
  ui::ThemePreference theme_preference_ = ui::ThemePreference::kSystem;
  std::string accent_;
  TodoCallbacks callbacks_;

  ui::WorkspaceLayout layout_;
  ui::LayoutSnapshot snapshot_;
  mutable ui::SnapshotActionIndex action_index_;
  std::vector<const content::Task*> tasks_;
  std::vector<ui::RectF> smart_rows_;
  std::vector<ui::RectF> custom_rows_;
  std::vector<ui::RectF> task_rows_;
  std::vector<std::string> custom_list_ids_;

  TodoSmartList smart_ = TodoSmartList::kAll;
  std::string list_id_;
  std::string selected_task_;
  std::string status_;
  struct Group {
    std::wstring title;
    ui::RectF rect;
    ui::Color ink;
    bool major;
  };
  std::vector<Group> groups_;
  std::array<int, 6> counts_{};
  std::vector<int> list_counts_;
  int completed_ = 0;
  ui_standard::SidebarMotion rail_slide_;
  bool collapsed_ = false, show_done_ = false, draft_ = false, sheet_ = false, templates_ = false;
  std::string query_, date_, draft_time_, pressed_, hover_;
  content::TaskDetails details_;
  content::ListStyle style_;
  ui::RectF sheet_rect_, picker_, draft_rect_, search_, viewport_;
  int picker_mode_ = 0;
  std::vector<std::wstring> choices_;
  HWND fields_[6]{};
  HFONT font_ = nullptr;
  HBRUSH paper_ = nullptr;
  float scroll_ = 0, max_scroll_ = 0, rail_scroll_ = 0, rail_max_ = 0;
  int hover_action_ = 0;
  uint64_t generation_ = 1;
};

}  // namespace dw::app
