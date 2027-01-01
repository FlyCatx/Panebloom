// 可选语言包。仅在用户选择安装时联网，后台下载到临时文件并验证摘要。
#pragma once
#include "common/path.h"
#include "ui/menu.h"
#include "workspace/shared/input_dialog.h"
#include "i18n/localization.h"
#include "content/note_assets.h"
#include "common/strings.h"
#include <urlmon.h>
#include <fstream>
#include <thread>
#include <atomic>
#pragma comment(lib,"urlmon.lib")
namespace dw::app::packs {
namespace fs=std::filesystem;
struct Asset {const char* group; const char* name; const char* url; const char* hash;};
inline constexpr Asset files[]={
 {"runtime","node.exe","https://nodejs.org/dist/v22.16.0/win-x64/node.exe","c5ff4c736112dd483c750fd4149d30c8a116db1a49b8b3ec88be4b65e6c86c19"},
#include "app/manager/pack_assets.inc"
};
inline bool Valid(const fs::path& file,const Asset& a){
  std::ifstream stream(file,std::ios::binary|std::ios::ate);
  if(!stream||stream.tellg()<=0||stream.tellg()>128*1024*1024)return false;
  std::string bytes(static_cast<size_t>(stream.tellg()),0);
  stream.seekg(0);
  return stream.read(bytes.data(),static_cast<std::streamsize>(bytes.size())) &&
    ToLowerAscii(content::Sha256Hex(bytes.data(),bytes.size()))==a.hash;
}
// 后台线程串行安装；卸载只处理固定清单中的模型。
inline bool Install(const fs::path& dir,const std::string& group,bool remove){
  for(const auto& a:files){
    if(group!=a.group && (remove||std::string_view(a.group)!="runtime"))continue;
    auto dst=dir/a.name;
    if(remove){fs::remove(dst);continue;}
    if(Valid(dst,a))continue;
    auto tmp=dst;tmp+=L".part";
    if(FAILED(URLDownloadToFileW(nullptr,Utf8ToUtf16(a.url).c_str(),tmp.c_str(),0,nullptr))||
       !Valid(tmp,a)||!MoveFileExW(tmp.c_str(),dst.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
      DeleteFileW(tmp.c_str());return false;
    }
  }
  return true;
}
inline void Manage(HWND owner,bool dark){
  static std::jthread worker;
  static std::atomic_bool busy=false;
  if(busy){ShowAlert(nullptr,i18n::TW(i18n::S::kPackBusy),L"Bergamot",MB_OK);return;}
  const auto dir=path::ExecutablePath().parent_path()/L"offline";
  const char* groups[]={"zh","fr","de"};
  const auto english = std::wstring(L" ↔ ") + i18n::TW(i18n::S::kTranslateEnglish);
  const std::wstring labels[] = {i18n::TW(i18n::S::kAppChinese) + english,
      i18n::TW(i18n::S::kTranslateFrench) + english, i18n::TW(i18n::S::kTranslateGerman) + english};
  std::vector<ui::MenuItem> menu;
  bool installed[3]={};
  for(int i=0;i<3;i++){
    installed[i]=true;
    for(auto& a:files)if(std::string_view(a.group)==groups[i]||std::string_view(a.group)=="runtime")
      if(GetFileAttributesW((dir/a.name).c_str())==INVALID_FILE_ATTRIBUTES)installed[i]=false;
    menu.push_back({labels[i],i18n::TW(installed[i]?i18n::S::kPackRemove:i18n::S::kPackDownload),i+1});
  }
  POINT pt{};GetCursorPos(&pt);
  int choice=ui::PopupMenu().Show(owner,pt,std::move(menu),dark)-1;
  if(choice<0||choice>=3)return;
  bool remove=installed[choice];
  if(!remove&&ShowAlert(nullptr,i18n::TW(i18n::S::kPackAsk),labels[choice].c_str(),MB_OKCANCEL)!=IDOK)return;
  busy=true;
  worker=std::jthread([owner,dir,group=std::string(groups[choice]),remove]{
    HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    bool ok=false;
    try{ok=Install(dir,group,remove);}catch(...){}
    if(SUCCEEDED(hr))CoUninitialize();
    // 回到管理窗口的 UI 线程绘制通知，避免后台线程访问图形设备。
    PostMessageW(owner,WM_APP+0x3A4,ok?(remove?1:2):0,0);
    busy=false;
  });
}
}
