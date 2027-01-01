// 桌面收纳托管日志。仅 UI 线程写入，先提交归属再移动，绝不覆盖同名文件。
#pragma once
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <algorithm>
#include "common/strings.h"
namespace dw::organizer {
namespace fs=std::filesystem;
struct Entry {
  std::string box,token;
  fs::path name;
};
// 用卷和文件编号识别退出后仍在桌面的原件，避免再启动时误收同名替代品。
inline std::string Identity(const fs::path& file){
  HANDLE h=CreateFileW(file.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
    nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
  if(h==INVALID_HANDLE_VALUE)return {};
  BY_HANDLE_FILE_INFORMATION info{};
  BOOL ok=GetFileInformationByHandle(h,&info);
  CloseHandle(h);
  if(!ok||(!info.nFileIndexHigh&&!info.nFileIndexLow)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))return {};
  return std::to_string(info.dwVolumeSerialNumber)+"-"+std::to_string(info.nFileIndexHigh)+"-"+std::to_string(info.nFileIndexLow);
}
struct Store{
  fs::path root,desktop;
  std::vector<Entry> entries;
  fs::path Held(const Entry& e)const{return root/e.token/e.name;}
  // 仅在归属或顺序变化时建立视图索引，逐帧绘制直接访问可见区。
  std::vector<int> Indices(const std::string& box)const{
    std::vector<int> indices;
    for(size_t i=0;i<entries.size();++i)
      if(entries[i].box==box)indices.push_back(int(i));
    return indices;
  }
  bool Save(){
    auto tmp=root/L"items.tmp";
    std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
    for(auto& e:entries)out<<e.box<<'\t'<<e.token<<'\t'<<Utf16ToUtf8(e.name.wstring())<<'\n';
    out.close();
    return out&&MoveFileExW(tmp.c_str(),(root/L"items.tsv").c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
  }
  bool Take(const Entry& e){
    auto file=desktop/e.name;
    if(Identity(Held(e))==e.token)return true;
    if(Identity(file)!=e.token)return false;
    auto dir=root/e.token;
    CreateDirectoryW(dir.c_str(),nullptr);
    auto flags=GetFileAttributesW(dir.c_str());
    return flags!=INVALID_FILE_ATTRIBUTES && !(flags&FILE_ATTRIBUTE_REPARSE_POINT) &&
      MoveFileExW(file.c_str(),Held(e).c_str(),MOVEFILE_WRITE_THROUGH);
  }
  bool Add(const std::string& box,const fs::path& file){
    if(root.empty()||desktop.empty()||entries.size()>=4096||_wcsicmp(file.parent_path().c_str(),desktop.c_str())||
       file.filename()==L"."||file.filename()==L".."||file.filename().wstring().find(L':')!=std::wstring::npos)return false;
    auto key=Identity(file);
    if(key.empty()||std::any_of(entries.begin(),entries.end(),[&](auto& e){return e.token==key;}))return false;
    entries.push_back({box,key,file.filename()});
    if(Save()&&Take(entries.back()))return true;
    entries.pop_back();Save();return false;
  }
  bool Release(Entry& e){
    auto file=Held(e);
    if(Identity(file).empty()){
      if(GetFileAttributesW(file.c_str())!=INVALID_FILE_ATTRIBUTES)return false;
      auto error=GetLastError();
      return error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND;
    }
    auto name=e.name;
    for(int i=1;i<=999;i++){
      if(MoveFileExW(file.c_str(),(desktop/name).c_str(),MOVEFILE_WRITE_THROUGH)){
        RemoveDirectoryW(file.parent_path().c_str());
        e.name=name;e.token=Identity(desktop/name);
        return true;
      }
      auto err=GetLastError();
      if(err!=ERROR_ALREADY_EXISTS&&err!=ERROR_FILE_EXISTS)return false;
      name=e.name.stem().wstring()+L" ("+std::to_wstring(i)+L")"+e.name.extension().wstring();
    }
    return false;
  }
  // 手动还原先将日志归属改为不可能的组件 ID。中断后按已移除的组件恢复，
  // 因而最后一次清理日志失败也不会在下次启动时重新托管已还原的文件。
  bool RestoreOne(size_t index){
    if(index>=entries.size())return false;
    auto& entry=entries[index];
    const auto original=entry.box;
    entry.box=":restore";
    if(!Save()){
      entry.box=original;
      return false;
    }
    if(!Release(entry)){
      entry.box=original;
      if(!Save())entry.box=":restore";
      return false;
    }
    entries.erase(entries.begin()+index);
    return Save();
  }
  // 保留退出后的归属。移除实例只释放该实例，失败时保留日志。
  template<class Active> bool Sync(Active active,bool exiting=false){
    if(root.empty()||entries.empty())return true;
    bool ok=true;
    std::erase_if(entries,[&](Entry& e){
      if(e.box==":restore"||exiting||!active(e.box)){
        if(!Release(e)){ok=false;return false;}
        return e.box==":restore" || !exiting;
      }
      if(GetFileAttributesW(Held(e).c_str())!=INVALID_FILE_ATTRIBUTES)return false;
      if(Identity(desktop/e.name)!=e.token)return true;
      if(!Take(e))ok=false;
      return false;
    });
    return Save()&&ok;
  }
  void Load(const fs::path& data,const fs::path& desk){
    if(desk.empty()||data.empty())return;
    std::error_code ec;
    fs::create_directories(data,ec);
    if(ec||(GetFileAttributesW(data.c_str())&FILE_ATTRIBUTE_REPARSE_POINT))return;
    root=data;desktop=desk;
    auto journal=root/L"items.tsv";
    std::ifstream in(journal,std::ios::binary);
    if(!in&&GetFileAttributesW(journal.c_str())!=INVALID_FILE_ATTRIBUTES){root.clear();return;}
    std::string line;
    while(entries.size()<4096&&std::getline(in,line)){
      auto row=SplitAscii(line,'\t');
      if(row.size()!=3||row[0].empty()||row[1].empty()||row[1].find_first_not_of("0123456789-")!=std::string::npos||
         row[2].empty()||row[2]=="."||row[2]==".."||row[2].find_first_of("\\/:")!=std::string::npos||
         row[2].find('\0')!=std::string::npos||!IsValidUtf8(row[2]))continue;
      auto dir=root/row[1];
      auto attr=GetFileAttributesW(dir.c_str());
      if(attr!=INVALID_FILE_ATTRIBUTES&&(attr&FILE_ATTRIBUTE_REPARSE_POINT))continue;
      entries.push_back({row[0],row[1],Utf8ToUtf16(row[2])});
    }
  }
};
inline Store store;
}
