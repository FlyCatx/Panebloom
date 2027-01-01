// 托盘图标与菜单命令。主要接口为 Create、Destroy、ShowMenu。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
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
  void SetContextMenuHandler(std::function<void(POINT)> handler) {
    context_menu_ = std::move(handler);
  }
  void UpdateTooltip(const std::wstring& tooltip);
  // 功能：通过托盘气泡提示一次事件；托盘不可用时直接返回 false。
  bool ShowNotification(const std::wstring& title, const std::wstring& body);
  void SetEditMode(bool enabled) { edit_mode_ = enabled; }

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);

  bool Install();
  UINT taskbar_created_ = 0;
  int retries_ = 0;
  HWND owner_ = nullptr;
  HWND hwnd_ = nullptr;
  HICON icon_ = nullptr;
  bool added_ = false;
  std::function<void(TrayCommand)> callback_;
  std::function<void(POINT)> context_menu_;
  std::wstring tooltip_ = L"PaneBloom";
  bool edit_mode_ = false;
};

}  // namespace dw::app
