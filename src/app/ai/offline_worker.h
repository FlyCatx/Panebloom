// 离线翻译 IPC。后台线程独占进程及管道，不跨线程调用窗口对象。
#pragma once
#include "widget/offline_translation.h"
#include <fstream>
#include <unordered_map>
#include <vector>
#include <filesystem>
#include <stop_token>
#include <string>
#include <windows.h>

namespace dw::app {
struct TranslationHandle {
  HANDLE h = nullptr;
  ~TranslationHandle() {
    if (h)
      CloseHandle(h);
  }
  void close() {
    if (h)
      CloseHandle(h);
    h = nullptr;
  }
};
// 后台首次查词时加载词表，之后只读。
inline std::string Dictionary(const std::filesystem::path& dir,std::string input){
  static const auto dictionary=[&]{
    std::ifstream stream(dir/L"dictionary.tsv",std::ios::binary);
    std::unordered_map<std::string,std::string> words;
    std::string line;
    while(words.size()<80000&&std::getline(stream,line)){
      auto tab=line.find('\t');
      if(tab!=std::string::npos && line.size()<4096)words.emplace(line.substr(0,tab),line.substr(tab+1));
    }
    return words;
  }();
  for(char& c:input)if(c>='A'&&c<='Z')c=char(c+32);
  auto it=dictionary.find(input);
  return it==dictionary.end()?widget::OfflineTranslation(input,true):it->second;
}
// 一个请求对应一个独立进程，超时、取消或协议错误时回退到内置短语表。
inline std::string RunLocalModel(const std::filesystem::path &dir,
                                 const std::string &input,
                                 std::stop_token stop,const std::string& target="中文",bool lookup=false) {
  const auto word=Dictionary(dir,input);
  if(lookup)return word;
  const std::wstring pair=target=="Français"?L"enfr":target=="Deutsch"?L"ende":
    target=="Français → English"?L"fren":target=="Deutsch → English"?L"deen":
    input.find_first_of("äåæçèé")!=std::string::npos?L"zhen":L"enzh";
  auto fallback = [&] {
    if(pair==L"enzh"||pair==L"zhen"){
      if(word!="本地词典未收录")return word;
      auto phrase=widget::OfflineTranslation(input,false);
      if(phrase!="本地短语库未覆盖该句")return phrase;
    }
    return std::string("请在组件设置中安装或检查对应的 Bergamot 语言包");
  };
  if(GetFileAttributesW((dir/(L"model."+pair+L".intgemm.alphas.bin")).c_str())==INVALID_FILE_ATTRIBUTES)return fallback();
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  TranslationHandle in, send, read, out, process, thread;
  if (input.empty() || input.size() > 2048 ||
      !CreatePipe(&in.h, &send.h, &sa, 4096) ||
      !CreatePipe(&read.h, &out.h, &sa, 16384) ||
      !SetHandleInformation(send.h, HANDLE_FLAG_INHERIT, 0) ||
      !SetHandleInformation(read.h, HANDLE_FLAG_INHERIT, 0))
    return fallback();
  auto req = "1\n" + input;
  DWORD n = 0;
  if (!WriteFile(send.h, req.data(), static_cast<DWORD>(req.size()), &n,
                 nullptr) ||
      n != req.size())
    return fallback();
  send.close();
  STARTUPINFOEXW si{};
  si.StartupInfo.cb = sizeof(si);
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = in.h;
  si.StartupInfo.hStdOutput = out.h;
  SIZE_T count = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &count);
  std::vector<BYTE> buf(count);
  si.lpAttributeList =
      reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buf.data());
  if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &count))
    return fallback();
  HANDLE allow[] = {in.h, out.h};
  auto exe = dir / L"node.exe";
  auto cmd = L"\"" + exe.wstring() + L"\" translate.mjs "+pair;
  PROCESS_INFORMATION pi{};
  bool started = UpdateProcThreadAttribute(
                     si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                     allow, sizeof(allow), nullptr, nullptr) &&
                 CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                                nullptr, dir.c_str(), &si.StartupInfo, &pi);
  DeleteProcThreadAttributeList(si.lpAttributeList);
  if (!started)
    return fallback();
  process.h = pi.hProcess;
  thread.h = pi.hThread;
  in.close();
  out.close();
  auto end = GetTickCount64() + 30000;
  while (WaitForSingleObject(process.h, 40) == WAIT_TIMEOUT) {
    if (stop.stop_requested() || GetTickCount64() > end) {
      TerminateProcess(process.h, 1);
      return fallback();
    }
  }
  DWORD code = 1;
  char answer[8195]{};
  if (!GetExitCodeProcess(process.h, &code) || code ||
      !ReadFile(read.h, answer, sizeof(answer), &n, nullptr) || n < 3 ||
      n > 8194 || answer[0] != '1' || answer[1] != '\n' ||
      !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, answer + 2,
                           int(n) - 2, nullptr, 0))
    return fallback();
  return std::string(answer + 2, n - 2);
}
} // namespace dw::app
