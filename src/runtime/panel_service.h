#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace dw::runtime {

// 功能：二级面板的宿主规格。坐标均为物理像素，定位只做一次 DPI 换算。
struct PanelSpec {
  std::string owner_id;
  std::string panel_key;
  HWND owner_hwnd = nullptr;
  RECT anchor{};
  RECT work_area{};
  int width_px = 0;
  int height_px = 0;
  UINT dpi = 96;
};

// 功能：面板实例接口；真实实现使用原生窗口，测试使用内存实现。
// 生命周期：由 PanelService 持有；Close 后仍可安全销毁。
class PanelInstance {
 public:
  virtual ~PanelInstance() = default;
  virtual bool Open(const PanelSpec& spec, std::function<void()> on_closed,
                    std::string* error) = 0;
  virtual void Close() = 0;
  virtual void Reposition(const PanelSpec& spec) = 0;
  virtual void Refresh() {}
  virtual bool open() const = 0;
  virtual HWND hwnd() const { return nullptr; }
};

using PanelFactory = std::function<std::unique_ptr<PanelInstance>()>;

// 功能：在 owner 下方优先打开，空间不足翻到上方，再夹取到工作区。
RECT ComputePanelRect(const RECT& anchor, const RECT& work, int width_px, int height_px,
                      int gap_px = 8);

// 功能：按 (ownerInstanceId, panelKey) 管理单实例二级面板。
// 规则：重复 Toggle 关闭；关闭后 250ms 冷却防闪烁；Esc/外部关闭由实例回调报告；
// owner 销毁清理全部面板。只在 UI 线程调用。
class PanelService {
 public:
  PanelService();
  ~PanelService();
  PanelService(const PanelService&) = delete;
  PanelService& operator=(const PanelService&) = delete;

  bool Toggle(const PanelSpec& spec, const PanelFactory& factory, std::string* error);
  void Close(const std::string& owner_id, const std::string& panel_key);
  void CloseOwner(const std::string& owner_id);
  void CloseAll();
  void RefreshOwner(const std::string& owner_id);
  void RefreshAll();
  void RepositionOwner(const std::string& owner_id, const RECT& anchor);
  bool IsOpen(const std::string& owner_id, const std::string& panel_key) const;
  size_t open_count() const;

  // 验收注入时钟；生产使用 GetTickCount64。
  void SetClockForTesting(std::function<uint64_t()> clock);
  static std::string MakeKey(const std::string& owner_id, const std::string& panel_key);

 private:
  struct Entry {
    std::unique_ptr<PanelInstance> instance;
    PanelSpec spec;
    bool open = false;
    uint64_t closed_at = 0;
  };
  uint64_t Now() const;
  void NotifyClosed(const std::string& key);

  std::map<std::string, Entry> panels_;
  std::function<uint64_t()> clock_;
};

}  // namespace dw::runtime
