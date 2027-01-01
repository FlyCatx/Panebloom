// 课程表二级面板。所有编辑保存在调用方的草稿中，确认后才交给内容库。
#pragma once
#include "i18n/localization.h"
#include "calendar/calendar_model.h"
#include "ui/ui_standard.h"
#include "workspace/shared/input_dialog.h"
#include "workspace/shared/workspace_window.h"
#include <algorithm>
#include <functional>
#include <vector>

namespace dw::app {
class CourseSheet final : public ui::Window {
  using R = ui::RectF;
  using Fn = std::function<void()>;
  std::vector<std::pair<R, Fn>> hits;
  bool done = false, accepted = false;
  int hover=-1;
  ui_standard::SidebarMotion highlight;
  void OnMouseMove(float x,float v,bool) override {
    int index=-1;
    for (size_t i=0;i<hits.size();++i)
      if (hits[i].first.Contains(x,v)) index=int(i);
    if (index==hover) return;
    hover=index;
    highlight.duration=0;
    highlight.target=0;
    highlight.Begin(hwnd(),index>=0,tokens().motion.toggle_ms);
    Invalidate();
  }
  float offset = 0, limit = 0, y = 0, width = 0;
  std::wstring title;
  std::function<void(CourseSheet &)> draw;
  ui::Canvas *canvas = nullptr;
  HWND editor = nullptr;
  HFONT font = nullptr;
  std::wstring *editing = nullptr;
  // 借用系统 EDIT 的输入法和选择能力，浮在原有卡片文字位置，无边框。
  void EndEdit(bool save = true) {
    if (!editor)
      return;
    if (save && editing) {
      wchar_t str[1025]{};
      GetWindowTextW(editor, str, 1025);
      *editing = str;
    }
    auto old = editor;
    editor = nullptr;
    editing = nullptr;
    DestroyWindow(old);
    DeleteObject(font);
    font = nullptr;
    Invalidate();
  }
  void BeginEdit(float row, std::wstring &value) {
    EndEdit();
    float scale = dpi() / 96.f;
    POINT pos{LONG(165 * scale), LONG((row + 10) * scale)};
    ClientToScreen(hwnd(), &pos);
    editing = &value;
    editor = CreateWindowExW(
        WS_EX_TOOLWINDOW, L"EDIT", value.c_str(), WS_POPUP | ES_AUTOHSCROLL,
        pos.x, pos.y, int((width - 198) * scale), int(24 * scale), hwnd(),
        nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!editor) {
      editing = nullptr;
      return;
    }
    font = CreateFontW(-int(14 * scale), 0, 0, 0, FW_NORMAL, 0, 0, 0,
                       DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                       L"Microsoft YaHei UI");
    SendMessageW(editor, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    SendMessageW(editor, EM_SETLIMITTEXT, 1024, 0);
    ShowWindow(editor, SW_SHOW);
    SetFocus(editor);
    SendMessageW(editor, EM_SETSEL, 0, -1);
  }
  LRESULT OnMessage(UINT msg, WPARAM w, LPARAM l) override {
    if (msg==WM_TIMER && w==highlight.timer) {
      highlight.Tick(hwnd());
      Invalidate();
      return 0;
    }
    if ((msg==WM_ENTERSIZEMOVE || msg==WM_DPICHANGED) && editor) EndEdit();
    if (msg == WM_CTLCOLOREDIT && editor &&
        reinterpret_cast<HWND>(l) == editor) {
      HDC dc = reinterpret_cast<HDC>(w);
      auto p = theme().palette;
      auto rgb = [](ui::Color v) {
        return RGB(int(v.r * 255), int(v.g * 255), int(v.b * 255));
      };
      SetBkColor(dc, rgb(p.card));
      SetTextColor(dc, rgb(p.text));
      SetDCBrushColor(dc, rgb(p.card));
      return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    if (msg == WM_COMMAND && editor && reinterpret_cast<HWND>(l) == editor &&
        HIWORD(w) == EN_KILLFOCUS)
      PostMessageW(hwnd(), WM_APP + 456, reinterpret_cast<WPARAM>(editor), 0);
    if (msg == WM_APP + 456 && reinterpret_cast<HWND>(w) == editor)
      EndEdit();
    return ui::Window::OnMessage(msg, w, l);
  }
  void OnMouseWheel(float, float, int delta) override {
    EndEdit();
    offset = std::clamp(offset - float(delta) * .48f, 0.f, limit);
    Invalidate();
  }
  bool OnClose() override {
    done = true;
    return true;
  }
  bool OnKeyDown(UINT key, UINT, UINT) override {
    if (key == VK_ESCAPE || key == VK_RETURN) {
      done = true;
      accepted = key == VK_RETURN;
      return true;
    }
    return false;
  }
  bool OnMouseDown(float x, float v, int) override {
    EndEdit();
    for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
      auto r = it->first;
      if (x >= r.left && x < r.right && v >= r.top && v < r.bottom) {
        auto f = it->second;
        f();
        Invalidate();
        return true;
      }
    }
    return false;
  }
  void Label(R r, const std::wstring &s, bool strong = false,
             bool center = false, bool accent = false) {
    auto style = ui::BodyStyle(tokens());
    style.weight = strong ? 600 : 400;
    if (center)
      style.align = ui::TextAlign::kCenter;
    auto p = theme().palette;
    canvas->DrawText(s, r, style, accent ? ui::Mix(p.text, p.accent, .20f) : p.text);
  }
  void Button(R r, const std::wstring &s, Fn fn, bool selected = false) {
    auto p = theme().palette;
    canvas->FillRoundRect(r, 10,
                          selected ? ui::Mix(p.card, p.accent, .25f) : p.card);
    Label(r, s, true, true);
    hits.emplace_back(r, std::move(fn));
  }
  void OnPaint(ui::Canvas &c) override {
    canvas = &c;
    auto b = body_rect();
    width = b.right;
    float h = b.bottom;
    auto p = theme().palette;
    c.FillRect(b, p.window);
    hits.clear();
    y = 58 - offset;
    c.PushClip({0, 52, width, h - 60});
    draw(*this);
    c.PopClip();
    limit = std::max(0.f, y + offset - h + 64);
    if (offset > limit) {
      offset = limit;
      Invalidate();
    }
    for (auto &hit : hits) {
      hit.first.top = std::max(52.f, hit.first.top);
      hit.first.bottom = std::min(h - 60, hit.first.bottom);
    }
    if (limit > 0) {
      float track = h - 120, thumb = track * track / (track + limit),
            top = 56 + (track - thumb) * offset / limit;
      c.FillRoundRect({width - 8, top, width - 4, top + thumb}, 2,
                      ui::WithAlpha(p.text, .32f));
    }
    Label({90, 5, width - 90, 46}, title, true, true);
    Button({16, h - 51, 116, h - 12}, i18n::TW(i18n::S::kUiCancel), [this] { done = true; });
    Button(
        {width - 144, h - 51, width - 16, h - 12}, i18n::TW(i18n::S::kAtlasPanelDone),
        [this] { done = accepted = true; }, true);
    if (hover>=0 && hover<int(hits.size())) {
      const auto& area=hits[hover].first;
      if (area.bottom>area.top) c.FillRoundRect(area,9,ui::WithAlpha(p.text,.08f*highlight.Value()));
    }
    canvas = nullptr;
  }

public:
  // 模态循环继续分发宿主消息，退出时恢复父窗口及嵌套退出消息。
  bool Run(ui::Window &parent, std::wstring heading, int height,
           std::function<void(CourseSheet &)> paint) {
    title = std::move(heading);
    draw = std::move(paint);
    Options opt;
    opt.class_name = L"PaneBloomCourseSheet";
    opt.title = L"";
    opt.width_dip = 476;
    opt.height_dip = height;
    opt.min_width_dip = 400;
    opt.min_height_dip = 300;
    opt.inset_sidebar = true;
    opt.tiling = false;
    auto owner = parent.hwnd();
    RECT r{};
    GetWindowRect(owner, &r);
    std::string err;
    if (!Create(owner, opt, &err))
      return false;
    SetTheme(parent.theme().dark ? ui::ThemePreference::kDark
                                 : ui::ThemePreference::kLight,
             "");
    MONITORINFO mon{sizeof(mon)};
    GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mon);
    auto m = mon.rcWork;
    int w = std::min<int>(m.right - m.left,
                          MulDiv(476, GetDpiForWindow(owner), 96));
    int h = std::min<int>(m.bottom - m.top - 12,
                          MulDiv(height, GetDpiForWindow(owner), 96));
    SetWindowPos(
        hwnd(), HWND_TOP,
        std::clamp<LONG>((r.left + r.right - w) / 2, m.left, m.right - w),
        std::clamp<LONG>((r.top + r.bottom - h) / 2, m.top, m.bottom - h), w, h,
        SWP_SHOWWINDOW);
    EnableWindow(owner, FALSE);
    MSG msg{};
    while (!done && IsWindow(hwnd()) && IsWindow(owner)) {
      int rc = GetMessageW(&msg, nullptr, 0, 0);
      if (rc <= 0) {
        if (!rc)
          PostQuitMessage(int(msg.wParam));
        break;
      }
      if (editor && msg.hwnd == editor && msg.message == WM_KEYDOWN &&
          (msg.wParam == VK_RETURN || msg.wParam == VK_ESCAPE ||
           msg.wParam == VK_TAB)) {
        EndEdit(msg.wParam != VK_ESCAPE);
        SetActiveWindow(hwnd());
        continue;
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    EndEdit(accepted);
    EnableWindow(owner, TRUE);
    Destroy();
    SetActiveWindow(owner);
    return accepted;
  }
  void Row(const std::wstring &name, const std::wstring &val, Fn fn) {
    R r{16, y, width - 16, y + 43};
    canvas->FillRoundRect(r, 11, theme().palette.card);
    Label({30, y, 164, y + 43}, name, true);
    if (val == i18n::TW(i18n::S::kCourseRequired) || val == i18n::TW(i18n::S::kCourseOptional)) {
      auto p = theme().palette;
      canvas->DrawText(val, {165, y, width - 32, y + 43},
                       ui::BodyStyle(tokens()), ui::Mix(p.card, p.text, .75f));
    } else if (name == i18n::TW(i18n::S::kCourseShowWeekends)) {
      const auto p = theme().palette;
      const bool on = val == i18n::TW(i18n::S::kInputDialogYes);
      canvas->FillRoundRect({width-71,y+10,width-31,y+33},11.5f,
                            on ? p.accent : ui::Mix(p.card,p.text,.38f));
      canvas->FillCircle(width-(on?42.5f:59.5f),y+21.5f,9,{1,1,1,1});
    } else {
      auto style = ui::BodyStyle(tokens());
      style.align = ui::TextAlign::kRight;
      canvas->DrawText(val,{165,y,width-32,y+43},style,theme().palette.text);
    }
    hits.emplace_back(r, std::move(fn));
    y += 48;
  }
  void Step(const std::wstring &name, int count, Fn minus, Fn plus) {
    Label({26, y, width - 165, y + 40}, name, true);
    Button({width - 154, y, width - 116, y + 37}, L"−", std::move(minus));
    Label({width - 116, y, width - 60, y + 37}, std::to_wstring(count), true,
          true);
    Button({width - 60, y, width - 22, y + 37}, L"＋", std::move(plus));
    y += 45;
  }
  void Grid(int cols, int count, std::function<std::wstring(int)> label,
            std::function<bool(int)> selected,
            std::function<void(int)> choose) {
    float cell = (width - 28) / cols;
    for (int i = 0; i < count; i++) {
      float x = 16 + cell * (i % cols), top = y + 42 * (i / cols);
      Button(
          {x, top, x + cell - 4, top + 37}, label(i),
          [choose, i] { choose(i); }, selected(i));
    }
    y += 42 * ((count + cols - 1) / cols) + 7;
  }
  void Text(std::wstring name, std::wstring &value,
            std::wstring placeholder = i18n::TW(i18n::S::kCourseOptional)) {
    float row = y;
    Row(name,
        editing == &value ? L""
        : value.empty()   ? placeholder
                          : value,
        [this, row, &value] { BeginEdit(row, value); });
  }
  void Date(calendar::Date &value) {
    auto d = value;
    CourseSheet next;
    if (next.Run(*this, i18n::TW(i18n::S::kCourseTermStart), 475, [&](CourseSheet &s) {
          auto first = calendar::FirstOfMonth(d.year, d.month);
          s.Step(
              std::to_wstring(d.year) + i18n::TW(i18n::S::kCourseMonth), d.month,
              [&] { d = calendar::AddMonths(d, -1); },
              [&] { d = calendar::AddMonths(d, 1); });
          float cell = (s.width - 28) / 7;
          const std::wstring initials = i18n::TW(i18n::S::kCourseWeekdayInitials);
          for (int i = 0; i < 7; ++i)
            s.Label({16 + i * cell, s.y, 12 + (i + 1) * cell, s.y + 30},
                    size_t(i) < initials.size() ? initials.substr(i, 1) : L"", true, true);
          s.y += 32;
          auto start =
              calendar::AddDays(first, -calendar::DayOfWeekMonday(first));
          s.Grid(
              7, 42,
              [&](int i) {
                auto v = calendar::AddDays(start, i);
                return v.month == d.month ? std::to_wstring(v.day) : L"";
              },
              [&](int i) {
                return calendar::SameDate(calendar::AddDays(start, i), d);
              },
              [&, start](int i) {
                auto v = calendar::AddDays(start, i);
                if (v.month == d.month)
                  d = v;
              });
        }))
      value = d;
  }
  void Weeks(std::vector<bool> &value) {
    auto draft = value;
    CourseSheet next;
    if (next.Run(*this, i18n::TW(i18n::S::kCourseClassWeeks),
                 std::min(680, 194 + 42 * ((int(value.size()) + 3) / 4)),
                 [&](CourseSheet &s) {
                   s.Grid(
                       3, 3,
                       [](int i) {
                         return std::wstring(i == 0   ? i18n::TW(i18n::S::kTodoAll)
                                             : i == 1 ? i18n::TW(i18n::S::kCourseOdd)
                                                      : i18n::TW(i18n::S::kCourseEven));
                       },
                       [&](int i) {
                         for (int k = 0; k < int(draft.size()); ++k)
                           if (draft[k] != (!i || i == k % 2 + 1))
                             return false;
                         return true;
                       },
                       [&](int i) {
                         for (int k = 0; k < int(draft.size()); ++k)
                           draft[k] = !i || i == k % 2 + 1;
                       });
                   s.Grid(
                       4, int(draft.size()),
                       [&](int i) {
                         return (draft[i] ? L"✓  " : L"○  ") +
                                std::to_wstring(i + 1);
                       },
                       [&](int i) { return bool(draft[i]); },
                       [&](int i) { draft[i] = !draft[i]; });
                 }))
      value = draft;
  }
};
} // namespace dw::app
