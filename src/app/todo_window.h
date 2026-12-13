#pragma once

#include <windows.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "calendar/calendar_model.h"
#include "ui/layout_snapshot.h"
#include "ui/theme.h"
#include "ui/window.h"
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
enum class TodoSmartList { kToday, kPlanned, kAll, kDone, kList };

struct TodoCallbacks {
  std::function<void()> on_changed;
  std::function<void(const std::string& task_id)> on_open_task;
  std::function<void(const std::string& list_id)> on_request_create;
  std::function<void(const std::string& message)> on_error;
};

class TodoWindow final : public ui::Window {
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
  void DrawDetail(ui::Canvas& canvas);
  void Activate(const ui::SnapshotElement& element);
  ui::TextStyle Style(float size, int weight) const;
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

  TodoSmartList smart_ = TodoSmartList::kToday;
  std::string list_id_;
  std::string selected_task_;
  std::string status_;
  float list_width_ = 0.0f;
  float scroll_ = 0.0f;
  bool dragging_separator_ = false;
  int hover_action_ = 0;
  uint64_t generation_ = 1;
};

}  // namespace dw::app
