// 发布验证。Lite 检查词典，装有可选包时走双向模型管道并拒绝短语回退。
#include <vector>
#include "app/ai/offline_worker.h"
#include <cstdio>
int wmain(int argc, wchar_t** argv) {
  if (argc!=2) return 2;
  if(dw::app::Dictionary(argv[1],"computer").find("计算机")==std::string::npos)return 3;
  if(!std::filesystem::exists(std::filesystem::path(argv[1])/L"node.exe"))return 0;
  for (std::string input:{"The train will arrive at the station in ten minutes.",
                         "明天上午我们一起去图书馆。"}) {
    auto result=dw::app::RunLocalModel(argv[1],input,{});
    if (result.find("Bergamot")!=std::string::npos || result.empty() || result==dw::widget::OfflineTranslation(input,false) ||
        result.find("▁")!=std::string::npos) return 1;
    std::puts(result.c_str());
  }
  return 0;
}
