#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "app/management_host.h"

namespace dw::app {

// Native Win32 management center. Navigation follows the product spec:
// My desktop / Add widgets / Appearance and layout / Extensions / Settings /
// About and diagnostics. The window is a view over the host's single-writer
// configuration and content services; it never writes files itself.
class ManagementWindow {
 public:
  ManagementWindow() = default;
  ~ManagementWindow();
  ManagementWindow(const ManagementWindow&) = delete;
  ManagementWindow& operator=(const ManagementWindow&) = delete;

  bool Show(HWND owner, ManagementHost* host, int page, std::string* error);
  void Close();
  void OnContentChanged();
  void OnConfigChanged();
  void OnLanguageChanged();
  bool visible() const;
  HWND hwnd() const { return hwnd_; }

 private:
  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

  void Layout();
  void Rebuild();
  void RebuildNav();
  void RebuildPage();
  void DestroyPageControls();
  void BuildDesktopPage();
  void BuildAddPage();
  void BuildAppearancePage();
  void BuildExtensionsPage();
  void BuildSettingsPage();
  void BuildAboutPage();
  void PopulatePropertyControls(int widget_index);
  void ShowPropertyGroup(int group);
  void ApplyProperties();
  void RefreshWidgetListSelection();
  void SetStatus(const std::wstring& text);
  void SetStatusError(const std::string& error);
  HWND AddPageControl(HWND control, int group);
  HWND AddStatic(const std::wstring& text, int x, int y, int width, int height, int id,
                 DWORD extra_style = 0, int group = -1);
  HWND AddButton(const std::wstring& text, int x, int y, int width, int height, int id,
                 int group = -1);
  HWND AddEdit(const std::wstring& text, int x, int y, int width, int height, int id,
               DWORD style = ES_AUTOHSCROLL, int group = -1);
  HWND AddCombo(int x, int y, int width, int height, int id, int group = -1);
  HWND AddCheck(const std::wstring& text, int x, int y, int width, int height, int id,
                int group = -1);
  HWND AddRadio(const std::wstring& text, int x, int y, int width, int height, int id, int group);
  HWND AddListView(int x, int y, int width, int height, int id);
  void AddEditLabel(const std::wstring& label, HWND edit, int x, int y, int group);
  void SetControlFont(HWND control);
  int Scale(int value) const;
  std::wstring DisplayName(const config::Widget& widget) const;
  std::wstring TypeLabel(config::WidgetType type) const;
  bool ReadNumberField(int id, double* value, std::string* error) const;
  std::wstring ReadWide(int id) const;
  std::string ReadUtf8(int id) const;
  int SelectedWidgetIndex() const;
  std::string SelectedWidgetId() const;
  void SetComboSelectionByData(HWND combo, int data);
  int ComboSelectedData(HWND combo) const;
  void FillMonitorCombo(HWND combo, const std::string& selected);
  void FillListCombo(HWND combo, const std::string& selected);
  void ApplyWidgetVisibility(bool visible);
  void DeleteSelectedWidget();
  void DuplicateSelectedWidget();
  void RenameSelectedWidget();
  void AddTodoList();
  void RenameTodoList();
  void DeleteTodoList();

  HWND hwnd_ = nullptr;
  HWND owner_ = nullptr;
  ManagementHost* host_ = nullptr;
  HFONT font_ = nullptr;
  HFONT title_font_ = nullptr;
  UINT dpi_ = 96;
  int page_ = 0;
  int property_tab_ = 0;
  std::string selected_widget_id_;
  std::vector<std::string> list_ids_;
  std::vector<std::string> todo_list_ids_;
  std::vector<std::string> trash_ids_;
  std::vector<HWND> page_controls_;
  std::vector<HWND> groups_[5];
  HWND nav_ = nullptr;
  HWND status_ = nullptr;
  HWND tab_ = nullptr;
  HWND name_edit_ = nullptr;
  HWND widget_list_ = nullptr;
  bool rebuilding_ = false;
};

}  // namespace dw::app
