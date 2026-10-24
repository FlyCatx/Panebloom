/*
 * 功能：二级面板的单实例状态机与工作区定位。
 * 结构：Entry 保存面板实例、开合状态和关闭时间；关闭回调只标记，不销毁
 * 正在执行回调的对象。实际窗口由 PanelInstance 实现（原生 UI 适配器）。
 * 主要函数：ComputePanelRect、Toggle、CloseOwner。
 * 线程：只在 UI 线程调用；工厂在锁外创建。
 */
#include "runtime/panel_service.h"

#include <algorithm>

namespace dw::runtime {
namespace {

constexpr uint64_t kReopenCooldownMs = 250;

}  // namespace

RECT ComputePanelRect(const RECT& anchor, const RECT& work, int width_px, int height_px,
                      int gap_px) {
  const int width = std::max(1, width_px);
  const int height = std::max(1, height_px);
  const int gap = std::max(0, gap_px);
  int left = anchor.left;
  int top = anchor.bottom + gap;
  if (top + height > work.bottom) {
    const int above = anchor.top - gap - height;
    top = above >= work.top ? above : work.bottom - height;
  }
  if (left + width > work.right) left = work.right - width;
  if (left < work.left) left = work.left;
  if (top + height > work.bottom) top = work.bottom - height;
  if (top < work.top) top = work.top;
  return RECT{left, top, left + width, top + height};
}

PanelService::PanelService() = default;
PanelService::~PanelService() { CloseAll(); }

std::string PanelService::MakeKey(const std::string& owner_id,
                                  const std::string& panel_key) {
  return owner_id + "\x1f" + panel_key;
}

uint64_t PanelService::Now() const {
  return clock_ ? clock_() : static_cast<uint64_t>(GetTickCount64());
}

void PanelService::SetClockForTesting(std::function<uint64_t()> clock) {
  clock_ = std::move(clock);
}

bool PanelService::IsOpen(const std::string& owner_id,
                          const std::string& panel_key) const {
  const auto it = panels_.find(MakeKey(owner_id, panel_key));
  return it != panels_.end() && it->second.open;
}

size_t PanelService::open_count() const {
  size_t count = 0;
  for (const auto& item : panels_) {
    if (item.second.open) ++count;
  }
  return count;
}

void PanelService::NotifyClosed(const std::string& key) {
  const auto it = panels_.find(key);
  if (it == panels_.end()) return;
  it->second.open = false;
  it->second.closed_at = Now();
}

bool PanelService::Toggle(const PanelSpec& spec, const PanelFactory& factory,
                          std::string* error) {
  if (!factory) {
    if (error) *error = "panel factory is empty";
    return false;
  }
  const std::string key = MakeKey(spec.owner_id, spec.panel_key);
  auto it = panels_.find(key);
  if (it != panels_.end()) {
    if (it->second.open && it->second.instance) {
      it->second.instance->Close();
      // 回调可能已经标记 closed；实例保留到下次替换，避免在自身栈上析构。
      it->second.open = false;
      it->second.closed_at = Now();
      return true;
    }
    // 冷却期内重复点击不重新打开，避免闪烁。
    if (Now() - it->second.closed_at < kReopenCooldownMs) return true;
  }
  auto instance = factory();
  if (!instance) {
    if (error) *error = "panel factory returned null";
    return false;
  }
  std::function<void()> on_closed = [this, key] { NotifyClosed(key); };
  if (!instance->Open(spec, std::move(on_closed), error)) {
    return false;
  }
  Entry& entry = panels_[key];
  entry.instance = std::move(instance);
  entry.spec = spec;
  entry.open = true;
  entry.closed_at = 0;
  return true;
}

void PanelService::Close(const std::string& owner_id, const std::string& panel_key) {
  const std::string key = MakeKey(owner_id, panel_key);
  const auto it = panels_.find(key);
  if (it == panels_.end()) return;
  if (it->second.instance && it->second.open) it->second.instance->Close();
  it->second.open = false;
  it->second.closed_at = Now();
}

void PanelService::CloseOwner(const std::string& owner_id) {
  const std::string prefix = owner_id + "\x1f";
  for (auto it = panels_.begin(); it != panels_.end();) {
    if (it->first.rfind(prefix, 0) != 0) {
      ++it;
      continue;
    }
    if (it->second.instance && it->second.open) it->second.instance->Close();
    it = panels_.erase(it);
  }
}

void PanelService::CloseAll() {
  for (auto& item : panels_) {
    if (item.second.instance && item.second.open) item.second.instance->Close();
    item.second.open = false;
  }
  panels_.clear();
}

void PanelService::RefreshOwner(const std::string& owner_id) {
  const std::string prefix = owner_id + "\x1f";
  for (auto& item : panels_) {
    if (item.first.rfind(prefix, 0) == 0 && item.second.instance) {
      item.second.instance->Refresh();
    }
  }
}

void PanelService::RefreshAll() {
  for (auto& item : panels_) {
    if (item.second.instance) item.second.instance->Refresh();
  }
}

void PanelService::RepositionOwner(const std::string& owner_id, const RECT& anchor) {
  const std::string prefix = owner_id + "\x1f";
  for (auto& item : panels_) {
    if (item.first.rfind(prefix, 0) != 0 || !item.second.instance) continue;
    item.second.spec.anchor = anchor;
    item.second.instance->Reposition(item.second.spec);
  }
}

}  // namespace dw::runtime
