// 备忘录列表、富文本编辑与附件管理。主要接口为 Show、Refresh、SelectNote。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#pragma once
#include "i18n/localization.h"

#include <windows.h>
#include "ui/ui_standard.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "calendar/calendar_model.h"
#include "config/settings.h"
#include "content/content_store.h"
#include "content/note_model.h"
#include "ui/layout_snapshot.h"
#include "ui/theme.h"
#include "workspace/shared/workspace_window.h"
#include "ui/workspace_layout.h"
#include "ui/workspace_tokens.h"

namespace dw::app {

// 功能：备忘录三栏窗口。布局由 ui::ComputeWorkspace 与 ui::SnapshotBuilder 一次产出，
//       绘制与命中只读同一份 ui::LayoutSnapshot。
// 生命周期：Create 后显示；宿主先调用 CommitPending 再 Destroy。析构会结束编辑会话。
class NotesWindow final : public WorkspaceWindow {
 public:
  // 功能：三栏焦点。F6 / Shift+F6 在栏间循环，标题栏与内容互斥。
  enum class Column { kRail, kList, kContent };
  // 功能：左栏当前选择。回收站不是文件夹，单独成页。
  enum class Folder { kAll, kTrash };

  // 参数：store 必须比窗口长寿，可为空（此时只显示空态并禁用编辑）；settings 可为空，
  //       空时使用周一开周与当前界面语言；workspace_tokens 为已解析的工作区 token；
  //       preference/accent 传给 ui::Window::SetTheme；两个回调分别报告“已提交变更”
  //       与“请求打开完整应用中的笔记”。
  NotesWindow(content::Store* store, config::UserSettings* settings,
              ui::WorkspaceTokens workspace_tokens, ui::ThemePreference preference,
              std::string accent, std::function<void(const std::string&)> on_note_changed,
              std::function<void(const std::string&)> on_note_open);
  ~NotesWindow() override;
  NotesWindow(const NotesWindow&) = delete;
  NotesWindow& operator=(const NotesWindow&) = delete;

  // 功能：创建并显示窗口。physical_rect 是期望的屏幕物理像素矩形，为空时由
  //       ui::Window::Create 居中；dpi 用于把物理矩形折算成 DIP；tokens_path 写入
  //       ui::Window::Options::tokens_path，由 ui::LoadTokensOnce 在启动时解析一次，
  //       empty 表示使用宿主默认路径。
  // 返回：Create 失败返回 false 并写 *error。编辑子窗创建失败不使 Show 失败：窗口
  //       降级为只读浏览并在状态区说明，编辑动作全部禁用，绝不伪称可编辑。
  // 说明：关闭只隐藏（close_hides），再次 Show 复用同一窗口与编辑子窗；只有 Destroy
  //       或进程退出才释放 EDIT、字体和画刷。真实 DPI 以窗口所属显示器为准。
  bool Show(HWND owner, const RECT& physical_rect, UINT dpi,
            const std::filesystem::path& tokens_path, std::string* error);

  // 功能：内容或设置变化后重建文档缓存、分组与布局；有未保存草稿时不清空编辑框。
  void Refresh();

  // 功能：最近一次布局快照，只读。命中、自绘、可访问性与验收导出共用。
  const ui::LayoutSnapshot& snapshot() const { return snapshot_; }

  // 功能：选中笔记并载入正文。会先提交当前草稿，失败则不切换并返回 false。
  // 参数：id 必须存在且不在回收站；不存在时返回 false 且保持原选择。
  bool SelectNote(const std::string& id);

  // 功能：当前编辑/查看的笔记 ID；新建空草稿尚未提交时为空串。
  std::string current_note_id() const { return note_id_; }

  // 功能：设置搜索词并重建列表；空串清除过滤。命中定位由正文首个命中行完成。
  // 线程：UI 线程；会写搜索编辑框但不会递归触发 EN_CHANGE。
  void SetSearch(const std::string& text);

  // 功能：按当前客户区、栏宽和滚动偏移重排并生成快照。窗口尺寸/DPI/数据变化时调用。
  void RebuildLayout();

  // 功能：提交未保存内容。切项、关闭、退出前调用；失败保留草稿并返回 false。
  // 参数：无。返回 true 表示已落盘或本来无脏内容；false 表示草稿仍在内存。
  void NewNote();
  bool CommitPending();

  // 功能：是否有未落盘内容。宿主据此决定退出确认。
  bool dirty() const { return dirty_; }

 protected:
  void OnPaint(ui::Canvas& canvas) override;
  void OnLocaleChanged() override { SetTitle(i18n::TW(i18n::S::kNotesWindowTitle)); Refresh(); }
  void OnResize() override;
  void OnRestored() override;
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
  bool OnClose() override;
  void OnDestroyed() override;
  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override;
  int AccessibleChildCount() const override;
  bool AccessibleChild(int index, ui::AccessibleNode* node) const override;
  bool AccessibleHitTest(float x, float y, int* action_id) const override;
  void AccessibleInvoke(int action_id) override;
  void AccessibleFocus(int action_id) override;

 private:
  ui::Color PaperColor() const;
  // 功能：中栏一行。分组头与笔记行共用结构，key 是稳定键（GroupKey 或笔记 ID）。
  struct Row {
    bool group = false;
    std::string key;
    std::string group_key;
    std::string note_id;
    std::string title;
    std::string summary;
    std::string date_text;
    bool has_thumbnail = false;
    float top = 0.0f;     // 相对列表内容原点，未含滚动偏移
    float height = 0.0f;
  };

  void BuildDocuments();
  void BuildRows();
  void BuildSnapshot();
  void DrawRail(ui::Canvas& canvas);
  void DrawList(ui::Canvas& canvas);
  void DrawContent(ui::Canvas& canvas);
  void DrawTopBand(ui::Canvas& canvas);
  void DrawRowThumbnail(ui::Canvas& canvas, const ui::RectF& row,
                        const ui::RectF& thumb);

  bool LoadDocument(const std::string& id);
  void ClearDocument();

  void EnsureEdits();
  void DestroyEdits();
  void SyncEdits();
  void LayoutEdits();
  void ApplyEditFonts();
  void ApplyEditColors();
  bool ImeComposing() const;
  std::string ReadEdit(HWND edit) const;
  void SetEditText(HWND edit, const std::string& text);
  void OnEditChanged(HWND source);

  void FocusColumn(Column column);
  void Activate(const std::string& element_id);
  void ActivateFormat(content::NoteBlockType type);
  void DeleteCurrentNote();
  void RestoreTrashEntry(const std::string& trash_id);
  void PurgeTrashEntry(const std::string& trash_id);
  void CopyCurrentText();
  void ShowMoreMenu(const ui::RectF& anchor);
  void ShowShareMenu(const ui::RectF& anchor);
  void KeepConflictCopy();
  void RetrySave();
  void SelectRow(int delta);
  void EnsureSelectionVisible();
  void AfterDeleteSelection(const std::string& deleted_id);
  void RefreshSelection();

  int SelectedRowIndex() const;
  bool TrashFolder() const { return folder_ == Folder::kTrash; }
  bool Narrow() const;
  bool EditingAvailable() const;
  std::string CurrentPlainText() const;
  std::string CurrentTitleText() const;

  void SetStatus(const std::wstring& text, bool error);
  const wchar_t* Text(const wchar_t* zh, const wchar_t* en) const;
  std::wstring FormatUpdated(int64_t updated_at) const;
  std::wstring FormatDeleted(int64_t deleted_at) const;
  int ToPx(float dip) const;

  content::Store* store_ = nullptr;
  config::UserSettings* settings_ = nullptr;
  std::function<void(const std::string&)> on_note_changed_;
  std::function<void(const std::string&)> on_note_open_;

  ui::WorkspaceTokens workspace_tokens_;
  ui::ThemePreference preference_ = ui::ThemePreference::kSystem;
  std::string accent_;
  calendar::WeekStart week_start_ = calendar::WeekStart::kMonday;
  i18n::Locale locale_ = i18n::Locale::kZhCN;

  ui::WorkspaceLayout layout_;
  ui::LayoutSnapshot snapshot_;
  mutable ui::SnapshotActionIndex action_index_;
  uint64_t layout_generation_ = 0;
  std::map<std::string, content::NoteDocument> documents_;
  std::vector<Row> rows_;

  content::NoteDocument document_;
  std::string note_id_;
  uint64_t revision_ = 0;
  std::string trash_id_;
  std::string folder_id_;
  Folder folder_ = Folder::kAll;
  Column column_ = Column::kList;
  std::string search_;
  std::string hover_id_;
  std::string press_id_;
  uint64_t last_row_click_ms_ = 0;
  std::string last_row_click_id_;
  bool dirty_ = false;
  bool creating_ = false;
  bool conflict_ = false;
  bool read_only_ = false;
  std::string read_only_reason_;
  std::wstring status_;
  bool status_error_ = false;
  bool search_open_ = false;

  // 三栏各自独立的滚动偏移与上限；正文滚动只在只读块预览中使用，原生 EDIT 自己管理
  // 可编辑正文的滚动和光标。
  float rail_scroll_ = 0.0f;
  float rail_max_ = 0.0f;
  float list_scroll_ = 0.0f;
  float list_max_ = 0.0f;
  float content_scroll_ = 0.0f;
  float content_max_ = 0.0f;

  float list_width_ = 0.0f;
  ui_standard::SidebarMotion slide_;
  bool rail_collapsed_ = false;
  bool group_dates_ = true, sort_title_ = false;
  bool single_ = false;
  std::filesystem::path design_path_;
  void OpenSingle();
  void RichTool(int index, ui::RectF anchor);
  bool dragging_separator_ = false;
  uint64_t last_separator_click_ms_ = 0;

  ui::RectF rail_view_;
  ui::RectF list_view_;
  ui::RectF content_header_;
  ui::RectF title_area_;
  ui::RectF body_area_;

  HWND title_edit_ = nullptr;
  HWND body_edit_ = nullptr;
  HWND search_edit_ = nullptr;
  HFONT title_font_ = nullptr;
  HFONT body_font_ = nullptr;
  HBRUSH edit_brush_ = nullptr;
  COLORREF edit_background_{};
  COLORREF edit_text_color_{};
  bool loading_ = false;
};

}  // namespace dw::app
