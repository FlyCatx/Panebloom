// 桌面收纳的宿主入口。视图随窗口的场景回调释放。
#pragma once
#include "window/widget_window.h"

namespace dw::app { class App; }
namespace dw::organizer {
void RefreshViews();
void Rename(app::App& host,config::Widget card);
void Attach(app::App& host,window::WidgetWindow& window, window::WidgetWindow::SceneProvider base);
}
