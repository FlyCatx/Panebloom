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

// 只向本安装目录的消息窗口请求正常退出。持有进程句柄等待实际释放文件，
// 用户取消保存、窗口无响应或退出超时都中止卸载，不强制终止进程。
bool CloseInstalledHosts(const std::filesystem::path& exe) {
  const auto legacy = dw::app::startup::PreviousHost(exe);
  HWND host = nullptr;
  const auto deadline = GetTickCount64() + 75000;
  while ((host = FindWindowExW(HWND_MESSAGE, host, dw::app::kMessageClass, nullptr)) != nullptr) {
    if (GetTickCount64() >= deadline) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(host, &pid);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!process) continue;
    wchar_t path[32768];
    DWORD length = ARRAYSIZE(path);
    bool closed = true;
    if (QueryFullProcessImageNameW(process, 0, path, &length) &&
        (!_wcsicmp(path, exe.c_str()) || !_wcsicmp(path, legacy.c_str()))) {
      DWORD_PTR accepted = 0;
      closed = SendMessageTimeoutW(host, dw::app::kPrepareUninstall, 0, 0,
                                    SMTO_BLOCK, 60000, &accepted) && accepted &&
               WaitForSingleObject(process, 15000) == WAIT_OBJECT_0;
      host = nullptr;
    }
    CloseHandle(process);
    if (!closed) return false;
  }
  return true;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return 2;
  const bool uninstall = argc == 2 && !wcscmp(argv[1], L"--prepare-uninstall");
  if (uninstall || (argc == 2 && !wcscmp(argv[1], L"--remove-startup"))) {
    LocalFree(argv);
    const auto exe = dw::path::ExecutablePath();
    if (uninstall && !CloseInstalledHosts(exe)) return 2;
    const auto com=OleInitialize(nullptr);
    int rc=dw::app::startup::RemoveStartup(exe);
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
