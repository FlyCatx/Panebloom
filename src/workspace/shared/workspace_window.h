// 统一自绘工作区的标题栏、隐藏策略和滚轮换算，窗口状态由派生类持有。
#pragma once
#include "ui/window.h"
namespace dw::app {
class WorkspaceWindow : public ui::Window {
 protected:
  static Options WorkspaceOptions(const wchar_t* name) {
    Options options;
    options.class_name = name;
    options.close_hides = true;
    options.inset_sidebar = true;
    return options;
  }
  static float WheelDistance(int delta, float step) {
    return -static_cast<float>(delta) * step / WHEEL_DELTA;
  }
};
}
