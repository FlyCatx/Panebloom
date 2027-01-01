// 待办浮层的布局和交互。主要接口为 Open、Close、Reposition。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "content/content_store.h"
#include "runtime/panel_service.h"
#include "ui/secondary_panel_window.h"

namespace dw::app {

// 功能：待办清单的详情面板。读取宿主唯一的 ContentStore，新增/勾选后立即
// 通过同一存储原子提交；面板不持有第二份任务数据。
// 生命周期：PanelService 拥有；窗口关闭回调只标记关闭，不销毁自身。
class TodoPanel final : public runtime::PanelInstance {
 public:
  TodoPanel(content::Store* store, std::string list_id,
            ui::ThemePreference theme, std::string accent,
            std::function<void()> on_content_changed, std::string date = {});
  ~TodoPanel() override;

  bool Open(const runtime::PanelSpec& spec, std::function<void()> on_closed,
            std::string* error) override;
  void Close() override;
  void Reposition(const runtime::PanelSpec& spec) override;
  void Refresh() override;
  bool open() const override;
  HWND hwnd() const override;

  // 验收辅助：返回某一任务行的客户端 DIP 命中矩形，不修改内容。
  bool TaskHitForTesting(const std::string& task_id, ui::RectF* rect) const;

 private:
  struct Hit {
    enum class Kind { kTask, kAdd };
    Kind kind = Kind::kTask;
    std::string task_id;
    ui::RectF rect;
  };
  void Draw(ui::Canvas& canvas, const ui::RectF& content);
  bool Click(float x, float y);
  void AddTask();
  void ToggleTask(const std::string& task_id);
  void SetStatus(const std::string& text, bool error);
  void RebuildTitle();
  std::string ListName() const;

  content::Store* store_ = nullptr;
  std::string list_id_;
  std::string date_;
  ui::ThemePreference theme_;
  std::string accent_;
  std::string status_;
  bool status_error_ = false;
  std::function<void()> on_content_changed_;
  std::unique_ptr<ui::SecondaryPanelWindow> window_;
  std::vector<Hit> hits_;
};

}  // namespace dw::app
