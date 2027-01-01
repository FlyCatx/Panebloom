// 保持旧版 Run 值名。路径不存在时也能识别已删除的旧发行目录。
#pragma once
#include <windows.h>
#include <filesystem>
#include "config/settings.h"
#include "app/profile/profile_paths.h"
#include "common/strings.h"
#include "i18n/localization.h"

namespace dw::app::startup {
inline constexpr wchar_t kKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr wchar_t kName[] = L"DesktopWidget";
enum class Entry { Missing, Current, Legacy, Unknown };

inline std::wstring Command(const std::filesystem::path& exe) {
  return L"\"" + exe.wstring() + L"\"";
}

inline Entry Inspect(HKEY key, const std::filesystem::path& exe, std::wstring* old,const wchar_t* name=kName) {
  old->clear();
  wchar_t value[2048]{};
  DWORD bytes = sizeof(value), type = 0;
  const auto rc = RegQueryValueExW(key, name, nullptr, &type,
                                  reinterpret_cast<BYTE*>(value), &bytes);
  if (rc == ERROR_FILE_NOT_FOUND) return Entry::Missing;
  if (rc != ERROR_SUCCESS || type != REG_SZ || bytes < 4 || bytes % sizeof(wchar_t) ||
      value[bytes / sizeof(wchar_t) - 1] || (wcslen(value)+1)*sizeof(wchar_t) != bytes)
    return Entry::Unknown;
  *old = value;
  if (!_wcsicmp(value, Command(exe).c_str())) return Entry::Current;
  if (old->front() != L'"' || old->back() != L'"' || old->find(L'"',1) != old->size()-1)
    return Entry::Unknown;
  const std::filesystem::path path(old->substr(1,old->size()-2));
  if (!path.is_absolute() || _wcsicmp(path.filename().c_str(), L"desktop_widget.exe"))
    return Entry::Unknown;
  const auto dir = path.parent_path().filename().wstring();
  if(dir==L"PaneBloom-1.0.0-build010"||dir==L"PaneBloom-1.0.0-build011")return Entry::Legacy;
  const std::wstring prefix = L"DesktopWidget-1.0.0-build00";
  if (dir.size() == prefix.size()+1 && !_wcsnicmp(dir.c_str(),prefix.c_str(),prefix.size()) &&
      dir.back() >= L'1' && dir.back() <= L'9') return Entry::Legacy;
  return Entry::Unknown;
}

// 只接受当前安装目录升级前的主程序，其他实例仍由其自身维护。
inline std::filesystem::path PreviousHost(const std::filesystem::path& exe) {
  return exe.parent_path()/L"desktop_widget.exe";
}
inline LSTATUS Write(HKEY key, const std::wstring& command,const wchar_t* name=kName) {
  if (command.empty()) {
    const auto rc = RegDeleteValueW(key, name);
    return rc == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : rc;
  }
  return RegSetValueExW(key,name,0,REG_SZ,reinterpret_cast<const BYTE*>(command.c_str()),
                        static_cast<DWORD>((command.size()+1)*sizeof(wchar_t)));
}

// 只接管路径与此实例完全匹配的旧值。
inline std::wstring RunName(HKEY key,const std::filesystem::path& exe){
  std::wstring old;
  if(Inspect(key,exe,&old)==Entry::Current)return kName;
  return L"PaneBloom-"+profile::Id(exe.parent_path());
}
inline bool Apply(HKEY key, const std::filesystem::path& exe, config::UserSettings& settings,
                  bool enabled, std::string* error,const wchar_t* name=kName) {
  std::wstring old;
  if (Inspect(key,exe,&old,name) == Entry::Unknown) {
    if (error) *error = i18n::T(i18n::S::kRunConflict);
    return false;
  }
  const auto next = enabled ? Command(exe) : std::wstring{};
  const auto rc = Write(key,next,name);
  if (rc != ERROR_SUCCESS) {
    if (error) *error = Win32ErrorText(static_cast<unsigned long>(rc));
    return false;
  }
  const bool previous = settings.autostart;
  settings.autostart = enabled;
  std::wstring actual;
  if (Inspect(key,exe,&actual,name)==(enabled?Entry::Current:Entry::Missing)){
    if(settings.Save(error))return true;
  }else if(error)*error=i18n::T(i18n::S::kStartupVerify);
  settings.autostart = previous;
  std::wstring observed;
  const auto entry = Inspect(key,exe,&observed,name);
  if ((entry == Entry::Unknown || observed != next || Write(key,old,name) != ERROR_SUCCESS) && error)
    *error += std::string(" ") + i18n::T(i18n::S::kRunRollback);
  return false;
}
}  // namespace dw::app::startup
