#pragma once

#include <windows.h>

#include <functional>
#include <string>

#include "content/content_store.h"

namespace dw::app {

// Native note editor. The desktop note widget stays a lightweight painted
// surface; editing happens in this ordinary top-level window so the system EDIT
// control provides IME, selection, clipboard, undo/redo, keyboard and scrolling
// semantics. Autosave is debounced and never treats an uncommitted IME
// composition string as final text.
class NoteEditor {
 public:
  NoteEditor() = default;
  ~NoteEditor();
  NoteEditor(const NoteEditor&) = delete;
  NoteEditor& operator=(const NoteEditor&) = delete;

  bool Show(HWND owner, content::Store* store, const std::string& note_id, bool read_only,
            std::function<void(const std::string&)> on_changed,
            std::function<void(const std::string&)> on_closed, std::string* error);
  void Close();
  void Refresh();
  // 功能：保存当前未提交草稿；失败时保留编辑态并返回 false。
  bool CommitPending() { return !dirty_ || Commit(true); }
  bool open() const { return hwnd_ != nullptr; }
  const std::string& note_id() const { return note_id_; }

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  bool LoadNote(std::string* error);
  void Layout();
  void ApplyFonts();
  void ScheduleAutosave();
  bool Commit(bool explicit_save);
  bool ImeComposing() const;
  void SetStatus(const std::wstring& text);
  std::wstring ReadText(HWND control) const;
  std::string ReadUtf8(HWND control) const;
  int Scale(int value) const;

  HWND hwnd_ = nullptr;
  HWND owner_ = nullptr;
  HWND title_label_ = nullptr;
  HWND title_edit_ = nullptr;
  HWND body_label_ = nullptr;
  HWND body_edit_ = nullptr;
  HWND status_ = nullptr;
  HWND save_button_ = nullptr;
  HWND close_button_ = nullptr;
  HFONT font_ = nullptr;
  HFONT title_font_ = nullptr;
  UINT dpi_ = 96;
  content::Store* store_ = nullptr;
  std::string note_id_;
  uint64_t revision_ = 0;
  bool read_only_ = false;
  bool dirty_ = false;
  bool loading_ = false;
  bool closing_ = false;
  std::function<void(const std::string&)> on_changed_;
  std::function<void(const std::string&)> on_closed_;
};

}  // namespace dw::app
