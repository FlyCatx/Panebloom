#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>

#include "content/content_store.h"

namespace dw::app {

// 原位便签草稿。窗口因显示器切换或 Explorer 重建而销毁时由宿主保留，
// 重建同一组件后可以继续编辑；保存或明确取消后清除。
struct InlineNoteDraft {
  std::string title;
  std::string body;
  bool dirty = false;
  uint64_t revision = 0;
};

// 功能：在桌面组件内部承载便签标题和正文的原生编辑会话。
// 结构：一个 WS_CHILD 宿主窗口加 EDIT 子窗口和两个按钮；宿主是组件窗口的
// 子窗口，因此随组件移动、裁切、隐藏和销毁，不会漂到屏幕绝对坐标。
// 线程：只允许创建组件的 UI 线程调用；EDIT 保留系统 IME、选择、撤销和剪贴板。
class InlineNoteEditor {
 public:
  InlineNoteEditor() = default;
  ~InlineNoteEditor();
  InlineNoteEditor(const InlineNoteEditor&) = delete;
  InlineNoteEditor& operator=(const InlineNoteEditor&) = delete;

  // 功能：在组件内容区开始编辑。note_id 必须已存在；缺失或读取失败时不
  // 创建空会话，返回 false 并写入 error。draft 非空时恢复保留的草稿。
  bool Begin(HWND widget_window, const std::string& widget_id, content::Store* store,
             const std::string& note_id, bool read_only, const InlineNoteDraft* draft,
             std::function<void()> on_changed, std::function<void()> on_closed,
             std::function<void(const std::string&, const InlineNoteDraft&)> on_retained,
             std::string* error);
  // 功能：保存未提交草稿并结束会话；保存失败保持编辑态并返回 false。
  bool CommitPending();
  // 功能：放弃草稿并关闭；有未保存内容时要求明确确认。
  void Cancel();
  // 功能：组件窗口销毁时立即结束，不弹确认，保留草稿给宿主。
  void DetachForWindowDestroy();
  bool active() const { return host_ != nullptr; }
  HWND host_window() const { return host_; }
  bool dirty() const { return dirty_; }
  const std::string& widget_id() const { return widget_id_; }
  const std::string& note_id() const { return note_id_; }
  // 功能：把当前文本写入 draft；无编辑会话时返回 false。
  bool SnapshotDraft(InlineNoteDraft* draft) const;

 private:
  static LRESULT CALLBACK HostProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  static LRESULT CALLBACK EditProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
                                   UINT_PTR subclass_id, DWORD_PTR ref_data);
  LRESULT HandleHost(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  void CreateControls();
  void Layout();
  void ApplyFonts();
  void ApplyColors();
  void UpdateStatus(const std::wstring& text, bool error);
  void MarkDirty();
  bool ReadOnly() const { return read_only_; }
  bool Save();
  void Close(bool keep_draft);
  bool ImeComposing() const;
  std::wstring ReadText(HWND edit) const;
  int Scale(int value) const;

  HWND parent_ = nullptr;
  HWND host_ = nullptr;
  HWND title_edit_ = nullptr;
  HWND body_edit_ = nullptr;
  HWND save_button_ = nullptr;
  HWND cancel_button_ = nullptr;
  HFONT font_ = nullptr;
  HFONT title_font_ = nullptr;
  HBRUSH background_brush_ = nullptr;
  HBRUSH edit_brush_ = nullptr;
  UINT dpi_ = 96;
  content::Store* store_ = nullptr;
  std::string widget_id_;
  std::string note_id_;
  uint64_t revision_ = 0;
  std::wstring status_;
  bool status_error_ = false;
  bool read_only_ = false;
  bool dirty_ = false;
  bool loading_ = false;
  bool closing_ = false;
  bool retain_on_destroy_ = false;
  std::function<void()> on_changed_;
  std::function<void()> on_closed_;
  std::function<void(const std::string&, const InlineNoteDraft&)> on_retained_;
};

}  // namespace dw::app
