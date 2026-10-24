// 功能：二级面板单实例、冷却、owner 清理与工作区定位的行为测试。
#include "support/test_harness.h"

#include <memory>
#include <string>

#include "runtime/panel_service.h"

using namespace dw;
using namespace test;

namespace {

struct FakePanel : runtime::PanelInstance {
  bool opened = false;
  int close_count = 0;
  int refresh_count = 0;
  std::function<void()> on_closed;
  RECT last_rect{};

  bool Open(const runtime::PanelSpec& spec, std::function<void()> closed,
            std::string* error) override {
    (void)error;
    opened = true;
    on_closed = std::move(closed);
    last_rect = runtime::ComputePanelRect(spec.anchor, spec.work_area, spec.width_px,
                                          spec.height_px);
    return true;
  }
  void Close() override {
    ++close_count;
    opened = false;
    if (on_closed) on_closed();
  }
  void Reposition(const runtime::PanelSpec& spec) override {
    last_rect = runtime::ComputePanelRect(spec.anchor, spec.work_area, spec.width_px,
                                          spec.height_px);
  }
  void Refresh() override { ++refresh_count; }
  bool open() const override { return opened; }
};

runtime::PanelSpec Spec(const std::string& owner, const std::string& key) {
  runtime::PanelSpec spec;
  spec.owner_id = owner;
  spec.panel_key = key;
  spec.anchor = RECT{100, 100, 400, 300};
  spec.work_area = RECT{0, 0, 1920, 1080};
  spec.width_px = 420;
  spec.height_px = 520;
  return spec;
}

}  // namespace

TEST_CASE(PanelServiceTogglesSingletonWithCooldown) {
  runtime::PanelService service;
  uint64_t clock = 1000;
  service.SetClockForTesting([&clock] { return clock; });
  int created = 0;
  auto factory = [&created] {
    ++created;
    return std::make_unique<FakePanel>();
  };
  std::string error;
  CHECK(service.Toggle(Spec("widget-a", "todo"), factory, &error));
  CHECK_EQ(created, 1);
  CHECK(service.IsOpen("widget-a", "todo"));
  CHECK_EQ(service.open_count(), static_cast<size_t>(1));

  // 重复 Toggle 关闭，不创建第二个窗口。
  CHECK(service.Toggle(Spec("widget-a", "todo"), factory, &error));
  CHECK(!service.IsOpen("widget-a", "todo"));
  CHECK_EQ(created, 1);
  CHECK_EQ(service.open_count(), static_cast<size_t>(0));

  // 250ms 冷却期内点击不重新打开。
  clock += 100;
  CHECK(service.Toggle(Spec("widget-a", "todo"), factory, &error));
  CHECK_EQ(created, 1);
  CHECK(!service.IsOpen("widget-a", "todo"));

  clock += 300;
  CHECK(service.Toggle(Spec("widget-a", "todo"), factory, &error));
  CHECK_EQ(created, 2);
  CHECK(service.IsOpen("widget-a", "todo"));

  // 不同 owner 的面板互不影响。
  CHECK(service.Toggle(Spec("widget-b", "todo"), factory, &error));
  CHECK(service.IsOpen("widget-a", "todo"));
  CHECK(service.IsOpen("widget-b", "todo"));
  CHECK_EQ(service.open_count(), static_cast<size_t>(2));

  service.CloseOwner("widget-a");
  CHECK(!service.IsOpen("widget-a", "todo"));
  CHECK(service.IsOpen("widget-b", "todo"));
  service.CloseAll();
  CHECK_EQ(service.open_count(), static_cast<size_t>(0));
}

TEST_CASE(PanelPlacementFlipsAndClampsToWorkArea) {
  const RECT work{0, 0, 1920, 1080};
  const RECT above_anchor{800, 900, 1000, 1000};
  const RECT above =
      runtime::ComputePanelRect(above_anchor, work, 420, 300);
  CHECK_EQ(above.bottom, 892);
  CHECK_EQ(above.left, 800);

  const RECT below_anchor{100, 100, 300, 200};
  const RECT below = runtime::ComputePanelRect(below_anchor, work, 420, 300);
  CHECK_EQ(below.top, 208);
  CHECK_EQ(below.left, 100);

  // 靠右/负坐标工作区夹取，不越界。
  const RECT right_anchor{1800, 100, 1900, 200};
  const RECT right = runtime::ComputePanelRect(right_anchor, work, 420, 300);
  CHECK(right.right <= work.right);
  CHECK(right.left >= work.left);

  const RECT negative_work{-1920, -200, 0, 880};
  const RECT negative_anchor{-1800, 100, -1600, 200};
  const RECT negative = runtime::ComputePanelRect(negative_anchor, negative_work, 420, 300);
  CHECK(negative.left >= negative_work.left);
  CHECK(negative.left + 420 <= negative_work.right);
  CHECK(negative.top >= negative_work.top);
  CHECK(negative.top + 300 <= negative_work.bottom);
}

TEST_CASE(PanelServiceRefreshAndRepositionReachInstance) {
  runtime::PanelService service;
  FakePanel* panel = nullptr;
  auto factory = [&panel] {
    auto created = std::make_unique<FakePanel>();
    panel = created.get();
    return created;
  };
  std::string error;
  runtime::PanelSpec spec = Spec("owner", "key");
  CHECK(service.Toggle(spec, factory, &error));
  service.RefreshOwner("owner");
  CHECK_EQ(panel->refresh_count, 1);
  service.RepositionOwner("owner", RECT{50, 50, 100, 60});
  CHECK_EQ(panel->last_rect.left, 50);
}
