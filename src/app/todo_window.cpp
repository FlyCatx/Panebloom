#include "app/todo_window.h"
#include "app/workspace_rail.h"

#include <algorithm>
#include <cmath>

#include "common/strings.h"
#include "config/settings.h"
#include "content/content_store.h"
#include "i18n/localization.h"
#include "ui/controls.h"

namespace dw::app {
namespace {

constexpr float kTaskRowHeight = 44.0f;
constexpr float kCheckboxSize = 20.0f;

bool TaskLess(const content::Task* a, const content::Task* b) {
  if (a->done != b->done) return !a->done;
  if (a->due_date != b->due_date) {
    if (a->due_date.empty()) return false;
    if (b->due_date.empty()) return true;
    return a->due_date < b->due_date;
  }
  if (a->sort != b->sort) return a->sort < b->sort;
  return a->id < b->id;
}

}  // namespace

TodoWindow::TodoWindow(content::Store* store, const config::UserSettings* settings,
                       ui::WorkspaceTokens workspace_tokens, ui::ThemePreference theme,
                       std::string accent, TodoCallbacks callbacks)
    : store_(store),
      settings_(settings),
      workspace_tokens_(std::move(workspace_tokens)),
      theme_preference_(theme),
      accent_(std::move(accent)),
      callbacks_(std::move(callbacks)) {}

TodoWindow::~TodoWindow() = default;

bool TodoWindow::Show(HWND owner, const RECT& physical_rect, UINT dpi, std::string* error) {
  (void)dpi;
  ui::Window::Options options;
  options.class_name = L"DesktopWidgetTodoWindow";
  options.title = Utf8ToUtf16(i18n::T(i18n::S::kTodoWindowTitle));
  options.width_dip = 1000;
  options.height_dip = 660;
  options.min_width_dip = 640;
  options.min_height_dip = 460;
  options.close_hides = true;
  options.inset_sidebar = true;
  options.tiling = true;
  if (!Create(owner, options, error)) return false;
  SetWindowPos(hwnd(), nullptr, physical_rect.left, physical_rect.top,
               physical_rect.right - physical_rect.left, physical_rect.bottom - physical_rect.top,
               SWP_NOZORDER | SWP_NOACTIVATE);
  SetTheme(theme_preference_, accent_);
  Rebuild();
  Invalidate();
  return true;
}

void TodoWindow::Refresh() {
  Rebuild();
  Invalidate();
}

void TodoWindow::SetSmartList(TodoSmartList list, const std::string& list_id) {
  smart_ = list;
  list_id_ = list_id;
  selected_task_.clear();
  scroll_ = 0.0f;
  Refresh();
}

void TodoWindow::SetSelectedTask(const std::string& task_id) {
  selected_task_ = task_id;
  Refresh();
}

ui::TextStyle TodoWindow::Style(float size, int weight) const {
  ui::TextStyle style;
  style.family = tokens().typography.cjk_family;
  style.size = size;
  style.weight = weight;
  return style;
}

std::string TodoWindow::SmartListTitle() const {
  switch (smart_) {
    case TodoSmartList::kToday:
      return i18n::T(i18n::S::kTodoToday);
    case TodoSmartList::kPlanned:
      return i18n::T(i18n::S::kTodoPlanned);
    case TodoSmartList::kAll:
      return i18n::T(i18n::S::kTodoAll);
    case TodoSmartList::kDone:
      return i18n::T(i18n::S::kTodoDone);
    case TodoSmartList::kList: {
      if (store_) {
        if (const content::TaskList* list = store_->FindList(list_id_)) return list->name;
      }
      return i18n::T(i18n::S::kTodoAll);
    }
  }
  return i18n::T(i18n::S::kTodoAll);
}

void TodoWindow::CollectTasks() {
  tasks_.clear();
  if (!store_) return;
  const calendar::Date today = calendar::TodayLocal();
  const std::string today_text = calendar::FormatDate(today);
  switch (smart_) {
    case TodoSmartList::kToday:
      // 今天显示当日项目，逾期单列在前面。
      for (const content::Task& task : store_->tasks()) {
        if (task.done || task.due_date.empty()) continue;
        if (task.due_date <= today_text) tasks_.push_back(&task);
      }
      break;
    case TodoSmartList::kPlanned:
      for (const content::Task& task : store_->tasks()) {
        if (task.done || task.due_date.empty()) continue;
        tasks_.push_back(&task);
      }
      break;
    case TodoSmartList::kAll:
      for (const content::Task& task : store_->tasks()) tasks_.push_back(&task);
      break;
    case TodoSmartList::kDone:
      for (const content::Task& task : store_->tasks()) {
        if (task.done) tasks_.push_back(&task);
      }
      break;
    case TodoSmartList::kList:
      for (const content::Task& task : store_->tasks()) {
        if (task.list_id == list_id_) tasks_.push_back(&task);
      }
      break;
  }
  std::stable_sort(tasks_.begin(), tasks_.end(), TaskLess);
}

void TodoWindow::Rebuild() {
  const ui::RectF body = body_rect();
  if (body.Width() < 1.0f || body.Height() < 1.0f) return;
  ++generation_;
  CollectTasks();

  ui::WorkspaceSpec spec;
  spec.mode = ui::WorkspaceMode::kThreeColumn;
  spec.columns = 1;
  spec.column_min = 270;
  spec.inset = workspace_tokens_.rail_inset;
  spec.rail_width = workspace_tokens_.rail_width;
  spec.list_width = list_width_ > 0.0f ? list_width_ : workspace_tokens_.list_width;
  spec.content_gap = workspace_tokens_.content_gap;
  layout_ = ui::ComputeWorkspace(body.Width(), body.Height(), spec, workspace_tokens_);

  smart_rows_.clear();
  custom_rows_.clear();
  custom_list_ids_.clear();
  float top = layout_.rail.top + 34.0f;
  for (int i = 0; i < 4; ++i) {
    smart_rows_.push_back(ui::RectF{layout_.rail.left + 10.0f, top, layout_.rail.right - 10.0f,
                                    top + workspace_tokens_.rail_row});
    top += workspace_tokens_.rail_row + 2.0f;
  }
  top += 12.0f;
  if (store_) {
    for (const content::TaskList& list : store_->lists()) {
      if (top + workspace_tokens_.rail_row > layout_.rail.bottom) break;
      custom_rows_.push_back(ui::RectF{layout_.rail.left + 10.0f, top, layout_.rail.right - 10.0f,
                                       top + workspace_tokens_.rail_row});
      custom_list_ids_.push_back(list.id);
      top += workspace_tokens_.rail_row + 2.0f;
    }
  }

  task_rows_.clear();
  const float header_height = 56.0f;
  const float rows_top = layout_.list.top + header_height;
  for (size_t i = 0; i < tasks_.size(); ++i) {
    const float row_top = rows_top + static_cast<float>(i) * kTaskRowHeight - scroll_;
    task_rows_.push_back(ui::RectF{layout_.list.left, row_top, layout_.list.right,
                                   row_top + kTaskRowHeight});
  }

  ui::SnapshotBuilder builder(generation_, body.Width(), body.Height(), dpi());
  ui::SnapshotAction create;
  create.kind = ui::SnapshotActionKind::kTool;
  create.target = "new";
  auto& add = builder.Add("new", {body.right-120, 9, body.right-12, 43}, create);
  add.accessible_name = Utf8ToUtf16(i18n::T(i18n::S::kTodoAdd));
  add.focus_order = builder.NextFocusOrder();
  const char* smart_targets[4] = {"today", "planned", "all", "done"};
  for (size_t i = 0; i < smart_rows_.size(); ++i) {
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kRailRow;
    action.target = smart_targets[i];
    ui::SnapshotElement& element =
        builder.Add(std::string("smart:") + smart_targets[i], smart_rows_[i], action);
    element.clip = layout_.rail;
    element.focus_order = builder.NextFocusOrder();
    element.selected = smart_ == static_cast<TodoSmartList>(i);
  }
  for (size_t i = 0; i < custom_rows_.size(); ++i) {
    ui::SnapshotAction action;
    action.kind = ui::SnapshotActionKind::kRailRow;
    action.target = custom_list_ids_[i];
    ui::SnapshotElement& element =
        builder.Add("list:" + custom_list_ids_[i], custom_rows_[i], action);
    element.clip = layout_.rail;
    element.focus_order = builder.NextFocusOrder();
    element.selected = smart_ == TodoSmartList::kList && list_id_ == custom_list_ids_[i];
  }
  for (size_t i = 0; i < task_rows_.size(); ++i) {
    const content::Task& task = *tasks_[i];
    // 勾选圈与标题分开命中：圆圈只完成，标题只打开。
    const ui::RectF check{task_rows_[i].left + 14.0f,
                          (task_rows_[i].top + task_rows_[i].bottom - kCheckboxSize) * 0.5f,
                          task_rows_[i].left + 14.0f + kCheckboxSize,
                          (task_rows_[i].top + task_rows_[i].bottom + kCheckboxSize) * 0.5f};
    ui::SnapshotAction check_action;
    check_action.kind = ui::SnapshotActionKind::kTool;
    check_action.target = "done:" + task.id;
    ui::SnapshotElement& check_element =
        builder.Add("check:" + task.id, check, check_action);
    check_element.clip = layout_.list;
    check_element.focus_order = builder.NextFocusOrder();
    check_element.selected = task.done;

    ui::SnapshotAction row_action;
    row_action.kind = ui::SnapshotActionKind::kListRow;
    row_action.target = task.id;
    ui::SnapshotElement& row_element = builder.Add(
        "task:" + task.id,
        ui::RectF{check.right + 8.0f, task_rows_[i].top, task_rows_[i].right - 8.0f,
                  task_rows_[i].bottom},
        row_action);
    row_element.clip = layout_.list;
    row_element.focus_order = builder.NextFocusOrder();
    row_element.selected = selected_task_ == task.id;
  }
  snapshot_ = builder.Take();
}

void TodoWindow::DrawRail(ui::Canvas& canvas) {
  const auto& ws = ui::WorkspacePalette(workspace_tokens_, theme().dark);
  const auto& palette = theme().palette;
  if (layout_.rail.Width() <= 0.0f) return;
  PaintRail(canvas, layout_.rail, ws);
  const char* labels[4] = {i18n::T(i18n::S::kTodoToday), i18n::T(i18n::S::kTodoPlanned),
                           i18n::T(i18n::S::kTodoAll), i18n::T(i18n::S::kTodoDone)};
  for (size_t i = 0; i < smart_rows_.size(); ++i) {
    const bool selected = smart_ == static_cast<TodoSmartList>(i);
    if (selected) {
      canvas.FillRoundRect(smart_rows_[i], workspace_tokens_.segment_inset, ws.rail_selected);
    }
    canvas.DrawTextUtf8(labels[i],
                        ui::RectF{smart_rows_[i].left + 10.0f, smart_rows_[i].top,
                                  smart_rows_[i].right - 34.0f, smart_rows_[i].bottom},
                        Style(13.0f, selected ? 600 : 400),
                        selected ? palette.text : palette.secondary);
    // 计数右对齐：每个清单按自己的谓词统计，不能共用“全部未完成”。
    int count = 0;
    if (store_) {
      const std::string today_text = calendar::FormatDate(calendar::TodayLocal());
      switch (static_cast<TodoSmartList>(i)) {
        case TodoSmartList::kToday:
          for (const content::Task& task : store_->tasks()) {
            if (!task.done && !task.due_date.empty() && task.due_date <= today_text) ++count;
          }
          break;
        case TodoSmartList::kPlanned:
          for (const content::Task& task : store_->tasks()) {
            if (!task.done && !task.due_date.empty()) ++count;
          }
          break;
        case TodoSmartList::kAll:
          for (const content::Task& task : store_->tasks()) {
            if (!task.done) ++count;
          }
          break;
        case TodoSmartList::kDone:
          for (const content::Task& task : store_->tasks()) {
            if (task.done) ++count;
          }
          break;
        case TodoSmartList::kList:
          break;
      }
    }
    ui::TextStyle count_style = Style(11.0f, 400);
    count_style.align = ui::TextAlign::kRight;
    canvas.DrawTextUtf8(std::to_string(count),
                        ui::RectF{smart_rows_[i].left, smart_rows_[i].top,
                                  smart_rows_[i].right - 10.0f, smart_rows_[i].bottom},
                        count_style, palette.secondary);
  }
  for (size_t i = 0; i < custom_rows_.size(); ++i) {
    const bool selected = smart_ == TodoSmartList::kList && list_id_ == custom_list_ids_[i];
    if (selected) {
      canvas.FillRoundRect(custom_rows_[i], workspace_tokens_.segment_inset, ws.rail_selected);
    }
    std::string name = custom_list_ids_[i];
    if (store_) {
      if (const content::TaskList* list = store_->FindList(custom_list_ids_[i])) {
        name = list->name;
      }
    }
    canvas.DrawTextUtf8(name,
                        ui::RectF{custom_rows_[i].left + 10.0f, custom_rows_[i].top,
                                  custom_rows_[i].right - 10.0f, custom_rows_[i].bottom},
                        Style(13.0f, selected ? 600 : 400),
                        selected ? palette.text : palette.secondary);
  }
}

void TodoWindow::DrawList(ui::Canvas& canvas) {
  const auto& palette = theme().palette;
  if (layout_.list.Width() <= 0.0f) return;
  canvas.FillRect(layout_.list, palette.window);
  canvas.DrawTextUtf8(SmartListTitle(),
                      ui::RectF{layout_.list.left + 16.0f, layout_.list.top + 12.0f,
                                layout_.list.right - 16.0f, layout_.list.top + 34.0f},
                      Style(13.0f, 700), palette.text);
  canvas.DrawTextUtf8(i18n::F(i18n::S::kTodoTaskCount, std::to_string(tasks_.size())),
                      ui::RectF{layout_.list.left + 16.0f, layout_.list.top + 32.0f,
                                layout_.list.right - 16.0f, layout_.list.top + 50.0f},
                      Style(11.0f, 400), palette.secondary);
  canvas.DrawLine(layout_.list.right - 1.0f, layout_.list.top, layout_.list.right - 1.0f,
                  layout_.list.bottom, palette.divider, 1.0f);

  canvas.PushClip(ui::RectF{layout_.list.left, layout_.list.top + 56.0f, layout_.list.right,
                            layout_.list.bottom});
  for (size_t i = 0; i < tasks_.size() && i < task_rows_.size(); ++i) {
    const ui::RectF& row = task_rows_[i];
    if (row.bottom < layout_.list.top + 56.0f || row.top > layout_.list.bottom) continue;
    const content::Task& task = *tasks_[i];
    const bool selected = selected_task_ == task.id;
    if (selected) {
      canvas.FillRoundRect(row.Inset(6.0f), workspace_tokens_.segment_inset,
                           ui::WithAlpha(palette.focus, 0.12f));
    }
    const ui::RectF check{row.left + 14.0f, (row.top + row.bottom - kCheckboxSize) * 0.5f,
                          row.left + 14.0f + kCheckboxSize,
                          (row.top + row.bottom + kCheckboxSize) * 0.5f};
    canvas.StrokeRoundRect(check, kCheckboxSize * 0.5f, palette.border, 1.2f);
    if (task.done) {
      canvas.DrawCheck(check.Inset(4.0f), palette.success, 1.6f);
    }
    ui::TextStyle title_style = Style(13.0f, task.done ? 400 : 600);
    canvas.DrawTextUtf8(std::string(task.details.priority, '!') + (task.details.priority ? " " : "") + task.title,
                        ui::RectF{check.right + 8.0f, row.top, row.right - 8.0f, row.top + 26.0f},
                        title_style, task.done ? palette.disabled : palette.text);
    if (!task.due_date.empty()) {
      ui::TextStyle due_style = Style(11.0f, 400);
      const bool overdue = !task.done && task.due_date < calendar::FormatDate(calendar::TodayLocal());
      canvas.DrawTextUtf8(task.due_date + "  " + task.due_time,
                          ui::RectF{check.right + 8.0f, row.top + 24.0f, row.right - 8.0f,
                                    row.bottom - 2.0f},
                          due_style, overdue ? palette.error : palette.secondary);
    }
  }
  canvas.PopClip();
  if (tasks_.empty()) {
    ui::TextStyle style = Style(12.0f, 400);
    style.align = ui::TextAlign::kCenter;
    canvas.DrawTextUtf8(i18n::T(i18n::S::kTodoEmpty),
                        ui::RectF{layout_.list.left + 16.0f, layout_.list.top + 120.0f,
                                  layout_.list.right - 16.0f, layout_.list.top + 160.0f},
                        style, palette.secondary);
  }
}

void TodoWindow::DrawDetail(ui::Canvas& canvas) {
  const auto& palette = theme().palette;
  const ui::RectF pane = layout_.content;
  if (pane.Width() <= 0.0f) return;
  const content::Task* task = selected_task_.empty() || !store_
                                  ? nullptr
                                  : store_->FindTask(selected_task_);
  if (!task) {
    ui::TextStyle style = Style(12.0f, 400);
    style.align = ui::TextAlign::kCenter;
    canvas.DrawTextUtf8(i18n::T(i18n::S::kTodoSelectHint),
                        ui::RectF{pane.left, pane.top + 80.0f, pane.right, pane.top + 120.0f},
                        style, palette.secondary);
    return;
  }
  canvas.DrawTextUtf8(task->title,
                      ui::RectF{pane.left + 24.0f, pane.top + 20.0f, pane.right - 24.0f,
                                pane.top + 64.0f},
                      Style(22.0f, 700), palette.text);
  std::string list_name = task->list_id;
  if (const content::TaskList* list = store_->FindList(task->list_id)) list_name = list->name;
  canvas.DrawTextUtf8(list_name,
                      ui::RectF{pane.left + 24.0f, pane.top + 64.0f, pane.right - 24.0f,
                                pane.top + 88.0f},
                      Style(12.0f, 400), palette.secondary);
  if (!task->due_date.empty()) {
    canvas.DrawTextUtf8(i18n::F(i18n::S::kTodoDue, task->due_date + " " + task->due_time),
                        ui::RectF{pane.left + 24.0f, pane.top + 96.0f, pane.right - 24.0f,
                                  pane.top + 120.0f},
                        Style(12.0f, 400), palette.secondary);
  }
  if (!task->details.notes.empty() && pane.Height() > 225.0f) {
    canvas.DrawTextUtf8(task->details.notes,
                        ui::RectF{pane.left + 24.0f, pane.top + 152.0f, pane.right - 24.0f,
                                  pane.bottom - 64.0f}, Style(13.0f, 400), palette.text);
  }
  canvas.DrawTextUtf8(task->done ? i18n::T(i18n::S::kTodoDoneMark)
                                 : i18n::T(i18n::S::kTodoOpenMark),
                      ui::RectF{pane.left + 24.0f, pane.top + 120.0f, pane.right - 24.0f,
                                pane.top + 144.0f},
                      Style(12.0f, 400), task->done ? palette.success : palette.warning);
  if (!status_.empty()) {
    canvas.DrawTextUtf8(status_,
                        ui::RectF{pane.left + 24.0f, pane.bottom - 60.0f, pane.right - 24.0f,
                                  pane.bottom - 32.0f},
                        Style(11.0f, 400), palette.error);
  }
}

void TodoWindow::OnPaint(ui::Canvas& canvas) {
  const auto& palette = theme().palette;
  canvas.FillRect(body_rect(), palette.window);
  if (const auto* add = ui::FindElement(snapshot_, "new")) {
    canvas.FillRoundRect(add->draw, 17, ui::WithAlpha(palette.accent, .18f));
    auto style = Style(13, 600);
    style.align = ui::TextAlign::kCenter;
    canvas.DrawText(L"＋ " + add->accessible_name, add->draw, style, palette.accent);
  }
  canvas.PushClip(body_rect());
  DrawRail(canvas);
  DrawList(canvas);
  DrawDetail(canvas);
  canvas.PopClip();
}

void TodoWindow::OnResize() { Rebuild(); }
void TodoWindow::OnDpiChanged() { Rebuild(); }
void TodoWindow::OnThemeChanged() { Rebuild(); }

bool TodoWindow::OnMouseDown(float x, float y, int button) {
  if (button != 0) return false;
  const ui::SnapshotElement* element = nullptr;
  if (ui::HitSnapshot(snapshot_, x, y, &element) && element) {
    Activate(*element);
    return true;
  }
  if (layout_.list.Width() > 0.0f &&
      ui::ListSeparator(layout_, workspace_tokens_).Contains(x, y)) {
    dragging_separator_ = true;
    SetCapture(hwnd());
    return true;
  }
  return false;
}

void TodoWindow::OnMouseMove(float x, float y, bool down) {
  if (dragging_separator_ && down) {
    const float desired = x - layout_.rail.right - workspace_tokens_.content_gap;
    if (desired >= workspace_tokens_.list_min && desired <= workspace_tokens_.list_max) {
      list_width_ = desired;
      Rebuild();
      Invalidate();
    }
    return;
  }
  const ui::SnapshotElement* element = nullptr;
  const int previous = hover_action_;
  hover_action_ = (ui::HitSnapshot(snapshot_, x, y, &element) && element)
                      ? action_index_.IdFor(element->id)
                      : 0;
  if (hover_action_ != previous) Invalidate();
}

void TodoWindow::OnMouseUp(float x, float y, int button) {
  (void)x;
  (void)y;
  (void)button;
  if (dragging_separator_) {
    dragging_separator_ = false;
    ReleaseCapture();
  }
}

void TodoWindow::OnMouseDoubleClick(float x, float y) {
  if (layout_.list.Width() > 0.0f &&
      ui::ListSeparator(layout_, workspace_tokens_).Contains(x, y)) {
    list_width_ = workspace_tokens_.list_width;
    Rebuild();
    Invalidate();
    return;
  }
  const ui::SnapshotElement* element = nullptr;
  if (ui::HitSnapshot(snapshot_, x, y, &element) && element &&
      element->action.kind == ui::SnapshotActionKind::kListRow && callbacks_.on_open_task) {
    callbacks_.on_open_task(element->action.target);
  }
}

void TodoWindow::OnMouseWheel(float x, float y, int delta) {
  (void)x;
  (void)y;
  const float page = layout_.list.Height() - 56.0f;
  const float max_scroll =
      std::max(0.0f, static_cast<float>(tasks_.size()) * kTaskRowHeight - page);
  scroll_ = std::clamp(scroll_ - delta * 0.5f, 0.0f, max_scroll);
  Rebuild();
  Invalidate();
}

bool TodoWindow::OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) {
  (void)repeat_count;
  (void)flags;
  const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  if (control && virtual_key == 'Z' && store_) {
    const auto result = store_->UndoTaskChange();
    if (result.ok() && callbacks_.on_changed) callbacks_.on_changed();
    else MessageBeep(MB_ICONINFORMATION);
    return true;
  }
  if (control && virtual_key == 'N') {
    if (callbacks_.on_request_create && store_) {
      callbacks_.on_request_create(smart_ == TodoSmartList::kList ? list_id_
                                                                 : store_->DefaultListId());
    }
    return true;
  }
  switch (virtual_key) {
    case VK_DOWN:
    case VK_UP: {
      if (tasks_.empty()) return true;
      int index = -1;
      for (size_t i = 0; i < tasks_.size(); ++i) {
        if (tasks_[i]->id == selected_task_) index = static_cast<int>(i);
      }
      index = virtual_key == VK_DOWN ? std::min(index + 1, static_cast<int>(tasks_.size()) - 1)
                                     : std::max(index - 1, 0);
      selected_task_ = tasks_[static_cast<size_t>(index)]->id;
      Rebuild();
      Invalidate();
      return true;
    }
    case VK_SPACE:
      if (!selected_task_.empty()) ToggleTask(selected_task_);
      return true;
    case VK_DELETE:
      DeleteSelected();
      return true;
    case VK_RETURN:
      if (!selected_task_.empty() && callbacks_.on_open_task) {
        callbacks_.on_open_task(selected_task_);
      }
      return true;
    default:
      return false;
  }
}

bool TodoWindow::WantsHandCursor(float x, float y) {
  const ui::SnapshotElement* element = nullptr;
  return ui::HitSnapshot(snapshot_, x, y, &element);
}

bool TodoWindow::HeaderControl(float x, float y) const {
  const ui::SnapshotElement* element = nullptr;
  return ui::HitSnapshot(snapshot_, x, y, &element);
}

void TodoWindow::ToggleTask(const std::string& task_id) {
  if (!store_) return;
  const content::Task* task = store_->FindTask(task_id);
  if (!task) return;
  const content::Result result = store_->SetTaskDone(task_id, !task->done);
  if (result.ok() && callbacks_.on_changed) callbacks_.on_changed();
  status_ = result.ok() ? std::string() : result.message;
  if (!result.ok() && callbacks_.on_error) callbacks_.on_error(result.message);
  Refresh();
}

void TodoWindow::DeleteSelected() {
  if (!store_ || selected_task_.empty()) return;
  if (MessageBoxW(hwnd(), L"将任务移到最近删除？", L"待办", MB_OKCANCEL) != IDOK) return;
  const content::Result result = store_->DeleteTask(selected_task_);
  if (result.ok() && callbacks_.on_changed) callbacks_.on_changed();
  if (!result.ok()) {
    status_ = result.message;
    if (callbacks_.on_error) callbacks_.on_error(result.message);
  } else {
    status_.clear();
    selected_task_.clear();
  }
  Refresh();
}

void TodoWindow::Activate(const ui::SnapshotElement& element) {
  switch (element.action.kind) {
    case ui::SnapshotActionKind::kRailRow: {
      const std::string& target = element.action.target;
      if (target == "today") SetSmartList(TodoSmartList::kToday);
      else if (target == "planned") SetSmartList(TodoSmartList::kPlanned);
      else if (target == "all") SetSmartList(TodoSmartList::kAll);
      else if (target == "done") SetSmartList(TodoSmartList::kDone);
      else SetSmartList(TodoSmartList::kList, target);
      return;
    }
    case ui::SnapshotActionKind::kTool: {
      const std::string& target = element.action.target;
      if (target == "new" && callbacks_.on_request_create)
        return callbacks_.on_request_create(smart_ == TodoSmartList::kList ? list_id_ : store_->DefaultListId());
      if (target.rfind("done:", 0) == 0) ToggleTask(target.substr(5));
      return;
    }
    case ui::SnapshotActionKind::kListRow:
      selected_task_ = element.action.target;
      Rebuild();
      Invalidate();
      return;
    default:
      return;
  }
}

int TodoWindow::AccessibleChildCount() const {
  return static_cast<int>(snapshot_.elements.size());
}

bool TodoWindow::AccessibleChild(int index, ui::AccessibleNode* node) const {
  if (!node || index < 0 || index >= AccessibleChildCount()) return false;
  const ui::SnapshotElement& element = snapshot_.elements[static_cast<size_t>(index)];
  if (element.action.empty()) return false;
  node->child_id = index;
  node->action_id = action_index_.IdFor(element.id);
  node->name = element.accessible_name.empty() ? element.text : element.accessible_name;
  node->role = L"button";
  node->rect = element.hit;
  node->disabled = element.disabled;
  node->selected = element.selected;
  return true;
}

bool TodoWindow::AccessibleHitTest(float x, float y, int* action_id) const {
  const ui::SnapshotElement* element = nullptr;
  if (!ui::HitSnapshot(snapshot_, x, y, &element) || !element) return false;
  if (action_id) *action_id = action_index_.IdFor(element->id);
  return true;
}

void TodoWindow::AccessibleInvoke(int action_id) {
  const std::string* element_id = action_index_.ElementIdFor(action_id);
  if (!element_id) return;
  const ui::SnapshotElement* element = ui::FindElement(snapshot_, *element_id);
  if (element) Activate(*element);
}

void TodoWindow::AccessibleFocus(int action_id) {
  const std::string* element_id = action_index_.ElementIdFor(action_id);
  if (!element_id) return;
  hover_action_ = action_id;
  Invalidate();
}

}  // namespace dw::app
