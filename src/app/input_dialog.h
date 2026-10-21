#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace dw::app {

struct InputField {
  std::wstring label;
  std::wstring value;
  bool multiline = false;
  // When non-empty, the field is a drop-down list instead of an edit control.
  std::vector<std::wstring> choices;
};

// Small native modal form used for explicit actions such as rename, new list or
// new todo. It uses ordinary EDIT controls so IME, clipboard and keyboard work.
// The desktop and management center never require hand-editing JSON.
bool ShowInputDialog(HWND owner, const std::wstring& title, std::vector<InputField>* fields);

}  // namespace dw::app
