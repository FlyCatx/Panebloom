// Windows 程序入口。wWinMain 解析启动参数并在主线程管理应用实例。
#include <windows.h>
#include <shellapi.h>

#include <string>

#include "app/app.h"
#include "app/profile/startup_modes.h"
#include "common/path.h"
#include "common/strings.h"

namespace {

bool HasOption(int argc, wchar_t** argv, const wchar_t* option) {
  for (int i = 1; i < argc; ++i) {
    if (std::wstring(argv[i]) == option) return true;
  }
  return false;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return 2;
  if(argc==2 && !wcscmp(argv[1],L"--remove-startup")){
    LocalFree(argv);
    const auto com=OleInitialize(nullptr);
    int rc=dw::app::startup::RemoveStartup(dw::path::ExecutablePath());
    if(SUCCEEDED(com))OleUninitialize();
    return rc;
  }
  dw::app::AppOptions options;
  std::string error;
  const bool parsed = dw::app::ParseCommandLine(argc, argv, &options, &error);
  if (!parsed) {
    for (int i = 1; i < argc; ++i) {
      const std::wstring arg = argv[i];
      if (arg == L"--help" || arg == L"-h" || arg == L"--version") {
        LocalFree(argv);
        return 0;
      }
    }
    if (!error.empty()) {
      dw::app::WriteStdout("error: " + error + "\n");
    }
    LocalFree(argv);
    return 2;
  }
  LocalFree(argv);
  if (options.validate_only) return dw::app::RunValidate(options);
  if (options.list_capabilities) return dw::app::RunListCapabilities(options);
  return dw::app::RunApp(instance, options);
}
