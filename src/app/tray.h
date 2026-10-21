#pragma once

#include <windows.h>
#include <shellapi.h>

#include <functional>
#include <string>

namespace dw::app {

enum class TrayCommand {
  kNone,
  kOpenManager,
  kReloadConfig,
  kToggleEditMode,
  kResetPlugins,
  kOpenConfig,
  kCopyDiagnostics,
  kToggleClickThrough,
  kShowAll,
  kHideAll,
  kFindOffscreen,
  kAbout,
  kExit,
};

class TrayIcon {
 public:
  TrayIcon() = default;
  ~TrayIcon();
  TrayIcon(const TrayIcon&) = delete;
  TrayIcon& operator=(const TrayIcon&) = delete;

  bool Create(HWND owner, std::function<void(TrayCommand)> callback, std::string* error);
  void Destroy();
  void ShowMenu(POINT screen_point);
  void UpdateTooltip(const std::wstring& tooltip);
  void SetEditMode(bool enabled) { edit_mode_ = enabled; }
  void SetClickThroughSuspended(bool suspended) { click_through_suspended_ = suspended; }

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);

  HWND hwnd_ = nullptr;
  HICON icon_ = nullptr;
  bool added_ = false;
  std::function<void(TrayCommand)> callback_;
  std::wstring tooltip_ = L"Desktop Widget";
  bool edit_mode_ = false;
  bool click_through_suspended_ = false;
};

}  // namespace dw::app
