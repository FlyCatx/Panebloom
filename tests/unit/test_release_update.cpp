// 离线发布契约测试；合成数据不访问网络、用户目录和系统安装记录。
#include "support/test_harness.h"
#include "common/update/release_update.h"
using namespace dw::app::release;
using namespace test;

TEST_CASE(ReleaseTagsCompareNumericComponents) {
  CHECK(Parse("v0.9.6") < Parse("v1.0.0-build023"));
  CHECK(Parse("1.0.0-build023") < Parse("v1.0.0-build024"));
  CHECK(Parse("1.0.0-build024") == Parse("v1.0.0-build24"));
  CHECK(Parse("1.0.0-build024") < Parse("v1.0.0-build025"));
  CHECK(Parse("1.0.0-build099") < Parse("1.0.0-build100"));
  CHECK(Parse("1.0.0-build100") < Parse("1.0.0"));
  for (auto tag : {"1.0", "1.2.3-rc", "1.2.3-build", "v1.0.0-build-1",
                   "1.2.3/evil", "1.2.3-build999999999999", "1.2.3."}) CHECK(!Parse(tag));
}

TEST_CASE(ReleaseRejectsUnpublishedAndMismatchedAssets) {
  CHECK(!Inspect(R"({"draft":true,"prerelease":false,"tag_name":"v2.0.0"})",false));
  CHECK(!Inspect(R"({"draft":false,"prerelease":true,"tag_name":"v2.0.0"})",true));
  CHECK(!Inspect(R"({"tag_name":"v2.0.0","tag_name":"v1.0.0"})",true));
  std::string data = R"({"draft":false,"prerelease":false,"tag_name":"v1.0.0-build025","body":"Hello\nworld","assets":[{"name":"PaneBloom-1.0.0-build025-win64.zip","size":99,"browser_download_url":"https://github.com/FlyCatx/Panebloom/releases/download/v1.0.0-build025/PaneBloom-1.0.0-build025-win64.zip","digest":"sha256:)";
  data += std::string(64,'a') + "\"}]}";
  auto info = Inspect(data,false);
  CHECK(info && info->size == 99 && info->summary == "Hello world");
  CHECK(Inspect(data,true)->size == 0);
  data.replace(data.find("github.com"),10,"evil.test");
  CHECK(Inspect(data,false)->size == 0);
}
