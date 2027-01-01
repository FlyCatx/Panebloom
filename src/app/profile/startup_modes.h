// 用户主动选择的登录方式。仅在设置窗口的 UI 线程调用，失败由调用者恢复原方式。
#pragma once
#include "common/strings.h"
#include "app/profile/autostart.h"
#include <shellapi.h>
#include <windows.h>

#include <filesystem>
#include <sddl.h>
#include <shlobj.h>
#include <string>
#include <taskschd.h>
#include <vector>
#include <wrl/client.h>
#pragma comment(lib, "taskschd.lib")
#pragma comment(lib, "oleaut32.lib")

namespace dw::app::startup {
struct ScopedBstr {
  BSTR value;
  explicit ScopedBstr(const std::wstring &s)
      : value(SysAllocString(s.c_str())) {}
  ~ScopedBstr() { SysFreeString(value); }
  operator BSTR() const { return value; }
};
inline std::wstring AccountSid() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    return {};
  DWORD bytes = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
  std::vector<BYTE> info(bytes);
  LPWSTR sid = nullptr;
  if (GetTokenInformation(token, TokenUser, info.data(), bytes, &bytes))
    ConvertSidToStringSidW(
        reinterpret_cast<TOKEN_USER *>(info.data())->User.Sid, &sid);
  CloseHandle(token);
  std::wstring result = sid ? sid : L"";
  LocalFree(sid);
  return result;
}
// 注册当前用户的交互式登录触发器，无账号密码和权限提升。
inline HRESULT LoginTask(const std::filesystem::path &exe,
                         const std::wstring &sid, bool enable,bool* inspect=nullptr,bool* exists=nullptr,bool* legacy=nullptr) {
  using Microsoft::WRL::ComPtr;
  ComPtr<ITaskService> scheduler;
  ComPtr<ITaskFolder> folder;
  ComPtr<IRegisteredTask> task;
  HRESULT hr = CoCreateInstance(CLSID_TaskScheduler, nullptr,
                                CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&scheduler));
  VARIANT empty{};
  if (FAILED(hr) ||
      FAILED(hr = scheduler->Connect(empty, empty, empty, empty)) ||
      FAILED(hr = scheduler->GetFolder(ScopedBstr(L"\\"), &folder)))
    return hr;
  ScopedBstr name(L"PaneBloom-"+sid+L"-"+profile::Id(exe.parent_path()));
  if(inspect)*inspect=false;
  if(exists)*exists=false;
  hr=folder->GetTask(name,&task);
  if(SUCCEEDED(hr)){
    ComPtr<ITaskDefinition> def;
    ComPtr<IActionCollection> actions;
    ComPtr<IAction> action;
    ComPtr<IExecAction> launch;
    LONG count=0;
    if(FAILED(task->get_Definition(&def)) || FAILED(def->get_Actions(&actions)) ||
       FAILED(actions->get_Count(&count)) || count!=1 || FAILED(actions->get_Item(1,&action)) ||
       FAILED(action.As(&launch)))return E_ACCESSDENIED;
    BSTR target=nullptr;
    hr=launch->get_Path(&target);
    bool ours=SUCCEEDED(hr)&&target&&(!_wcsicmp(target,exe.c_str())||
        !_wcsicmp(target,PreviousHost(exe).c_str()));
    if(legacy)*legacy=ours&&_wcsicmp(target,exe.c_str())!=0;
    SysFreeString(target);
    if(!ours)return E_ACCESSDENIED;
    if(exists)*exists=true;
    if(inspect){
      VARIANT_BOOL on=VARIANT_FALSE;
      hr=task->get_Enabled(&on);
      *inspect=SUCCEEDED(hr)&&on==VARIANT_TRUE;
      return hr;
    }
    task.Reset();
  }else if(hr!=HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))return hr;
  else if(inspect||!enable)return S_OK;
  if (!enable) {
    hr = folder->DeleteTask(name, 0);
    return hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? S_OK : hr;
  }
  std::wstring command;
  for (auto c : exe.wstring())
    if (c == '&')
      command += L"&amp;";
    else
      command += c;
  ScopedBstr xml(
      L"<Task version=\"1.2\" "
      L"xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">"
      L"<Triggers><LogonTrigger><UserId>" +
      sid +
      L"</UserId></LogonTrigger></Triggers>"
      L"<Principals><Principal id=\"User\"><UserId>" +
      sid +
      L"</UserId><LogonType>InteractiveToken</"
      L"LogonType><RunLevel>LeastPrivilege</RunLevel></Principal></Principals>"
      L"<Settings><MultipleInstancesPolicy>IgnoreNew</"
      L"MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</"
      L"DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</"
      L"StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit></"
      L"Settings>"
      L"<Actions Context=\"User\"><Exec><Command>" +
      command + L"</Command><Arguments>--autostart</Arguments></Exec></Actions></Task>");
  ScopedBstr user(sid);
  VARIANT who{};
  who.vt = VT_BSTR;
  who.bstrVal = user;
  return folder->RegisterTask(name, xml, TASK_CREATE_OR_UPDATE, who, empty,
                              TASK_LOGON_INTERACTIVE_TOKEN, empty, &task);
}
// 登录助手只在用户选择服务方式时单独申请管理员权限。
enum class ServiceState { Absent,Disabled,Enabled,Unknown };
// 核实服务启动类型及其指向的桌面程序，避免把同名服务当成自己的。
inline ServiceState InspectService(const std::filesystem::path& exe,const std::wstring& sid){
  auto scm=OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT);
  if(!scm)return ServiceState::Unknown;
  auto name=L"PaneBloom-"+sid+L"-"+profile::Id(exe.parent_path());
  auto svc=OpenServiceW(scm,name.c_str(),SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS);
  auto state=ServiceState::Unknown;
  if(!svc){
    if(GetLastError()==ERROR_SERVICE_DOES_NOT_EXIST)state=ServiceState::Absent;
  }else{
    DWORD bytes=0;
    std::vector<BYTE> buffer(8192);
    auto config=reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buffer.data());
    if(QueryServiceConfigW(svc,config,static_cast<DWORD>(buffer.size()),&bytes)){
      int count=0;
      auto args=CommandLineToArgvW(config->lpBinaryPathName,&count);
      if(args&&count==4&&args[1]==sid&&args[2]==name&&(!_wcsicmp(args[3],exe.c_str())||!_wcsicmp(args[3],PreviousHost(exe).c_str())))
      {
        SERVICE_STATUS status{};
        if(QueryServiceStatus(svc,&status))
          state=config->dwStartType==SERVICE_AUTO_START &&
                (status.dwCurrentState==SERVICE_RUNNING||status.dwCurrentState==SERVICE_START_PENDING)
                ?ServiceState::Enabled:ServiceState::Disabled;
      }
      if(args)LocalFree(args);
    }
    CloseServiceHandle(svc);
  }
  CloseServiceHandle(scm);
  return state;
}
inline bool LoginService(const std::filesystem::path& exe,const std::wstring& sid,bool enable,std::string* error){
  auto helper=exe.parent_path()/L"panebloom_login.exe";
  auto state=InspectService(exe,sid);
  if(state==ServiceState::Unknown){*error=i18n::T(i18n::S::kStartupDenied);return false;}
  if(enable && state==ServiceState::Disabled && !LoginService(exe,sid,false,error))return false;
  if(state==(enable?ServiceState::Enabled:ServiceState::Absent))return true;
  SHELLEXECUTEINFOW sh{sizeof(sh)};
  sh.fMask=SEE_MASK_NOCLOSEPROCESS|SEE_MASK_NOASYNC;
  sh.lpVerb=L"runas";sh.lpFile=helper.c_str();
  auto args=std::wstring(enable?L"--install ":L"--remove ")+sid+L" "+profile::Id(exe.parent_path());
  sh.lpParameters=args.c_str();sh.nShow=SW_HIDE;
  DWORD result=ERROR_ACCESS_DENIED;
  if(ShellExecuteExW(&sh)&&sh.hProcess){
    if(WaitForSingleObject(sh.hProcess,30000)==WAIT_OBJECT_0)GetExitCodeProcess(sh.hProcess,&result);
    CloseHandle(sh.hProcess);
  }else result=GetLastError();
  if(result==0){
    for(int i=0;i<30;++i){
      if(InspectService(exe,sid)==(enable?ServiceState::Enabled:ServiceState::Absent))return true;
      Sleep(50);
    }
    result=ERROR_INVALID_SERVICE_CONTROL;
  }
  *error=std::string(i18n::T(i18n::S::kStartupDenied))+" ("+std::to_string(result)+") "+Win32ErrorText(result);
  return false;
}
inline void Observe(const std::filesystem::path& exe,config::UserSettings& settings){
  auto sid=AccountSid();
  HKEY key=nullptr;
  // 保留已有的开机启动选择，精确匹配同目录旧命令后才迁移。
  const auto previous=PreviousHost(exe);
  if(RegOpenKeyExW(HKEY_CURRENT_USER,kKey,0,KEY_QUERY_VALUE|KEY_SET_VALUE,&key)==ERROR_SUCCESS){
    std::wstring old;
    for(const auto& name:{std::wstring(kName),L"PaneBloom-"+profile::Id(exe.parent_path())})
      if(Inspect(key,previous,&old,name.c_str())==Entry::Current)
        Write(key,Command(exe),name.c_str());
    RegCloseKey(key);
  }
  if(RegOpenKeyExW(HKEY_CURRENT_USER,kKey,0,KEY_QUERY_VALUE,&key)==ERROR_SUCCESS){
    std::wstring value;
    bool own=Inspect(key,exe,&value,RunName(key,exe).c_str())==Entry::Current;
    RegCloseKey(key);
    if(own){settings.autostart=true;settings.startup_method="registry";return;}
  }
  if(InspectService(exe,sid)==ServiceState::Enabled){settings.autostart=true;settings.startup_method="service";return;}
  bool active=false;
  bool legacy=false;
  if(SUCCEEDED(LoginTask(exe,sid,false,&active,nullptr,&legacy))){
    if(active && legacy) LoginTask(exe,sid,true);
    settings.autostart=active;
    if(active)settings.startup_method="task";
  }
}
inline int RemoveStartup(const std::filesystem::path& exe){
  auto sid=AccountSid();
  if(sid.empty())return 1;
  bool active=false,exists=false;
  HRESULT probe=LoginTask(exe,sid,false,&active,&exists);
  bool complete=SUCCEEDED(probe)||probe==HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE);
  std::string error;
  if(!LoginService(exe,sid,false,&error))complete=false;
  if(exists&&FAILED(LoginTask(exe,sid,false)))complete=false;
  HKEY key=nullptr;
  auto rc=RegOpenKeyExW(HKEY_CURRENT_USER,kKey,0,KEY_QUERY_VALUE|KEY_SET_VALUE,&key);
  if(rc==ERROR_FILE_NOT_FOUND)return complete?0:1;
  if(rc!=ERROR_SUCCESS)return 1;
  for(auto& name:{std::wstring(kName),L"PaneBloom-"+profile::Id(exe.parent_path())}){
    std::wstring old;
    if(Inspect(key,exe,&old,name.c_str())==Entry::Current ||
       !_wcsicmp(old.c_str(),Command(PreviousHost(exe)).c_str())){
      rc=Write(key,L"",name.c_str());
      if(rc!=ERROR_SUCCESS)break;
    }
  }
  RegCloseKey(key);
  return complete&&rc==ERROR_SUCCESS?0:1;
}
inline bool Alternative(const std::filesystem::path &exe,
                        const std::string &method, bool enable,
                        std::string *error) {
  auto sid = AccountSid();
  if (sid.empty()) {
    *error = i18n::T(i18n::S::kStartupAccount);
    return false;
  }
  if (method == "service")
    return LoginService(exe, sid, enable, error);
  auto hr = LoginTask(exe, sid, enable);
  if (FAILED(hr))
    *error = std::string(i18n::T(i18n::S::kStartupTaskFail))+" " + Win32ErrorText(HRESULT_CODE(hr));
  if(FAILED(hr))return false;
  bool active=false;
  if(SUCCEEDED(LoginTask(exe,sid,false,&active))&&active==enable)return true;
  LoginTask(exe,sid,!enable);
  *error=i18n::T(i18n::S::kStartupVerify);
  return false;
}
} // namespace dw::app::startup
