#include "ui/layout_snapshot.h"

#include <algorithm>

namespace dw::ui {
namespace {

bool EmptyRect(const RectF& rect) { return rect.Width() <= 0.0f || rect.Height() <= 0.0f; }

RectF Intersect(const RectF& a, const RectF& b) {
  return RectF{std::max(a.left, b.left), std::max(a.top, b.top), std::min(a.right, b.right),
               std::min(a.bottom, b.bottom)};
}

}  // namespace

SnapshotBuilder::SnapshotBuilder(uint64_t generation, float width, float height, float dpi) {
  snapshot_.generation = generation;
  snapshot_.layout_version = generation;
  snapshot_.width = std::max(width, 0.0f);
  snapshot_.height = std::max(height, 0.0f);
  snapshot_.dpi = dpi > 0.0f ? dpi : 96.0f;
}

SnapshotElement& SnapshotBuilder::Add(std::string id, const RectF& draw, SnapshotAction action) {
  SnapshotElement element;
  element.id = std::move(id);
  element.draw = draw;
  element.hit = draw;
  element.clip = RectF{};
  element.action = std::move(action);
  snapshot_.elements.push_back(std::move(element));
  return snapshot_.elements.back();
}

SnapshotElement* SnapshotBuilder::Find(const std::string& id) {
  for (auto it = snapshot_.elements.rbegin(); it != snapshot_.elements.rend(); ++it) {
    if (it->id == id) return &*it;
  }
  return nullptr;
}

void SnapshotBuilder::SetClip(const std::string& id, const RectF& clip) {
  if (SnapshotElement* element = Find(id)) element->clip = clip;
}

void SnapshotBuilder::SetFocusOrder(const std::string& id, int order) {
  if (SnapshotElement* element = Find(id)) element->focus_order = order;
}

int SnapshotBuilder::NextFocusOrder() { return next_focus_order_++; }

void SnapshotBuilder::Finish() {
  // 完全移出裁切的元素不参与后续命中，也不出现在可访问树里：热区随裁切一起失效。
  snapshot_.elements.erase(
      std::remove_if(snapshot_.elements.begin(), snapshot_.elements.end(),
                     [](const SnapshotElement& element) {
                       if (EmptyRect(element.clip)) return false;
                       const RectF visible = Intersect(element.hit, element.clip);
                       return visible.Width() <= 0.0f || visible.Height() <= 0.0f;
                     }),
      snapshot_.elements.end());

  snapshot_.focus_count = 0;
  for (const SnapshotElement& element : snapshot_.elements) {
    if (element.focus_order >= 0) ++snapshot_.focus_count;
  }
}

LayoutSnapshot SnapshotBuilder::Take() {
  Finish();
  LayoutSnapshot result = std::move(snapshot_);
  snapshot_ = LayoutSnapshot{};
  return result;
}

bool ContainsHit(const SnapshotElement& element, float x, float y) {
  if (!element.hit.Contains(x, y)) return false;
  if (EmptyRect(element.clip)) return true;
  return element.clip.Contains(x, y);
}

bool IsInteractive(const SnapshotElement& element) {
  if (element.disabled || element.action.empty()) return false;
  if (EmptyRect(element.clip)) return true;
  const RectF visible = Intersect(element.hit, element.clip);
  return visible.Width() > 0.0f && visible.Height() > 0.0f;
}

bool HitSnapshot(const LayoutSnapshot& snapshot, float x, float y,
                 const SnapshotElement** element) {
  if (element) *element = nullptr;
  for (auto it = snapshot.elements.rbegin(); it != snapshot.elements.rend(); ++it) {
    if (!IsInteractive(*it)) continue;
    if (!ContainsHit(*it, x, y)) continue;
    if (element) *element = &*it;
    return true;
  }
  return false;
}

const SnapshotElement* FindElement(const LayoutSnapshot& snapshot, const std::string& id) {
  for (const SnapshotElement& element : snapshot.elements) {
    if (element.id == id) return &element;
  }
  return nullptr;
}

int SnapshotActionIndex::IdFor(const std::string& element_id) {
  if (element_id.empty()) return 0;
  const auto found = ids_.find(element_id);
  if (found != ids_.end()) return found->second;
  const int id = next_++;
  ids_.emplace(element_id, id);
  reverse_.emplace(id, element_id);
  return id;
}

const std::string* SnapshotActionIndex::ElementIdFor(int action_id) const {
  const auto found = reverse_.find(action_id);
  return found == reverse_.end() ? nullptr : &found->second;
}

void SnapshotActionIndex::Clear() {
  ids_.clear();
  reverse_.clear();
  next_ = 1;
}

}  // namespace dw::ui
