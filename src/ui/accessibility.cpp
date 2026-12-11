/*
 * 功能：把自绘窗口的虚拟控件暴露为 MSAA IAccessible 对象。
 * 主要函数：CreateAccessible、AccessibleObject::get_accName、accHitTest、accDoDefaultAction。
 * 生命周期：对象引用计数由 COM 客户端持有；宿主析构后返回 CO_E_OBJNOTCONNECTED。
 */
#include "ui/accessibility.h"

#include <oleauto.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <new>

namespace dw::ui {
namespace {

long RoleFor(const std::wstring& role) {
  if (role == L"button") return ROLE_SYSTEM_PUSHBUTTON;
  if (role == L"tab") return ROLE_SYSTEM_PAGETAB;
  if (role == L"listitem") return ROLE_SYSTEM_LISTITEM;
  if (role == L"checkbox") return ROLE_SYSTEM_CHECKBUTTON;
  if (role == L"combobox") return ROLE_SYSTEM_COMBOBOX;
  if (role == L"edit") return ROLE_SYSTEM_TEXT;
  if (role == L"menuitem") return ROLE_SYSTEM_MENUITEM;
  if (role == L"radio") return ROLE_SYSTEM_RADIOBUTTON;
  if (role == L"slider") return ROLE_SYSTEM_SLIDER;
  return ROLE_SYSTEM_PUSHBUTTON;
}

bool ChildIndex(const VARIANT& child, int count, int* index) {
  if (child.vt != VT_I4 || !index) return false;
  const long id = child.lVal;
  if (id == CHILDID_SELF) {
    *index = -1;
    return true;
  }
  if (id < 1 || id > count) return false;
  *index = static_cast<int>(id - 1);
  return true;
}

class AccessibleObject final : public IAccessible {
 public:
  AccessibleObject(AccessibleHost* host, HWND hwnd)
      : host_(host), hwnd_(hwnd), lifetime_(host->AccessibleLifetime()) {}

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
    if (!object) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IUnknown || iid == IID_IDispatch || iid == IID_IAccessible) {
      *object = static_cast<IAccessible*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG value = --references_;
    if (value == 0) delete this;
    return value;
  }

  HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* count) override {
    if (!count) return E_POINTER;
    *count = 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override {
    return E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override {
    return E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*,
                                   EXCEPINFO*, UINT*) override {
    return E_NOTIMPL;
  }

  HRESULT STDMETHODCALLTYPE get_accParent(IDispatch** parent) override {
    if (!parent) return E_POINTER;
    *parent = nullptr;
    return S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE get_accChildCount(long* count) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    if (!count) return E_POINTER;
    *count = std::max(0, host_->AccessibleChildCount());
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE get_accChild(VARIANT, IDispatch** child) override {
    if (!child) return E_POINTER;
    *child = nullptr;
    return S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE get_accName(VARIANT child, BSTR* name) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    if (!name) return E_POINTER;
    *name = nullptr;
    int index = -1;
    if (!ChildIndex(child, host_->AccessibleChildCount(), &index)) return E_INVALIDARG;
    const std::wstring value =
        index < 0 ? host_->AccessibleWindowName() : Node(index).name;
    *name = SysAllocString(value.c_str());
    return *name ? S_OK : E_OUTOFMEMORY;
  }
  HRESULT STDMETHODCALLTYPE get_accValue(VARIANT child, BSTR* value) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    if (!value) return E_POINTER;
    *value = nullptr;
    int index = -1;
    if (!ChildIndex(child, host_->AccessibleChildCount(), &index) || index < 0) {
      return S_FALSE;
    }
    const std::wstring text = Node(index).value;
    if (text.empty()) return S_FALSE;
    *value = SysAllocString(text.c_str());
    return *value ? S_OK : E_OUTOFMEMORY;
  }
  HRESULT STDMETHODCALLTYPE get_accDescription(VARIANT child, BSTR* description) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    if (!description) return E_POINTER;
    *description = nullptr;
    int index = -1;
    if (!ChildIndex(child, host_->AccessibleChildCount(), &index) || index < 0) {
      return S_FALSE;
    }
    const std::wstring text = Node(index).description;
    if (text.empty()) return S_FALSE;
    *description = SysAllocString(text.c_str());
    return *description ? S_OK : E_OUTOFMEMORY;
  }
  HRESULT STDMETHODCALLTYPE get_accRole(VARIANT child, VARIANT* role) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    if (!role) return E_POINTER;
    VariantInit(role);
    int index = -1;
    if (!ChildIndex(child, host_->AccessibleChildCount(), &index)) return E_INVALIDARG;
    role->vt = VT_I4;
    role->lVal = index < 0 ? ROLE_SYSTEM_WINDOW : RoleFor(Node(index).role);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE get_accState(VARIANT child, VARIANT* state) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    if (!state) return E_POINTER;
    VariantInit(state);
    int index = -1;
    if (!ChildIndex(child, host_->AccessibleChildCount(), &index)) return E_INVALIDARG;
    long flags = 0;
    if (index < 0) {
      flags = 0;
    } else {
      const AccessibleNode node = Node(index);
      flags |= STATE_SYSTEM_FOCUSABLE;
      if (node.focused) flags |= STATE_SYSTEM_FOCUSED;
      if (node.disabled) flags |= STATE_SYSTEM_UNAVAILABLE;
      if (node.selected) flags |= STATE_SYSTEM_SELECTED;
      if (node.checked) flags |= STATE_SYSTEM_CHECKED;
      if (node.rect.Width() <= 0.0f || node.rect.Height() <= 0.0f) flags |= STATE_SYSTEM_INVISIBLE;
    }
    state->vt = VT_I4;
    state->lVal = flags;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE get_accHelp(VARIANT, BSTR* help) override {
    if (!help) return E_POINTER;
    *help = nullptr;
    return S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE get_accHelpTopic(BSTR* file, VARIANT, long* topic) override {
    if (file) *file = nullptr;
    if (topic) *topic = 0;
    return S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE get_accKeyboardShortcut(VARIANT, BSTR* shortcut) override {
    if (!shortcut) return E_POINTER;
    *shortcut = nullptr;
    return S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE get_accFocus(VARIANT* child) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    if (!child) return E_POINTER;
    VariantInit(child);
    const int count = host_->AccessibleChildCount();
    for (int i = 0; i < count; ++i) {
      const AccessibleNode node = Node(i);
      if (node.focused) {
        child->vt = VT_I4;
        child->lVal = node.child_id;
        return S_OK;
      }
    }
    child->vt = VT_I4;
    child->lVal = CHILDID_SELF;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE get_accSelection(VARIANT* child) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    if (!child) return E_POINTER;
    VariantInit(child);
    const int count = host_->AccessibleChildCount();
    for (int i = 0; i < count; ++i) {
      const AccessibleNode node = Node(i);
      if (node.selected) {
        child->vt = VT_I4;
        child->lVal = node.child_id;
        return S_OK;
      }
    }
    child->vt = VT_EMPTY;
    return S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE get_accDefaultAction(VARIANT child, BSTR* action) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    if (!action) return E_POINTER;
    *action = nullptr;
    int index = -1;
    if (!ChildIndex(child, host_->AccessibleChildCount(), &index) || index < 0) {
      return S_FALSE;
    }
    const std::wstring role = Node(index).role;
    if (role == L"edit" || role == L"tab") return S_FALSE;
    *action = SysAllocString(L"Activate");
    return *action ? S_OK : E_OUTOFMEMORY;
  }
  HRESULT STDMETHODCALLTYPE accSelect(long flags, VARIANT child) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    int index = -1;
    if (!ChildIndex(child, host_->AccessibleChildCount(), &index) || index < 0) {
      return E_INVALIDARG;
    }
    if ((flags & SELFLAG_TAKEFOCUS) != 0) {
      host_->AccessibleFocus(Node(index).action_id);
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE accLocation(long* left, long* top, long* width, long* height,
                                        VARIANT child) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    if (!left || !top || !width || !height) return E_POINTER;
    int index = -1;
    if (!ChildIndex(child, host_->AccessibleChildCount(), &index) || index < 0) {
      RECT client{};
      GetClientRect(hwnd_, &client);
      POINT origin{0, 0};
      ClientToScreen(hwnd_, &origin);
      *left = origin.x;
      *top = origin.y;
      *width = client.right;
      *height = client.bottom;
      return S_OK;
    }
    const AccessibleNode node = Node(index);
    const float dpi = static_cast<float>(GetDpiForWindow(hwnd_));
    const float scale = (dpi > 0.0f ? dpi : 96.0f) / 96.0f;
    POINT origin{0, 0};
    ClientToScreen(hwnd_, &origin);
    *left = origin.x + static_cast<long>(std::lround(node.rect.left * scale));
    *top = origin.y + static_cast<long>(std::lround(node.rect.top * scale));
    *width = static_cast<long>(std::lround(node.rect.Width() * scale));
    *height = static_cast<long>(std::lround(node.rect.Height() * scale));
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE accNavigate(long direction, VARIANT start,
                                        VARIANT* destination) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    if (!destination) return E_POINTER;
    VariantInit(destination);
    int index = -1;
    if (!ChildIndex(start, host_->AccessibleChildCount(), &index)) return E_INVALIDARG;
    const int count = host_->AccessibleChildCount();
    int target = -1;
    if (direction == NAVDIR_FIRSTCHILD) target = count > 0 ? 0 : -1;
    else if (direction == NAVDIR_LASTCHILD) target = count > 0 ? count - 1 : -1;
    else if (direction == NAVDIR_NEXT) target = index < 0 ? 0 : index + 1;
    else if (direction == NAVDIR_PREVIOUS) target = index <= 0 ? -1 : index - 1;
    if (target < 0 || target >= count) return S_FALSE;
    destination->vt = VT_I4;
    destination->lVal = Node(target).child_id;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE accHitTest(long screen_x, long screen_y, VARIANT* child) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    if (!child) return E_POINTER;
    VariantInit(child);
    POINT point{screen_x, screen_y};
    ScreenToClient(hwnd_, &point);
    const float dpi = static_cast<float>(GetDpiForWindow(hwnd_));
    const float scale = (dpi > 0.0f ? dpi : 96.0f) / 96.0f;
    int action = 0;
    if (host_->AccessibleHitTest(point.x / scale, point.y / scale, &action)) {
      const int count = host_->AccessibleChildCount();
      for (int i = 0; i < count; ++i) {
        const AccessibleNode node = Node(i);
        if (node.action_id == action) {
          child->vt = VT_I4;
          child->lVal = node.child_id;
          return S_OK;
        }
      }
    }
    child->vt = VT_I4;
    child->lVal = CHILDID_SELF;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE accDoDefaultAction(VARIANT child) override {
    if (lifetime_.expired()) return CO_E_OBJNOTCONNECTED;
    int index = -1;
    if (!ChildIndex(child, host_->AccessibleChildCount(), &index) || index < 0) {
      return E_INVALIDARG;
    }
    host_->AccessibleInvoke(Node(index).action_id);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE put_accValue(VARIANT, BSTR) override { return E_NOTIMPL; }

 private:
  AccessibleNode Node(int index) const {
    AccessibleNode node;
    if (index >= 0) host_->AccessibleChild(index, &node);
    return node;
  }

  AccessibleHost* host_ = nullptr;
  HWND hwnd_ = nullptr;
  std::weak_ptr<const int> lifetime_;
  std::atomic<ULONG> references_{1};
};

}  // namespace

HRESULT CreateAccessible(AccessibleHost* host, IAccessible** accessible) {
  if (!host || !accessible) return E_POINTER;
  *accessible = new (std::nothrow) AccessibleObject(host, host->AccessibleHwnd());
  return *accessible ? S_OK : E_OUTOFMEMORY;
}

}  // namespace dw::ui
