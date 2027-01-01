#pragma once
// DirectWrite 布局只在创建目标的线程复用。保留最近命中的记录，避免整表清空造成卡顿。
#include <dwrite.h>
#include <wrl/client.h>

#include <list>
#include <map>
#include <tuple>

namespace dw::ui {
template <class Key, size_t Capacity>
class TextCache {
  using Layout = Microsoft::WRL::ComPtr<IDWriteTextLayout>;
  using Order = std::list<const Key*>;
  struct Entry {
    Layout layout;
    typename Order::iterator position;
  };
  std::map<Key, Entry> entries_;
  Order order_;

 public:
  TextCache() = default;
  TextCache(const TextCache&) = delete;
  TextCache& operator=(const TextCache&) = delete;

  Layout Find(const Key& key) {
    auto it = entries_.find(key);
    if (it == entries_.end()) return {};
    order_.splice(order_.begin(), order_, it->second.position);
    return it->second.layout;
  }

  void Insert(Key key, Layout layout) {
    auto [it, inserted] = entries_.try_emplace(std::move(key));
    if (!inserted) return;
    // map 插入不移动既有键。先移除链表节点，再释放对应的键和布局。
    order_.push_front(&it->first);
    it->second = {std::move(layout), order_.begin()};
    if (entries_.size() > Capacity) {
      auto oldest = entries_.find(*order_.back());
      order_.pop_back();
      entries_.erase(oldest);
    }
  }
  void Clear() {
    order_.clear();
    entries_.clear();
  }
};
}  // namespace dw::ui
