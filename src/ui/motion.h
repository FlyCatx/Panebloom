// 所有短过渡遵守系统偏好，高对比度模式直接显示最终状态。
#pragma once
#include <windows.h>
namespace dw::ui {
inline UINT MotionDuration(int ms) {
  BOOL animate = FALSE;
  HIGHCONTRASTW hc{sizeof(HIGHCONTRASTW)};
  if (ms <= 0 || !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animate,0) || !animate ||
      !SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0) || (hc.dwFlags & HCF_HIGHCONTRASTON))
    return 0;
  return static_cast<UINT>(ms);
}
}
