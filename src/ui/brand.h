// 系统持有共享图标，窗口及托盘不释放句柄。
#pragma once
#include <windows.h>
namespace dw::ui {
inline HICON BrandIcon(bool small, int size = 0) {
  return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101),
    IMAGE_ICON, size ? size : GetSystemMetrics(small ? SM_CXSMICON : SM_CXICON),
    size ? size : GetSystemMetrics(small ? SM_CYSMICON : SM_CYICON), LR_SHARED));
}
}
