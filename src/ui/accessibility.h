#pragma once

#include <windows.h>
#include <oleacc.h>

#include <memory>
#include <string>

#include "ui/types.h"

namespace dw::ui {

// 功能：一个自绘控件的可访问性快照，坐标使用 DIP 客户区坐标。
struct AccessibleNode {
  int child_id = 0;
  int action_id = 0;
  std::wstring name;
  std::wstring role;
  std::wstring value;
  std::wstring description;
  RectF rect;
  bool focused = false;
  bool disabled = false;
  bool selected = false;
  bool checked = false;
};

// 功能：窗口向 MSAA 提供虚拟子节点和默认动作。
// 生命周期：IAccessible 可由系统持有至窗口关闭之后；宿主析构使旧引用失效。
class AccessibleHost {
 public:
  virtual ~AccessibleHost() = default;
  virtual int AccessibleChildCount() const = 0;
  virtual bool AccessibleChild(int index, AccessibleNode* node) const = 0;
  virtual bool AccessibleHitTest(float x, float y, int* action_id) const = 0;
  virtual void AccessibleInvoke(int action_id) = 0;
  virtual void AccessibleFocus(int action_id) = 0;
  virtual std::wstring AccessibleWindowName() const = 0;
  virtual HWND AccessibleHwnd() const = 0;
  std::weak_ptr<const int> AccessibleLifetime() const { return lifetime_; }

 private:
  std::shared_ptr<const int> lifetime_ = std::make_shared<const int>(0);
};

// 功能：创建引用计数为 1 的 IAccessible；调用方用 Release 释放。
HRESULT CreateAccessible(AccessibleHost* host, IAccessible** accessible);

}  // namespace dw::ui
