/*
 * 功能：待办详情面板的原生窗口适配与任务行交互。
 * 结构：只读 ContentStore 快照绘制；点击勾选/新增通过 Store 的原子提交，
 * 成功后请求所有卡片刷新。保存失败保留内存草稿并显示错误。
 * 生命周期：PanelService 拥有；关闭后窗口销毁，实例由服务在下一次切换时替换。
 * 线程：只在 UI 线程调用；Store 也只由 UI 线程写。
 */
#include "widget/content_labels.h"
#include "workspace/schedule/todo_panel.h"

#include <algorithm>
#include <cmath>

#include "workspace/shared/input_dialog.h"
#include "common/strings.h"
#include "i18n/localization.h"
#include "ui/controls.h"
#include "ui/theme.h"

namespace dw::app {
namespace {

std::wstring W(const char* text) { return Utf8ToUtf16(std::string(text)); }

}  // namespace

TodoPanel::TodoPanel(content::Store* store, std::string list_id,
                     ui::ThemePreference theme, std::string accent,
                     std::function<void()> on_content_changed, std::string date)
    : store_(store),
      list_id_(std::move(list_id)),
      date_(std::move(date)),
      theme_(theme),
      accent_(std::move(accent)),
      on_content_changed_(std::move(on_content_changed)) {}

TodoPanel::~TodoPanel() = default;

std::string TodoPanel::ListName() const {
  if (!date_.empty()) return date_;
  if (!store_) return {};
  const content::TaskList* list = store_->FindList(list_id_);
  if (!list) list = store_->DefaultList();
  return list ? ListLabel(*list) : std::string(i18n::T(i18n::S::kTodoNoLists));
}

bool TodoPanel::Open(const runtime::PanelSpec& spec, std::function<void()> on_closed,
                     std::string* error) {
  if (!store_) {
    if (error) *error = "todo panel requires a content store";
    return false;
  }
  if (list_id_.empty()) list_id_ = store_->DefaultListId();
  const UINT dpi = spec.dpi == 0 ? 96 : spec.dpi;
  const int width_px = spec.width_px > 0 ? spec.width_px : 460;
  const int height_px = spec.height_px > 0 ? spec.height_px : 540;
  const RECT rect = runtime::ComputePanelRect(spec.anchor, spec.work_area, width_px,
                                              height_px);
  window_ = std::make_unique<ui::SecondaryPanelWindow>();
  ui::SecondaryPanelWindow::Content content;
  content.paint = [this](ui::Canvas& canvas, const ui::RectF& area) { Draw(canvas, area); };
  content.click = [this](float x, float y) { return Click(x, y); };
  if (!window_->Show(spec.owner_hwnd, Utf8ToUtf16(ListName()), rect, dpi, theme_,
                     accent_, std::move(content), std::move(on_closed), error)) {
    window_.reset();
    return false;
  }
  return true;
}

void TodoPanel::Close() {
  if (window_) window_->ClosePanel();
}

void TodoPanel::Reposition(const runtime::PanelSpec& spec) {
  if (!window_) return;
  const UINT dpi = spec.dpi == 0 ? 96 : spec.dpi;
  const RECT rect = runtime::ComputePanelRect(
      spec.anchor, spec.work_area, spec.width_px > 0 ? spec.width_px : 460,
      spec.height_px > 0 ? spec.height_px : 540);
  window_->Reposition(rect, dpi);
}

void TodoPanel::Refresh() {
  if (!window_) return;
  RebuildTitle();
  window_->Refresh();
}

bool TodoPanel::open() const { return window_ && window_->panel_open(); }

HWND TodoPanel::hwnd() const { return window_ ? window_->hwnd() : nullptr; }

void TodoPanel::RebuildTitle() {
  if (window_) window_->SetTitle(Utf8ToUtf16(ListName()));
}

void TodoPanel::SetStatus(const std::string& text, bool error) {
  status_ = text;
  status_error_ = error;
  if (window_) window_->Refresh();
}

void TodoPanel::Draw(ui::Canvas& canvas, const ui::RectF& content) {
  hits_.clear();
  const ui::Palette& palette = window_->theme().palette;
  const ui::Tokens& tokens = window_->tokens();
  ui::TextStyle body = ui::BodyStyle(tokens);
  ui::TextStyle caption = ui::CaptionStyle(tokens);
  ui::TextStyle section = ui::SectionStyle(tokens);
  if (store_) {
    const content::TaskList* list = store_->FindList(list_id_);
    if (!list) list = store_->DefaultList();
    if (list) list_id_ = list->id;
  }
  const std::string list_name = ListName();
  canvas.DrawText(Utf8ToUtf16(list_name),
                  ui::RectF{content.left, content.top, content.right, content.top + 32.0f},
                  section, palette.text);
  std::vector<const content::Task*> tasks;
  if (store_ && date_.empty()) {
    tasks = store_->TasksForList(list_id_, true);
  } else if (store_) {
    for (const auto& task : store_->tasks()) {
      if (task.due_date == date_) tasks.push_back(&task);
    }
  }
  float y = content.top + 42.0f;
  const float row_height = 40.0f;
  const float add_height = 36.0f;
  const float bottom = content.bottom - add_height - 30.0f;
  if (tasks.empty()) {
    canvas.DrawText(W(i18n::T(i18n::S::kTodoEmpty)),
                    ui::RectF{content.left, y, content.right, y + 44.0f}, body,
                    palette.secondary);
    y += 52.0f;
  }
  for (const content::Task* task : tasks) {
    if (y + row_height > bottom) break;
    const ui::RectF row{content.left, y, content.right, y + row_height};
    if (task->done) canvas.FillRoundRect(row, 6.0f, ui::WithAlpha(palette.selected, 0.6f));
    const ui::RectF box{row.left + 6.0f, row.top + 10.0f, row.left + 26.0f,
                        row.top + 30.0f};
    canvas.StrokeRoundRect(box, 5.0f,
                           task->done ? palette.accent : palette.border, 1.5f);
    if (task->done) canvas.DrawCheck(box.Inset(3.0f), palette.accent, 2.0f);
    canvas.DrawText(Utf8ToUtf16(task->title),
                    ui::RectF{box.right + 10.0f, row.top, row.right - 80.0f,
                              row.bottom},
                    body, task->done ? palette.secondary : palette.text);
    if (!task->due_date.empty()) {
      canvas.DrawText(Utf8ToUtf16(task->due_date),
                      ui::RectF{row.right - 78.0f, row.top, row.right - 8.0f,
                                row.bottom},
                      caption, palette.secondary);
    }
    Hit hit;
    hit.kind = Hit::Kind::kTask;
    hit.task_id = task->id;
    hit.rect = row;
    hits_.push_back(std::move(hit));
    y += row_height + 2.0f;
  }
  const ui::RectF add_rect{content.left, content.bottom - add_height, content.right,
                           content.bottom};
  ui::DrawButton(canvas, palette, add_rect, W(i18n::T(i18n::S::kTodoAdd)),
                 ui::ControlState{}, ui::ButtonKind::kPrimary, tokens.radii.control);
  Hit add_hit;
  add_hit.kind = Hit::Kind::kAdd;
  add_hit.rect = add_rect;
  hits_.push_back(std::move(add_hit));
  if (!status_.empty()) {
    canvas.DrawText(Utf8ToUtf16(status_),
                    ui::RectF{content.left, content.bottom - add_height - 24.0f,
                              content.right, content.bottom - add_height - 4.0f},
                    caption, status_error_ ? palette.error : palette.secondary);
  }
}

bool TodoPanel::Click(float x, float y) {
  for (const auto& hit : hits_) {
    if (!hit.rect.Contains(x, y)) continue;
    if (hit.kind == Hit::Kind::kAdd) {
      AddTask();
    } else {
      ToggleTask(hit.task_id);
    }
    return true;
  }
  return false;
}

void TodoPanel::AddTask() {
  if (!store_ || !window_) return;
  std::vector<InputField> fields;
  fields.push_back({W(i18n::T(i18n::S::kTodoTaskTitle)), L"", false});
  window_->SetAutoCloseEnabled(false);
  const bool submitted =
      ShowInputDialog(window_->hwnd(), W(i18n::T(i18n::S::kTodoAdd)), &fields);
  window_->SetAutoCloseEnabled(true);
  if (!submitted) return;
  const std::string title = Utf16ToUtf8(fields[0].value);
  std::string id;
  const content::Result result = store_->CreateTask(list_id_, title, date_, &id);
  if (!result.ok()) {
    SetStatus(result.message.empty() ? "cannot add task" : result.message, true);
    return;
  }
  status_.clear();
  status_error_ = false;
  if (on_content_changed_) on_content_changed_();
  Refresh();
}

void TodoPanel::ToggleTask(const std::string& task_id) {
  if (!store_) return;
  const content::Task* task = store_->FindTask(task_id);
  if (!task) {
    SetStatus("task disappeared", true);
    return;
  }
  const content::Result result = store_->SetTaskDone(task_id, !task->done);
  if (!result.ok()) {
    SetStatus(result.message.empty() ? "cannot update task" : result.message, true);
    return;
  }
  status_.clear();
  status_error_ = false;
  if (on_content_changed_) on_content_changed_();
  Refresh();
}

bool TodoPanel::TaskHitForTesting(const std::string& task_id, ui::RectF* rect) const {
  for (const auto& hit : hits_) {
    if (hit.kind == Hit::Kind::kTask && hit.task_id == task_id) {
      if (rect) *rect = hit.rect;
      return true;
    }
  }
  return false;
}

}  // namespace dw::app
