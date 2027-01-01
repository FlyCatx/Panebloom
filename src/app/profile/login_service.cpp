// 独立登录服务。仅匹配安装时指定的 SID，桌面程序以交互用户身份运行。
#include <windows.h>

#include <filesystem>
#include <shlobj.h>
#pragma comment(lib,"shell32.lib")
#pragma comment(lib,"ole32.lib")
#include <sddl.h>
#include <string>
#include <userenv.h>
#include <vector>
#include <wtsapi32.h>
namespace {
std::wstring account, name;
std::filesystem::path target;
SERVICE_STATUS_HANDLE status_handle{};
HANDLE stop_event = nullptr;
void State(DWORD state) {
  SERVICE_STATUS status{};
  status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  status.dwCurrentState = state;
  if (state == SERVICE_RUNNING)
    status.dwControlsAccepted =
        SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SESSIONCHANGE;
  SetServiceStatus(status_handle, &status);
}
// 登录事件不接受外部命令行；只启动同一安装目录中的固定文件。
void Launch(DWORD session) {
  HANDLE token = nullptr;
  if (!session || !WTSQueryUserToken(session, &token))
    return;
  DWORD n = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &n);
  std::vector<BYTE> buf(n);
  LPWSTR sid = nullptr;
  if (GetTokenInformation(token, TokenUser, buf.data(), n, &n) &&
      ConvertSidToStringSidW(
          reinterpret_cast<TOKEN_USER *>(buf.data())->User.Sid, &sid) &&
      account == sid) {
    auto exe=target;
    auto dir=exe.parent_path();
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    wchar_t desktop[] = L"winsta0\\default";
    si.lpDesktop = desktop;
    PROCESS_INFORMATION pi{};
    LPVOID environment = nullptr;
    if (CreateEnvironmentBlock(&environment, token, FALSE)) {
      auto cmd = L"\"" + exe.wstring() + L"\" --autostart";
      if (CreateProcessAsUserW(token, exe.c_str(), cmd.data(), nullptr, nullptr,
                               FALSE, CREATE_UNICODE_ENVIRONMENT, environment,
                               dir.c_str(), &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
      }
      DestroyEnvironmentBlock(environment);
    }
  }
  LocalFree(sid);
  CloseHandle(token);
}
DWORD WINAPI Control(DWORD type, DWORD event, LPVOID data, LPVOID) {
  if (type == SERVICE_CONTROL_STOP) {
    State(SERVICE_STOP_PENDING);
    SetEvent(stop_event);
  }
  if (type == SERVICE_CONTROL_SESSIONCHANGE && event == WTS_SESSION_LOGON &&
      data)
    Launch(static_cast<WTSSESSION_NOTIFICATION *>(data)->dwSessionId);
  return NO_ERROR;
}
void WINAPI Run(DWORD argc, LPWSTR *argv) {
  status_handle = RegisterServiceCtrlHandlerExW(name.c_str(), Control, nullptr);
  if (!status_handle)
    return;
  stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!stop_event) {
    State(SERVICE_STOPPED);
    return;
  }
  State(SERVICE_RUNNING);
  WTS_SESSION_INFOW *sessions = nullptr;
  DWORD count = 0;
  // 手动启用时宿主正在运行，避免重复启动并回写旧设置。
  if (!(argc==2 && !wcscmp(argv[1],L"configure")) &&
      WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &sessions,
                            &count)) {
    for (DWORD i = 0; i < count; i++)
      if (sessions[i].State == WTSActive)
        Launch(sessions[i].SessionId);
    WTSFreeMemory(sessions);
  }
  WaitForSingleObject(stop_event, INFINITE);
  State(SERVICE_STOPPED);
  CloseHandle(stop_event);
}
} // namespace
// 服务程序的唯一来源是用户授权的当前助手映像。程序文件由系统目录继承访问权限。
static DWORD Configure(bool install) {
  namespace fs=std::filesystem;
  PWSTR root=nullptr;
  if(FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles,0,nullptr,&root)))return ERROR_PATH_NOT_FOUND;
  auto helper=fs::path(root)/(name+L"-login.exe");
  CoTaskMemFree(root);
  wchar_t self[32768]{};
  if(!GetModuleFileNameW(nullptr,self,32768))return GetLastError();
  auto exe=fs::path(self).parent_path()/L"panebloom.exe";
  auto command=L"\""+helper.wstring()+L"\" "+account+L" "+name+L" \""+exe.wstring()+L"\"";
  auto scm=OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT|(install?SC_MANAGER_CREATE_SERVICE:0));
  if(!scm)return GetLastError();
  DWORD result=ERROR_SUCCESS;
  if(install){
    // 同名服务存在时绝不替换它的映像。上次停止后进程退出可能迟于服务删除。
    auto existing=OpenServiceW(scm,name.c_str(),SERVICE_QUERY_CONFIG);
    if(existing){CloseServiceHandle(existing);CloseServiceHandle(scm);return ERROR_SERVICE_EXISTS;}
    DWORD probe=GetLastError();
    if(probe!=ERROR_SERVICE_DOES_NOT_EXIST){CloseServiceHandle(scm);return probe;}
    if(GetFileAttributesW(helper.c_str())!=INVALID_FILE_ATTRIBUTES){
      if(GetFileAttributesW(helper.c_str())&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)){
        CloseServiceHandle(scm);return ERROR_INVALID_NAME;
      }
      if(!DeleteFileW(helper.c_str())){auto code=GetLastError();CloseServiceHandle(scm);return code;}
    }
    // 不继承来源 ACL。新文件独占写入，已存在的文件不得被替换。
    auto input=CreateFileW(self,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    if(input==INVALID_HANDLE_VALUE){auto code=GetLastError();CloseServiceHandle(scm);return code;}
    auto output=CreateFileW(helper.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(output==INVALID_HANDLE_VALUE)result=GetLastError();
    else{
      char bytes[16384];
      for(;;){
        DWORD n=0,written=0;
        if(!ReadFile(input,bytes,sizeof(bytes),&n,nullptr)){result=GetLastError();break;}
        if(!n)break;
        if(!WriteFile(output,bytes,n,&written,nullptr)||n!=written){result=ERROR_WRITE_FAULT;break;}
      }
    }
    if(input!=INVALID_HANDLE_VALUE)CloseHandle(input);
    if(output!=INVALID_HANDLE_VALUE)CloseHandle(output);
    if(result==ERROR_SUCCESS){
      auto service=CreateServiceW(scm,name.c_str(),name.c_str(),SERVICE_START|SERVICE_QUERY_STATUS|SERVICE_STOP|DELETE,
        SERVICE_WIN32_OWN_PROCESS,SERVICE_AUTO_START,SERVICE_ERROR_NORMAL,command.c_str(),
        nullptr,nullptr,nullptr,nullptr,nullptr);
      if(!service)result=GetLastError();
      else{
        LPCWSTR args[]={L"configure"};
        if(!StartServiceW(service,1,args))result=GetLastError();
        else{
          SERVICE_STATUS status{};
          for(int i=0;i<150;++i){
            if(!QueryServiceStatus(service,&status)){result=GetLastError();break;}
            if(status.dwCurrentState==SERVICE_RUNNING)break;
            if(status.dwCurrentState==SERVICE_STOPPED){
              result=status.dwWin32ExitCode?status.dwWin32ExitCode:ERROR_SERVICE_NOT_ACTIVE;break;
            }
            Sleep(50);
          }
          if(!result&&status.dwCurrentState!=SERVICE_RUNNING)result=ERROR_SERVICE_REQUEST_TIMEOUT;
        }
        if(result){SERVICE_STATUS status{};ControlService(service,SERVICE_CONTROL_STOP,&status);DeleteService(service);}
        CloseServiceHandle(service);
      }
    }
    if(result&&output!=INVALID_HANDLE_VALUE)DeleteFileW(helper.c_str());
  }else{
    auto svc=OpenServiceW(scm,name.c_str(),SERVICE_STOP|SERVICE_QUERY_STATUS|DELETE);
    if(!svc)result=GetLastError();
    else{
      SERVICE_STATUS status{};
      ControlService(svc,SERVICE_CONTROL_STOP,&status);
      for(int i=0;i<100&&QueryServiceStatus(svc,&status)&&status.dwCurrentState!=SERVICE_STOPPED;++i)Sleep(50);
      if(!DeleteService(svc))result=GetLastError();
      CloseServiceHandle(svc);
      if(!result){
        for(int i=0;i<60;++i){
          if(DeleteFileW(helper.c_str())||GetLastError()==ERROR_FILE_NOT_FOUND)break;
          Sleep(50);
        }
      }
    }
  }
  CloseServiceHandle(scm);
  return result;
}
int wmain(int argc, wchar_t **argv) {
  if(argc!=4)return 2;
  if(!wcscmp(argv[1],L"--install")||!wcscmp(argv[1],L"--remove")){
    account=argv[2];
    std::wstring key=argv[3];
    PSID sid=nullptr;
    if(account.find_first_not_of(L"S-0123456789")!=account.npos||
       !ConvertStringSidToSidW(account.c_str(),&sid))return 2;
    LocalFree(sid);
    if(key.empty()||key.size()>20||key.find_first_not_of(L"0123456789")!=key.npos)return 2;
    name=L"PaneBloom-"+account+L"-"+key;
    return static_cast<int>(Configure(!wcscmp(argv[1],L"--install")));
  }
  account=argv[1];
  name=argv[2];
  target=argv[3];
  if(!target.is_absolute()||target.filename()!=L"panebloom.exe")return 2;
  SERVICE_TABLE_ENTRYW table[] = {{name.data(), Run}, {nullptr, nullptr}};
  return StartServiceCtrlDispatcherW(table) ? 0 : 1;
}
