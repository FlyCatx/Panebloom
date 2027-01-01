#pragma once
// 单一会话工作区。UI 线程拥有子控件、字体和草稿，服务由 App 持有。
#include "ai/ai_service.h"
#include "ui/window.h"
#include <map>
namespace dw::app {
class ChatWindow final : public ui::Window {
 public:
  ~ChatWindow() override;
  bool Show(HWND, ai::Service*, const std::string&, ui::ThemePreference, const std::string&,
            std::string*);
  void Refresh();
  bool valid() const { return hwnd() != nullptr; }

 private:
  void OnLocaleChanged() override {
    if (input_) RefreshTranscript(true);
  }
  void OnMouseMove(float, float y, bool down) override;
  void OnMouseUp(float, float, int) override;
  void ScrollTo(float y);
  void HistoryMenu(POINT point);
  void ChangeHistory(const std::string& id, ai::Service::HistoryAction action);
  void OnResize() override;
  void OnPaint(ui::Canvas&) override;
  bool OnMouseDown(float, float, int) override;
  void OnMouseWheel(float, float, int) override;
  bool HeaderControl(float x, float y) const override {
    return !preview_.empty() && x >= right_ - 40 && x <= right_ && y <= 50;
  }
  void OnDestroyed() override;
  void OnDpiChanged() override;
  void OnThemeChanged() override;
  LRESULT OnMessage(UINT, WPARAM, LPARAM) override;
  static LRESULT CALLBACK TranscriptProc(HWND, UINT, WPARAM, LPARAM);
  static LRESULT CALLBACK InputProc(HWND, UINT, WPARAM, LPARAM);
  void Switch(const std::string&);
  void Preview();
  void RefreshTranscript(bool);
  void SendCurrent();
  bool ImeComposing() const;
  struct Link {
    ui::RectF rect;
    std::string id;
    std::wstring prompt;
  };
  std::vector<Link> links_;
  std::map<std::string, std::wstring> drafts_;
  float side_ = 0, left_ = 0, right_ = 0, top_ = 0;
  int scroll_ = 0;
  bool trash_ = false, dragging_ = false;
  float grab_ = 0, content_height_ = 0, view_height_ = 0;
  ui::RectF thumb_{}, trash_button_{};
  bool busy_ = false, rich_ = false;
  std::wstring status_;
  std::string conversation_id_, last_transcript_, preview_;
  HWND input_ = nullptr, transcript_ = nullptr;
  WNDPROC old_input_proc_ = nullptr, old_transcript_proc_ = nullptr;
  HFONT font_ = nullptr;
  HBRUSH brush_ = nullptr;
  ai::Service* service_ = nullptr;
};
}  // namespace dw::app
