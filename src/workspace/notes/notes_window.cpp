// 备忘录列表、富文本编辑与附件管理。由 Show 打开窗口，RebuildLayout 同步列表和编辑区域。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#include "i18n/localization.h"
#include "workspace/notes/notes_window.h"
#include "workspace/shared/input_dialog.h"
#include "workspace/shared/workspace_rail.h"

#include <commctrl.h>
#include <richedit.h>
#include <shellapi.h>
#include <windowsx.h>
#include <commdlg.h>
#include "common/path.h"
#include "common/json.h"
#include "cJSON.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <string>
#include <utility>

#include "common/log.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "ui/canvas.h"
#include "ui/chrome.h"
#include "ui/controls.h"
#include "ui/menu.h"

#pragma comment(lib, "comctl32.lib")

namespace dw::app {
namespace {

// 富文本流在 UI 线程同步传递，禁止嵌入 OLE 对象，附件仍由内容仓库管理。
struct RichStream {
  std::string data;
  size_t cursor=0;
  static DWORD CALLBACK Read(DWORD_PTR cookie, LPBYTE bytes, LONG size, LONG* count) {
    auto& src=*reinterpret_cast<RichStream*>(cookie);
    *count=static_cast<LONG>(std::min<size_t>(size,src.data.size()-src.cursor));
    memcpy(bytes,src.data.data()+src.cursor,*count);
    src.cursor+=*count;
    return 0;
  }
  static DWORD CALLBACK Write(DWORD_PTR cookie, LPBYTE bytes, LONG size, LONG* count) {
    auto& dst=*reinterpret_cast<RichStream*>(cookie);
    dst.data.append(reinterpret_cast<char*>(bytes),size);
    *count=size;
    return 0;
  }
};
std::string ExportRich(HWND edit) {
  RichStream dst;
  EDITSTREAM stream{reinterpret_cast<DWORD_PTR>(&dst),0,RichStream::Write};
  SendMessageW(edit,EM_STREAMOUT,SF_RTFNOOBJS,reinterpret_cast<LPARAM>(&stream));
  return dst.data;
}
void ImportRich(HWND edit,const std::string& data,bool selection) {
  RichStream src{data};
  EDITSTREAM stream{reinterpret_cast<DWORD_PTR>(&src),0,RichStream::Read};
  SendMessageW(edit,EM_STREAMIN,SF_RTF | (selection ? SFF_SELECTION : 0),reinterpret_cast<LPARAM>(&stream));
}

// 功能：EDIT 子窗的控件 ID。只用于父窗口的 WM_COMMAND 分发，不进入可访问动作 ID。
constexpr int kTitleEditId = 0x7A01;
constexpr int kBodyEditId = 0x7A02;
constexpr int kSearchEditId = 0x7A03;
// 功能：防抖保存定时器。与 ui::Window 内部的 0x9401 分块定时器错开。
constexpr UINT_PTR kAutosaveTimer = 0x97A0;
// 功能：可访问动作 ID 的窗口按钮基址；按钮 0/1/2 对应关闭/最小化/最大化。
constexpr int kAccessibleTrafficBase = 33000;

constexpr float kRailTopPad = 20.0f;
constexpr float kRailSectionTop = 1.0f;
constexpr float kGroupHeaderHeight = 28.0f;
constexpr float kGroupGap = 24.0f;
constexpr float kListTopPad = 12.0f;
constexpr float kContentHeaderHeight = 32.0f;
constexpr float kStatusButtonWidth = 68.0f;
constexpr float kStatusButtonHeight = 24.0f;
constexpr float kSearchBoxWidth = 200.0f;
constexpr float kThumbnailSize = 44.0f;

// 功能：工具栏自绘符号。全部用 Canvas 几何路径绘制，不依赖未登记进 svg_icons 的
//       图标名；未识别字符不会走 DrawGlyph 的 info 兜底。
enum class Mark {
  kNone,
  kPlus,
  kBack,
  kSearch,
  kMore,
  kShare,
  kFolder,
  kTrash,
  kDoc,
  kHeading,
  kBold,
  kBullet,
  kNumbered,
  kCheckItem,
};

bool Intersects(const ui::RectF& a, const ui::RectF& b) {
  return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}

ui::RectF RowRect(const ui::RectF& view, float top, float height, float scroll) {
  const float y = view.top + top - scroll;
  return ui::RectF{view.left, y, view.right, y + height};
}

ui::RectF InsetRow(const ui::RectF& row) {
  return ui::RectF{row.left + 10.0f, row.top, row.right - 10.0f, row.bottom};
}

COLORREF ToColorRef(const ui::Color& color) {
  const auto channel = [](float value) {
    return static_cast<BYTE>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
  };
  return RGB(channel(color.r), channel(color.g), channel(color.b));
}

// 功能：顶带一次布局结果。BuildSnapshot 与 DrawTopBand 共用同一组矩形，不允许各自
//       再算一遍；不可见项留空矩形。
struct TopBandLayout {
  ui::RectF back;
  ui::RectF folders;
  ui::RectF new_note;
  ui::RectF format[4];
  ui::RectF share;
  ui::RectF more;
  ui::RectF search;
  ui::RectF search_box;
  ui::RectF rail_collapse;
  ui::RectF rail_new_folder;
  ui::RectF list_more;
  ui::RectF list_title;
  ui::RectF list_count;
  bool format_visible = false;
  bool search_box_visible = false;
};

constexpr int kFormatCount = 4;

TopBandLayout ComputeTopBand(const ui::WorkspaceLayout& layout,
                             const ui::WorkspaceTokens& tokens, bool narrow,
                             bool search_open, bool single) {
  TopBandLayout band;
  const float icon = tokens.icon_button;
  const float top = std::round((tokens.top_band - icon) * 0.5f);
  const ui::RectF& content = layout.content;
  if (content.Width() <= 0.0f) return band;

  const auto box=[&](float x,float width=36.f) {return ui::RectF{x,top,x+width,top+icon};};
  const bool rail=layout.rail.Width()>0;
  const float edge=content.right-8;
  const float start=content.left+8;
  if (single) {
    band.more=box(edge-icon);
  } else {
    if (rail) {
      band.rail_collapse=box(layout.rail.right-icon-4);
      band.rail_new_folder=box(band.rail_collapse.left-icon-6);
    }
    if (!narrow) {
      if (!rail) band.folders=box(96);
      const float label=rail?layout.list.left+20:150;
      band.list_more=box(layout.list.right-icon-10);
      band.list_title={label,8,band.list_more.left-4,27};
      band.list_count={label,25,band.list_more.left-4,44};
    } else band.back=box(92);
    band.new_note=box(narrow?134:start);
    band.search=box(edge-icon);
    float right=band.search.left-8;
    if (search_open && !narrow) {
      const float width=std::min(310.f,content.Width()-340.f);
      if (width>=120) {
        band.search_box_visible=true;
        band.search_box=box(edge-width,width);
        band.search=box(band.search_box.left);
        right=band.search_box.left-12;
      }
    }
    band.more=box(right-icon);
    if (!narrow) band.share=box(band.more.left-icon);
  }
  const float group_width=4*icon+16;
  const float end=(single?band.more.left:band.share.left)-12;
  const float first=single?std::max(100.f,end-group_width-20):
      std::clamp((start+edge-group_width)/2,start+icon+12,std::max(start+icon+12,end-group_width));
  if ((single || !narrow) && first+group_width<=end) {
    band.format_visible=true;
    for (int i=0;i<4;++i) band.format[i]=box(first+i*(icon+4),i==0?40.f:36.f);
  }
  return band;
}

// 功能：只读预览行。结构化块在原生 EDIT 无法表达时（图片、附件、链接）按行渲染，
//       滚动以整行为单位，避免在绘制回调里测量换行。
struct PreviewLine {
  std::string text;
  float height = 17.0f;
  float indent = 0.0f;
  float size = 13.0f;
  bool bold = false;
  bool check = false;
  bool checked = false;
};

std::vector<PreviewLine> PreviewFromDocument(const content::NoteDocument& document) {
  std::vector<PreviewLine> lines;
  int numbered = 0;
  for (const content::NoteBlock& block : document.blocks) {
    PreviewLine line;
    if (block.type != content::NoteBlockType::kNumberedList) numbered = 0;
    switch (block.type) {
      case content::NoteBlockType::kParagraph:
        line.text = block.text;
        break;
      case content::NoteBlockType::kHeading:
        line.text = block.text;
        line.height = 26.0f;
        line.size = 16.0f;
        line.bold = true;
        break;
      case content::NoteBlockType::kBoldLine:
        line.text = block.text;
        line.bold = true;
        break;
      case content::NoteBlockType::kBulletList:
        line.text = "\xE2\x80\xA2  " + block.text;
        line.indent = 10.0f;
        break;
      case content::NoteBlockType::kNumberedList:
        ++numbered;
        line.text = std::to_string(numbered) + ".  " + block.text;
        line.indent = 10.0f;
        break;
      case content::NoteBlockType::kCheckItem:
        line.text = block.text;
        line.indent = 10.0f;
        line.check = true;
        line.checked = block.checked;
        break;
      case content::NoteBlockType::kLink:
        line.text = block.text;
        break;
      case content::NoteBlockType::kImage:
        line.text = block.text.empty() ? "[image]" : "[image] " + block.text;
        line.height = 32.0f;
        break;
      case content::NoteBlockType::kAttachment:
        line.text = block.text.empty() ? "[attachment]" : "[attachment] " + block.text;
        break;
    }
    lines.push_back(std::move(line));
  }
  return lines;
}

// 功能：EDIT 子窗的子类过程。只把“属于窗口级”的快捷键送回父窗口，其余按键（输入法、
//       选择、撤销、剪贴板、方向键、Tab）全部交回系统 EDIT 处理。
// 说明：控件 ID 已足够区分来源，因此不需要子类引用数据。
LRESULT CALLBACK EditSubclassProc(HWND edit, UINT message, WPARAM wparam, LPARAM lparam,
                                  UINT_PTR, DWORD_PTR) {
  if (message==WM_LBUTTONDOWN && GetDlgCtrlID(edit)==kBodyEditId) {
    POINTL pt{GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)};
    const auto pos=SendMessageW(edit,EM_CHARFROMPOS,0,reinterpret_cast<LPARAM>(&pt));
    const auto start=SendMessageW(edit,EM_LINEINDEX,SendMessageW(edit,EM_LINEFROMCHAR,pos,0),0);
    wchar_t mark[3]{};
    TEXTRANGEW range{{static_cast<LONG>(start),static_cast<LONG>(start+1)},mark};
    SendMessageW(edit,EM_GETTEXTRANGE,0,reinterpret_cast<LPARAM>(&range));
    if (pos<=start+1 && (*mark==L'○' || *mark==L'☑')) {
      SendMessageW(edit,EM_SETSEL,start,start+1);
      SendMessageW(edit,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(*mark==L'○'?L"☑":L"○"));
      return 0;
    }
  }
  if (message == WM_KEYDOWN) {
    const UINT key = static_cast<UINT>(wparam);
    const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (control && key=='K' && GetDlgCtrlID(edit)==kBodyEditId) {
      SendMessageW(GetParent(edit),WM_KEYDOWN,key,0);
      return 0;
    }
    const bool forward = key == VK_F6 || key == VK_ESCAPE ||
                         (control && (key == 'N' || key == 'F' || key == 'S'));
    if (forward) {
      HWND parent = GetParent(edit);
      if (parent) SendMessageW(parent, WM_KEYDOWN, wparam, lparam);
      return 0;
    }
  }
  auto result=DefSubclassProc(edit,message,wparam,lparam);
  if((message==WM_PAINT || message==WM_PRINTCLIENT) && GetDlgCtrlID(edit)==kSearchEditId)
    EditHint(edit,i18n::TW(i18n::S::kUiSearch),reinterpret_cast<HDC>(wparam));
  return result;
}

std::wstring W(const std::string& utf8) { return dw::Utf8ToUtf16(utf8); }

}  // namespace

NotesWindow::NotesWindow(content::Store* store, config::UserSettings* settings,
                         ui::WorkspaceTokens workspace_tokens,
                         ui::ThemePreference preference, std::string accent,
                         std::function<void(const std::string&)> on_note_changed,
                         std::function<void(const std::string&)> on_note_open)
    : store_(store),
      settings_(settings),
      on_note_changed_(std::move(on_note_changed)),
      on_note_open_(std::move(on_note_open)),
      workspace_tokens_(workspace_tokens),
      preference_(preference),
      accent_(std::move(accent)) {
  if (settings_) {
    week_start_ = settings_->week_start;
    locale_ = settings_->locale;
  } else {
    week_start_ = calendar::WeekStart::kMonday;
    // 没有设置时按宿主已应用的语言显示；两者不一致时以显式 locale_ 为准。
    locale_ = i18n::CurrentLocale();
  }
  list_width_ = workspace_tokens_.list_width;
  document_.note_id = "pending";
  document_.folder_id = folder_id_.empty() ? content::FallbackFolderId() : folder_id_;
}

NotesWindow::~NotesWindow() { DestroyEdits(); }

bool NotesWindow::Show(HWND owner, const RECT& physical_rect, UINT dpi,
                       const std::filesystem::path& tokens_path, std::string* error) {
  if (hwnd()) {
    // close_hides=true：关闭只是隐藏，宿主再次打开时不重建窗口，编辑子窗仍在。
    ShowWindow(hwnd(), SW_SHOWNORMAL);
    SetForegroundWindow(hwnd());
    EnsureEdits();
    Refresh();
    return true;
  }
  const UINT target_dpi =
      dpi ? dpi : (owner ? GetDpiForWindow(owner) : GetDpiForSystem());
  auto options = WorkspaceOptions(L"DesktopWidgetNotesWindow");
  options.native_children = true;
  options.title = W(i18n::T(i18n::S::kNotesWindowTitle));
  int width_dip = 1000;
  int height_dip = 660;
  if (physical_rect.right > physical_rect.left && physical_rect.bottom > physical_rect.top) {
    width_dip = MulDiv(physical_rect.right - physical_rect.left, 96,
                       static_cast<int>(target_dpi ? target_dpi : 96));
    height_dip = MulDiv(physical_rect.bottom - physical_rect.top, 96,
                        static_cast<int>(target_dpi ? target_dpi : 96));
  }
  options.width_dip = std::max(width_dip, 420);
  options.height_dip = std::max(height_dip, 360);
  options.min_width_dip = 420;
  options.min_height_dip = 360;
  // 设计参数只在创建时解析一次；绘制路径只读 ui::Tokens，不重新读文件。
  search_open_ = false;
  design_path_ = tokens_path;
  options.tokens_path = tokens_path;
  // 内嵌侧栏形态：客户区从 y=0 开始，三键由 ui::Window 画在顶带左上角。
  options.tiling = true;
  // 关闭只隐藏：App 每应用复用一个窗口，退出时才 Destroy，草稿不会随隐藏丢失。
  if (!Create(owner, options, error)) return false;
  SetTheme(preference_, accent_);
  if (physical_rect.right > physical_rect.left && physical_rect.bottom > physical_rect.top) {
    // ui::Window::Create 先居中显示；这里再应用宿主给出的物理矩形。
    SetWindowPos(hwnd(), nullptr, physical_rect.left, physical_rect.top,
                 physical_rect.right - physical_rect.left,
                 physical_rect.bottom - physical_rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
  }
  EnsureEdits();
  Refresh();
  // 首屏给一个确定的选择：列表第一项；没有笔记时停在空态（Ctrl+N 新建）。
  if (note_id_.empty() && !TrashFolder()) {
    for (const Row& row : rows_) {
      if (!row.group) {
        SelectNote(row.note_id);
        break;
      }
    }
  }
  if (note_id_.empty() && !TrashFolder()) NewNote();
  FocusColumn(Column::kList);
  const std::string geometry =
      std::to_string(options.width_dip) + "x" + std::to_string(options.height_dip);
  const std::string dpi_text = std::to_string(static_cast<int>(this->dpi()));
  LogInfo("notes.window.open", {{"dip", geometry}, {"dpi", dpi_text}});
  return true;
}

void NotesWindow::Refresh() {
  if (settings_) {
    // 周首日只影响日历；笔记的时间分组按“本地自然日差”计算，不受周首日影响。
    // 这里仍读取并保存 WeekStart，保证设置变化后与日历页使用同一份用户偏好，
    // 将来“按周分组”或“本周”过滤直接复用，不再二次读文件。
    week_start_ = settings_->week_start;
    locale_ = settings_->locale;
  }
  BuildDocuments();
  if (!creating_ && !note_id_.empty()) {
    const content::Note* note = store_ ? store_->FindNote(note_id_) : nullptr;
    if (!note) {
      ClearDocument();
      note_id_.clear();
      revision_ = 0;
    } else if (!dirty_ && !TrashFolder() && revision_ != note->revision) {
      LoadDocument(note_id_);
    }
  }
  RebuildLayout();
}

void NotesWindow::BuildDocuments() {
  std::map<std::string, content::NoteDocument> next;
  int rejected = 0;
  if (store_) {
    for (const content::Note& note : store_->notes()) {
      auto existing = documents_.find(note.id);
      if (existing != documents_.end() && existing->second.updated_at == note.updated_at) {
        next.emplace(note.id, std::move(existing->second));
        continue;
      }
      content::NoteDocument document;
      std::string error;
      if (content::DocumentFromLegacyNote(note, &document, &error)) {
        next.emplace(note.id, std::move(document));
      } else {
        // 转换失败（块数上限、非法 UTF-8、超长）时不创建可编辑副本，避免把截断后的
        // 文本当成完整内容写回；只在状态栏说明数量。
        ++rejected;
        LogWarn("notes.document.rejected", {{"note", note.id}, {"error", error}});
      }
    }
  }
  documents_ = std::move(next);
  if (rejected > 0) {
    SetStatus(W(std::to_string(rejected) + " note(s) could not be opened; block editor required"),
              true);
  }
}

void NotesWindow::BuildRows() {
  rows_.clear();
  if (!store_) return;
  const calendar::Date today = calendar::TodayLocal();
  const std::string needle = dw::ToLowerAscii(search_);

  if (TrashFolder()) {
    std::vector<const content::TrashEntry*> entries;
    for (const content::TrashEntry& entry : store_->trash()) {
      if (entry.kind != "note") continue;
      if (!needle.empty() && dw::ToLowerAscii(entry.title).find(needle) == std::string::npos) {
        continue;
      }
      entries.push_back(&entry);
    }
    std::sort(entries.begin(), entries.end(),
              [](const content::TrashEntry* a, const content::TrashEntry* b) {
                if (a->deleted_at != b->deleted_at) return a->deleted_at > b->deleted_at;
                return a->id < b->id;
              });
    float y = 0.0f;
    Row header;
    header.group = true;
    header.key = "trash";
    header.group_key = "trash";
    header.title = std::string(i18n::T(i18n::S::kTrashTitle));
    header.top = 0.0f;
    header.height = kGroupHeaderHeight;
    rows_.push_back(header);
    y += kGroupHeaderHeight + 8;
    for (const content::TrashEntry* entry : entries) {
      Row row;
      row.key = entry->id;
      row.note_id = entry->id;
      row.title = entry->title.empty() ? std::string(i18n::T(i18n::S::kCommonUnnamed))
                                       : entry->title;
      row.date_text = dw::FormatLocalDateTimeMs(entry->deleted_at, false);
      row.top = y;
      row.height = workspace_tokens_.note_row;
      rows_.push_back(std::move(row));
      y += workspace_tokens_.note_row;
    }
    return;
  }

  std::vector<const content::NoteDocument*> visible;
  for (const auto& item : documents_) {
    const content::NoteDocument& document = item.second;
    if (!needle.empty()) {
      bool hit = dw::ToLowerAscii(content::DisplayTitle(document)).find(needle) !=
                 std::string::npos;
      if (!hit) hit = dw::ToLowerAscii(document.plain_text).find(needle) != std::string::npos;
      if (!hit) {
        // 附件与图片的显示名单独参与检索，正文投影里没有它们。
        for (const content::NoteBlock& block : document.blocks) {
          if (block.type != content::NoteBlockType::kImage &&
              block.type != content::NoteBlockType::kAttachment) {
            continue;
          }
          if (dw::ToLowerAscii(block.text).find(needle) != std::string::npos) {
            hit = true;
            break;
          }
        }
      }
      if (!hit) continue;
    }
    if (folder_id_.empty() || document.folder_id == folder_id_) visible.push_back(&document);
  }
  std::sort(visible.begin(), visible.end(),
            [this](const content::NoteDocument* a, const content::NoteDocument* b) {
              if (sort_title_ && a->pinned==b->pinned) return content::DisplayTitle(*a)<content::DisplayTitle(*b);
              return content::NoteSortLess(*a, *b);
            });

  float y = 0.0f;
  std::string last_group_key;
  for (const content::NoteDocument* document : visible) {
    const calendar::Date updated = calendar::LocalDateFromUnixMs(document->updated_at);
    const content::NoteGroup group = content::GroupForDate(today, updated);
    const std::string key = content::GroupKey(group, updated);
    if (group_dates_ && key != last_group_key) {
      if (!rows_.empty()) y += kGroupGap;
      Row header;
      header.group = true;
      header.key = key;
      header.group_key = key;
      switch (group) {
        case content::NoteGroup::kToday:
          header.title = dw::Utf16ToUtf8(i18n::TW(i18n::S::kUiToday));
          break;
        case content::NoteGroup::kYesterday:
          header.title = dw::Utf16ToUtf8(i18n::TW(i18n::S::kUiYesterday));
          break;
        case content::NoteGroup::kLast7Days:
          header.title = dw::Utf16ToUtf8(i18n::TW(i18n::S::kUsageWeek));
          break;
        case content::NoteGroup::kLast30Days:
          header.title = dw::Utf16ToUtf8(i18n::TW(i18n::S::kNotesGroupLast30));
          break;
        case content::NoteGroup::kOlderMonth:
          header.title = i18n::MonthTitle(updated.year, updated.month);
          break;
      }
      header.top = y;
      header.height = kGroupHeaderHeight;
      rows_.push_back(std::move(header));
      y += kGroupHeaderHeight + 8;
      last_group_key = key;
    }
    Row row;
    row.key = document->note_id;
    row.note_id = document->note_id;
    row.title = content::DisplayTitle(*document);
    if (row.title.empty()) row.title = i18n::T(i18n::S::kCommonUnnamed);
    row.summary = content::SummaryText(*document, 96);
    row.date_text = calendar::FormatDate(updated);
    if (locale_==i18n::Locale::kZhCN) {
      if (group==content::NoteGroup::kYesterday) row.date_text=i18n::T(i18n::S::kUiYesterday);
      if (group==content::NoteGroup::kToday) row.date_text=dw::FormatLocalDateTimeMs(document->updated_at,false).substr(11,5);
      if (group==content::NoteGroup::kLast7Days) {
        const char* days[]={i18n::T(i18n::S::kDayLong6),i18n::T(i18n::S::kDayLong0),i18n::T(i18n::S::kDayLong1),i18n::T(i18n::S::kDayLong2),i18n::T(i18n::S::kDayLong3),i18n::T(i18n::S::kDayLong4),i18n::T(i18n::S::kDayLong5)};
        row.date_text=days[calendar::DayOfWeekSunday(updated)];
      }
    }
    row.has_thumbnail = content::NoteHasThumbnail(*document);
    row.top = y;
    row.height = workspace_tokens_.note_row;
    rows_.push_back(std::move(row));
    y += workspace_tokens_.note_row;
  }
}

void NotesWindow::RebuildLayout() {
  if (!hwnd()) return;
  RECT client{};
  GetClientRect(hwnd(), &client);
  const float width_dip = static_cast<float>(client.right) * 96.0f / dpi();
  const float height_dip = static_cast<float>(client.bottom) * 96.0f / dpi();
  if (width_dip <= 0.0f || height_dip <= 0.0f) return;

  list_width_ = std::clamp(list_width_ <= 0.0f ? workspace_tokens_.list_width : list_width_,
                           workspace_tokens_.list_min, workspace_tokens_.list_max);
  ui::WorkspaceSpec spec;
  spec.mode = ui::WorkspaceMode::kThreeColumn;
  const float progress=slide_.Value();
  spec.rail_collapsed = progress<=0;
  spec.list_collapsed = single_;
  spec.rail_width = workspace_tokens_.rail_width;
  spec.list_width = list_width_;
  spec.content_gap = 0;
  spec.inset = workspace_tokens_.rail_inset;
  // 三栏页面按“一列内容”计算折叠阈值：正文先保 360 DIP，其次保列表 220。
  spec.columns = 1;
  spec.rows = 1;
  spec.column_min = 360.0f;
  layout_ = ui::ComputeWorkspace(width_dip, height_dip, spec, workspace_tokens_);

  if (!single_ && layout_.rail.Width()<=0 && layout_.list.Width()>0) {
    layout_.list.left=0;
    layout_.list.right=list_width_;
    layout_.content.left=list_width_;
  }
  if (layout_.rail.Width()>0 && progress<1) {
    const float offset=layout_.rail.right*(1-progress);
    layout_.rail=layout_.rail.Offset(-offset,0);
    layout_.list=layout_.list.Offset(-offset,0);
    layout_.content.left-=offset;
  }
  layout_.content.right=width_dip;
  if (single_) {
    layout_.rail = layout_.list = {};
    layout_.content = {0,workspace_tokens_.top_band,width_dip,height_dip};
  }
  rail_view_ = ui::RectF{layout_.rail.left, layout_.rail.top, layout_.rail.right,
                         layout_.rail.bottom - 8.0f};
  list_view_ = ui::RectF{layout_.list.left + 10.0f, layout_.list.top + kListTopPad,
                         layout_.list.right - 10.0f - workspace_tokens_.scroll_width,
                         layout_.list.bottom - 8.0f};
  content_header_ = ui::RectF{layout_.content.left, layout_.content.top + 4.0f,
                              layout_.content.right, layout_.content.top + kContentHeaderHeight};
  title_area_ = ui::RectF{layout_.content.left + 23.0f, content_header_.bottom,
                          layout_.content.right - 30.0f, content_header_.bottom + 20.0f};
  body_area_ = ui::RectF{layout_.content.left + 23.0f, title_area_.bottom + 1.0f,
                         layout_.content.right - 30.0f - workspace_tokens_.scroll_width,
                         layout_.content.bottom - 10.0f};

  BuildRows();

  const float rail_height = (2.f + (store_ ? static_cast<float>(store_->folders().size()) : 0.f)) * (workspace_tokens_.rail_row + 4);
  rail_max_ = std::max(0.0f, kRailTopPad + rail_height - rail_view_.Height());
  rail_scroll_ = std::clamp(rail_scroll_, 0.0f, rail_max_);
  float list_height = 0.0f;
  if (!rows_.empty()) {
    const Row& last = rows_.back();
    list_height = last.top + last.height;
  }
  list_max_ = std::max(0.0f, list_height - list_view_.Height());
  list_scroll_ = std::clamp(list_scroll_, 0.0f, list_max_);
  content_max_ = 0.0f;
  if (TrashFolder() || !EditingAvailable()) {
    float total = 0.0f;
    for (const PreviewLine& line : PreviewFromDocument(document_)) total += line.height;
    content_max_ = std::max(0.0f, total - body_area_.Height());
  }
  content_scroll_ = std::clamp(content_scroll_, 0.0f, content_max_);

  BuildSnapshot();
  SyncEdits();
}

void NotesWindow::BuildSnapshot() {
  ui::SnapshotBuilder builder(++layout_generation_, layout_.client.right, layout_.client.bottom,
                              dpi());
  const bool narrow = Narrow();
  const TopBandLayout band = ComputeTopBand(layout_, workspace_tokens_, narrow, search_open_, single_);
  const ui::RectF top_band{0.0f, 0.0f, layout_.client.right, workspace_tokens_.top_band};
  int focus = builder.NextFocusOrder();

  auto add = [&](const std::string& id, const ui::RectF& rect, ui::SnapshotAction action,
                 const ui::RectF& clip, bool focusable, bool selected,
                 bool disabled) -> ui::SnapshotElement& {
    ui::SnapshotElement& element = builder.Add(id, rect, std::move(action));
    if (clip.Width() > 0.0f && clip.Height() > 0.0f) builder.SetClip(id, clip);
    if (focusable) builder.SetFocusOrder(id, focus++);
    element.selected = selected;
    element.disabled = disabled;
    element.hovered = id == hover_id_;
    return element;
  };

  if (layout_.rail.Width() > 0.0f) {
    const float row_height = workspace_tokens_.rail_row;
    for (int index = 0; index < 2 + (store_ ? static_cast<int>(store_->folders().size()) : 0); ++index) {
      const ui::RectF rect{layout_.rail.left + 10.0f,
                           layout_.rail.top + kRailTopPad +
                               static_cast<float>(index) * (row_height + 4.0f) - rail_scroll_,
                           layout_.rail.right - 10.0f,
                           layout_.rail.top + kRailTopPad +
                               static_cast<float>(index) * (row_height + 4.0f) - rail_scroll_ +
                               row_height};
      if (!Intersects(rect, rail_view_)) continue;
      if (index >= 2) {
        const auto& folder = store_->folders()[index-2];
        auto& row = add("folder:" + folder.id, rect,
            {ui::SnapshotActionKind::kRailRow, folder.id, -1}, rail_view_, true,
            !TrashFolder() && folder.id == folder_id_, false);
        row.accessible_name = row.text = W(folder.name);
        continue;
      }
      const bool trash = index == 1;
      ui::SnapshotElement& element =
          add(trash ? "rail.trash" : "rail.folder.all", rect,
              {ui::SnapshotActionKind::kRailRow, trash ? "trash" : "all", -1}, rail_view_, true,
              trash ? TrashFolder() : (!TrashFolder() && folder_id_.empty()), false);
      element.text = trash ? i18n::TW(i18n::S::kNotesTrash) : i18n::TW(i18n::S::kNotesWindowTitle);
      element.accessible_name = element.text;
    }
    if (band.rail_collapse.Width() > 0.0f) {
      ui::SnapshotElement& element =
          add("rail.collapse", band.rail_collapse,
              {ui::SnapshotActionKind::kTool, "rail.collapse", -1}, top_band, true, false, false);
      element.text = i18n::TW(i18n::S::kNotesWindowHideFolders);
      element.accessible_name = element.text;
    }
    if (band.rail_new_folder.Width() > 0.0f) {
      ui::SnapshotElement& element =
          add("rail.new_folder", band.rail_new_folder,
              {ui::SnapshotActionKind::kTool, "folder.new", -1}, top_band, true, false, false);
      element.text = i18n::TW(i18n::S::kNotesNewFolder);
      element.accessible_name = element.text;

    }
  }

  if (band.list_more.Width() > 0.0f) {
    ui::SnapshotElement& element =
        add("list.more", band.list_more, {ui::SnapshotActionKind::kTool, "list.more", -1},
            top_band, true, false, false);
    element.text = i18n::TW(i18n::S::kClockMore);
    element.accessible_name = element.text;
  }
  if (band.list_title.Width() > 0.0f) {
    ui::SnapshotElement& title =
        add("list.title", band.list_title, {}, top_band, false, false, false);
    title.text = dw::Utf8ToUtf16(std::string(i18n::T(i18n::S::kNotesWindowTitle)));
  }
  if (band.list_count.Width() > 0.0f) {
    add("list.count", band.list_count, {}, top_band, false, false, false);
  }

  for (const Row& row : rows_) {
    const ui::RectF rect = RowRect(list_view_, row.top, row.height, list_scroll_);
    if (!Intersects(rect, list_view_)) continue;
    if (row.group) {
      ui::SnapshotElement& header =
          add("list.group." + row.group_key, rect, {}, list_view_, false, false, false);
      header.text = dw::Utf8ToUtf16(row.title);
      header.accessible_name = header.text;
    } else {
      const bool selected = TrashFolder() ? row.note_id == trash_id_ : row.note_id == note_id_;
      ui::SnapshotElement& item =
          add("list.note." + row.note_id, InsetRow(rect),
              {ui::SnapshotActionKind::kListRow, row.note_id, -1}, list_view_, true, selected,
              false);
      item.text = dw::Utf8ToUtf16(row.title);
      item.accessible_name = item.text + L", " + dw::Utf8ToUtf16(row.summary);
      item.baseline = rect.top + workspace_tokens_.note_row * 0.5f;
    }
  }

  if (layout_.list.Width() > 0.0f) {
    const ui::RectF separator = ui::ListSeparator(layout_, workspace_tokens_);
    if (separator.Width() > 0.0f) {
      ui::SnapshotElement& element =
          add("separator.list", separator,
              {ui::SnapshotActionKind::kSeparator, "list", -1}, ui::RectF{}, true,
              dragging_separator_, false);
      element.accessible_name = i18n::TW(i18n::S::kNotesWindowSplitView);
    }
  }

  if (band.back.Width() > 0.0f) {
    ui::SnapshotElement& element =
        add("tool.back", band.back, {ui::SnapshotActionKind::kTool, "back", -1}, top_band, true,
            false, false);
    element.text = i18n::TW(i18n::S::kNotesWindowBackToList);
    element.accessible_name = element.text;
  }
  if (band.folders.Width() > 0.0f) {
    ui::SnapshotElement& element =
        add("rail.open", band.folders, {ui::SnapshotActionKind::kTool, "rail.open", -1},
            top_band, true, false, false);
    element.text = i18n::TW(i18n::S::kNotesWindowShowFolders);
    element.accessible_name = element.text;
  }
  {
    ui::SnapshotElement& element =
        add("tool.new", band.new_note, {ui::SnapshotActionKind::kTool, "new", -1}, top_band, true,
            creating_, false);
    element.text = i18n::TW(i18n::S::kNotesWindowNewNote);
    element.accessible_name = element.text;
  }
  if (band.format_visible) {
    static const char* kTargets[] = {"format.0","format.1","format.2","format.3"};
    const wchar_t* labels[] = {i18n::TW(i18n::S::kNotesWindowFormat),i18n::TW(i18n::S::kNotesWindowChecklist),i18n::TW(i18n::S::kNotesWindowInsertTable),i18n::TW(i18n::S::kNotesWindowLinksAndAttachments)};
    for (int index = 0; index < kFormatCount; ++index) {
      const bool disabled = !EditingAvailable();
      ui::SnapshotElement& element =
          add(std::string("tool.") + kTargets[index], band.format[index],
              {ui::SnapshotActionKind::kTool, kTargets[index], -1}, top_band, true, false,
              disabled);
      element.text = labels[index];
      element.accessible_name = element.text;
      if (disabled) {
        element.accessible_name +=
            read_only_reason_.empty() ? i18n::TW(i18n::S::kNotesWindowNoEditableNote)
                                      : W(": " + read_only_reason_);
      }
    }
  }
  if (band.share.Width() > 0.0f) {
    ui::SnapshotElement& element =
        add("tool.share", band.share, {ui::SnapshotActionKind::kTool, "share", -1}, top_band,
            true, false, false);
    element.text = i18n::TW(i18n::S::kNotesWindowShareOrExport);
    element.accessible_name = element.text;
  }
  {
    ui::SnapshotElement& element =
        add("tool.more", band.more, {ui::SnapshotActionKind::kTool, "more", -1}, top_band, true,
            false, false);
    element.text = i18n::TW(i18n::S::kClockMore);
    element.accessible_name = element.text;
  }
  {
    ui::SnapshotElement& element =
        add("tool.search", band.search, {ui::SnapshotActionKind::kTool, "search", -1}, top_band,
            true, search_open_, false);
    element.text = i18n::TW(i18n::S::kUiSearch);
    element.accessible_name = element.text;
  }
  if (band.search_box_visible) {
    ui::SnapshotElement& element =
        add("search.box", band.search_box,
            {ui::SnapshotActionKind::kTool, "search.focus", -1}, top_band, true, false,
            false);
    element.text = i18n::TW(i18n::S::kNotesWindowSearchNotesAndAttachments);
    element.accessible_name = element.text;
  }

  // 正文头部的状态动作。只在保存失败、冲突和回收站选择时出现，正常不占位置。
  float status_right = content_header_.right - 8.0f;
  if (conflict_) {
    const ui::RectF rect{status_right - kStatusButtonWidth, content_header_.top + 8.0f,
                         status_right, content_header_.top + 8.0f + kStatusButtonHeight};
    ui::SnapshotElement& element =
        add("status.keep", rect, {ui::SnapshotActionKind::kTool, "copy.keep", -1},
            content_header_, true, false, false);
    element.text = i18n::TW(i18n::S::kNotesWindowKeepACopy);
    element.accessible_name = element.text;
    status_right = rect.left - 8.0f;
  } else if (store_ && store_->save_state() == content::SaveState::kFailed) {
    const ui::RectF rect{status_right - kStatusButtonWidth, content_header_.top + 8.0f,
                         status_right, content_header_.top + 8.0f + kStatusButtonHeight};
    ui::SnapshotElement& element =
        add("status.retry", rect, {ui::SnapshotActionKind::kTool, "retry", -1}, content_header_,
            true, false, false);
    element.text = W(i18n::T(i18n::S::kBtnRetry));
    element.accessible_name = element.text;
    status_right = rect.left - 8.0f;
  }
  if (TrashFolder() && !trash_id_.empty()) {
    const ui::RectF purge{status_right - kStatusButtonWidth, content_header_.top + 8.0f,
                          status_right, content_header_.top + 8.0f + kStatusButtonHeight};
    ui::SnapshotElement& element =
        add("trash.purge", purge, {ui::SnapshotActionKind::kTool, "trash.purge", -1},
            content_header_, true, false, false);
    element.text = i18n::TW(i18n::S::kNotesWindowDeleteForever);
    element.accessible_name = element.text;
    status_right = purge.left - 8.0f;
    const ui::RectF restore{status_right - kStatusButtonWidth, content_header_.top + 8.0f,
                            status_right, content_header_.top + 8.0f + kStatusButtonHeight};
    ui::SnapshotElement& restore_element =
        add("trash.restore", restore, {ui::SnapshotActionKind::kTool, "trash.restore", -1},
            content_header_, true, false, false);
    restore_element.text = W(i18n::T(i18n::S::kTrashRestore));
    restore_element.accessible_name = restore_element.text;
  }

  snapshot_ = builder.Take();
}

void NotesWindow::DrawRail(ui::Canvas& canvas) {
  if (layout_.rail.Width() <= 0.0f) return;
  const auto& palette = theme().palette;
  const auto& workspace = ui::WorkspacePalette(workspace_tokens_, theme().dark);
  const ui::RectF rail{layout_.rail.left, 0.0f, layout_.rail.right, layout_.rail.bottom};
  PaintRail(canvas, rail, workspace);
  ui::TextStyle section = ui::CaptionStyle(tokens());
  section.weight = 600;
  canvas.DrawText(i18n::TW(i18n::S::kMonitorWindowThisPc),
                  ui::RectF{rail.left + 16.0f, layout_.rail.top + kRailSectionTop, rail.right - 16.0f,
                            layout_.rail.top + kRailSectionTop + 20.0f},
                  section, palette.secondary);

  canvas.PushClip(rail_view_);
  for (int index = 0; index < 2 + (store_ ? static_cast<int>(store_->folders().size()) : 0); ++index) {
    const bool trash = index == 1;
    const std::string id = index >= 2 ? "folder:" + store_->folders()[index-2].id :
        trash ? "rail.trash" : "rail.folder.all";
    const ui::SnapshotElement* element = ui::FindElement(snapshot_, id);
    if (!element) continue;
    const ui::RectF rect = element->draw;
    if (element->selected) {
      canvas.FillRoundRect(rect, tokens().radii.control,theme().dark?ui::Color{.65f,.46f,.08f,1}:ui::Color{.95f,.71f,.13f,1});
    } else if (element->hovered || hover_id_ == id) {
      // 悬停只 Invalidate 不重建快照，因此以 hover_id_ 为准，避免用旧的 hovered 位。
      canvas.FillRoundRect(rect, tokens().radii.control, workspace.row_hover);
    }
    const ui::Color ink=element->selected?palette.white:palette.text;
    ToolIcon(canvas,{rect.left+3,rect.top,rect.left+28,rect.bottom},trash?0xE74D:0xE8B7,ink,16);
    ui::TextStyle label = ui::BodyStyle(tokens());
    label.size = 12.5f;
    label.weight = element->selected ? 600 : 400;
    const ui::RectF label_rect{rect.left + 32.0f, rect.top, rect.right - 44.0f, rect.bottom};
    canvas.DrawText(element->text, label_rect, label, ink);
    int count = 0;
    if (store_) {
      if (trash) {
        for (const content::TrashEntry& entry : store_->trash()) {
          if (entry.kind == "note") ++count;
        }
      } else {
        for (const auto& note : store_->notes())
          if (index == 0 || note.folder_id == store_->folders()[index-2].id) ++count;
      }
    }
    ui::TextStyle count_style = ui::CaptionStyle(tokens());
    count_style.align = ui::TextAlign::kRight;
    canvas.DrawText(std::to_wstring(count),
                    ui::RectF{rect.right - 44.0f, rect.top, rect.right - 10.0f, rect.bottom},
                    count_style, element->selected?palette.white:palette.secondary);
  }
  canvas.PopClip();
}

void NotesWindow::DrawList(ui::Canvas& canvas) {
  if (layout_.list.Width() <= 0.0f) return;
  const auto& palette = theme().palette;
  const auto& workspace = ui::WorkspacePalette(workspace_tokens_, theme().dark);
  canvas.FillRect(layout_.list, theme().dark?palette.window:palette.white);
  canvas.PushClip(layout_.list);
  for (const Row& row : rows_) {
    const ui::RectF rect = RowRect(list_view_, row.top, row.height, list_scroll_);
    if (!Intersects(rect, list_view_)) continue;
    if (row.group) {
      ui::TextStyle header = ui::CaptionStyle(tokens());
      header.weight = 700;
      header.size=16;
      canvas.DrawText(dw::Utf8ToUtf16(row.title),
                      ui::RectF{list_view_.left + 6.0f, rect.top + 4.0f, list_view_.right,
                                rect.bottom - 8.0f},
                      header, palette.text);
      canvas.DrawLine(list_view_.left + 6.0f, rect.bottom - 1.0f, list_view_.right,
                      rect.bottom - 1.0f, ui::WithAlpha(palette.divider, 0.6f), 1.0f);
      continue;
    }
    const ui::RectF inset = InsetRow(rect);
    const bool selected = TrashFolder() ? row.note_id == trash_id_ : row.note_id == note_id_;
    const std::string element_id = "list.note." + row.note_id;
    const bool hovered = hover_id_ == element_id;
    if (selected) {
      const bool muted=layout_.rail.Width()>0 || GetActiveWindow()!=hwnd();
      canvas.FillRoundRect(inset,tokens().radii.control,muted?ui::WithAlpha(palette.text,.14f):workspace.note_selected);
    } else if (hovered) {
      canvas.FillRoundRect(inset, tokens().radii.control, workspace.row_hover);
    }
    const float text_left = inset.left + 16.0f;
    if (!selected) canvas.DrawLine(text_left,inset.bottom,inset.right-6,inset.bottom,
                                   ui::WithAlpha(palette.divider,.55f),1);
    float text_right = inset.right - 12.0f;
    const ui::RectF thumbnail_rect{inset.right - 12.0f - kThumbnailSize,
                                   inset.top + (inset.Height() - kThumbnailSize) * 0.5f,
                                   inset.right - 12.0f,
                                   inset.top + (inset.Height() + kThumbnailSize) * 0.5f};
    if (row.has_thumbnail) {
      DrawRowThumbnail(canvas, inset, thumbnail_rect);
      text_right = thumbnail_rect.left - 10.0f;
    }
    ui::TextStyle title = ui::BodyStyle(tokens());
    title.size = 13.0f;
    title.weight = 600;
    title.ellipsis = true;
    canvas.DrawTextUtf8(row.title,
                        ui::RectF{text_left, inset.top + 8.0f, text_right,
                                  inset.top + 28.0f},
                        title, palette.text);
    ui::TextStyle summary = ui::CaptionStyle(tokens());
    summary.size = 11.5f;
    std::string second = row.date_text;
    if (!row.summary.empty()) second += "  " + row.summary;
    canvas.DrawTextUtf8(second,
                        ui::RectF{text_left, inset.top + 28.0f, text_right,
                                  inset.top + 48.0f},
                        summary, selected ? palette.text : palette.secondary);
    if (selected && column_ == Column::kList && GetFocus() == hwnd() && (GetKeyState(VK_TAB) & 0x8000)) {
      canvas.DrawFocusRing(inset, tokens().radii.control, palette.focus, 2.0f);
    }
  }
  canvas.PopClip();
  const float track_x = layout_.list.right - 4.0f - workspace_tokens_.scroll_width;
  const float visible_fraction =
      list_max_ > 0.0f ? list_view_.Height() / (list_view_.Height() + list_max_) : 1.0f;
  if (list_max_ > 0.0f) {
    ui::DrawScrollbar(canvas, palette,
                      ui::RectF{track_x, list_view_.top, track_x + workspace_tokens_.scroll_width,
                                list_view_.bottom},
                      list_max_ > 0.0f ? list_scroll_ / list_max_ : 0.0f, visible_fraction);
  }
  canvas.DrawLine(layout_.list.right - 0.5f, layout_.list.top, layout_.list.right - 0.5f,
                  layout_.list.bottom, palette.divider, 1.0f);
}

void NotesWindow::DrawRowThumbnail(ui::Canvas& canvas, const ui::RectF& row,
                                   const ui::RectF& thumb) {
  (void)row;
  const auto& palette = theme().palette;
  canvas.FillRoundRect(thumb, 6.0f, palette.control);
  canvas.StrokeRoundRect(thumb, 6.0f, ui::WithAlpha(palette.border, 0.55f), 1.0f);
  // 0.9.7 未接入：缩略图像素需要资源根与 gfx::ImageAssetService（后台解码 + 上传）。
  // 构造参数没有资源根，因此这里只绘制固定 44×44 方框和图片标记，不冒充已解码缩略图；
  // 接入路径是 ImageAssetService::Request（Refresh 时）→ AcquireBitmap（绘制时）。
  const float cx = (thumb.left + thumb.right) * 0.5f;
  const float cy = (thumb.top + thumb.bottom) * 0.5f;
  canvas.StrokeRoundRect(ui::RectF{cx - 9.0f, cy - 7.0f, cx + 9.0f, cy + 7.0f}, 2.0f,
                         palette.secondary, 1.2f);
  canvas.FillCircle(cx + 4.0f, cy - 2.0f, 1.6f, palette.secondary);
  canvas.DrawLine(cx - 7.0f, cy + 5.0f, cx - 1.0f, cy - 1.0f, palette.secondary, 1.2f);
  canvas.DrawLine(cx - 1.0f, cy - 1.0f, cx + 5.0f, cy + 5.0f, palette.secondary, 1.2f);
}

void NotesWindow::DrawContent(ui::Canvas& canvas) {
  const auto& palette = theme().palette;
  canvas.FillRect(layout_.content, PaperColor());

  // 正文头部：正常只显示修改时间；保存中、失败、只读和冲突出现在右侧。
  ui::TextStyle time_style = ui::CaptionStyle(tokens());
  time_style.align = ui::TextAlign::kCenter;
  const std::wstring time_text = TrashFolder() && !trash_id_.empty()
                                     ? FormatDeleted(document_.updated_at)
                                     : FormatUpdated(document_.updated_at);
  canvas.DrawText(time_text,
                  ui::RectF{content_header_.left, content_header_.top + 4.0f,
                            content_header_.right, content_header_.top + 26.0f},
                  time_style, palette.secondary);

  if (!status_.empty()) {
    ui::TextStyle status_style = ui::CaptionStyle(tokens());
    status_style.align = ui::TextAlign::kRight;
    const ui::Color ink = status_error_ ? palette.error : palette.secondary;
    ui::RectF status_rect{content_header_.left, content_header_.top + 26.0f,
                          content_header_.right - 8.0f, content_header_.bottom};
    // 有状态按钮时把文字让到按钮左边，避免压住“重试/保留副本”。
    for (const char* id : {"status.retry", "status.keep"}) {
      if (const ui::SnapshotElement* element = ui::FindElement(snapshot_, id)) {
        status_rect.right = std::min(status_rect.right, element->draw.left - 8.0f);
      }
    }
    canvas.DrawText(status_, status_rect, status_style, ink);
  }
  for (const char* id : {"status.retry", "status.keep"}) {
    const ui::SnapshotElement* element = ui::FindElement(snapshot_, id);
    if (!element) continue;
    ui::ControlState state;
    state.hover = hover_id_ == id;
    state.pressed = press_id_ == id;
    state.focused = false;
    ui::DrawButton(canvas, palette, element->draw, element->text, state,
                   ui::ButtonKind::kQuiet, tokens().radii.control);
  }

  if (const auto* current=store_ ? store_->FindNote(note_id_) : nullptr; current && !current->assets.empty()) {
    const auto count=std::to_wstring(current->assets.size());
    canvas.DrawText(i18n::TW(i18n::S::kNotesWindowAttachment)+count+L" · "+W(current->assets.back().name),
        {content_header_.left+22,content_header_.top,content_header_.left+content_header_.Width()*.34f,
         content_header_.top+30},ui::CaptionStyle(tokens()),palette.secondary);
  }
  if (TrashFolder() && !trash_id_.empty()) {
    for (const char* id : {"trash.restore", "trash.purge"}) {
      const ui::SnapshotElement* element = ui::FindElement(snapshot_, id);
      if (!element) continue;
      ui::ControlState state;
      state.hover = hover_id_ == id;
      ui::DrawButton(canvas, palette, element->draw, element->text, state,
                     std::string(id) == "trash.purge" ? ui::ButtonKind::kDanger
                                                      : ui::ButtonKind::kSecondary,
                     tokens().radii.control);
    }
  }

  if (TrashFolder() || !EditingAvailable()) {
    // 只读模式：用只读块预览承载回收站详情与“含资源块”的笔记，滚动按整行。
    canvas.PushClip(body_area_);
    float y = body_area_.top - content_scroll_;
    ui::TextStyle body = ui::BodyStyle(tokens());
    body.size = 13.0f;
    body.ellipsis = false;
    if (TrashFolder()) {
      const ui::TextStyle strong = body;
      canvas.DrawTextUtf8(document_.title.empty() ? std::string(i18n::T(i18n::S::kTrashTitle))
                                                 : document_.title,
                          ui::RectF{body_area_.left, y, body_area_.right, y + 24.0f}, strong,
                          palette.text);
      y += 24.0f;
      body.wrap = true;
      body.valign = ui::TextVAlign::kTop;
      canvas.DrawTextUtf8(document_.plain_text, {body_area_.left,y,body_area_.right,body_area_.bottom},
                          body, palette.secondary);
    } else {
      if (note_id_.empty() && !creating_) {
        canvas.DrawText(i18n::TW(i18n::S::kNotesWindowSelectANoteOrPress),
                        ui::RectF{body_area_.left, y, body_area_.right, y + 24.0f},
                        ui::BodyStyle(tokens()), palette.secondary);
        y += 24.0f;
      }
      if (!read_only_reason_.empty()) {
        canvas.DrawTextUtf8(read_only_reason_,
                            ui::RectF{body_area_.left, y, body_area_.right, y + 20.0f},
                            ui::CaptionStyle(tokens()), palette.secondary);
        y += 22.0f;
      }
      for (const PreviewLine& line : PreviewFromDocument(document_)) {
        if (line.check) {
          const ui::RectF circle{body_area_.left + line.indent, y + 3.0f,
                                 body_area_.left + line.indent + 12.0f, y + 15.0f};
          canvas.StrokeRoundRect(circle, 6.0f, palette.border, 1.2f);
          if (line.checked) canvas.DrawCheck(circle, palette.text, 1.2f);
        }
        ui::TextStyle style = body;
        style.size = line.size;
        style.weight = line.bold ? 600 : 400;
        const float left = body_area_.left + line.indent + (line.check ? 18.0f : 0.0f);
        canvas.DrawTextUtf8(line.text,
                            ui::RectF{left, y, body_area_.right, y + line.height}, style,
                            palette.text);
        y += line.height;
      }
    }
    canvas.PopClip();
    if (content_max_ > 0.0f) {
      const float track_x = layout_.content.right - 4.0f - workspace_tokens_.scroll_width;
      ui::DrawScrollbar(canvas, palette,
                        ui::RectF{track_x, body_area_.top, track_x + workspace_tokens_.scroll_width,
                                  body_area_.bottom},
                        content_scroll_ / content_max_, body_area_.Height() /
                                                            (body_area_.Height() + content_max_));
    }
    return;
  }
  // 可编辑时正文由原生 EDIT 覆盖，这里只画一块同色底，避免重绘时露出旧像素。
  canvas.FillRect(body_area_, PaperColor());
}

void NotesWindow::DrawTopBand(ui::Canvas& canvas) {
  const auto& palette = theme().palette;
  const float band_left = layout_.rail.Width() > 0.0f ? layout_.rail.right : 0.0f;
  canvas.FillRect(
      ui::RectF{band_left, 0.0f, layout_.client.right, workspace_tokens_.top_band},
      theme().dark?palette.window:palette.white);
  canvas.DrawLine(band_left, workspace_tokens_.top_band - 0.5f, layout_.client.right,
                  workspace_tokens_.top_band - 0.5f, ui::WithAlpha(palette.divider, 0.5f), 1.0f);

  const bool narrow = Narrow();
  const TopBandLayout band = ComputeTopBand(layout_, workspace_tokens_, narrow, search_open_, single_);

  // 列表列头：标题、数量、更多键。标题与数量是非交互项，直接读快照矩形。
  if (band.list_title.Width() > 0.0f) {
    ui::TextStyle title = ui::BodyStyle(tokens());
    title.size = 13.0f;
    title.weight = 700;
    std::wstring heading=TrashFolder()?i18n::TW(i18n::S::kNotesTrash):W(i18n::T(i18n::S::kNotesWindowTitle));
    if (!TrashFolder() && store_) for (const auto& folder:store_->folders())
      if (folder.id==folder_id_) heading=W(folder.name);
    canvas.DrawText(heading,
                    band.list_title, title, palette.text);
    int count = 0;
    if (TrashFolder()) {
      if (store_) {
        for (const content::TrashEntry& entry : store_->trash()) {
          if (entry.kind == "note") ++count;
        }
      }
    } else {
      for (const Row& row : rows_) {
        if (!row.group) ++count;
      }
    }
    canvas.DrawText(std::to_wstring(count) + i18n::TW(i18n::S::kNotesWindowNotes), band.list_count, ui::CaptionStyle(tokens()),
                    palette.secondary);
  }

  for (auto r : {band.list_more,band.new_note,band.folders}) ToolSurface(canvas,r,theme().dark);
  auto actions=band.more;
  if (band.share.Width()>0) actions.left=band.share.left;
  ToolSurface(canvas,actions,theme().dark);
  if (band.search_box_visible) {
    canvas.FillRoundRect(band.search_box,band.search_box.Height()/2,PaperColor());
    canvas.StrokeRoundRect(band.search_box.Inset(.5f),band.search_box.Height()/2-.5f,
      GetFocus()==search_edit_?theme().palette.focus:theme().palette.border,1);
  }
  else ToolSurface(canvas,band.search,theme().dark);
  // 工具键统一绘制：悬停/按下背景 + 几何符号。
  const auto draw_key = [&](const char* id, Mark mark, bool disabled) {
    const ui::SnapshotElement* element = ui::FindElement(snapshot_, id);
    if (!element || element->draw.Width() <= 0.0f) return;
    const bool hovered = hover_id_ == id;
    const bool pressed = press_id_ == id;
    if (id==std::string_view("tool.search") && band.search_box_visible) {
      ToolIcon(canvas,element->draw,0xE721,palette.secondary,13);
      return;
    }
    if (element->selected) {
      // 选中的工具键（例如已展开的搜索）用控制色底片表达，不套用笔记行的金色。
      canvas.FillRoundRect(element->draw, tokens().radii.control, palette.control);
    } else if (pressed) {
      canvas.FillRoundRect(element->draw, tokens().radii.control, palette.pressed);
    } else if (hovered) {
      canvas.FillRoundRect(element->draw, tokens().radii.control, palette.hover);
    }
    const ui::Color ink = disabled ? palette.disabled : palette.text;
    ui::RectF icon = element->draw;
    const float mark_size = workspace_tokens_.icon_size;
    icon = ui::RectF{(element->draw.left + element->draw.right - mark_size) * 0.5f,
                     (element->draw.top + element->draw.bottom - mark_size) * 0.5f,
                     (element->draw.left + element->draw.right + mark_size) * 0.5f,
                     (element->draw.top + element->draw.bottom + mark_size) * 0.5f};
    const float cx = (icon.left + icon.right) * 0.5f;
    const float cy = (icon.top + icon.bottom) * 0.5f;
    const std::string_view key=id;
    if (key=="tool.new") return ToolIcon(canvas,element->draw,0xE70F,ink);
    if (key=="rail.open" || key=="rail.collapse") return SidebarIcon(canvas,element->draw,ink);
    if (key=="rail.new_folder") return ToolIcon(canvas,element->draw,0xE8F4,ink);
    if (key=="tool.share") return ToolIcon(canvas,element->draw,0xE72D,ink);
    switch (mark) {
      case Mark::kPlus:
        canvas.DrawLine(cx - 5.0f, cy, cx + 5.0f, cy, ink, 1.5f);
        canvas.DrawLine(cx, cy - 5.0f, cx, cy + 5.0f, ink, 1.5f);
        break;
      case Mark::kBack:
        canvas.DrawChevron(icon, false, ink, 1.6f);
        break;
      case Mark::kSearch:
        canvas.StrokeRoundRect(ui::RectF{cx - 6.0f, cy - 6.0f, cx + 2.0f, cy + 2.0f}, 4.0f, ink,
                               1.4f);
        canvas.DrawLine(cx + 2.0f, cy + 2.0f, cx + 7.0f, cy + 7.0f, ink, 1.6f);
        break;
      case Mark::kMore:
        for (int dot = -1; dot <= 1; ++dot) {
          canvas.FillCircle(cx + static_cast<float>(dot) * 4.5f, cy, 1.3f, ink);
        }
        break;
      case Mark::kShare:
        canvas.DrawLine(cx - 5.0f, cy + 5.0f, cx + 5.0f, cy - 5.0f, ink, 1.5f);
        canvas.DrawLine(cx + 5.0f, cy - 5.0f, cx - 1.0f, cy - 5.0f, ink, 1.5f);
        canvas.DrawLine(cx + 5.0f, cy - 5.0f, cx + 5.0f, cy + 1.0f, ink, 1.5f);
        break;
      case Mark::kFolder:
        canvas.StrokeRoundRect(ui::RectF{cx - 8.0f, cy - 5.0f, cx + 8.0f, cy + 6.0f}, 2.0f, ink,
                               1.3f);
        canvas.DrawLine(cx - 8.0f, cy - 5.0f, cx - 2.0f, cy - 5.0f, ink, 1.3f);
        break;
      case Mark::kTrash:
        canvas.StrokeRoundRect(ui::RectF{cx - 6.0f, cy - 3.0f, cx + 6.0f, cy + 7.0f}, 2.0f, ink,
                               1.3f);
        canvas.DrawLine(cx - 7.0f, cy - 4.0f, cx + 7.0f, cy - 4.0f, ink, 1.3f);
        canvas.DrawLine(cx - 2.0f, cy - 6.0f, cx + 2.0f, cy - 6.0f, ink, 1.3f);
        break;
      case Mark::kDoc:
        canvas.StrokeRoundRect(ui::RectF{cx - 5.0f, cy - 7.0f, cx + 5.0f, cy + 7.0f}, 2.0f, ink,
                               1.3f);
        for (int line = -1; line <= 1; ++line) {
          canvas.DrawLine(cx - 2.0f, cy + static_cast<float>(line) * 3.5f, cx + 2.0f,
                          cy + static_cast<float>(line) * 3.5f, ink, 1.0f);
        }
        break;
      case Mark::kHeading:
      case Mark::kBold:
      case Mark::kBullet:
      case Mark::kNumbered: {
        ui::TextStyle glyph = ui::SectionStyle(tokens());
        glyph.size = 13.0f;
        glyph.weight = 700;
        glyph.align = ui::TextAlign::kCenter;
        const wchar_t* text = mark == Mark::kHeading ? L"H"
                              : mark == Mark::kBold ? L"B"
                              : mark == Mark::kBullet ? L"\u2022"
                                                      : L"1.";
        canvas.DrawText(text, icon, glyph, ink);
        break;
      }
      case Mark::kCheckItem: {
        canvas.StrokeRoundRect(ui::RectF{cx - 7.0f, cy - 7.0f, cx + 7.0f, cy + 7.0f}, 7.0f, ink,
                               1.4f);
        canvas.DrawCheck(ui::RectF{cx - 6.0f, cy - 6.0f, cx + 6.0f, cy + 6.0f}, ink, 1.2f);
        break;
      }
      case Mark::kNone:
        break;
    }
  };

  draw_key("tool.back", Mark::kBack, false);
  draw_key("rail.open", Mark::kFolder, false);
  draw_key("tool.new", Mark::kDoc, false);
  if (band.format_visible) {
    auto group = band.format[0];
    group.right = band.format[3].right;
    ToolSurface(canvas,group,theme().dark);
    const wchar_t* glyphs[] = {L"Aa", L"\uE9D5", L"\uE80A", L"\uE723"};
    for (int i=0;i<4;++i) {
      auto r = band.format[i];
      if (hover_id_ == "tool.format."+std::to_string(i))
        canvas.FillRoundRect(r,r.Height()/2,ui::WithAlpha(palette.text,.09f));
      auto style = ui::BodyStyle(tokens());
      style.align = ui::TextAlign::kCenter;
      style.size = i ? 17.f : 12.f;
      if (i) style.family = "Segoe MDL2 Assets";
      if (i == 2) {
        const float x=(r.left+r.right)/2, y=(r.top+r.bottom)/2;
        canvas.StrokeRoundRect({x-9,y-7,x+9,y+7},2,palette.text,1.2f);
        canvas.DrawLine(x,y-7,x,y+7,palette.text,1);
        for (float h : {-2.f,2.f}) canvas.DrawLine(x-9,y+h,x+9,y+h,palette.text,1);
      } else canvas.DrawText(glyphs[i],r,style,EditingAvailable()?palette.text:palette.secondary);
    }
    if (single_) canvas.DrawText(W(document_.title),{94,0,group.left-6,workspace_tokens_.top_band},
                                 ui::BodyStyle(tokens()),palette.text);
  }
  draw_key("tool.share", Mark::kShare, false);
  draw_key("tool.more", Mark::kMore, false);
  draw_key("tool.search", Mark::kSearch, false);
  draw_key("list.more", Mark::kMore, false);
  draw_key("rail.collapse", Mark::kBack, false);
  draw_key("rail.new_folder", Mark::kPlus, false);


}

ui::Color NotesWindow::PaperColor() const {
  const auto& ws = workspace_tokens_.dark;
  return theme().dark ? ui::Mix(ws.dial_face, ws.card_surface, .62f) : theme().palette.white;
}

void NotesWindow::OnPaint(ui::Canvas& canvas) {
  if (layout_.client.right <= 0.0f || layout_.client.bottom <= 0.0f) return;
  const auto& palette = theme().palette;
  const ui::RectF client{0.0f, 0.0f, layout_.client.right, layout_.client.bottom};
  canvas.FillRect(client, theme().dark?palette.window:palette.white);
  DrawRail(canvas);
  DrawList(canvas);
  DrawContent(canvas);
  DrawTopBand(canvas);
}

void NotesWindow::OnResize() { RebuildLayout(); }
void NotesWindow::OnRestored() { RebuildLayout(); }
void NotesWindow::OnDpiChanged() {
  ApplyEditFonts();
  RebuildLayout();
}
void NotesWindow::OnThemeChanged() {
  ApplyEditColors();
  RebuildLayout();
}

bool NotesWindow::OnMouseDown(float x, float y, int button) {
  if (button != 0) return false;
  press_id_.clear();
  const ui::SnapshotElement* element = nullptr;
  if (ui::HitSnapshot(snapshot_, x, y, &element) && element) {
    press_id_ = element->id;
    if (element->action.kind == ui::SnapshotActionKind::kSeparator) {
      const uint64_t now = GetTickCount64();
      if (last_separator_click_ms_ != 0 && now - last_separator_click_ms_ <= GetDoubleClickTime()) {
        // 双击还原默认列表宽度。窗口类没有注册 CS_DBLCLKS，双击只能在这里按时间判定。
        list_width_ = workspace_tokens_.list_width;
        last_separator_click_ms_ = 0;
        dragging_separator_ = false;
        RebuildLayout();
        return true;
      }
      last_separator_click_ms_ = now;
      dragging_separator_ = true;
      SetCapture(hwnd());
      return true;
    }
    if (element->action.kind == ui::SnapshotActionKind::kListRow) {
      if (!TrashFolder()) SetCapture(hwnd());
      FocusColumn(Column::kList);
    } else if (element->action.kind == ui::SnapshotActionKind::kRailRow) {
      FocusColumn(Column::kRail);
    }
    Invalidate();
    return true;
  }
  if (layout_.list.Width() > 0.0f && layout_.list.Contains(x, y)) {
    FocusColumn(Column::kList);
    return true;
  }
  if (layout_.content.Contains(x, y)) {
    FocusColumn(Column::kContent);
    return true;
  }
  return false;
}

void NotesWindow::OnMouseMove(float x, float y, bool down) {
  if (dragging_separator_ && !down) {
    // 基类在 WM_CAPTURECHANGED 里只清理窗口三键状态；捕获丢失时在这里结束拖动，
    // 避免松手后仍按鼠标位置改列宽。
    dragging_separator_ = false;
    if (GetCapture() == hwnd()) ReleaseCapture();
    RebuildLayout();
  }
  if (dragging_separator_ && down) {
    const float candidate = x - layout_.list.left;
    // 先保正文 360 DIP：列宽上限同时受列表 token 与“正文最小宽”约束。
    const float content_floor = 360.0f;
    const float by_content =
        layout_.frame.right - layout_.list.left - workspace_tokens_.content_gap - content_floor;
    const float upper = std::max(workspace_tokens_.list_min,
                                 std::min(workspace_tokens_.list_max, by_content));
    list_width_ = std::clamp(candidate, workspace_tokens_.list_min, upper);
    RebuildLayout();
    return;
  }
  const ui::SnapshotElement* element = nullptr;
  std::string hover;
  if (ui::HitSnapshot(snapshot_, x, y, &element) && element) hover = element->id;
  if (hover != hover_id_) {
    hover_id_ = hover;
    Invalidate();
  }
  // 分隔条的水平调整指针：ui::Window 只暴露手型/箭头，这里在移动消息里补一次
  // SetCursor；完整方案是给 Window 增加可覆写的光标钩子。
  if (hover == "separator.list" || dragging_separator_) {
    SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
  }
}

void NotesWindow::OnMouseUp(float x, float y, int button) {
  if (button != 0) return;
  if (dragging_separator_) {
    dragging_separator_ = false;
    if (GetCapture() == hwnd()) ReleaseCapture();
    RebuildLayout();
    press_id_.clear();
    return;
  }
  const std::string pressed = press_id_;
  press_id_.clear();
  if (pressed.empty()) return;
  if (GetCapture() == hwnd()) {
    ReleaseCapture();
    if (pressed.starts_with("list.note.") && !layout_.client.Contains(x,y) && on_note_open_) {
      if (CommitPending()) on_note_open_(pressed.substr(10));
      return;
    }
  }
  const ui::SnapshotElement* element = nullptr;
  if (!ui::HitSnapshot(snapshot_, x, y, &element) || !element || element->id != pressed) {
    Invalidate();
    return;
  }
  if (element->action.kind == ui::SnapshotActionKind::kListRow) {
    const uint64_t now = GetTickCount64();
    const bool double_click = last_row_click_id_ == element->id && last_row_click_ms_ != 0 &&
                              now - last_row_click_ms_ <= GetDoubleClickTime();
    last_row_click_id_ = element->id;
    last_row_click_ms_ = now;
    Activate(element->id);
    if (double_click) {
      if (!single_ && !TrashFolder() && note_id_ == pressed.substr(10)) OpenSingle();
      last_row_click_id_.clear();
      last_row_click_ms_ = 0;
    }
    return;
  }
  Activate(element->id);
}

// 子窗独占当前记录的编辑权，关闭后父窗按版本重新加载。
void NotesWindow::OpenSingle() {
  if (!CommitPending() || note_id_.empty()) return;
  NotesWindow child(store_,settings_,workspace_tokens_,preference_,accent_,on_note_changed_,on_note_open_);
  child.single_=true;
  RECT r{};
  GetWindowRect(hwnd(),&r);
  const int w=std::min<int>(ToPx(500),r.right-r.left);
  const int h=std::min<int>(ToPx(500),r.bottom-r.top);
  const int x=(r.left+r.right-w)/2,y=(r.top+r.bottom-h)/2;
  std::string error;
  if (!child.Show(hwnd(),{x,y,x+w,y+h},GetDpiForWindow(hwnd()),design_path_,&error)) return SetStatus(W(error),true);
  child.SelectNote(note_id_);
  child.FocusColumn(Column::kContent);
  EnableWindow(hwnd(),FALSE);
  MSG msg{};
  while (IsWindowVisible(child.hwnd())) {
    const auto result=GetMessageW(&msg,nullptr,0,0);
    if (result<=0) {
      if (!result) PostQuitMessage(static_cast<int>(msg.wParam));
      break;
    }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  EnableWindow(hwnd(),TRUE);
  child.Destroy();
  Refresh();
  SetForegroundWindow(hwnd());
}

// 主窗与单篇窗共享正文选区和工具命令，格式变化也触发自动保存。
void NotesWindow::RichTool(int index, ui::RectF anchor) {
  if (!EditingAvailable()) return;
  POINT pt{ToPx(anchor.left),ToPx(anchor.bottom+4)};
  ClientToScreen(hwnd(),&pt);
  HWND body=body_edit_;
  SetFocus(body);
  ui::PopupMenu menu;
  if (index==3 || index==4) {
    const int cmd=index==4 ? 3 : menu.Show(hwnd(),pt,{{i18n::TW(i18n::S::kNotesWindowChoosePhotoOrVideo),L"",1},{i18n::TW(i18n::S::kNotesWindowAttachFile),L"",2},
        {i18n::TW(i18n::S::kNotesWindowAddLink),L"Ctrl+K",3}},theme().dark);
    if (!cmd) return;
    if (cmd==3) {
      std::vector<InputField> fields{{i18n::TW(i18n::S::kNotesWindowUrl),L"https://"}};
      if (!ShowInputDialog(hwnd(),i18n::TW(i18n::S::kLinksAdd),&fields)) return;
      auto url=fields.front().value;
      if (!(url.starts_with(L"https://") || url.starts_with(L"http://")) || url.size()<=8)
        return SetStatus(i18n::TW(i18n::S::kNotesWindowEnterAFullHttpOr),true);
      SendMessageW(body,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(url.c_str()));
    } else {
      std::wstring file;
      if (!PickNoteAttachment(hwnd(),cmd==1,&file)) return;
      if (creating_ && ReadEdit(title_edit_).empty() && ReadEdit(body).empty())
        SetWindowTextW(title_edit_,std::filesystem::path(file).filename().c_str());
      if (!CommitPending() || note_id_.empty()) return;
      auto result=store_->AttachFile(note_id_,revision_,file);
      if (!result.ok()) return SetStatus(W(result.message),true);
      revision_=store_->FindNote(note_id_)->revision;
      if (on_note_changed_) on_note_changed_(note_id_);
      SetStatus(i18n::TW(i18n::S::kNotesWindowAttachmentSavedUseMoreTo),false);
      return;
    }
  } else if (index==2) {
    const std::string row=R"(\trowd\trgaph60\trrh360\clbrdrt\brdrs\clbrdrl\brdrs\clbrdrb\brdrs\clbrdrr\brdrs\cellx2700\clbrdrt\brdrs\clbrdrl\brdrs\clbrdrb\brdrs\clbrdrr\brdrs\cellx5400\pard\intbl\cell\cell\row )";
    ImportRich(body,R"({\rtf1\ansi\par )"+row+row+R"(\pard\par})",true);
  } else if (index==1) {
    const auto start=SendMessageW(body,EM_LINEINDEX,static_cast<WPARAM>(-1),0);
    wchar_t mark[3]{};
    TEXTRANGEW range{{static_cast<LONG>(start),static_cast<LONG>(start+2)},mark};
    SendMessageW(body,EM_GETTEXTRANGE,0,reinterpret_cast<LPARAM>(&range));
    const bool remove=(*mark==L'○'||*mark==L'☑') && mark[1]==L' ';
    SendMessageW(body,EM_SETSEL,start,start+(remove?2:0));
    SendMessageW(body,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(remove ? L"" : L"○ "));
  } else {
    const int cmd=menu.Show(hwnd(),pt,{{L"B",L"",1,false,false,false,{},5},{L"𝑰",L"",2},
      {L"U",L"",3},{L"S",L"",4},{L"✎",L"",5},{L"",L"",0,false,false,true},
      {i18n::TW(i18n::S::kListTitle),L"",6},{i18n::TW(i18n::S::kNotesWindowHeading),L"",7},{i18n::TW(i18n::S::kNotesWindowSubheading),L"",8},{i18n::TW(i18n::S::kNotesWindowBody),L"",9},
      {i18n::TW(i18n::S::kNotesWindowMonospaced),L"",10},{i18n::TW(i18n::S::kNotesWindowBulletedList),L"",11},{i18n::TW(i18n::S::kNotesWindowDashedList),L"",12},
      {i18n::TW(i18n::S::kNotesWindow1NumberedList),L"",13},{i18n::TW(i18n::S::kNotesWindowQuote),L"",14}},theme().dark);
    if (!cmd) return;
    if (cmd>=11) {
      if (cmd==12 || cmd==14) {
        const auto start=SendMessageW(body,EM_LINEINDEX,static_cast<WPARAM>(-1),0);
        SendMessageW(body,EM_SETSEL,start,start);
        SendMessageW(body,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(cmd==12?L"–  ":L"│ "));
      } else {
        PARAFORMAT2 para{};
        para.cbSize=sizeof(para);
        SendMessageW(body,EM_GETPARAFORMAT,0,reinterpret_cast<LPARAM>(&para));
        para.dwMask=PFM_NUMBERING|PFM_NUMBERINGSTART|PFM_NUMBERINGSTYLE|PFM_OFFSET;
        WORD type=cmd==11 ? PFN_BULLET : PFN_ARABIC;
        para.wNumbering=para.wNumbering==type ? 0 : type;
        para.wNumberingStart=1;
        para.wNumberingStyle=PFNS_PERIOD;
        para.dxOffset=para.wNumbering ? 320 : 0;
        SendMessageW(body,EM_SETPARAFORMAT,0,reinterpret_cast<LPARAM>(&para));
      }
    } else {
      CHARFORMAT2W fmt{};
      fmt.cbSize=sizeof(fmt);
      SendMessageW(body,EM_GETCHARFORMAT,SCF_SELECTION,reinterpret_cast<LPARAM>(&fmt));
      if (cmd<=4) {
        fmt.dwMask=1u<<(cmd-1);
        fmt.dwEffects^=fmt.dwMask;
      } else if (cmd==5) {
        fmt.dwMask=CFM_BACKCOLOR;
        fmt.dwEffects^=CFE_AUTOBACKCOLOR;
        fmt.crBackColor=theme().dark ? RGB(117,75,13) : RGB(255,226,125);
      } else {
        fmt.dwMask=CFM_SIZE|CFM_FACE|CFM_BOLD;
        fmt.yHeight=cmd==6 ? 320 : cmd==7 ? 270 : cmd==8 ? 225 : 195;
        fmt.dwEffects=cmd<9 ? CFE_BOLD : 0;
        wcscpy_s(fmt.szFaceName,cmd==10?L"Consolas":L"Microsoft YaHei UI");
      }
      SendMessageW(body,EM_SETCHARFORMAT,SCF_SELECTION,reinterpret_cast<LPARAM>(&fmt));
    }
  }
  SetFocus(body);
  OnEditChanged(body);
}

void NotesWindow::OnMouseDoubleClick(float x, float y) {
  // 窗口类当前没有 CS_DBLCLKS，正常情况下收不到该消息；保留实现以便 ui::Window 的
  // 窗口类样式补齐后直接生效，且与 OnMouseUp 的时间判定不冲突。
  const ui::SnapshotElement* element = nullptr;
  if (ui::HitSnapshot(snapshot_, x, y, &element) && element &&
      element->action.kind == ui::SnapshotActionKind::kSeparator) {
    list_width_ = workspace_tokens_.list_width;
    RebuildLayout();
  }
}

void NotesWindow::OnMouseWheel(float x, float y, int delta) {
  const float amount = WheelDistance(delta, 48.0f);
  if (layout_.rail.Width() > 0.0f && layout_.rail.Contains(x, y) && rail_max_ > 0.0f) {
    rail_scroll_ = std::clamp(rail_scroll_ + amount, 0.0f, rail_max_);
    RebuildLayout();
    return;
  }
  if (layout_.list.Width() > 0.0f && layout_.list.Contains(x, y) && list_max_ > 0.0f) {
    list_scroll_ = std::clamp(list_scroll_ + amount, 0.0f, list_max_);
    RebuildLayout();
    return;
  }
  if (layout_.content.Contains(x, y) && content_max_ > 0.0f) {
    content_scroll_ = std::clamp(content_scroll_ + amount, 0.0f, content_max_);
    RebuildLayout();
  }
}

bool NotesWindow::OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) {
  (void)repeat_count;
  (void)flags;
  const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
  if (control && virtual_key == 'N') {
    if (single_) return true;
    NewNote();
    return true;
  }
  if (control && virtual_key=='K') { RichTool(4,{}); return true; }
  if (single_ && virtual_key==VK_ESCAPE) { PostMessageW(hwnd(),WM_CLOSE,0,0); return true; }
  if (control && virtual_key == 'F') {
    if (single_) return true;
    search_open_ = true;
    RebuildLayout();
    if (search_edit_) {
      SetFocus(search_edit_);
      SendMessageW(search_edit_, EM_SETSEL, 0, -1);
    }
    return true;
  }
  if (control && virtual_key == 'S') {
    CommitPending();
    return true;
  }
  if (virtual_key == VK_F6) {
    const Column order[] = {Column::kRail, Column::kList, Column::kContent};
    int index = 1;
    for (int i = 0; i < 3; ++i) {
      if (order[i] == column_) index = i;
    }
    index = (index + (shift ? 2 : 1)) % 3;
    FocusColumn(order[index]);
    return true;
  }
  if (virtual_key == VK_ESCAPE) {
    if (search_open_) {
      search_open_ = false;
      SetSearch(std::string());
      FocusColumn(Column::kList);
      return true;
    }
    if (column_ == Column::kContent) {
      FocusColumn(Column::kList);
      return true;
    }
    return false;
  }
  if (column_ == Column::kRail) {
    if (virtual_key == VK_UP || virtual_key == VK_DOWN) {
      // 左栏只有两项：上 = 全部笔记，下 = 最近删除。
      const bool trash = TrashFolder();
      const bool want_trash = virtual_key == VK_DOWN;
      if (want_trash != trash) {
        if (!CommitPending()) return true;
        folder_ = want_trash ? Folder::kTrash : Folder::kAll;
        trash_id_.clear();
        if (want_trash) {
          note_id_.clear();
          ClearDocument();
        }
        RefreshSelection();
      }
      return true;
    }
  }
  if (column_ == Column::kList) {
    if (virtual_key == VK_UP) {
      SelectRow(-1);
      return true;
    }
    if (virtual_key == VK_DOWN) {
      SelectRow(1);
      return true;
    }
    if (virtual_key == VK_RETURN) {
      FocusColumn(Column::kContent);
      return true;
    }
    if (virtual_key == VK_DELETE) {
      // 只在列表焦点下请求删除；正文里的 Delete 保留原生编辑行为。
      DeleteCurrentNote();
      return true;
    }
  }
  return false;
}

bool NotesWindow::WantsHandCursor(float x, float y) {
  const ui::SnapshotElement* element = nullptr;
  if (!ui::HitSnapshot(snapshot_, x, y, &element) || !element) return false;
  return element->action.kind != ui::SnapshotActionKind::kNone;
}

bool NotesWindow::HeaderControl(float x, float y) const {
  if (y > workspace_tokens_.top_band) return false;
  const ui::SnapshotElement* element = nullptr;
  return ui::HitSnapshot(snapshot_, x, y, &element) && element != nullptr;
}

bool NotesWindow::OnClose() {
  if (!CommitPending()) {
    const int choice = ShowAlert(
        hwnd(), W(i18n::T(i18n::S::kNoteCloseConfirm)).c_str(),
        W(i18n::T(i18n::S::kNoteSaveFailedTitle)).c_str(), MB_YESNO | MB_ICONWARNING);
    if (choice != IDYES) return true;  // 留在窗口，草稿继续保留
    dirty_ = false;
  }
  KillTimer(hwnd(), kAutosaveTimer);
  // 只结束编辑会话的未提交状态；EDIT 子窗保留，宿主重新 Show 时无需重建。
  // close_hides=true 由基类隐藏窗口，DestroyEdits 在 OnDestroyed/析构里执行。
  return false;
}

void NotesWindow::OnDestroyed() {
  KillTimer(hwnd(), kAutosaveTimer);
  DestroyEdits();
}

LRESULT NotesWindow::OnMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_NOTIFY: {
      const auto* link=reinterpret_cast<const ENLINK*>(lparam);
      if (link && link->nmhdr.hwndFrom==body_edit_ && link->nmhdr.code==EN_LINK &&
          link->msg==WM_LBUTTONUP && GetKeyState(VK_CONTROL)<0 &&
          link->chrg.cpMax-link->chrg.cpMin<2048) {
        wchar_t url[2049]{};
        TEXTRANGEW range{link->chrg,url};
        SendMessageW(body_edit_,EM_GETTEXTRANGE,0,reinterpret_cast<LPARAM>(&range));
        if (std::wstring_view(url).starts_with(L"https://") || std::wstring_view(url).starts_with(L"http://"))
          ShellExecuteW(hwnd(),L"open",url,nullptr,nullptr,SW_SHOWNORMAL);
        return 1;
      }
      return 0;
    }
    case WM_COMMAND: {
      const int id = LOWORD(wparam);
      const int code = HIWORD(wparam);
      if (id >= kTitleEditId && id <= kSearchEditId) {
        if (code == EN_CHANGE) {
          OnEditChanged(reinterpret_cast<HWND>(lparam));
        } else if (code == EN_SETFOCUS) {
          column_ = id == kSearchEditId ? Column::kList : Column::kContent;
          Invalidate();
        }
        return 1;  // 已处理；返回非零避免再落到 DefWindowProc
      }
      return 0;
    }
    case WM_CTLCOLOREDIT: {
      HDC dc = reinterpret_cast<HDC>(wparam);
      if (dc) {
        SetTextColor(dc, edit_text_color_);
        SetBkColor(dc, edit_background_);
        SetBkMode(dc, OPAQUE);
      }
      return reinterpret_cast<LRESULT>(edit_brush_ ? edit_brush_
                                                   : GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_TIMER:
      if (wparam==slide_.timer) {
        slide_.Tick(hwnd());
        RebuildLayout();
        Invalidate();
        return 1;
      }
      if (wparam == kAutosaveTimer) {
        KillTimer(hwnd(), kAutosaveTimer);
        if (!dirty_) return 1;
        if (ImeComposing()) {
          // 输入法组合中不提交半成品：300 ms 后再看一次。
          SetTimer(hwnd(), kAutosaveTimer, 300, nullptr);
          return 1;
        }
        CommitPending();
        return 1;
      }
      return 0;
    default:
      return 0;
  }
}

int NotesWindow::AccessibleChildCount() const {
  int count = 3;
  for (const ui::SnapshotElement& element : snapshot_.elements) {
    if (element.focus_order >= 0) ++count;
  }
  return count;
}

bool NotesWindow::AccessibleChild(int index, ui::AccessibleNode* node) const {
  if (!node || index < 0 || index >= AccessibleChildCount()) return false;
  if (index < 3) {
    const ui::ChromeLayout chrome = ui::LayoutChrome(layout_.client.right, tokens(), true);
    const ui::RectF rects[3] = {chrome.close, chrome.minimize, chrome.maximize};
    node->child_id = index + 1;
    node->action_id = kAccessibleTrafficBase + index;
    node->name = index == 0 ? W(i18n::T(i18n::S::kCommonClose))
                            : index == 1 ? i18n::TW(i18n::S::kTrafficMinimize)
                                         : i18n::TW(i18n::S::kTrafficMaximize);
    node->role = L"button";
    node->rect = rects[index];
    node->description = node->name;
    return true;
  }
  int seen = 0;
  for (const ui::SnapshotElement& element : snapshot_.elements) {
    if (element.focus_order < 0) continue;
    if (seen != index - 3) {
      ++seen;
      continue;
    }
    node->child_id = index + 1;
    node->action_id = action_index_.IdFor(element.id);
    node->name = element.accessible_name.empty() ? element.text : element.accessible_name;
    node->role = element.action.kind == ui::SnapshotActionKind::kSeparator
                     ? L"separator"
                     : (element.action.kind == ui::SnapshotActionKind::kListRow ||
                        element.action.kind == ui::SnapshotActionKind::kRailRow)
                           ? L"listitem"
                           : L"button";
    node->rect = element.draw;
    node->focused = element.selected && (column_ == Column::kList || column_ == Column::kRail);
    node->disabled = element.disabled;
    node->selected = element.selected;
    node->description = node->name;
    return true;
  }
  return false;
}

bool NotesWindow::AccessibleHitTest(float x, float y, int* action_id) const {
  if (!action_id) return false;
  const ui::ChromeLayout chrome = ui::LayoutChrome(layout_.client.right, tokens(), true);
  const ui::ChromeAction action = ui::HitTestChrome(chrome, x, y);
  if (action != ui::ChromeAction::kNone) {
    *action_id = kAccessibleTrafficBase + static_cast<int>(action) - 1;
    return true;
  }
  const ui::SnapshotElement* element = nullptr;
  if (!ui::HitSnapshot(snapshot_, x, y, &element) || !element) return false;
  *action_id = action_index_.IdFor(element->id);
  return true;
}

void NotesWindow::AccessibleInvoke(int action_id) {
  if (action_id >= kAccessibleTrafficBase && action_id <= kAccessibleTrafficBase + 2) {
    const int index = action_id - kAccessibleTrafficBase;
    if (index == 0) {
      PostMessageW(hwnd(), WM_CLOSE, 0, 0);
    } else if (index == 1) {
      ShowWindow(hwnd(), SW_MINIMIZE);
    } else {
      ShowWindow(hwnd(), IsZoomed(hwnd()) ? SW_RESTORE : SW_MAXIMIZE);
    }
    return;
  }
  const std::string* id = action_index_.ElementIdFor(action_id);
  if (id) Activate(*id);
}

void NotesWindow::AccessibleFocus(int action_id) {
  if (action_id >= kAccessibleTrafficBase && action_id <= kAccessibleTrafficBase + 2) return;
  const std::string* id = action_index_.ElementIdFor(action_id);
  if (!id) return;
  if (dw::StartsWith(*id, "list.note.")) {
    SelectNote(id->substr(10));
    FocusColumn(Column::kList);
  } else if (*id == "rail.trash" || *id == "rail.folder.all") {
    FocusColumn(Column::kRail);
  }
}

void NotesWindow::FocusColumn(Column column) {
  // 栏被折叠时不能把键盘焦点交给不可见列：先回落到仍然可见的栏。
  if (column == Column::kRail && layout_.rail.Width() <= 0.0f) {
    column = layout_.list.Width() > 0.0f ? Column::kList : Column::kContent;
  }
  if (column == Column::kList && layout_.list.Width() <= 0.0f) {
    column = Column::kContent;
  }
  if (column == Column::kContent && !EditingAvailable()) {
    column = layout_.list.Width() > 0.0f ? Column::kList : Column::kRail;
  }
  column_ = column;
  if (column == Column::kContent && body_edit_) {
    SetFocus(body_edit_);
  } else if (column == Column::kList) {
    SetFocus(hwnd());
    EnsureSelectionVisible();
  } else {
    SetFocus(hwnd());
  }
  RebuildLayout();
}

bool NotesWindow::LoadDocument(const std::string& id) {
  if (!store_) return false;
  const content::Note* note = store_->FindNote(id);
  if (!note) return false;
  content::NoteDocument document;
  std::string error;
  if (!content::DocumentFromLegacyNote(*note, &document, &error)) {
    SetStatus(W(error), true);
    return false;
  }
  document_ = std::move(document);
  revision_ = note->revision;
  note_id_ = id;
  trash_id_.clear();
  creating_ = false;
  conflict_ = false;
  dirty_ = false;
  read_only_ = !content::IsTextOnlyDocument(document_);
  read_only_reason_ = read_only_
                          ? std::string(i18n::T(i18n::S::kNotesWindowThisNoteIsReadOnly)) + i18n::T(i18n::S::kNotesWindowItsLinksAndAttachments)
                          : std::string();
  loading_ = true;
  EnsureEdits();
  SetEditText(title_edit_, document_.title);
  SetEditText(body_edit_, content::BuildPlainText(document_.blocks));
  if (!note->rich_text.empty()) {
    const auto plain=ReadEdit(body_edit_);
    ImportRich(body_edit_,note->rich_text,false);
    if (ReadEdit(body_edit_)!=plain) SetEditText(body_edit_,plain);
  }
  ApplyEditColors();
  SendMessageW(body_edit_,EM_SETSEL,0,0);
  SendMessageW(body_edit_,EM_EMPTYUNDOBUFFER,0,0);
  loading_ = false;
  status_.clear();
  status_error_ = false;
  documents_[id] = document_;
  return true;
}

void NotesWindow::ClearDocument() {
  document_ = content::NoteDocument{};
  document_.note_id = "pending";
  document_.folder_id = folder_id_.empty() ? content::FallbackFolderId() : folder_id_;
  document_.updated_at = dw::NowUnixMs();
  content::NoteBlock block;
  block.type = content::NoteBlockType::kParagraph;
  document_.blocks.push_back(block);
  revision_ = 0;
  dirty_ = false;
  conflict_ = false;
  read_only_ = false;
  read_only_reason_.clear();
  creating_ = false;
  loading_ = true;
  SetEditText(title_edit_, std::string());
  SetEditText(body_edit_, std::string());
  loading_ = false;
  status_.clear();
  status_error_ = false;
}

void NotesWindow::EnsureEdits() {
  if (!hwnd() || title_edit_) return;
  // 编辑职责边界：这里只承载纯文本，IME 组合、选择、撤销/重做、剪贴板、鼠标拖选、
  // 插入符闪烁、双击选词和系统无障碍文本接口全部由原生 EDIT 负责，本窗口不重写。
  // 行级样式（标题/粗体/列表/检查项）由 content::NoteBlock 保存，EDIT 只显示纯文本。
  // 已知限制：若宿主给 ui::Window::Options 传 render_device，窗口走 DirectComposition
  // 合成表面，合成内容会覆盖子 HWND；管理中心的做法是无边框顶层 EDIT 宿主
  // （见 management_window.cpp::SyncNativeEdits）。0.9.7 按需求使用 WS_CHILD，集成方
  // 启用合成后端时必须改成顶层宿主，或让正文区域回到普通 HWND 目标。
  const DWORD title_style = WS_CHILD | ES_LEFT | ES_AUTOHSCROLL | WS_TABSTOP;
  const DWORD body_style = WS_CHILD | ES_LEFT | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN |
                           WS_TABSTOP;
  const DWORD search_style = WS_CHILD | ES_LEFT | ES_AUTOHSCROLL | WS_TABSTOP;
  title_edit_ = CreateWindowExW(0, L"EDIT", L"", title_style, 0, 0, 10, 10, hwnd(),
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTitleEditId)),
                                GetModuleHandleW(nullptr), nullptr);
  static const auto rich = LoadLibraryW(L"Msftedit.dll");
  body_edit_ = CreateWindowExW(0, rich ? MSFTEDIT_CLASS : L"EDIT", L"", body_style | WS_VSCROLL | ES_NOHIDESEL, 0, 0, 10, 10, hwnd(),
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBodyEditId)),
                               GetModuleHandleW(nullptr), nullptr);
  search_edit_ = CreateWindowExW(0, L"EDIT", L"", search_style, 0, 0, 10, 10, hwnd(),
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSearchEditId)),
                                 GetModuleHandleW(nullptr), nullptr);
  if (!title_edit_ || !body_edit_ || !search_edit_) {
    LogWarn("notes.edit.create_failed", {{"error", dw::Win32ErrorText(GetLastError())}});
    DestroyEdits();
    SetStatus(i18n::TW(i18n::S::kNotesWindowEditorUnavailableReadOnly),
              true);
    return;
  }
  SendMessageW(body_edit_,EM_SETEVENTMASK,0,ENM_CHANGE|ENM_LINK);
  SendMessageW(body_edit_,EM_AUTOURLDETECT,TRUE,0);
  for (HWND edit : {title_edit_, body_edit_, search_edit_}) {
    SetWindowSubclass(edit, EditSubclassProc, 0, reinterpret_cast<DWORD_PTR>(this));
    // EM_SETLIMITTEXT 按字符计，而内容上限按 UTF-8 字节计；这里只设一个宽松的字符
    // 护栏，真正的 200 字节标题 / 64 KiB 正文由 content::ValidateDocument 拒绝。
    const WPARAM character_limit = edit == title_edit_ ? static_cast<WPARAM>(512)
                                                       : static_cast<WPARAM>(0x7FFFFFFE);
    SendMessageW(edit, EM_SETLIMITTEXT, character_limit, 0);
    SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(2, 2));
    if (edit == title_edit_) {
      // 单行 EDIT 的空提示；多行 EDIT 不支持 cue banner，正文空态由绘制提示表达。
      const std::wstring cue = W(i18n::T(i18n::S::kNoteTitleLabel));
      SendMessageW(edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue.c_str()));
    } else if (edit == search_edit_) {
      SendMessageW(edit, EM_SETCUEBANNER, TRUE,
                   reinterpret_cast<LPARAM>(i18n::TW(i18n::S::kUiSearch)));
    }
  }
  ApplyEditFonts();
  ApplyEditColors();
}

void NotesWindow::DestroyEdits() {
  for (HWND* edit : {&title_edit_, &body_edit_, &search_edit_}) {
    if (*edit) {
      // 父窗口销毁时子 EDIT 已由系统先销毁，句柄可能失效；只对仍然有效的窗口解子类。
      if (IsWindow(*edit)) {
        RemoveWindowSubclass(*edit, EditSubclassProc, 0);
        DestroyWindow(*edit);
      }
      *edit = nullptr;
    }
  }
  if (title_font_) {
    DeleteObject(title_font_);
    title_font_ = nullptr;
  }
  if (body_font_) {
    DeleteObject(body_font_);
    body_font_ = nullptr;
  }
  if (edit_brush_) {
    DeleteObject(edit_brush_);
    edit_brush_ = nullptr;
  }
}

void NotesWindow::ApplyEditFonts() {
  if (title_font_) {
    DeleteObject(title_font_);
    title_font_ = nullptr;
  }
  if (body_font_) {
    DeleteObject(body_font_);
    body_font_ = nullptr;
  }
  const std::wstring family = W(locale_ == i18n::Locale::kEnUS ? tokens().typography.latin_family
                                                               : tokens().typography.cjk_family);
  const auto make_font = [&](float size_dip, int weight) {
    LOGFONTW logfont{};
    logfont.lfHeight = -MulDiv(static_cast<int>(std::lround(size_dip)),
                               static_cast<int>(dpi()), 96);
    logfont.lfWeight = weight;
    logfont.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(logfont.lfFaceName, family.c_str(), _TRUNCATE);
    return CreateFontIndirectW(&logfont);
  };
  title_font_ = make_font(14.0f, FW_SEMIBOLD);
  body_font_ = make_font(13.0f, FW_NORMAL);
  if (title_edit_) SendMessageW(title_edit_, WM_SETFONT,
                                reinterpret_cast<WPARAM>(title_font_), TRUE);
  if (body_edit_) SendMessageW(body_edit_, WM_SETFONT,
                               reinterpret_cast<WPARAM>(body_font_), TRUE);
  if (search_edit_) SendMessageW(search_edit_, WM_SETFONT,
                                 reinterpret_cast<WPARAM>(body_font_), TRUE);
}

void NotesWindow::ApplyEditColors() {
  const bool was_loading=loading_;
  loading_=true;
  if (edit_brush_) {
    DeleteObject(edit_brush_);
    edit_brush_ = nullptr;
  }
  edit_background_ = ToColorRef(PaperColor());
  edit_text_color_ = ToColorRef(theme().palette.text);
  edit_brush_ = CreateSolidBrush(edit_background_);
  SendMessageW(body_edit_,EM_SETBKGNDCOLOR,0,edit_background_);
  CHARFORMAT2W fmt{};
  fmt.cbSize=sizeof(fmt);
  fmt.dwMask=CFM_COLOR;
  fmt.crTextColor=edit_text_color_;
  SendMessageW(body_edit_,EM_SETCHARFORMAT,SCF_ALL,reinterpret_cast<LPARAM>(&fmt));
  loading_=was_loading;
  for (HWND edit : {title_edit_, body_edit_, search_edit_}) {
    if (edit) InvalidateRect(edit, nullptr, TRUE);
  }
}

void NotesWindow::SyncEdits() {
  if (!hwnd()) return;
  const bool edit_visible = EditingAvailable();
  const bool search_visible = search_open_ &&
                              ui::FindElement(snapshot_, "search.box") != nullptr;
  if (title_edit_) {
    ShowWindow(title_edit_, edit_visible ? SW_SHOWNA : SW_HIDE);
    ShowWindow(body_edit_, edit_visible ? SW_SHOWNA : SW_HIDE);
  }
  if (search_edit_) ShowWindow(search_edit_, search_visible ? SW_SHOWNA : SW_HIDE);
  if (!edit_visible && (GetFocus() == title_edit_ || GetFocus() == body_edit_)) {
    SetFocus(hwnd());
  }
  if (!search_visible && GetFocus() == search_edit_) SetFocus(hwnd());
  LayoutEdits();
}

void NotesWindow::LayoutEdits() {
  if (!hwnd()) return;
  const auto place = [&](HWND edit, const ui::RectF& dip, bool enabled) {
    if (!edit) return;
    SetWindowPos(edit, HWND_TOP, ToPx(dip.left), ToPx(dip.top), std::max(10, ToPx(dip.Width())),
                 std::max(10, ToPx(dip.Height())), SWP_NOACTIVATE);
    EnableWindow(edit, enabled ? TRUE : FALSE);
  };
  place(title_edit_, title_area_, !read_only_);
  place(body_edit_, body_area_, !read_only_);
  if (const ui::SnapshotElement* box = ui::FindElement(snapshot_, "search.box")) {
    place(search_edit_, {box->draw.left+33,box->draw.top+8,box->draw.right-12,box->draw.bottom-6}, true);
  }
}

std::string NotesWindow::ReadEdit(HWND edit) const {
  if (!edit) return std::string();
  const int length = GetWindowTextLengthW(edit);
  if (length <= 0) return std::string();
  std::wstring text(static_cast<size_t>(length) + 1, L'\0');
  GetWindowTextW(edit, text.data(), length + 1);
  text.resize(wcslen(text.c_str()));
  return dw::Utf16ToUtf8(text);
}

void NotesWindow::SetEditText(HWND edit, const std::string& text) {
  if (!edit) return;
  auto wide = dw::Utf8ToUtf16(text);
  if (edit == body_edit_) {
    std::wstring normalized;
    for (wchar_t ch : wide) {
      if (ch == L'\n' && (normalized.empty() || normalized.back() != L'\r')) normalized += L'\r';
      normalized += ch;
    }
    wide.swap(normalized);
  }
  SetWindowTextW(edit, wide.c_str());
}

bool NotesWindow::ImeComposing() const {
  HWND focus = GetFocus();
  if (!focus) focus = body_edit_;
  if (!focus) return false;
  HIMC context = ImmGetContext(focus);
  if (!context) return false;
  const LONG length = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
  ImmReleaseContext(focus, context);
  return length > 0;
}

void NotesWindow::OnEditChanged(HWND source) {
  if (loading_) return;
  if (source == search_edit_) {
    search_ = ReadEdit(search_edit_);
    list_scroll_ = 0.0f;
    RebuildLayout();
    return;
  }
  if (TrashFolder() || read_only_ || !store_ || (!creating_ && note_id_.empty())) return;
  dirty_ = true;
  status_.clear();
  status_error_ = false;
  KillTimer(hwnd(), kAutosaveTimer);
  SetTimer(hwnd(), kAutosaveTimer, 500, nullptr);
  Invalidate();
}

bool NotesWindow::CommitPending() {
  if (!store_) return true;
  if (TrashFolder()) return true;
  if (!title_edit_ || !body_edit_) return !dirty_;
  if (ImeComposing()) {
    SetStatus(W(i18n::T(i18n::S::kNoteStatusUnsaved)), false);
    return false;
  }
  const std::string title = ReadEdit(title_edit_);
  const std::string body = ReadEdit(body_edit_);

  if (creating_ && dw::TrimAscii(title).empty() && dw::TrimAscii(body).empty()) {
    // 空草稿不新增记录：离开未输入的新建页不写内容文件。
    creating_ = false;
    dirty_ = false;
    ClearDocument();
    RebuildLayout();
    return true;
  }
  if (!dirty_ && !creating_) return true;

  content::NoteDocument next = document_;
  next.title = title;
  const auto rich = ExportRich(body_edit_);
  std::string error;
  if (!content::RebuildBlocksFromText(&next, body, &error)) {
    // 超长给用户看的短文案；其他原因（结构不允许压平、非法 UTF-8）保留原始说明。
    const bool too_long = error.find("longer than") != std::string::npos;
    SetStatus(too_long ? W(i18n::T(i18n::S::kNoteTooLong))
                       : W(i18n::F(i18n::S::kStatusSaveFailed, error)),
              true);
    LogWarn("notes.commit.rejected", {{"error", error}});
    return false;
  }
  next.updated_at = dw::NowUnixMs();
  if (next.note_id.empty()) {
    // 新建草稿尚未分配 ID：先补一个仅用于校验的临时 ID，提交成功后用 Store 的 ID。
    next.note_id = "pending";
  }
  if (!content::ValidateDocument(next, &error)) {
    SetStatus(W(i18n::F(i18n::S::kStatusSaveFailed, error)), true);
    LogWarn("notes.commit.invalid", {{"error", error}});
    return false;
  }
  std::string styles;
  for (const auto& block : next.blocks) {
    styles += block.checked ? 'x' : static_cast<char>('0' + static_cast<int>(block.type));
  }

  if (creating_) {
    std::string new_id;
    const content::Result result = store_->CreateNote(title, body, &new_id, styles, folder_id_, rich);
    if (!result.ok()) {
      if (result.save_failed() && !new_id.empty()) {
        note_id_ = new_id;
        creating_ = false;
        document_.note_id = new_id;
        revision_ = store_->FindNote(new_id)->revision;
        dirty_ = true;
      }
      SetStatus(W(i18n::F(i18n::S::kStatusSaveFailed, result.message)), true);
      RebuildLayout();
      return false;
    }
    creating_ = false;
    dirty_ = false;
    note_id_ = new_id;
    next.note_id = new_id;
    document_ = std::move(next);
    revision_ = store_->FindNote(new_id)->revision;
    documents_[new_id] = document_;
    SetStatus(W(i18n::T(i18n::S::kStatusSaved)), false);
    if (on_note_changed_) on_note_changed_(new_id);
    RebuildLayout();
    return true;
  }

  const content::Note* current = store_->FindNote(note_id_);
  if (!current) {
    SetStatus(W(i18n::T(i18n::S::kNoteDeletedNotice)), true);
    dirty_ = true;
    return false;
  }
  SetStatus(W(i18n::T(i18n::S::kStatusSaving)), false);
  const content::Result result = store_->UpdateNote(note_id_, revision_, title, body, &styles, &rich);
  if (result.ok()) {
    dirty_ = false;
    conflict_ = false;
    const content::Note* updated = store_->FindNote(note_id_);
    if (updated) revision_ = updated->revision;
    document_ = std::move(next);
    if (updated) document_.updated_at = updated->updated_at;
    documents_[note_id_] = document_;
    SetStatus(W(i18n::T(i18n::S::kStatusSaved)), false);
    if (on_note_changed_) on_note_changed_(note_id_);
    RebuildLayout();
    return true;
  }
  if (result.save_failed()) revision_ = store_->FindNote(note_id_)->revision;
  if (result.code == content::ResultCode::kConflict) {
    // 过期 revision 不改写期望值：再次保存仍会被拒绝，用户只能保留副本或重新载入。
    conflict_ = true;
    SetStatus(W(i18n::T(i18n::S::kStatusConflict)), true);
    dirty_ = true;
    RebuildLayout();
    return false;
  }
  dirty_ = true;
  // 明确标出“未保存”：Store 只把草稿留在内存，这里不能显示成已保存状态。
  SetStatus(W(i18n::F(i18n::S::kStatusSaveFailed, result.message)) +
                i18n::TW(i18n::S::kNotesWindowUnsaved),
            true);
  RebuildLayout();
  return false;
}

void NotesWindow::SetStatus(const std::wstring& text, bool error) {
  status_ = text;
  status_error_ = error;
  Invalidate();
}

void NotesWindow::SetSearch(const std::string& text) {
  search_ = text;
  // 宿主主动设置检索词时把搜索框一并展开，否则过滤结果没有可见的清除入口。
  if (!text.empty()) search_open_ = true;
  loading_ = true;
  if (search_edit_ && ReadEdit(search_edit_) != text) SetEditText(search_edit_, text);
  loading_ = false;
  list_scroll_ = 0.0f;
  RebuildLayout();
}

bool NotesWindow::SelectNote(const std::string& id) {
  if (!store_ || !store_->FindNote(id)) return false;
  if (TrashFolder() || (!folder_id_.empty() && folder_id_ != store_->FindNote(id)->folder_id)) {
    if (!CommitPending()) return false;
    folder_ = Folder::kAll;
    folder_id_.clear();
    trash_id_.clear();
  }
  if (id == note_id_ && !creating_) return true;
  if (!CommitPending()) return false;
  if (!LoadDocument(id)) return false;
  EnsureSelectionVisible();
  column_ = Column::kList;
  RebuildLayout();
  return true;
}

void NotesWindow::RefreshSelection() {
  RebuildLayout();
  if (TrashFolder()) {
    note_id_.clear();
    ClearDocument();
    trash_id_.clear();
    if (!rows_.empty()) {
      const Row& first = rows_.size() > 1 ? rows_[1] : rows_[0];
      if (!first.group) trash_id_ = first.note_id;
    }
    if (store_ && !trash_id_.empty()) {
      for (const content::TrashEntry& entry : store_->trash()) {
        if (entry.id != trash_id_) continue;
        document_.title = entry.title;
        document_.plain_text.clear();
        json::Document payload;
        std::string reason;
        if (json::Document::Parse(entry.payload, json::Limits{}, &payload, &reason)) {
          auto* text = cJSON_GetObjectItemCaseSensitive(payload.root(), "body");
          if (cJSON_IsString(text)) document_.plain_text = text->valuestring;
        }
        document_.updated_at = entry.deleted_at;
        break;
      }
    }
    RebuildLayout();
    return;
  }
  if (!note_id_.empty() && store_ && store_->FindNote(note_id_)) {
    LoadDocument(note_id_);
  } else {
    note_id_.clear();
    ClearDocument();
    for (const Row& row : rows_) {
      if (!row.group) {
        LoadDocument(row.note_id);
        break;
      }
    }
  }
  RebuildLayout();
}

int NotesWindow::SelectedRowIndex() const {
  for (size_t index = 0; index < rows_.size(); ++index) {
    if (!rows_[index].group && rows_[index].note_id == note_id_) {
      return static_cast<int>(index);
    }
  }
  return -1;
}

void NotesWindow::SelectRow(int delta) {
  if (rows_.empty()) return;
  int index = SelectedRowIndex();
  if (index < 0) {
    for (size_t i = 0; i < rows_.size(); ++i) {
      if (!rows_[i].group) {
        index = static_cast<int>(i);
        break;
      }
    }
    if (index < 0) return;
    if (delta == 0) {
      Activate("list.note." + rows_[static_cast<size_t>(index)].note_id);
      return;
    }
  }
  int cursor = index;
  for (int step = 0; step < std::abs(delta); ++step) {
    int next = cursor;
    do {
      next += delta > 0 ? 1 : -1;
      if (next < 0 || next >= static_cast<int>(rows_.size())) return;
    } while (rows_[static_cast<size_t>(next)].group);
    cursor = next;
  }
  if (cursor == index) return;
  Activate("list.note." + rows_[static_cast<size_t>(cursor)].note_id);
  EnsureSelectionVisible();
}

void NotesWindow::EnsureSelectionVisible() {
  if (rows_.empty() || list_view_.Height() <= 0.0f) return;
  int index = SelectedRowIndex();
  if (index < 0) {
    if (!TrashFolder()) return;
    for (size_t i = 0; i < rows_.size(); ++i) {
      if (!rows_[i].group && rows_[i].note_id == trash_id_) {
        index = static_cast<int>(i);
        break;
      }
    }
    if (index < 0) return;
  }
  const Row& row = rows_[static_cast<size_t>(index)];
  const float top = row.top;
  const float bottom = row.top + row.height;
  float scroll = list_scroll_;
  if (top < scroll) scroll = top;
  if (bottom > scroll + list_view_.Height()) scroll = bottom - list_view_.Height();
  scroll = std::clamp(scroll, 0.0f, list_max_);
  if (scroll != list_scroll_) {
    list_scroll_ = scroll;
    RebuildLayout();
  }
}

void NotesWindow::AfterDeleteSelection(const std::string& deleted_id) {
  std::string next_id;
  std::string previous_id;
  int index = -1;
  for (size_t i = 0; i < rows_.size(); ++i) {
    if (!rows_[i].group && rows_[i].note_id == deleted_id) {
      index = static_cast<int>(i);
      break;
    }
  }
  if (index >= 0) {
    for (size_t i = static_cast<size_t>(index) + 1; i < rows_.size(); ++i) {
      if (!rows_[i].group) {
        next_id = rows_[i].note_id;
        break;
      }
    }
    for (int i = index - 1; i >= 0; --i) {
      if (!rows_[static_cast<size_t>(i)].group) {
        previous_id = rows_[static_cast<size_t>(i)].note_id;
        break;
      }
    }
  }
  note_id_.clear();
  dirty_ = false;
  conflict_ = false;
  ClearDocument();
  BuildDocuments();
  RebuildLayout();
  const std::string target = !next_id.empty() ? next_id : previous_id;
  if (!target.empty()) {
    SelectNote(target);
  } else {
    for (const Row& row : rows_) {
      if (!row.group) {
        SelectNote(row.note_id);
        break;
      }
    }
  }
}

void NotesWindow::NewNote() {
  if (!store_) {
    SetStatus(W(std::string(i18n::T(i18n::S::kStatusUnavailable))), true);
    return;
  }
  if (!CommitPending()) return;
  folder_ = Folder::kAll;
  creating_ = true;
  note_id_.clear();
  trash_id_.clear();
  ClearDocument();
  creating_ = true;
  dirty_ = false;
  column_ = Column::kContent;
  RebuildLayout();
  FocusColumn(Column::kContent);
  if (title_edit_) {
    SetFocus(title_edit_);
    SendMessageW(title_edit_, EM_SETSEL, 0, -1);
  }
}

void NotesWindow::DeleteCurrentNote() {
  if (!store_ || TrashFolder()) return;
  if (note_id_.empty()) return;
  if (ShowAlert(hwnd(), W(i18n::T(i18n::S::kDlgDeleteNoteConfirm)).c_str(),
                  W(i18n::T(i18n::S::kCommonDelete)).c_str(),
                  MB_YESNO | MB_ICONQUESTION) != IDYES) {
    return;
  }
  if (!CommitPending()) return;
  const std::string deleted = note_id_;
  const content::Result result = store_->DeleteNote(deleted);
  if (!result.ok()) {
    SetStatus(W(i18n::F(i18n::S::kStatusSaveFailed, result.message)), true);
    return;
  }
  if (on_note_changed_) on_note_changed_(deleted);
  SetStatus(W(i18n::T(i18n::S::kNoteDeletedNotice)), false);
  AfterDeleteSelection(deleted);
}

void NotesWindow::RestoreTrashEntry(const std::string& trash_id) {
  if (!store_ || trash_id.empty()) return;
  std::string restored;
  const content::Result result = store_->RestoreTrash(trash_id, &restored);
  if (!result.ok()) {
    SetStatus(W(i18n::F(i18n::S::kStatusSaveFailed, result.message)), true);
    return;
  }
  SetStatus(W(i18n::T(i18n::S::kTrashRestore)), false);
  if (on_note_changed_) on_note_changed_(restored);
  Refresh();
  if (!restored.empty()) {
    folder_ = Folder::kAll;
    SelectNote(restored);
  }
}

void NotesWindow::PurgeTrashEntry(const std::string& trash_id) {
  if (!store_ || trash_id.empty()) return;
  // 单条永久删除与“清空回收站”是两种动作：这里不借用 kDlgPurgeTrashConfirm 的
  // “清空整个回收站”文案，避免确认框承诺的范围与实际操作不一致。
  if (ShowAlert(hwnd(),
                  i18n::TW(i18n::S::kNotesWindowPermanentlyDeleteThisNoteThis),
                  W(i18n::T(i18n::S::kTrashTitle)).c_str(),
                  MB_YESNO | MB_ICONWARNING) != IDYES) {
    return;
  }
  const content::Result result = store_->PurgeTrash(trash_id);
  if (!result.ok()) {
    SetStatus(W(i18n::F(i18n::S::kStatusSaveFailed, result.message)), true);
    return;
  }
  if (on_note_changed_) on_note_changed_(std::string());
  ClearDocument();
  trash_id_.clear();
  Refresh();
  RefreshSelection();
}

void NotesWindow::CopyCurrentText() {
  if (!hwnd()) return;
  std::string text = CurrentPlainText();
  if (text.empty()) {
    SetStatus(W(i18n::T(i18n::S::kStatusNone)), false);
    return;
  }
  if (!OpenClipboard(hwnd())) {
    SetStatus(W(dw::Win32ErrorText(GetLastError())), true);
    return;
  }
  EmptyClipboard();
  const std::wstring wide = dw::Utf8ToUtf16(text);
  const size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (!memory) {
    CloseClipboard();
    SetStatus(W(i18n::T(i18n::S::kStatusError)), true);
    return;
  }
  if (void* target = GlobalLock(memory)) {
    memcpy(target, wide.c_str(), bytes);
    GlobalUnlock(memory);
    if (!SetClipboardData(CF_UNICODETEXT, memory)) {
      GlobalFree(memory);
      CloseClipboard();
      SetStatus(W(i18n::T(i18n::S::kStatusError)), true);
      return;
    }
  } else {
    GlobalFree(memory);
    CloseClipboard();
    return;
  }
  CloseClipboard();
  SetStatus(i18n::TW(i18n::S::kNotesWindowTextCopied), false);
}

void NotesWindow::ShowShareMenu(const ui::RectF& anchor) {
  const ui::SnapshotElement* element = ui::FindElement(snapshot_, "tool.share");
  const ui::RectF rect = element ? element->draw : anchor;
  POINT point{};
  ClientToScreen(hwnd(), &point);
  point.x += ToPx(rect.left);
  point.y += ToPx(rect.bottom + 4.0f);
  std::vector<ui::MenuItem> items;
  ui::MenuItem copy;
  copy.label = W(i18n::T(i18n::S::kBtnCopy));
  copy.command = 1;
  items.push_back(copy);
  ui::MenuItem export_text;
  export_text.label = i18n::TW(i18n::S::kNotesWindowExportText);
  export_text.command = 2;
  items.push_back(export_text);
  ui::PopupMenu menu;
  const int command = menu.Show(hwnd(), point, items, theme().dark);
  if (command == 1) CopyCurrentText();
  if (command == 2) {
    wchar_t file[MAX_PATH] = L"Note.txt";
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = hwnd();
    dialog.lpstrFile = file;
    dialog.nMaxFile = MAX_PATH;
    dialog.lpstrFilter = L"UTF-8 (*.txt)\0*.txt\0\0";
    dialog.lpstrDefExt = L"txt";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!PickFile(&dialog,true)) return;
    std::string error;
    if (!path::WriteFileAtomic(file, CurrentTitleText()+"\r\n"+CurrentPlainText(), &error))
      SetStatus(W(error), true);
    else SetStatus(i18n::TW(i18n::S::kNotesWindowExported),false);
  }
}

void NotesWindow::ShowMoreMenu(const ui::RectF& anchor) {
  const ui::SnapshotElement* element = ui::FindElement(snapshot_, "tool.more");
  const ui::RectF rect = element ? element->draw : anchor;
  POINT point{};
  ClientToScreen(hwnd(), &point);
  point.x += ToPx(rect.left);
  point.y += ToPx(rect.bottom + 4.0f);
  std::vector<ui::MenuItem> items;
  ui::MenuItem pin;
  pin.label = i18n::TW(i18n::S::kNotesWindowPinNote);
  ui::MenuItem attach;
  attach.label = i18n::TW(i18n::S::kNotesWindowAddImageOrFile);
  attach.command = 6;
  attach.disabled = note_id_.empty() || TrashFolder();
  items.push_back(attach);
  if (const auto* note = store_->FindNote(note_id_); note && !note->assets.empty()) {
    ui::MenuItem files;
    files.label = i18n::TW(i18n::S::kNotesWindowSaveAttachmentAs);
    for (const auto& file : note->assets)
      files.submenu.push_back({W(file.name), L"", 500 + static_cast<int>(files.submenu.size())});
    items.push_back(std::move(files));
  }
  pin.command = 5;
  pin.disabled = note_id_.empty() || TrashFolder();
  if (document_.pinned) pin.label = i18n::TW(i18n::S::kAtlasPanelUnpin);
  items.push_back(pin);
  ui::MenuItem move;
  move.label = i18n::TW(i18n::S::kNotesWindowMoveToFolder);
  move.disabled = pin.disabled;
  move.submenu.push_back({i18n::TW(i18n::S::kNotesWindowDefaultFolder), L"", 100});
  if (store_) for (const auto& f : store_->folders())
    move.submenu.push_back({W(f.name), L"", 100 + static_cast<int>(move.submenu.size())});
  items.push_back(move);
  ui::MenuItem open_window;
  open_window.label = i18n::TW(i18n::S::kLibraryAddHere);
  open_window.command = 4;
  open_window.disabled = on_note_open_ == nullptr || note_id_.empty();
  items.push_back(open_window);
  ui::MenuItem separator;
  separator.separator = true;
  items.push_back(separator);
  ui::MenuItem copy;
  copy.label = W(i18n::T(i18n::S::kBtnCopy));
  copy.command = 1;
  copy.disabled = note_id_.empty();
  items.push_back(copy);
  ui::MenuItem delete_item;
  delete_item.label = W(i18n::T(i18n::S::kCommonDelete));
  delete_item.command = 2;
  delete_item.disabled = note_id_.empty() || TrashFolder();
  items.push_back(delete_item);
  if (single_) {
    ui::MenuItem actions{i18n::TW(i18n::S::kNotesWindowNoteActions),L"",0};
    actions.submenu=std::move(items);
    items={{i18n::TW(i18n::S::kNotesWindowAddLink),L"",7},{i18n::TW(i18n::S::kNotesWindowShare),L"",8},std::move(actions)};
  }
  ui::PopupMenu menu;
  const int command = menu.Show(hwnd(), point, items, theme().dark);
  if (command == 7) return RichTool(4,rect);
  if (command == 8) return ShowShareMenu(rect);
  if (command == 6 || command >= 500) {
    if (!CommitPending()) return;
    const auto* note = store_->FindNote(note_id_);
    if (!note) return;
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = hwnd();
    dialog.lpstrFile = file;
    dialog.nMaxFile = MAX_PATH;
    dialog.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST;
    if (command == 6) {
      dialog.Flags |= OFN_FILEMUSTEXIST;
      std::wstring selected;
      if (!PickNoteAttachment(hwnd(),false,&selected)) return;
      auto result = store_->AttachFile(note_id_, revision_, selected);
      if (!result.ok()) return SetStatus(W(result.message),true);
      Refresh();
      if (on_note_changed_) on_note_changed_(note_id_);
      SetStatus(i18n::TW(i18n::S::kNotesWindowAttachmentSaved),false);
    } else {
      const auto asset = note->assets.at(command-500);
      std::filesystem::path source;
      std::string error, bytes;
      if (!content::ResolveAssetPath(store_->path().parent_path()/L"assets",asset.relative_path,&source,&error) ||
          !path::ReadFileToString(source,content::kMaxAssetBytes,&bytes,&error) ||
          content::Sha256Hex(bytes.data(),bytes.size()) != asset.sha256)
        return SetStatus(i18n::TW(i18n::S::kNotesWindowAttachmentMissingOrInvalid),true);
      dialog.Flags |= OFN_OVERWRITEPROMPT;
      wcsncpy_s(file,W(asset.name).c_str(),_TRUNCATE);
      if (PickFile(&dialog,true) && !path::WriteFileAtomic(file,bytes,&error)) SetStatus(W(error),true);
    }
    return;
  }
  if (command == 5 || command >= 100) {
    if (!store_ || !CommitPending()) return;
    const auto* note = store_->FindNote(note_id_);
    if (!note) return;
    auto folder = note->folder_id;
    if (command == 100) folder.clear();
    if (command > 100) folder = store_->folders().at(command-101).id;
    auto result = store_->OrganizeNote(note_id_, revision_, folder, command == 5 ? !note->pinned : note->pinned);
    if (!result.ok()) return SetStatus(W(result.message), true);
    if (command >= 100) folder_id_ = folder;
    documents_.erase(note_id_);
    Refresh();
    if (on_note_changed_) on_note_changed_(note_id_);
    return;
  }
  switch (command) {
    case 1: CopyCurrentText(); break;
    case 2: DeleteCurrentNote(); break;
    case 4:
      if (on_note_open_ && !note_id_.empty() && CommitPending()) on_note_open_(note_id_);
      break;
    default: break;
  }

}

void NotesWindow::KeepConflictCopy() {
  if (!store_ || !conflict_) return;
  const std::string title = CurrentTitleText();
  const std::string body = CurrentPlainText();
  const std::string suffix = dw::Utf16ToUtf8(i18n::TW(i18n::S::kNotesWindowCopy));
  const std::string copy_title = dw::TrimAscii(title).empty() ? suffix : title + suffix;
  std::string new_id;
  const content::Result result = store_->CreateNote(copy_title, body, &new_id, {}, folder_id_, ExportRich(body_edit_));
  if (!result.ok()) {
    SetStatus(W(i18n::F(i18n::S::kStatusSaveFailed, result.message)), true);
    return;
  }
  conflict_ = false;
  dirty_ = false;
  note_id_ = new_id;
  if (!LoadDocument(new_id)) return;
  SetStatus(i18n::TW(i18n::S::kNotesWindowCopySaved), false);
  if (on_note_changed_) on_note_changed_(new_id);
  RebuildLayout();
}

void NotesWindow::RetrySave() {
  if (!store_) return;
  const content::Result result = store_->RetrySave();
  if (!result.ok()) {
    SetStatus(W(i18n::F(i18n::S::kStatusSaveFailed, result.message)), true);
    RebuildLayout();
    return;
  }
  CommitPending();
  RebuildLayout();
}

void NotesWindow::Activate(const std::string& element_id) {
  if (element_id.empty()) return;
  if (element_id == "tool.new") {
    NewNote();
    return;
  }
  if (element_id == "tool.back") {
    // 窄窗：收起文件夹栏让列表重新拿到宽度；宽窗恢复三栏。
    rail_collapsed_ = true;
    slide_.Begin(hwnd(),false,tokens().motion.toggle_ms);
    RebuildLayout();
    return;
  }
  if (element_id == "rail.collapse") {
    rail_collapsed_ = true;
    slide_.Begin(hwnd(),false,tokens().motion.toggle_ms);
    search_open_ = true;
    RebuildLayout();
    return;
  }
  if (element_id == "rail.new_folder" && store_) {
    std::vector<InputField> fields{{i18n::TW(i18n::S::kListName), L""}};
    if (!CommitPending() || !ShowInputDialog(hwnd(), i18n::TW(i18n::S::kNotesNewFolder), &fields)) return;
    std::string id;
    const auto result = store_->CreateFolder(dw::Utf16ToUtf8(fields[0].value), &id);
    if (!result.ok()) return SetStatus(W(result.message), true);
    return Activate("folder:" + id);
  }
  if (element_id.starts_with("folder:") || element_id == "rail.folder.all") {
    if (!CommitPending()) return;
    folder_id_ = element_id.starts_with("folder:") ? element_id.substr(7) : "";
    note_id_.clear();
    ClearDocument();
    if (!CommitPending()) return;
    folder_ = Folder::kAll;
    trash_id_.clear();
    RefreshSelection();
    return;
  }
  if (element_id == "rail.trash") {
    if (!CommitPending()) return;
    folder_ = Folder::kTrash;
    note_id_.clear();
    dirty_ = false;
    ClearDocument();
    RebuildLayout();
    for (const Row& row : rows_) {
      if (!row.group) {
        trash_id_ = row.note_id;
        break;
      }
    }
    if (store_ && !trash_id_.empty()) {
      for (const content::TrashEntry& entry : store_->trash()) {
        if (entry.id != trash_id_) continue;
        document_.title = entry.title;
        document_.plain_text.clear();
        json::Document payload;
        std::string reason;
        if (json::Document::Parse(entry.payload, json::Limits{}, &payload, &reason)) {
          auto* text = cJSON_GetObjectItemCaseSensitive(payload.root(), "body");
          if (cJSON_IsString(text)) document_.plain_text = text->valuestring;
        }
        document_.updated_at = entry.deleted_at;
        break;
      }
    }
    RebuildLayout();
    return;
  }
  if (element_id == "rail.open") {
    rail_collapsed_ = false;
    slide_.Begin(hwnd(),true,tokens().motion.toggle_ms);
    search_open_ = !search_.empty();
    RebuildLayout();
    return;
  }
  if (element_id == "list.more") {
    const auto* button=ui::FindElement(snapshot_,element_id);
    if (!button) return;
    POINT pt{ToPx(button->draw.left),ToPx(button->draw.bottom+4)};
    ClientToScreen(hwnd(),&pt);
    ui::PopupMenu menu;
    int cmd=menu.Show(hwnd(),pt,{{i18n::TW(i18n::S::kNotesWindowSortByModifiedDate),L"",1,false,!sort_title_},
        {i18n::TW(i18n::S::kNotesWindowSortByTitle),L"",2,false,sort_title_},{i18n::TW(i18n::S::kNotesWindowGroupByDate),L"",3,false,group_dates_},
        {L"",L"",0,false,false,true},{i18n::TW(i18n::S::kNotesWindowNewFolder),L"",4}},theme().dark);
    if (cmd==4) return Activate("rail.new_folder");
    if (!cmd) return;
    if (cmd==3) { group_dates_=!group_dates_; if (group_dates_) sort_title_=false; }
    else {sort_title_=cmd==2;group_dates_=!sort_title_;}
    list_scroll_=0;
    RebuildLayout();
    return;
  }
  if (element_id == "tool.share") {
    ShowShareMenu(ui::RectF{});
    return;
  }
  if (element_id == "tool.more") {
    ShowMoreMenu(ui::RectF{});
    return;
  }
  if (element_id == "tool.search") {
    search_open_ = !search_open_ || rail_collapsed_;
    RebuildLayout();
    if (search_open_ && search_edit_) {
      SetFocus(search_edit_);
      SendMessageW(search_edit_, EM_SETSEL, 0, -1);
    } else if (!search_open_) {
      SetSearch(std::string());
      SetFocus(hwnd());
    }
    return;
  }
  if (element_id == "search.focus") {
    if (search_edit_) SetFocus(search_edit_);
    return;
  }
  if (element_id == "status.retry") {
    RetrySave();
    return;
  }
  if (element_id == "status.keep") {
    KeepConflictCopy();
    return;
  }
  if (element_id == "trash.restore") {
    RestoreTrashEntry(trash_id_);
    return;
  }
  if (element_id == "trash.purge") {
    PurgeTrashEntry(trash_id_);
    return;
  }
  if (dw::StartsWith(element_id, "tool.format.")) {
    const int index = element_id.back()-'0';
    if (const auto* tool = ui::FindElement(snapshot_,element_id)) RichTool(index,tool->draw);
    return;
  }
  if (dw::StartsWith(element_id, "list.note.")) {
    const std::string id = element_id.substr(std::string("list.note.").size());
    if (TrashFolder()) {
      trash_id_ = id;
      document_.title.clear();
      document_.updated_at = 0;
      if (store_) {
        for (const content::TrashEntry& entry : store_->trash()) {
          if (entry.id != id) continue;
          document_.title = entry.title;
        document_.plain_text.clear();
        json::Document payload;
        std::string reason;
        if (json::Document::Parse(entry.payload, json::Limits{}, &payload, &reason)) {
          auto* text = cJSON_GetObjectItemCaseSensitive(payload.root(), "body");
          if (cJSON_IsString(text)) document_.plain_text = text->valuestring;
        }
          document_.updated_at = entry.deleted_at;
          break;
        }
      }
      RebuildLayout();
      return;
    }
    SelectNote(id);
  }
}

void NotesWindow::ActivateFormat(content::NoteBlockType type) {
  if (!EditingAvailable()) {
    SetStatus(read_only_reason_.empty() ? W(std::string(i18n::T(i18n::S::kNoteReadOnlyNotice)))
                                       : W(read_only_reason_),
              true);
    return;
  }
  if (!body_edit_) return;
  // 用选区起始行到结束行作为作用范围；无选区时作用于插入点所在行。
  // EM_GETSEL 返回 UTF-16 代码单元偏移，因此换行计数必须在宽字符文本上做，不能用
  // UTF-8 字节偏移（中文会把行号算错）。
  DWORD start = 0;
  DWORD end = 0;
  SendMessageW(body_edit_, EM_GETSEL, reinterpret_cast<WPARAM>(&start),
               reinterpret_cast<LPARAM>(&end));
  const std::string body = ReadEdit(body_edit_);
  const std::wstring wide = dw::Utf8ToUtf16(body);
  const size_t first = static_cast<size_t>(std::count(
      wide.begin(), wide.begin() + std::min<size_t>(start, wide.size()), L'\n'));
  const size_t last_offset = std::min<size_t>(end, wide.size());
  const size_t last = static_cast<size_t>(
      std::count(wide.begin(), wide.begin() + last_offset, L'\n'));
  const size_t count = last > first ? last - first + 1 : 1;
  content::NoteDocument next = document_;
  next.title = ReadEdit(title_edit_);
  std::string error;
  if (!content::RebuildBlocksFromText(&next, body, &error)) {
    SetStatus(W(error), true);
    return;
  }
  // 重复点同一个格式键即切回正文：这是清除行样式的唯一入口，保存前必须能回到
  // “全是段落”的状态（0.9.7 的 v1 写盘只接受纯文本段落）。
  bool all_same = true;
  for (size_t index = first; index < first + count && index < next.blocks.size(); ++index) {
    if (next.blocks[index].type != type) {
      all_same = false;
      break;
    }
  }
  const content::NoteBlockType target =
      all_same ? content::NoteBlockType::kParagraph : type;
  if (!content::SetBlockType(&next, first, count, target, &error)) {
    SetStatus(W(error), true);
    return;
  }
  document_ = std::move(next);
  dirty_ = true;
  KillTimer(hwnd(), kAutosaveTimer);
  SetTimer(hwnd(), kAutosaveTimer, 500, nullptr);
  // 原生 EDIT 只显示纯文本，行样式在 0.9.7 没有内联视觉反馈；用状态栏给出确切作用
  // 范围，并说明样式要等块编辑器或桌面组件渲染后才可见。
  const std::wstring label =
      target == content::NoteBlockType::kParagraph
          ? i18n::TW(i18n::S::kNotesWindowBody)
          : target == content::NoteBlockType::kHeading
                ? i18n::TW(i18n::S::kNotesWindowHeading2)
                : target == content::NoteBlockType::kBoldLine
                      ? i18n::TW(i18n::S::kNotesWindowBoldLine)
                      : target == content::NoteBlockType::kBulletList
                            ? i18n::TW(i18n::S::kNotesWindowBullets)
                            : target == content::NoteBlockType::kNumberedList
                                  ? i18n::TW(i18n::S::kNotesWindowNumberedList)
                                  : i18n::TW(i18n::S::kNotesWindowChecklist2);
  SetStatus(label + L" " + std::to_wstring(first + 1) + L"-" + std::to_wstring(first + count),
            false);
  RebuildLayout();
}

std::string NotesWindow::CurrentTitleText() const {
  return title_edit_ ? ReadEdit(title_edit_) : document_.title;
}

std::string NotesWindow::CurrentPlainText() const {
  return body_edit_ ? ReadEdit(body_edit_) : content::BuildPlainText(document_.blocks);
}

bool NotesWindow::EditingAvailable() const {
  if (!store_ || TrashFolder()) return false;
  if (read_only_) return false;
  if (!title_edit_ || !body_edit_) return false;
  return true;
}

bool NotesWindow::Narrow() const { return layout_.list.Width() <= 0.0f; }

int NotesWindow::ToPx(float dip) const {
  return static_cast<int>(std::lround(dip * dpi() / 96.0));
}

const wchar_t* NotesWindow::Text(const wchar_t* zh, const wchar_t* en) const {
  return locale_ == i18n::Locale::kEnUS ? en : zh;
}

std::wstring NotesWindow::FormatUpdated(int64_t updated_at) const {
  if (updated_at <= 0) return std::wstring();
  const calendar::Date date = calendar::LocalDateFromUnixMs(updated_at);
  const std::string time = dw::FormatLocalDateTimeMs(updated_at, false);
  std::wstring result = dw::Utf8ToUtf16(time);
  // 修改时间以正文可用区居中显示；日期本身由列表行承担，这里只保留完整时间。
  if (date.valid() && time.size()>=16 && locale_==i18n::Locale::kZhCN)
    return std::to_wstring(date.year)+i18n::TW(i18n::S::kCalViewYear)+std::to_wstring(date.month)+i18n::TW(i18n::S::kCalViewMonth)+std::to_wstring(date.day)+i18n::TW(i18n::S::kNotesWindowDay)+W(time.substr(11,5));
  if (date.valid() && result.empty()) result = dw::Utf8ToUtf16(calendar::FormatDate(date));
  return result;
}

std::wstring NotesWindow::FormatDeleted(int64_t deleted_at) const {
  if (deleted_at <= 0) return std::wstring();
  return dw::Utf8ToUtf16(dw::FormatLocalDateTimeMs(deleted_at, false));
}

}  // namespace dw::app
