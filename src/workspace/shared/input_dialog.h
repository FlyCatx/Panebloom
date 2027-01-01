// 模态表单、原生输入控件和背景材质。主要接口为 SetSheetPreferences、SetSheetDevice、PickNoteAttachment。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#pragma once

#include <windows.h>
#include <commdlg.h>

#include <string>
#include <vector>

namespace dw::gfx { class RenderDevice; class WallpaperBackdrop; }
namespace dw::app {
void RequestSheetFrame(HWND hwnd);
void SetSheetPreferences(const std::string& material,bool light);
void SetSheetDevice(gfx::RenderDevice* device, gfx::WallpaperBackdrop* wallpaper=nullptr);

struct InputField {
  std::wstring label;
  std::wstring value;
  bool multiline = false;
  // When non-empty, the field is a drop-down list instead of an edit control.
  std::vector<std::wstring> choices;
  bool password=false;
};

// Small native modal form used for explicit actions such as rename, new list or
// new todo. It uses ordinary EDIT controls so IME, clipboard and keyboard work.
// The desktop and management center never require hand-editing JSON.
bool PickNoteAttachment(HWND owner, bool media, std::wstring* selected);
bool PickFile(OPENFILENAMEW* request, bool save, bool folder=false);
bool HandleUtilityFrame(HWND hwnd,UINT message,WPARAM wp,LPARAM lp,LRESULT* result);
int PickItem(HWND owner, const std::wstring& title, const std::vector<std::wstring>& options);
int ShowAlert(HWND owner, const wchar_t* message, const wchar_t* title, UINT flags,bool savePrompt=false);
// 新建浮窗及编辑卡片；切换类型返回 IDRETRY，原内容保留在字段中。
int AgendaSheet(HWND owner, std::vector<InputField>* fields, bool reminder, bool quick, bool creating, RECT* anchor=nullptr);
using FormValidation=std::wstring (*)(const std::vector<InputField>&);
bool ShowInputDialog(HWND owner, const std::wstring& title, std::vector<InputField>* fields,
                     FormValidation validate=nullptr);

}  // namespace dw::app
