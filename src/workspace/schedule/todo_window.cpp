// Show 打开待办工作区，Refresh 更新任务列表，OnPaint 绘制清单与详情。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#include "widget/content_labels.h"
#include "workspace/shared/input_dialog.h"
#include "workspace/schedule/todo_window.h"
#include "workspace/shared/workspace_rail.h"

#include <algorithm>
#include <cmath>
#include <commctrl.h>
#include <sstream>

#include "common/strings.h"
#include "config/settings.h"
#include "content/content_store.h"
#include "i18n/localization.h"
#include "ui/controls.h"
#include "ui/menu.h"

namespace dw::app {
namespace {

using R = ui::RectF;
using C = ui::Color;
using Smart = TodoSmartList;
const wchar_t* labels(int index) {
  constexpr i18n::S ids[]={i18n::S::kUiToday,i18n::S::kTodoWindowScheduled,i18n::S::kTodoAll,i18n::S::kTodoWindowFlagged,i18n::S::kTodoWindowUrgent,i18n::S::kAtlasPanelDone};
  return i18n::TW(ids[index]);
}
constexpr wchar_t marks[] = {0xE787, 0xE8DF, 0xE7B8, 0xE7C1, 0xE823, 0xE73E};
constexpr int hues[] = {0xFF4035, 0xFF9500, 0xFFBF00, 0x25C755, 0x50ABEF, 0x087FFF,
                        0x5953DB, 0xEF3A68, 0xB574DC, 0xA28768, 0x59656E, 0xD9A29A};
constexpr int tiles[] = {0x439BDE, 0xDB6265, 0x484848, 0xEEA867, 0xDE5077, 0x78848B};
constexpr int accents[] = {0x0788FF, 0xFF373D, 0x282828, 0xF09235, 0xF03D72, 0x73808A};
C Ink(int rgb) {
  return {((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, 1};
}
std::wstring Read(HWND field) {
  std::wstring value(GetWindowTextLengthW(field) + 1, L'\0');
  value.resize(GetWindowTextW(field, value.data(), static_cast<int>(value.size())));
  return value;
}
bool Match(std::wstring text, std::wstring query) {
  return query.empty() ||
         FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE, text.c_str(), -1,
                         query.c_str(), -1, nullptr, nullptr, nullptr, 0) >= 0;
}
// 将编辑键送到所属窗口，正文仍由系统输入法处理。
LRESULT CALLBACK FieldProc(HWND edit, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
  if (msg == WM_KEYDOWN && (wp == VK_ESCAPE || wp == VK_RETURN || wp == VK_TAB)) {
    if (wp == VK_TAB && GetDlgCtrlID(edit) >= 101 && GetDlgCtrlID(edit) <= 103)
      SetFocus(GetDlgItem(GetParent(edit), 101 + (GetDlgCtrlID(edit) - 100) % 3));
    else
      SendMessageW(GetParent(edit), WM_KEYDOWN, wp, lp);
    return 0;
  }
  if (msg == WM_CHAR && (wp == VK_ESCAPE || wp == VK_RETURN || wp == VK_TAB)) return 0;
  auto result = DefSubclassProc(edit, msg, wp, lp);
  if (msg == WM_PAINT || msg == WM_PRINTCLIENT) {
    int id = GetDlgCtrlID(edit);
    EditHint(edit,
             id == 100 || id == 105 ? i18n::TW(i18n::S::kUiSearch)
             : id == 102            ? i18n::TW(i18n::S::kTodoWindowNotes)
             : id == 103            ? i18n::TW(i18n::S::kTodoWindowAddTag)
                                    : L"",
             reinterpret_cast<HDC>(wp));
  }
  return result;
}
void Label(ui::Canvas& c, std::wstring text, R rect, C ink, float size = 13, int weight = 400,
           ui::TextAlign align = ui::TextAlign::kLeft, const char* family = "") {
  ui::TextStyle s;
  s.size = size;
  s.weight = weight;
  s.align = align;
  s.family = family;
  c.DrawText(text, rect, s, ink);
}
constexpr auto center = ui::TextAlign::kCenter;
constexpr auto right = ui::TextAlign::kRight;
void Badge(ui::Canvas& c, R r, const content::ListStyle& style) {
  float x = (r.left + r.right) / 2, y = (r.top + r.bottom) / 2;
  const auto color = Ink(hues[style.color]);
  auto icon = Utf8ToUtf16(style.icon);
  if (icon.empty() || (icon.size() == 1 && icon.front() >= 0xE000 && icon.front() < 0xF900)) {
    c.FillCircle(x, y, r.Width() / 2, color);
    ToolIcon(c, r, icon.empty() ? 0xE8FD : icon.front(), Ink(0xffffff), r.Width() * .59f);
  } else
    Label(c, icon, r, color, r.Width() * .68f, 400, center, "Segoe UI Emoji");
}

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
  auto options = WorkspaceOptions(L"DesktopWidgetTodoWindow");
  options.native_children = true;
  options.title = Utf8ToUtf16(i18n::T(i18n::S::kTodoWindowTitle));
  options.width_dip = 1000;
  options.height_dip = 660;
  options.min_width_dip = 640;
  options.min_height_dip = 460;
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

std::string TodoWindow::SmartListTitle() const {
  if (smart_ == Smart::kList) {
    if (const auto* list = store_->FindList(list_id_)) return ListLabel(*list);
    return i18n::T(i18n::S::kTodoAll);
  }
  return Utf16ToUtf8(labels(static_cast<int>(smart_)));
}

void TodoWindow::CollectTasks() {
  tasks_.clear();
  counts_.fill(0);
  completed_ = 0;
  list_counts_.clear();
  if (!store_) return;
  if (smart_ == Smart::kList && !store_->FindList(list_id_)) smart_ = Smart::kAll;
  const auto today = calendar::FormatDate(calendar::TodayLocal());
  std::map<std::string, int> totals;
  for (const auto& task : store_->tasks()) {
    const bool matches[] = {!task.due_date.empty() && task.due_date <= today,
                            !task.due_date.empty(),
                            true,
                            task.details.flagged,
                            task.details.priority == 3,
                            task.done};
    for (int i = 0; i < 6; ++i)
      if (matches[i] && (i == 5 || !task.done)) ++counts_[i];
    if (!task.done) ++totals[task.list_id];
    if (smart_ == Smart::kList ? task.list_id != list_id_ : !matches[static_cast<int>(smart_)]) continue;
    if (!query_.empty() && !Match(Utf8ToUtf16(task.title + " " + task.details.notes + " " +
                                              task.details.tags + " " + task.details.location),
                                  Utf8ToUtf16(query_)))
      continue;
    if (task.done) ++completed_;
    if (task.done && !show_done_ && smart_ != Smart::kDone) continue;
    tasks_.push_back(&task);
  }
  for (const auto& list : store_->lists()) list_counts_.push_back(totals[list.id]);
  std::stable_sort(tasks_.begin(), tasks_.end(), TaskLess);
}

// 先排出分组、条目及输入框，再生成同源命中区域。日期一律从本地今天推算。
void TodoWindow::Rebuild() {
  RECT client{};
  GetClientRect(hwnd(), &client);
  R body{0, 0, float(client.right) * 96 / dpi(), float(client.bottom) * 96 / dpi()};
  if (!store_ || !hwnd() || body.Width() < 1 || body.Height() < 1) return;
  CollectTasks();
  ui::WorkspaceSpec spec;
  spec.mode = ui::WorkspaceMode::kInsetRail;
  spec.rail_collapsed = collapsed_ && !rail_slide_.duration;
  spec.columns = spec.rows = 1;
  spec.column_min = 340;
  spec.rail_width = std::clamp(body.Width() * .32f, 260.f, 360.f);
  spec.inset = 8;
  spec.content_gap = 8;
  layout_ = ui::ComputeWorkspace(body.Width(), body.Height(), spec, workspace_tokens_);
  auto rail = layout_.rail;
  if(rail_slide_.duration&&rail.Width()>0){
    layout_.rail.right=rail.left+rail.Width()*rail_slide_.Value();
  }
  const float w = body.right, h = body.bottom, l = layout_.rail.Width() > 0 ? layout_.rail.right + 16 : 16;
  const float end = w - 16;
  const auto& p = theme().palette;
  ui::SnapshotBuilder builder(++generation_, w, h, dpi());
  auto add = [&](std::string id, R rect, std::wstring name, R clip = R{}) {
    auto& el = builder.Add(id, rect, {ui::SnapshotActionKind::kTool, id, -1});
    el.accessible_name = name;
    el.clip = clip;
    el.focus_order = builder.NextFocusOrder();
    el.disabled = sheet_ && !id.starts_with("sheet.");
  };
  const float side = std::max(182.f,layout_.rail.right-4);
  add("collapse", {side - 36, 8, side, 44}, i18n::TW(i18n::S::kUiToggleSidebar));
  add("create", {side - 78, 8, side - 42, 44}, i18n::TW(i18n::S::kTodoWindowNewList));
  smart_rows_.clear();
  custom_rows_.clear();
  custom_list_ids_.clear();
  if (rail.Width() > 0) {
    rail_max_ = std::max(0.f, 365 + 38.f * static_cast<float>(store_->lists().size()) - rail.bottom);
    rail_scroll_ = std::min(rail_scroll_, rail_max_);
    float tile = (rail.Width() - 32) / 2;
    for (int i = 0; i < 6; ++i) {
      float x = rail.left + 13 + (i % 2) * (tile + 6), y = 55 + 66.f * (i / 2) - rail_scroll_;
      R r{x, y, x + tile, y + 60};
      smart_rows_.push_back(r);
      add("smart" + std::to_string(i), r, labels(i), rail);
    }
    add("shopping", {rail.left + 14, 268 - rail_scroll_, rail.right - 14, 316 - rail_scroll_},
        i18n::TW(i18n::S::kTodoWindowNewGroceryList), rail);
    float y = 350 - rail_scroll_;
    for (const auto& list : store_->lists()) {
      R r{rail.left + 10, y, rail.right - 10, y + 36};
      custom_rows_.push_back(r);
      custom_list_ids_.push_back(list.id);
      add("list:" + list.id, r, Utf8ToUtf16(ListLabel(list)), rail);
      y += 38;
    }
  }
  search_ = {w - 232, 8, w - 8, 44};
  add("search", search_, i18n::TW(i18n::S::kUiSearch));
  add("new", {search_.left - 46, 8, search_.left - 10, 44}, i18n::TW(i18n::S::kInputDialogNewReminder));
  if (smart_ == Smart::kList && search_.left - l > 125) {
    add("share", {search_.left - 118, 8, search_.left - 82, 44}, i18n::TW(i18n::S::kTodoWindowDuplicateList));
    add("options", {search_.left - 82, 8, search_.left - 46, 44}, i18n::TW(i18n::S::kTodoWindowListActions));
  }
  const bool today = smart_ == Smart::kToday;
  if (!today && smart_ != Smart::kDone) {
    add("show", {end - 62, 103, end, 135}, show_done_ ? i18n::TW(i18n::S::kTodoHideDone) : i18n::TW(i18n::S::kTodoShowDone));
    if (completed_) add("clear", {l + 110, 103, l + 176, 135}, i18n::TW(i18n::S::kTodoWindowClearCompleted));
  }
  viewport_ = {l, today ? 99.f : 136.f, end, h - 10};
  groups_.clear();
  task_rows_.clear();
  const auto now = calendar::TodayLocal();
  const auto day = calendar::FormatDate(now);
  std::vector<const content::Task*> ordered;
  float y = viewport_.top;
  auto group = [&](std::wstring name, C ink, bool major) {
    float height = major ? 36.f : 29.f;
    groups_.push_back({name, {l, y, end, y + height}, ink, major});
    y += height;
  };
  auto row = [&](const content::Task* task) {
    const auto& d = task->details;
    float height =
        (!task->due_date.empty() || !d.notes.empty() || !d.location.empty() || !d.tags.empty()) ? 49.f
                                                                                                : 32.f;
    ordered.push_back(task);
    task_rows_.push_back({l, y, end, y + height});
    y += height;
  };
  if (today) {
    for (int part = 0; part < 4; ++part) {
      bool shown = false;
      auto title = part == 0 ? i18n::TW(i18n::S::kTodoWindowOverdue) : part == 1 ? i18n::TW(i18n::S::kTodoWindowMorning) : part == 2 ? i18n::TW(i18n::S::kTodoWindowAfternoon) : i18n::TW(i18n::S::kTodoWindowTonight);
      for (auto* task : tasks_) {
        int slot = task->due_date < day       ? 0
                   : task->due_time < "12:00" ? 1
                   : task->due_time < "18:00" ? 2
                                              : 3;
        if (slot != part) continue;
        if (!shown) group(title, part ? p.secondary : Ink(0xF04444), false);
        shown = true;
        row(task);
      }
      if (part && !shown) group(title, p.secondary, false);
    }
  } else if (smart_ == Smart::kPlanned) {
    std::map<std::string, std::vector<const content::Task*>> buckets;
    std::map<std::string, std::wstring> headings;
    const auto horizon = calendar::FormatDate(calendar::AddDays(now, 6));
    for (int i = 0; i < 7; ++i) {
      auto date = calendar::AddDays(now, i);
      auto key = calendar::FormatDate(date);
      headings[key] = i == 0   ? i18n::TW(i18n::S::kUiToday)
                      : i == 1 ? i18n::TW(i18n::S::kUiTomorrow2)
                      : i == 2 ? i18n::TW(i18n::S::kTodoWindowDayAfterTomorrow)
                               : i18n::CurrentLocale()==i18n::Locale::kEnUS ?
                                   Utf8ToUtf16(i18n::ShortDate(date.year,date.month,date.day)+" "+i18n::WeekdayShort((calendar::DayOfWeekSunday(date)+6)%7))
                               : std::to_wstring(date.month) + i18n::TW(i18n::S::kCalViewMonth) + std::to_wstring(date.day) +
                                     i18n::TW(i18n::S::kTodoWindowSun) + i18n::TW(i18n::S::kInputDialogSmtwtfs)[calendar::DayOfWeekSunday(date)];
    }
    for (int i = 0; i < 12; ++i) {
      auto date = calendar::AddMonths(now, i);
      headings[calendar::FormatDate(date).substr(0, 7) + "-99"] =
          i18n::CurrentLocale()==i18n::Locale::kEnUS ?
          (i?Utf8ToUtf16(i18n::MonthTitle(date.year,date.month)):std::wstring(i18n::TW(i18n::S::kTodoWindowRestOfMonth))) :
          (i ? std::to_wstring(date.year) + i18n::TW(i18n::S::kCalViewYear) : L"") + std::to_wstring(date.month) +
          (i ? i18n::TW(i18n::S::kCalViewMonth) : i18n::TW(i18n::S::kTodoWindowRestOfMonth));
    }
    for (auto* task : tasks_) {
      auto key = task->due_date;
      if (key < day) {
        key = "";
        headings[key] = i18n::TW(i18n::S::kTodoWindowOverdue);
      } else if (key > horizon) {
        key = key.substr(0, 7) + "-99";
        if (!headings.contains(key)) headings[key] = Utf8ToUtf16(key.substr(0, 7));
      }
      buckets[key].push_back(task);
    }
    for (const auto& [key, title] : headings) {
      group(title, key == day ? p.text : ui::WithAlpha(p.text, .34f),
            key == day || key.ends_with("-99"));
      for (auto* task : buckets[key]) row(task);
      if (key == day && buckets[key].empty()) y += 30;
    }
  } else if (smart_ == Smart::kAll) {
    std::map<std::string, std::vector<const content::Task*>> buckets;
    for (auto* task : tasks_) buckets[task->list_id].push_back(task);
    for (const auto& list : store_->lists()) {
      if (buckets[list.id].empty() && !query_.empty()) continue;
      group(Utf8ToUtf16(ListLabel(list)), Ink(hues[list.style.color]), true);
      for (auto* task : buckets[list.id]) row(task);
    }
  } else
    for (auto* task : tasks_) row(task);
  tasks_ = std::move(ordered);
  if (draft_ && (today || smart_ == Smart::kPlanned)) {
    for (auto& section : groups_) section.rect.top += 104, section.rect.bottom += 104;
    for (auto& r : task_rows_) r.top += 104, r.bottom += 104;
  }
  float draft_y = (draft_ && (today || smart_ == Smart::kPlanned)) ? viewport_.top : y;
  max_scroll_ = std::max(0.f, y + (draft_ ? 110 : 36) - viewport_.bottom);
  scroll_ = std::clamp(scroll_, 0.f, max_scroll_);
  for (auto& section : groups_) {
    section.rect.top -= scroll_;
    section.rect.bottom -= scroll_;
  }
  for (size_t i = 0; i < tasks_.size(); ++i) {
    auto r = task_rows_[i];
    r.top -= scroll_;
    r.bottom -= scroll_;
    task_rows_[i] = r;
    const auto& task = *tasks_[i];
    add("check:" + task.id, {l, r.top, l + 25, r.top + 32}, i18n::TW(i18n::S::kTodoWindowToggleCompleted), viewport_);
    add("task:" + task.id, {l + 25, r.top, end - 36, r.bottom}, Utf8ToUtf16(task.title), viewport_);
    add("edit:" + task.id, {end - 36, r.top, end, r.bottom}, i18n::TW(i18n::S::kAtlasPanelDetails), viewport_);
  }
  if (!draft_ && smart_ == Smart::kPlanned) {
    for (const auto& g : groups_)
      if (g.title == i18n::TW(i18n::S::kUiToday)) draft_y = g.rect.bottom + scroll_;
  }
  draft_y -= scroll_;
  draft_rect_ = {l, draft_y, end, draft_y + 104};
  if (draft_) {
    float x = l + 30;
    for (auto id : {"date", "place", "tags", "flag", "save"}) {
      float width = x < l + 190 ? 80.f : 32.f;
      add(id, {x, draft_y + 65, x + width, draft_y + 90}, Utf8ToUtf16(id), viewport_);
      x += width + 4;
    }
    add("cancel", {end - 32, draft_y, end, draft_y + 32}, i18n::TW(i18n::S::kUiCancel), viewport_);
  } else if (smart_ != Smart::kDone && !today &&
             (smart_ != Smart::kPlanned || std::none_of(tasks_.begin(), tasks_.end(), [&](auto* item) {
                return item->due_date == day;
              })))
    add("blank", {l, draft_y, end, draft_y + 32}, i18n::TW(i18n::S::kTodoWindowAddReminder), viewport_);
  if (sheet_) LayoutSheet(builder);
  builder.Finish();
  snapshot_ = builder.Take();
  EditControls();
}

void TodoWindow::DrawRail(ui::Canvas& c) {
  auto r = layout_.rail;
  const auto& p = theme().palette;
  PaintRail(c, r, ui::WorkspacePalette(workspace_tokens_, theme().dark));
  if (r.Width() > 0) {
    c.PushClip(r);
    for (int i = 0; i < 6; ++i) {
      auto tile = smart_rows_[i];
      if (int(smart_) == i) c.FillRoundRect(tile.Inset(-3), 13, ui::WithAlpha(p.accent, .24f));
      c.PushRoundClip(tile, 10);
      for (int j = 0; j < 30; ++j)
        c.FillRect({tile.left, tile.top + 2.f * j, tile.right, tile.top + 2.f * j + 3},
                   ui::Mix(Ink(tiles[i]), p.white, .27f - .008f * j));
      c.PopRoundClip();
      float x = tile.left + 10, y = tile.top + 6;
      ToolIcon(c, {x, y, x + 20, y + 26}, marks[i], p.white);
      Label(c, labels(i), {x, y + 24, tile.right, y + 54}, p.white, 13, 600);
      if (i != 5)
        Label(c, std::to_wstring(counts_[i]), {x + 22, y, tile.right - 10, y + 26}, p.white, 16, 700,
              right);
    }
    float y = 292 - rail_scroll_, x = r.left + 28;
    C green = Ink(0x23BF40);
    c.FillCircle(x + 10, y, 12, green);
    c.FillCircle(r.right - 32, y, 10, green);
    ToolIcon(c, {x, y - 10, x + 20, y + 10}, 0xE7BF, p.white, 13);
    ToolIcon(c, {r.right - 42, y - 10, r.right - 22, y + 10}, 0xE710, p.white, 11);
    Label(c, i18n::TW(i18n::S::kTodoWindowSuggestedListGroceries), {x + 30, y - 16, r.right - 48, y + 16}, p.text);
    Label(c, i18n::TW(i18n::S::kTodoWindowMyLists), {x - 6, y + 34, r.right, y + 58}, p.secondary, 12);
    for (size_t i = 0; i < custom_rows_.size(); ++i) {
      auto row = custom_rows_[i];
      const auto& list = store_->lists()[i];
      bool sel = smart_ == Smart::kList && list.id == list_id_;
      if (sel || hover_ == "list:" + list.id) c.FillRoundRect(row, 9, ui::WithAlpha(p.text, .06f));
      Badge(c, {x, row.top + 6, x + 24, row.bottom - 6}, list.style);
      Label(c, Utf8ToUtf16(ListLabel(list)), {x + 34, row.top, row.right - 48, row.bottom},
            sel ? p.accent : p.text, 13, 600);
      Label(c, std::to_wstring(list_counts_[i]), {row.right - 48, row.top, row.right - 14, row.bottom},
            p.secondary, 13, 400, right);
    }
    c.PopClip();
  }
  auto box = [&](const char* id) { return ui::FindElement(snapshot_, id)->draw; };
  if (r.Width() == 0) ToolSurface(c, {104, 8, 182, 44}, theme().dark);
  SidebarIcon(c, box("collapse"), p.text);
  ToolIcon(c, box("create"), 0xE8FD, p.text);
  auto plus = box("create");
  c.FillCircle(plus.right - 10, plus.bottom - 11, 5, p.text);
  ToolIcon(c, {plus.right - 15, plus.bottom - 16, plus.right - 5, plus.bottom - 6}, 0xE710, p.window, 8);
  R buttons = box("new");
  if (auto* share = ui::FindElement(snapshot_, "share")) buttons.left = share->draw.left;
  ToolSurface(c, buttons, theme().dark);
  ToolIcon(c, box("new"), 0xE710, p.text);
  if (buttons.Width() > 40) {
    ToolIcon(c, box("share"), 0xE72D, p.text);
    ToolIcon(c, box("options"), 0xE713, p.text);
  }
  ToolSurface(c, search_, theme().dark);
  ToolIcon(c, {search_.left + 6, 8, search_.left + 32, 44}, 0xE721, p.secondary, 13);
}

void TodoWindow::DrawList(ui::Canvas& c) {
  const auto& p = theme().palette;
  float l = viewport_.left, e = viewport_.right;
  const auto* list = smart_ == Smart::kList ? store_->FindList(list_id_) : nullptr;
  auto tint = list                    ? Ink(hues[list->style.color])
              : smart_ == Smart::kAll ? p.text
                                      : Ink(accents[int(smart_)]);
  Label(c, Utf8ToUtf16(SmartListTitle()), {l, 48, e - 72, 100}, tint, 32, 700);
  if (list)
    Label(c,
          std::to_wstring(
              counts_[2] ? std::count_if(store_->tasks().begin(), store_->tasks().end(),
                                         [&](const auto& t) { return !t.done && t.list_id == list_id_; })
                         : 0),
          {e - 72, 48, e, 100}, tint, 32, 400, right);
  if (smart_ != Smart::kToday) {
    Label(c, std::to_wstring(completed_) + i18n::TW(i18n::S::kTodoWindowCompleted), {l, 103, l + 106, 135}, p.secondary);
    if (smart_ != Smart::kDone) {
      Label(c, i18n::TW(i18n::S::kTodoWindowClear), {l + 110, 103, l + 176, 135}, completed_ ? tint : p.secondary);
      Label(c, show_done_ ? i18n::TW(i18n::S::kMenuHide) : i18n::TW(i18n::S::kMenuShow), {e - 66, 103, e, 135}, tint, 13, 400, right);
    }
    c.DrawLine(l, 135, e, 135, p.divider, 1);
  }
  c.PushClip(viewport_);
  for (auto& g : groups_) {
    Label(c, g.title, g.rect, g.ink, g.major ? 16.f : 12.f, 600);
    if (!g.major || smart_ == Smart::kPlanned)
      c.DrawLine(l, g.rect.bottom, e, g.rect.bottom, p.divider, 1);
  }
  for (size_t i = 0; i < tasks_.size(); ++i) {
    const auto& t = *tasks_[i];
    auto r = task_rows_[i];
    if (r.bottom < viewport_.top || r.top > viewport_.bottom) continue;
    const auto& d = t.details;
    if (selected_task_ == t.id) c.FillRoundRect(r, 7, ui::WithAlpha(tint, .08f));
    float y = r.top;
    c.FillCircle(l + 10, y + 16, 8, t.done ? tint : ui::WithAlpha(p.text, .32f));
    if (!t.done)
      c.FillCircle(l + 10, y + 16, 6.8f, theme().dark ? Ink(0x262626) : p.white);
    else
      ToolIcon(c, {l, y + 6, l + 20, y + 26}, 0xE73E, p.white, 11);
    auto text = Utf8ToUtf16((d.priority == 3 ? "!!! " : "") + t.title);
    Label(c, text, {l + 30, y, e - 54, y + 32}, t.done ? p.secondary : p.text, 13, 500);
    if (t.done)
      c.DrawLine(l + 30, y + 16, std::min(e - 50, l + 31 + 12.f * float(text.size())), y + 16,
                 p.secondary, 1);
    if (d.flagged) ToolIcon(c, {e - 54, y, e - 32, y + 32}, 0xE7C1, Ink(hues[1]), 14);
    if (hover_ == "task:" + t.id || hover_ == "edit:" + t.id || selected_task_ == t.id)
      ToolIcon(c, {e - 32, y, e, y + 32}, 0xE946, tint, 16);
    if (r.Height() > 32)
      Label(c,
            Utf8ToUtf16(t.due_date + " " + t.due_time + " " + d.notes + " " + d.tags + " " + d.location),
            {l + 30, y + 26, e - 20, r.bottom}, p.secondary, 12);
  }
  if (tasks_.empty() && !draft_ && smart_ != Smart::kPlanned)
    Label(c, query_.empty() ? i18n::TW(i18n::S::kTodoWindowNoReminders) : i18n::TW(i18n::S::kTodoWindowNoMatchingReminders), viewport_,
          ui::WithAlpha(p.text, .3f), 22, 600, center);
  float y = draft_rect_.top;
  if (draft_ || ui::FindElement(snapshot_, "blank")) {
    for (int i = 0; i < 16; ++i)
      c.FillCircle(l + 10 + 8 * std::cos(.3926991f * i), y + 16 + 8 * std::sin(.3926991f * i), .7f,
                   p.secondary);
  }
  if (draft_) {
    ToolIcon(c, {e - 32, y, e, y + 32}, 0xE711, p.secondary, 13);
    auto chip = [&](const char* id, std::wstring title, bool on) {
      R box = ui::FindElement(snapshot_, id)->draw;
      c.FillRoundRect(box, 12, ui::WithAlpha(on ? p.accent : p.text, on ? .15f : .055f));
      Label(c, title, box, on ? p.accent : p.secondary, 12, 500, center);
    };
    chip("date", date_.empty() ? i18n::TW(i18n::S::kTodoWindowAddDate) : Utf8ToUtf16(date_), !date_.empty());
    chip("place", details_.location.empty() ? i18n::TW(i18n::S::kTodoWindowAddLocation) : Utf8ToUtf16(details_.location),
         !details_.location.empty());
    chip("tags", L"#", false);
    chip("flag", L"⚑", details_.flagged);
    chip("save", L"✓", true);
  }
  c.PopClip();
  if (max_scroll_ > 0) {
    float height = viewport_.Height(), thumb = std::max(28.f, height * height / (height + max_scroll_));
    float top = viewport_.top + scroll_ / max_scroll_ * (height - thumb);
    c.FillRoundRect({e + 4, top, e + 11, top + thumb}, 3.5f, ui::WithAlpha(p.text, .38f));
  }
}

void TodoWindow::LayoutSheet(ui::SnapshotBuilder& b) {
  float x = (layout_.client.right - 484) / 2, y = (layout_.client.bottom - 290) / 2;
  sheet_rect_ = {x, y, x + 484, y + 290};
  auto add = [&](std::string id, R box, std::wstring text) {
    id = "sheet." + id;
    auto& el = b.Add(id, box, {ui::SnapshotActionKind::kTool, id, -1});
    el.accessible_name = text;
    el.focus_order = b.NextFocusOrder();
    el.disabled = picker_mode_ && !id.starts_with("sheet.pick");
  };
  add("new", {x + 107, y + 20, x + 242, y + 44}, i18n::TW(i18n::S::kTodoWindowNewList));
  add("templates", {x + 242, y + 20, x + 377, y + 44}, i18n::TW(i18n::S::kTypeTemplate));
  if (templates_) {
    for (int i = 0; i < 3; ++i)
      add("preset" + std::to_string(i), {x + 20, y + 60 + 54.f * i, x + 464, y + 108 + 54.f * i},
          i == 0   ? i18n::TW(i18n::S::kTodoWindowGroceries)
          : i == 1 ? i18n::TW(i18n::S::kAtlasPanelWork)
                   : i18n::TW(i18n::S::kTodoWindowTravel));
  } else {
    for (int i = 0; i < 12; ++i) {
      float u = x + 73 + 24.f * (i % 6), v = y + 112 + 28.f * (i / 6);
      add("color" + std::to_string(i), {u - 11, v - 11, u + 11, v + 11},
          i18n::TW(i18n::S::kTodoWindowColor) + std::to_wstring(i + 1));
    }
    add("emoji", {x + 312, y + 109, x + 352, y + 149}, i18n::TW(i18n::S::kTodoWindowEmoji));
    add("symbol", {x + 370, y + 109, x + 410, y + 149}, i18n::TW(i18n::S::kLaunchIcon));
    add("type", {x + 87, y + 179, x + 187, y + 204}, style_.shopping ? i18n::TW(i18n::S::kTodoWindowShopping) : i18n::TW(i18n::S::kTodoWindowStandard));
    add("ok", {x + 414, y + 250, x + 464, y + 274}, i18n::TW(i18n::S::kTodoWindowOk));
  }
  add("cancel", {x + 354, y + 250, x + 404, y + 274}, i18n::TW(i18n::S::kUiCancel));
  if (!picker_mode_) return;
  choices_.clear();
  bool emoji = picker_mode_ == 1;
  if (emoji) {
    std::wistringstream stream(
        i18n::TW(i18n::S::kTodoLaughLoveLikeHappyCry));
    std::wstring s;
    auto query = Read(fields_[5]);
    while (stream >> s) {
      if (!Match(s, query)) continue;
      auto name =
          std::find_if(s.begin(), s.end(), [](wchar_t ch) { return ch >= 0x4e00 && ch <= 0x9fff; });
      choices_.emplace_back(s.begin(), name);
    }
  } else {
    for (wchar_t ch :
         std::wstring(L"\uE8FD\uE734\uE718\uE7B8\uE787\uE8F1\uE8A5\uE8A4\uE8A7\uE8F2\uE8B7\uE8C7\uE710"
                      L"\uE713\uE714\uE715\uE716\uE717\uE71D\uE721\uE722\uE723\uE724\uE725\uE726\uE727"
                      L"\uE728\uE729\uE72A\uE72B\uE72D\uE72E\uE72F\uE730\uE735\uE73E\uE753\uE754\uE767"
                      L"\uE768\uE769\uE774\uE77B\uE77C\uE783\uE790\uE7BA\uE7BF\uE7C1\uE7C3\uE7C9\uE7E3"
                      L"\uE7E8\uE806\uE80F\uE81D\uE821\uE823\uE82D\uE830\uE838\uE839\uE8D4\uE8D7\uE8E1"
                      L"\uE8EA\uE8F3\uE909\uE91B\uE91C\uEA39\uEB51"))
      choices_.emplace_back(1, ch);
  }
  float step = std::min(emoji ? 48.f : 40.f, (layout_.client.bottom - 74) / 12);
  float width = step * 6 + 20,
        height =
            step * std::max(emoji ? 10.f : 12.f, float((choices_.size() + 5) / 6)) + (emoji ? 58 : 20);
  float u = std::min(x + (emoji ? 332 : 390) - width / 2, layout_.client.right - width - 10);
  float v = std::min(y + 156, layout_.client.bottom - height - 10);
  picker_ = {u, v, u + width, v + height};
  for (size_t i = 0; i < choices_.size(); ++i) {
    float a = u + 10 + step * float(i % 6), f = v + (emoji ? 48 : 10) + step * float(i / 6);
    add("pick" + std::to_string(i), {a, f, a + step, f + step}, choices_[i]);
  }
}

void TodoWindow::DrawSheet(ui::Canvas& c) {
  const auto& p = theme().palette;
  auto r = sheet_rect_;
  float x = r.left, y = r.top;
  c.FillRect(layout_.client, {0, 0, 0, .2f});
  C paper = theme().dark ? Ink(0x262626) : p.white, soft = ui::Mix(paper, p.text, .08f);
  for (int i = 10; i > 0; --i) c.FillRoundRect(r.Inset(-float(i)), 24 + i * 1.f, {0, 0, 0, .018f});
  c.FillRoundRect(r, 24, paper);
  ui::DrawPopupEdge(c, r, 24, paper, theme().high_contrast, p.border);
  c.DrawLine(x + 20, y + 232, x + 464, y + 232, p.divider, 1);
  if (!templates_) {
    Label(c, i18n::TW(i18n::S::kTodoWindowName), {x + 22, y + 60, x + 66, y + 90}, p.text);
    c.StrokeRoundRect({x + 65, y + 62, x + 464, y + 88}, 6,
                      GetFocus() == fields_[4] ? p.accent : p.divider, 2);
    Label(c, i18n::TW(i18n::S::kTodoWindowColor2), {x + 22, y + 96, x + 66, y + 128}, p.text);
    Label(c, i18n::TW(i18n::S::kTodoWindowIcon), {x + 282, y + 96, x + 326, y + 128}, p.text);
    c.DrawLine(x + 241, y + 104, x + 241, y + 154, p.divider, 1);
    c.DrawLine(x + 20, y + 169, x + 464, y + 169, p.divider, 1);
    Label(c, i18n::TW(i18n::S::kTodoWindowListType), {x + 20, y + 179, x + 87, y + 204}, p.text);
  }
  bool drawn = false;
  for (auto& el : snapshot_.elements) {
    if (!el.id.starts_with("sheet.")) continue;
    auto id = el.id.substr(6);
    auto box = el.draw;
    float a = (box.left + box.right) / 2, b = (box.top + box.bottom) / 2;
    if (id.starts_with("color")) {
      int index = std::stoi(id.substr(5));
      c.FillCircle(a, b, 8, Ink(hues[index]));
      if (style_.color == index) c.FillCircle(a, b, 3, p.white);
    } else if (id == "emoji" || id == "symbol") {
      bool symbol = style_.icon.empty() ||
                    (Utf8ToUtf16(style_.icon)[0] >= 0xE000 && Utf8ToUtf16(style_.icon)[0] < 0xF900);
      if ((id == "symbol") == symbol) {
        c.StrokeRoundRect(box, 20, Ink(hues[style_.color]), 2);
        Badge(c, box.Inset(4), style_);
      } else {
        c.FillCircle(a, b, 20, ui::Mix(paper, Ink(hues[style_.color]), .3f));
        ToolIcon(c, box, id == "emoji" ? 0xE76E : 0xE8FD, p.text, 20);
      }
    } else if (!id.starts_with("pick")) {
      bool active = id == "new"         ? !templates_
                    : id == "templates" ? templates_
                                        : id == "ok" && !Read(fields_[4]).empty();
      c.FillRoundRect(box, 6, active ? p.accent : hover_ == el.id ? p.divider : soft);
      Label(c, el.accessible_name + (id == "type" ? L"      ⌄" : L""), box,
            active       ? p.white
            : id == "ok" ? p.secondary
                         : p.text,
            13, active ? 600 : 400, center);
    }
  }
  if (!picker_mode_) return;
  c.FillRoundRect(picker_.Inset(-3), 18, {0, 0, 0, .1f});
  const auto fill = ui::Mix(paper, p.accent, .045f);
  c.FillRoundRect(picker_, 16, fill);
  ui::DrawPopupEdge(c, picker_, 16, fill, theme().high_contrast, p.border);
  if (picker_mode_ == 1)
    c.StrokeRoundRect({picker_.left + 9, picker_.top + 8, picker_.right - 9, picker_.top + 40}, 14,
                      p.accent, 2);
  for (auto& el : snapshot_.elements)
    if (el.id.starts_with("sheet.pick")) {
      drawn = true;
      R box = el.draw.Inset(5);
      c.FillRoundRect(box, box.Width() / 2, hover_ == el.id ? p.divider : soft);
      Badge(c, box, {10, Utf16ToUtf8(el.accessible_name), false});
      if (style_.icon == Utf16ToUtf8(el.accessible_name))
        c.StrokeRoundRect(box.Inset(-2), box.Width() / 2, p.accent, 2);
    }
  if (!drawn) Label(c, i18n::TW(i18n::S::kTodoWindowNoEmojiFound), picker_, p.secondary, 13, 400, center);
}

void TodoWindow::EditControls() {
  auto pixels = [this](float v) { return int(std::lround(v * dpi() / 96)); };
  bool dark = theme().dark;
  if (!paper_) paper_ = CreateSolidBrush(dark ? RGB(38, 38, 38) : RGB(255, 255, 255));
  if (!font_)
    font_ =
        CreateFontW(-pixels(13), 0, 0, 0, 400, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                    CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
  float x = sheet_rect_.left, y = sheet_rect_.top, l = draft_rect_.left + 30, t = draft_rect_.top,
        e = draft_rect_.right - 34;
  R boxes[] = {{search_.left + 32, 16, search_.right - 14, 36},
               {l, t + 6, e, t + 26},
               {l, t + 26, e, t + 45},
               {l, t + 45, e, t + 64},
               {x + 70, y + 65, x + 459, y + 85},
               {picker_.left + 20, picker_.top + 14, picker_.right - 20, picker_.top + 34}};
  const wchar_t* cues[] = {i18n::TW(i18n::S::kUiSearch), L"", i18n::TW(i18n::S::kTodoWindowNotes), i18n::TW(i18n::S::kTodoWindowAddTag), L"", i18n::TW(i18n::S::kUiSearch)};
  for (int i = 0; i < 6; ++i) {
    auto& field = fields_[i];
    if (!field) {
      field =
          CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 1, 1, hwnd(),
                          reinterpret_cast<HMENU>(INT_PTR(100 + i)), GetModuleHandleW(nullptr), nullptr);
      SetWindowSubclass(field, FieldProc, 1, 0);
      SendMessageW(field, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cues[i]));
    }
    auto box = boxes[i];
    bool visible = sheet_ ? (i == 4 && !templates_ && !picker_mode_) || (i == 5 && picker_mode_ == 1)
                          : i == 0 || (i < 4 && draft_ && box.top >= viewport_.top &&
                                       box.bottom <= viewport_.bottom);
    if (!visible) {
      ShowWindow(field, SW_HIDE);
      continue;
    }
    SendMessageW(field, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
    SetWindowPos(field, HWND_TOP, pixels(box.left), pixels(box.top), pixels(box.Width()),
                 pixels(box.Height()), SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(field, nullptr, TRUE);
  }
}
LRESULT TodoWindow::OnMessage(UINT message, WPARAM wp, LPARAM lp) {
  if(message==WM_TIMER&&wp==rail_slide_.timer){rail_slide_.Tick(hwnd());Refresh();return 0;}
  if (message == WM_CTLCOLOREDIT) {
    auto dc = reinterpret_cast<HDC>(wp);
    SetBkColor(dc, theme().dark ? RGB(38, 38, 38) : RGB(255, 255, 255));
    SetTextColor(dc, theme().dark ? RGB(245, 245, 245) : RGB(34, 34, 34));
    return reinterpret_cast<LRESULT>(paper_);
  }
  if (message == WM_COMMAND && HIWORD(wp) == EN_CHANGE) {
    if (LOWORD(wp) == 100) {
      query_ = Utf16ToUtf8(Read(fields_[0]));
      scroll_ = 0;
      Refresh();
    }
    if (LOWORD(wp) == 104) Invalidate();
    if (LOWORD(wp) == 105 && picker_mode_ == 1) Refresh();
  }
  return ui::Window::OnMessage(message, wp, lp);
}

void TodoWindow::OnPaint(ui::Canvas& c) {
  if (layout_.client.right != body_rect().right || layout_.client.bottom != body_rect().bottom)
    Rebuild();
  if (!store_ || snapshot_.elements.empty()) return;
  c.FillRect(body_rect(), theme().dark ? Ink(0x262626) : theme().palette.white);
  DrawRail(c);
  DrawList(c);
  if (sheet_) DrawSheet(c);
}
void TodoWindow::OnResize() { Rebuild(); }
void TodoWindow::OnDpiChanged() {
  if (font_) DeleteObject(font_);
  font_ = nullptr;
  Rebuild();
}
void TodoWindow::OnThemeChanged() {
  if (paper_) DeleteObject(paper_);
  paper_ = nullptr;
  Rebuild();
}
void TodoWindow::OnDestroyed() {
  if (font_) DeleteObject(font_);
  if (paper_) DeleteObject(paper_);
  font_ = nullptr;
  paper_ = nullptr;
}
bool TodoWindow::OnClose() {
  if (sheet_) {
    Command("sheet.cancel");
    return true;
  }
  return draft_ && !Read(fields_[1]).empty() && !SaveDraft();
}
void TodoWindow::BeginDraft(std::string date) {
  if (!draft_) {
    if (smart_ == Smart::kDone) SetSmartList(Smart::kAll);
    for (int i = 1; i <= 3; ++i) SetWindowTextW(fields_[i], L"");
    if (!query_.empty()) SetWindowTextW(fields_[0], L"");
    draft_ = true;
    details_ = {};
    date_ = date;
    draft_time_ = {};
    if (date_.empty() && (smart_ == Smart::kToday || smart_ == Smart::kPlanned))
      date_ = calendar::FormatDate(calendar::TodayLocal());
    details_.priority = smart_ == Smart::kUrgent ? 3 : 0;
    details_.flagged = smart_ == Smart::kFlagged;
  }
  scroll_ = (smart_ == Smart::kToday || smart_ == Smart::kPlanned) ? 0.f : 1e7f;
  Refresh();
  SetFocus(fields_[1]);
}
bool TodoWindow::SaveDraft() {
  if (!draft_) return true;
  auto title = Read(fields_[1]);
  if (title.find_first_not_of(L" \t") == std::wstring::npos) {
    SetFocus(fields_[1]);
    return false;
  }
  details_.notes = Utf16ToUtf8(Read(fields_[2]));
  details_.tags = Utf16ToUtf8(Read(fields_[3]));
  std::string key;
  auto list = smart_ == Smart::kList ? list_id_ : store_->DefaultListId();
  if (list.empty()) {
    auto result = store_->CreateList(i18n::T(i18n::S::kTodoDefaultList), &list);
    if (!result.ok()) {
      if (callbacks_.on_error) callbacks_.on_error(result.message);
      return false;
    }
  }
  auto result = store_->CreateTask(list, Utf16ToUtf8(title), date_, &key, draft_time_, 0, details_);
  if (!result.ok()) {
    if (callbacks_.on_error) callbacks_.on_error(result.message);
    return false;
  }
  draft_ = false;
  SetFocus(hwnd());
  if (callbacks_.on_changed) callbacks_.on_changed();
  Refresh();
  return true;
}
void TodoWindow::CreateList() {
  auto name = Utf16ToUtf8(Read(fields_[4]));
  if (name.find_first_not_of(" \t") == std::string::npos) {
    SetFocus(fields_[4]);
    return;
  }
  std::string key;
  auto result = store_->CreateList(name, &key, style_);
  if (!result.ok()) {
    if (callbacks_.on_error) callbacks_.on_error(result.message);
    return;
  }
  sheet_ = false;
  collapsed_ = false; rail_slide_={};KillTimer(hwnd(),rail_slide_.timer);
  rail_scroll_ = 1e6f;
  SetFocus(hwnd());
  SetWindowTextW(fields_[0], L"");
  SetSmartList(Smart::kList, key);
  if (callbacks_.on_changed) callbacks_.on_changed();
}

void TodoWindow::Command(std::string id) {
  if (sheet_) {
    if (picker_mode_) {
      if (id.starts_with("sheet.pick"))
        style_.icon = Utf16ToUtf8(choices_.at(std::stoul(id.substr(10))));
      picker_mode_ = 0;
    } else if (id == "sheet.cancel") {
      sheet_ = false;
      SetFocus(hwnd());
    } else if (id == "sheet.ok") {
      CreateList();
      return;
    } else if (id == "sheet.templates")
      templates_ = true;
    else if (id == "sheet.new")
      templates_ = false;
    else if (id.starts_with("sheet.preset")) {
      int index = id.back() - '0';
      style_ = {index == 0   ? 3
                : index == 1 ? 5
                             : 7,
                index == 0   ? "🥕"
                : index == 1 ? "💼"
                             : "✈",
                index == 0};
      SetWindowTextW(fields_[4], index == 0 ? i18n::TW(i18n::S::kTodoWindowGroceries) : index == 1 ? i18n::TW(i18n::S::kAtlasPanelWork) : i18n::TW(i18n::S::kTodoWindowTravel));
      templates_ = false;
    } else if (id.starts_with("sheet.color"))
      style_.color = std::stoi(id.substr(11));
    else if (id == "sheet.type")
      style_.shopping = !style_.shopping;
    else if (id == "sheet.emoji" || id == "sheet.symbol") {
      SetWindowTextW(fields_[5], L"");
      picker_mode_ = id == "sheet.emoji" ? 1 : 2;
    }
    Refresh();
    if (sheet_ && !templates_)
      SetFocus(picker_mode_ == 1 ? fields_[5] : picker_mode_ ? hwnd() : fields_[4]);
    return;
  }
  if (id == "new" || id == "blank") {
    if (draft_ && !Read(fields_[1]).empty() && !SaveDraft()) return;
    BeginDraft();
    return;
  }
  if (id == "cancel") {
    draft_ = false;
    SetFocus(hwnd());
  }
  if (id == "save") {
    SaveDraft();
    return;
  }
  if (id == "date" || id == "place") {
    bool date = id == "date";
    std::vector<InputField> f;
    if (date)
      f = {{i18n::TW(i18n::S::kTodoWindowDateYyyyMmDd), Utf8ToUtf16(date_)}, {i18n::TW(i18n::S::kTodoWindowTimeHhMm), Utf8ToUtf16(draft_time_)}};
    else
      f = {{i18n::TW(i18n::S::kPropPositionTab), Utf8ToUtf16(details_.location)}};
    if (ShowInputDialog(hwnd(), date ? i18n::TW(i18n::S::kTodoWindowReminder) : i18n::TW(i18n::S::kTodoWindowAddLocation), &f)) {
      if (date) {
        date_ = Utf16ToUtf8(f[0].value);
        draft_time_ = Utf16ToUtf8(f[1].value);
      } else
        details_.location = Utf16ToUtf8(f[0].value);
    }
    SetFocus(fields_[1]);
  }
  if (id == "tags") SetFocus(fields_[3]);
  if (id == "flag") details_.flagged = !details_.flagged;
  if (id == "search") {
    SetFocus(fields_[0]);
    return;
  }
  if (id == "collapse"){collapsed_=!collapsed_;rail_slide_.Begin(hwnd(),!collapsed_,tokens().motion.toggle_ms);}
  if (id == "show") show_done_ = !show_done_;
  if (id == "clear" &&
      ShowAlert(hwnd(), i18n::TW(i18n::S::kTodoWindowMoveCompletedRemindersInThis), i18n::TW(i18n::S::kTodoWindowTitle), MB_OKCANCEL) == IDOK) {
    bool prev = show_done_;
    show_done_ = true;
    CollectTasks();
    show_done_ = prev;
    std::vector<std::string> keys;
    for (auto* item : tasks_)
      if (item->done) keys.push_back(item->id);
    for (auto& key : keys) {
      auto result = store_->DeleteTask(key);
      if (!result.ok()) {
        if (callbacks_.on_error) callbacks_.on_error(result.message);
        break;
      }
    }
    if (callbacks_.on_changed) callbacks_.on_changed();
  }
  if (id == "create" || id == "shopping" || id.starts_with("list:") || id.starts_with("smart")) {
    if (draft_ && !Read(fields_[1]).empty() && !SaveDraft()) return;
    draft_ = false;
    if (id.starts_with("smart"))
      SetSmartList(static_cast<Smart>(id.back() - '0'));
    else if (id.starts_with("list:"))
      SetSmartList(Smart::kList, id.substr(5));
    else {
      style_ = {5, "", false};
      templates_ = false;
      sheet_ = true;
      SetWindowTextW(fields_[4], L"");
      if (id == "shopping") {
        Command("sheet.preset0");
        return;
      }
      Refresh();
      SetFocus(fields_[4]);
      return;
    }
  }
  if (id == "share" && callbacks_.copy) {
    std::string lines = SmartListTitle();
    for (auto* task : tasks_) lines += "\r\n" + std::string(task->done ? "☑ " : "○ ") + task->title;
    callbacks_.copy(lines);
  }
  if (id == "options") {
    auto* list = store_->FindList(list_id_);
    if (!list) return;
    auto rev = list->revision;
    std::vector<InputField> f = {{i18n::TW(i18n::S::kListName), Utf8ToUtf16(list->name)}};
    if (ShowInputDialog(hwnd(), i18n::TW(i18n::S::kTodoWindowRenameList), &f)) {
      auto result = store_->RenameList(list_id_, rev, Utf16ToUtf8(f[0].value));
      if (!result.ok() && callbacks_.on_error) callbacks_.on_error(result.message);
      if (result.ok() && callbacks_.on_changed) callbacks_.on_changed();
    }
  }
  if (id.starts_with("check:")) {
    ToggleTask(id.substr(6));
    return;
  }
  if (id.starts_with("task:") || id.starts_with("edit:")) {
    selected_task_ = id.substr(5);
    SetFocus(hwnd());
    if (id.starts_with("edit:") && callbacks_.on_open_task) callbacks_.on_open_task(selected_task_);
  }
  Refresh();
}
bool TodoWindow::OnMouseDown(float x, float y, int button) {
  if (button != 0) return false;
  const ui::SnapshotElement* el = nullptr;
  pressed_ = ui::HitSnapshot(snapshot_, x, y, &el) ? el->id : "";
  if (pressed_.empty() && picker_mode_) {
    Command("");
    return true;
  }
  return sheet_ || !pressed_.empty();
}
void TodoWindow::OnMouseMove(float x, float y, bool) {
  const ui::SnapshotElement* el = nullptr;
  std::string id = ui::HitSnapshot(snapshot_, x, y, &el) ? el->id : "";
  if (id != hover_) {
    hover_ = id;
    Invalidate();
  }
}
void TodoWindow::OnMouseUp(float x, float y, int button) {
  const ui::SnapshotElement* el = nullptr;
  auto id = pressed_;
  pressed_.clear();
  if (button == 0 && !id.empty() && ui::HitSnapshot(snapshot_, x, y, &el) && id == el->id) Command(id);
}
void TodoWindow::OnMouseDoubleClick(float x, float y) {
  const ui::SnapshotElement* el = nullptr;
  if (ui::HitSnapshot(snapshot_, x, y, &el) && el->id.starts_with("task:"))
    Command("edit:" + el->id.substr(5));
}
void TodoWindow::OnMouseWheel(float x, float y, int delta) {
  if (sheet_) return;
  if (layout_.rail.Contains(x, y))
    rail_scroll_ = std::clamp(rail_scroll_ - delta * .65f, 0.f, rail_max_);
  else
    scroll_ = std::clamp(scroll_ - delta * .65f, 0.f, max_scroll_);
  Refresh();
}

bool TodoWindow::OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) {
  if (sheet_) {
    if (virtual_key == VK_ESCAPE) Command("sheet.cancel");
    if (virtual_key == VK_RETURN && !templates_ && !picker_mode_) CreateList();
    return true;
  }
  if (GetFocus() == fields_[0] && virtual_key == VK_ESCAPE) {
    SetWindowTextW(fields_[0], L"");
    SetFocus(hwnd());
    return true;
  }
  if (draft_ && virtual_key == VK_ESCAPE) {
    Command("cancel");
    return true;
  }
  if (draft_ && virtual_key == VK_RETURN) {
    SaveDraft();
    return true;
  }
  (void)repeat_count;
  (void)flags;
  const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  if (control && virtual_key == 'Z' && store_) {
    const auto result = store_->UndoTaskChange();
    if (result.ok() && callbacks_.on_changed)
      callbacks_.on_changed();
    else
      MessageBeep(MB_ICONINFORMATION);
    return true;
  }
  if (control && virtual_key == 'N') {
    BeginDraft();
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
  if (ShowAlert(hwnd(), i18n::TW(i18n::S::kTodoWindowMoveTaskToRecentlyDeleted), i18n::TW(i18n::S::kAddTodoTitle), MB_OKCANCEL) != IDOK) return;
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

void TodoWindow::Activate(const ui::SnapshotElement& el) {
  if (!el.disabled) Command(el.id);
}

int TodoWindow::AccessibleChildCount() const { return static_cast<int>(snapshot_.elements.size()); }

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
