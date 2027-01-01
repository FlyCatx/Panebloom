// 校验 GitHub 正式发布及下载；后台线程独占网络句柄，界面只读取已发布结果。
#include "common/update/release_update.h"
#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <charconv>
#include <thread>
#include "common/path.h"
#include "common/strings.h"
#include "common/json.h"
#include "cJSON.h"

namespace dw::app::release {
constexpr char kRoot[]="https://github.com/FlyCatx/Panebloom/releases";
std::string Bare(std::string tag){
  if(tag.starts_with('v')) tag.erase(0,1);
  return tag;
}
std::string Url(const Info& i){return std::string(kRoot)+"/download/"+i.tag+"/"+i.name;}

// 同组无构建号视为最终版。拒绝溢出与额外后缀。
std::optional<Version> Parse(std::string tag){
  auto s=Bare(tag);
  Version v{0,0,0,UINT_MAX};
  const char* p=s.data();
  const char* end=p+s.size();
  for(int i=0;i<4;++i){
    auto r=std::from_chars(p,end,v[i]);
    if(r.ec!=std::errc{} || v[i]==UINT_MAX) return {};
    p=r.ptr;
    if(i<2){
      if(p==end || *p++!='.') return {};
    }else if(i==2 && p!=end){
      if(!std::string_view(p).starts_with("-build")) return {};
      p+=6;
    }else if(p==end) return v;
    else return {};
  }
  return {};
}
std::string Field(cJSON* obj,const char* key){
  auto p=cJSON_GetObjectItemCaseSensitive(obj,key);
  return cJSON_IsString(p)?p->valuestring:"";
}

// 仅接受匹配版本、架构和包类型的官方资产，缺少摘要禁止安装。
std::optional<Info> Inspect(const std::string& text,bool installed){
  json::Document doc;
  std::string err;
  if(!json::Document::Parse(text,{},&doc,&err)) return {};
  auto root=doc.root();
  Info i;
  i.tag=Field(root,"tag_name");
  if(!Parse(i.tag)||!cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(root,"draft"))||
     !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(root,"prerelease"))) return {};
  for(char c:Field(root,"body")){
    if(i.summary.size()>=240 && (c&0xc0)!=0x80) break;
    i.summary+=static_cast<unsigned char>(c)<32?' ':c;
  }
  i.name="PaneBloom-"+Bare(i.tag)+(installed?"-win64-Setup.exe":"-win64.zip");
  cJSON* a=nullptr;
  cJSON_ArrayForEach(a,cJSON_GetObjectItemCaseSensitive(root,"assets")){
    if(Field(a,"name")!=i.name) continue;
    auto d=Field(a,"digest");
    int n=0;
    if(i.size || !json::GetInt(a,"size","",&n,&err) || n<=0 || n>268435456 ||
       Field(a,"browser_download_url")!=Url(i) || !d.starts_with("sha256:") ||
       d.size()!=71 || d.find_first_not_of("0123456789abcdef",7)!=std::string::npos){
      i.size=0;
      break;
    }
    i.size=static_cast<unsigned>(n);
    i.digest=d.substr(7);
  }
  return i;
}

// 显式逐跳校验 HTTPS 来源，限制总时长和字节数。
static bool Fetch(std::string url,unsigned limit,Job& j,std::string& data,bool* not_found=nullptr){
  if(not_found) *not_found=false;
  using H=std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;
  H session(WinHttpOpen(L"PaneBloom",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0),WinHttpCloseHandle);
  if(!session||!WinHttpSetTimeouts(session.get(),5000,5000,10000,15000)) return false;
  auto end=GetTickCount64()+180000;
  for(int hop=0;hop<4&&!j.cancel;++hop){
    auto pos=url.find('/',8);
    if(!url.starts_with("https://")||pos==std::string::npos) return false;
    auto host=url.substr(8,pos-8);
    if(host!="api.github.com"&&host!="github.com"&&host!="release-assets.githubusercontent.com"&&host!="objects.githubusercontent.com") return false;
    H conn(WinHttpConnect(session.get(),Utf8ToUtf16(host).c_str(),443,0),WinHttpCloseHandle);
    if(!conn) return false;
    H req(WinHttpOpenRequest(conn.get(),L"GET",Utf8ToUtf16(url.substr(pos)).c_str(),
      nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE),WinHttpCloseHandle);
    DWORD flags=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES,status=0,n=sizeof(status);
    if(!req||!WinHttpSetOption(req.get(),WINHTTP_OPTION_DISABLE_FEATURE,&flags,sizeof(flags))||
       !WinHttpSendRequest(req.get(),nullptr,0,nullptr,0,0,0)||!WinHttpReceiveResponse(req.get(),nullptr)||
       !WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&n,nullptr)) return false;
    if(status==302||status==301||status==307||status==308){
      wchar_t location[8192]{};
      n=sizeof(location);
      if(!WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_LOCATION,nullptr,location,&n,nullptr)) return false;
      url=Utf16ToUtf8(location);
      continue;
    }
    if(status==404 && not_found) *not_found=true;
    if(status!=200) return false;
    char block[32768];
    while(!j.cancel&&GetTickCount64()<end){
      if(!WinHttpReadData(req.get(),block,sizeof(block),&n)) return false;
      if(!n) return true;
      if(data.size()+n>limit) return false;
      data.append(block,n);
      j.percent=static_cast<unsigned>(data.size()*100/limit);
    }
  }
  return false;
}

static Phase Run(Job& j,const std::string& version,bool notes){
  std::string data;
  if(j.phase==Phase::Downloading){
    auto& i=j.info;
    if(!i.size||!Fetch(Url(i),i.size,j,data)) return Phase::Failed;
    j.phase=Phase::Verifying;
    BYTE hash[32]{};
    if(data.size()!=i.size||BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
       reinterpret_cast<PUCHAR>(data.data()),i.size,hash,sizeof(hash))<0||
       ToLowerAscii(HexEncode(hash,sizeof(hash)))!=i.digest) return Phase::Invalid;
    auto dir=std::filesystem::temp_directory_path()/("PaneBloom-"+RandomHex(16));
    if(j.cancel||!std::filesystem::create_directory(dir)) return Phase::Failed;
    j.package=dir/i.name;
    std::string err;
    return path::WriteFileAtomic(j.package,data,&err)?Phase::Ready:Phase::Failed;
  }
  if(!Parse(version)) return Phase::Failed;
  bool not_found=false;
  auto fetch=[&](std::string suffix){
    data.clear();
    return Fetch("https://api.github.com/repos/FlyCatx/Panebloom/releases/"+suffix,4194304,j,data,&not_found);
  };
  if(notes){
    if(!fetch("tags/v"+Bare(version))){
      if(!not_found) return Phase::Failed;
      if(!fetch("tags/"+Bare(version))) return not_found?Phase::NoTag:Phase::Failed;
    }
  }else if(!fetch("latest")) return Phase::Failed;
  auto item=Inspect(data,path::PathExists(path::ExecutableDirectory()/L"installed.ini"));
  if(!item || (notes && Parse(item->tag)!=Parse(version))) return Phase::Failed;
  j.info=*item;
  if(notes) return Phase::Notes;
  if(Parse(item->tag)<=Parse(version)) return Phase::Latest;
  return item->size?Phase::Available:Phase::Invalid;
}
bool Job::Busy() const{
  auto p=phase.load();
  return p==Phase::Checking||p==Phase::Downloading||p==Phase::Verifying;
}
std::shared_ptr<Job> Start(std::string version,bool notes,const Info* download){
  auto j=std::make_shared<Job>();
  if(download) j->info=*download;
  j->phase=download?Phase::Downloading:Phase::Checking;
  try{
    std::thread([j,version,notes]{
      try{j->phase=Run(*j,version,notes);}
      catch(...){j->phase=Phase::Failed;}
    }).detach();
  }catch(...){j->phase=Phase::Failed;}
  return j;
}
void OpenNotes(const std::string& tag){
  auto url=Utf8ToUtf16(std::string(kRoot)+(Parse(tag)?"/tag/"+tag:""));
  ShellExecuteW(nullptr,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
}

// 助手运行在独立临时目录，等待进程退出并再次校验。
bool Launch(const Job& j){
  if(j.phase!=Phase::Ready) return false;
  try{
    auto dir=path::ExecutableDirectory();
    auto helper=j.package.parent_path()/(L"apply-"+std::to_wstring(GetTickCount64())+L".ps1");
    if(!std::filesystem::copy_file(dir/L"resources/apply-update.ps1",helper)) return false;
    wchar_t sys[MAX_PATH]{};
    if(!GetSystemDirectoryW(sys,MAX_PATH)) return false;
    auto ps=std::filesystem::path(sys)/L"WindowsPowerShell/v1.0/powershell.exe";
    auto args=L"-NoProfile -NonInteractive -File \""+helper.wstring()+L"\" "+
      std::to_wstring(GetCurrentProcessId())+L" \""+j.package.wstring()+L"\" \""+
      dir.wstring()+L"\" "+Utf8ToUtf16(j.info.digest);
    // 脚本策略拒绝运行时不得退出。仅收到助手完成摘要复核后的信号才退出。
    auto eventName=L"Local\\PaneBloom.Update."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetTickCount64());
    auto ready=CreateEventW(nullptr,TRUE,FALSE,eventName.c_str());
    if(!ready)return false;
    args+=L" "+eventName;
    SHELLEXECUTEINFOW launch{sizeof(launch)};
    launch.fMask=SEE_MASK_NOCLOSEPROCESS|SEE_MASK_NOASYNC;
    launch.lpFile=ps.c_str();launch.lpParameters=args.c_str();launch.nShow=SW_HIDE;
    bool ok=false;
    if(ShellExecuteExW(&launch)&&launch.hProcess){
      HANDLE events[]={ready,launch.hProcess};
      ok=WaitForMultipleObjects(2,events,FALSE,10000)==WAIT_OBJECT_0;
      CloseHandle(launch.hProcess);
    }
    CloseHandle(ready);
    return ok;
  }catch(...){return false;}
}
}  // namespace dw::app::release
