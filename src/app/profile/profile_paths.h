// 安装目录决定数据身份。旧数据只在显式导入时读取，暂存校验通过后才切换。
#pragma once
#include <windows.h>
#include <filesystem>
#include "cJSON.h"
#include "common/json.h"
#include "config/settings.h"
namespace dw::app::profile {
namespace fs=std::filesystem;
inline std::wstring Id(const fs::path& dir) {
  std::error_code ec;
  auto path=fs::weakly_canonical(dir,ec);
  auto text=(ec?dir:path).lexically_normal().wstring();
  while(text.size()>3 && text.back()==L'\\')text.pop_back();
  CharLowerBuffW(text.data(),static_cast<DWORD>(text.size()));
  unsigned long long h=14695981039346656037ull;
  for(auto c:text)h=(h^c)*1099511628211ull;
  return std::to_wstring(h);
}
inline fs::path Root(const fs::path& dir,const fs::path& local) {
  return GetFileAttributesW((dir/L"installed.ini").c_str())!=INVALID_FILE_ATTRIBUTES
    ?local/L"Instances"/Id(dir):dir/L"data";
}
inline bool HasData(const fs::path& root){
  return fs::is_regular_file(root/L"settings.json") || fs::is_regular_file(root/L"config/widget.json") ||
         fs::is_regular_file(root/L"content/content.json");
}
// 仅复制可迁移数据。拒绝重解析点和仍托管原件的日志目录。
inline bool Import(const fs::path& src,const fs::path& dst) {
  if(!HasData(src)||fs::exists(dst)||GetFileAttributesW(src.c_str())&FILE_ATTRIBUTE_REPARSE_POINT)return false;
  auto tmp=dst; tmp+=L".import-"+std::to_wstring(GetTickCount64());
  if(!fs::create_directories(tmp))return false;
  for(auto name:{L"settings.json",L"config",L"content",L"assets",L"attachments",L"organizer"}){
    auto path=src/name;
    if(!fs::exists(path))continue;
    if(GetFileAttributesW(path.c_str())&FILE_ATTRIBUTE_REPARSE_POINT)return false;
    if(fs::is_regular_file(path)){
      if(!fs::copy_file(path,tmp/name))return false;
    }else{
      fs::create_directory(tmp/name);
      for(auto& item:fs::recursive_directory_iterator(path)){
        if(GetFileAttributesW(item.path().c_str())&FILE_ATTRIBUTE_REPARSE_POINT)return false;
        auto to=tmp/item.path().lexically_relative(src);
        if(item.is_directory()){fs::create_directory(to);continue;}
        if(path.filename()==L"organizer" && item.path()!=path/L"items.tsv")return false;
        // 归属记录仅供迁移核对，不能让两份配置同时移动同一桌面原件。
        if(path.filename()==L"organizer")to=tmp/L"previous-organizer.tsv";
        if(!fs::copy_file(item.path(),to)||fs::file_size(to)!=item.file_size())return false;
      }
    }
  }
  config::UserSettings prefs;
  std::string err;
  if(!prefs.Load(tmp,&err)||prefs.read_only)return false;
  prefs.autostart=false;
  if(!prefs.Save(&err))return false;
  for(auto name:{L"config/widget.json",L"config/theme.json",L"content/content.json"}){
    json::Document doc;
    json::Limits limits;
    limits.max_bytes=128*1024*1024;
    if(fs::exists(tmp/name)&&(!json::Document::ParseFile(tmp/name,limits,&doc,&err)||!cJSON_IsObject(doc.root())))return false;
  }
  fs::rename(tmp,dst);
  return true;
}
}
