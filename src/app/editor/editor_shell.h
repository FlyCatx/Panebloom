// 模板编辑窗口、撤销历史与预览。主要接口为 Show、ApplyPreferences、OnLanguageChanged。
// 窗口和控件由创建线程管理，宿主传入的服务在窗口存续期间保持有效。
#pragma once

#include <windows.h>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "editor/editor_document.h"
#include "editor/editor_layout.h"
#include "config/config.h"
#include "gfx/image_asset.h"
#include "gfx/render_device.h"
#include "ui/window.h"
#include "window/widget_window.h"

namespace dw::app {

// 功能：原生组件模板设计器。文档、部署实例和用户内容分离；编辑器只维护
// 模板工作副本，部署通过宿主回调写入配置，不直接改用户内容。
// 结构：左侧图层树/工具箱、中间可缩放画布、右侧属性、顶部文件/历史/预览/
// 部署工具条；预览复用 scene 编译器和现有 WidgetWindow 渲染路径。
class EditorShell final : public ui::Window {
 public:
  EditorShell() = default;
  ~EditorShell() override;
  EditorShell(const EditorShell&) = delete;
  EditorShell& operator=(const EditorShell&) = delete;

  using DeployCallback = std::function<bool(const editor::Document&, std::string*)>;

  bool Show(HWND owner, gfx::RenderDevice* render_device, ui::ThemePreference theme,
            const std::string& accent, const std::filesystem::path& config_dir,
            const std::filesystem::path& data_dir, const config::Theme& scene_theme,
            DeployCallback deploy, std::string* error);
  void ApplyPreferences(ui::ThemePreference theme, const std::string& accent);
  void OnLanguageChanged();
  bool CaptureToPng(const std::filesystem::path& path, std::string* error);
  // 功能：在真实编辑器窗口上执行画布拖拽、Ctrl+Z/Ctrl+Y 与保存重开验收，
  // 返回 JSON 摘要。仅用于显式验收命令。
  bool RunInteractionAcceptance(const std::filesystem::path& directory,
                                std::string* result, std::string* error);
  bool HasUnsavedChanges() const;
  // 功能：退出程序前保存模板；失败保留窗口和草稿。
  bool SaveForExit(std::string* error);

 protected:
  void OnPaint(ui::Canvas& canvas) override;
  bool OnMouseDown(float x, float y, int button) override;
  void OnMouseMove(float x, float y, bool down) override;
  void OnMouseUp(float x, float y, int button) override;
  bool OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) override;
  LRESULT OnMessage(UINT message, WPARAM wparam, LPARAM lparam) override;
  bool OnClose() override;
  void OnDestroyed() override;

 private:
  struct RectButton {
    int id = 0;
    ui::RectF rect;
    std::wstring label;
    bool selected = false;
    bool disabled = false;
  };
  struct CanvasLayout {
    ui::RectF region;
    ui::RectF document;
    float scale = 1.0f;
  };

  editor::Node* SelectedNode();
  const editor::Node* SelectedNode() const;
  void PushHistory();
  void RestoreHistory(size_t index);
  bool Dirty() const;
  void NewTemplate();
  void OpenTemplate();
  void SaveTemplate();
  void DeployTemplate();
  void TogglePreview();
  bool CreatePreview(std::string* error);
  void ClosePreview();
  void AddNode(editor::NodeType type);
  void DeleteSelected();
  void EditNodeText();
  void EditNodeNumber(int field);
  void EditNodeColor(bool fill);
  void EditNodeBinding();
  void EditNodeImage();
  void DrawToolbar(ui::Canvas& canvas, const ui::RectF& body);
  void DrawPalette(ui::Canvas& canvas, const ui::RectF& tree);
  void DrawTree(ui::Canvas& canvas, const ui::RectF& tree);
  void DrawCanvas(ui::Canvas& canvas, const ui::RectF& center);
  void DrawInspector(ui::Canvas& canvas, const ui::RectF& inspector);
  void DrawNode(ui::Canvas& canvas, const editor::Node& node, const CanvasLayout& layout,
                bool selected);
  void ShowStatus(const std::string& text, bool error);
  std::wstring DisplayName(const editor::Node& node) const;

  // 工具条命令的文字、可用状态与溢出菜单；绘制、命中和菜单共用同一来源。
  std::wstring CommandLabel(int command) const;
  bool CommandEnabled(int command) const;
  bool CommandPrimary(int command) const;
  void ShowToolbarOverflow();
  void DispatchCommand(int command);
  void LogState(const char* event) const;

  // 功能：编辑器图片资源的异步请求、定时轮询和文档代次清理。
  struct ImageEntry {
    std::string path;
    uint64_t epoch = 0;
    std::shared_ptr<gfx::ImageAsset> asset;
  };
  void EnsureImageAsset(const editor::Node& node);
  void PollImageAssets();
  void ClearImageAssets();
  bool WaitForImages(int timeout_ms);
  void RefreshNodeImage(editor::Node* node);

  gfx::RenderDevice* render_device_ = nullptr;
  HWND owner_ = nullptr;
  ui::ThemePreference theme_preference_;
  std::string accent_;
  std::filesystem::path config_dir_;
  std::filesystem::path data_dir_;
  config::Theme scene_theme_;
  DeployCallback deploy_;
  editor::Document document_;
  editor::DirtyTracker dirty_;
  std::vector<editor::Document> history_;
  size_t history_index_ = 0;
  std::string selected_id_;
  std::string status_;
  bool status_error_ = false;
  bool dragging_canvas_ = false;
  bool moving_node_ = false;
  bool resizing_node_ = false;
  bool dirty_preview_ = false;
  POINT drag_start_{};
  editor::Node drag_start_node_;
  double zoom_ = 1.0;
  int hover_id_ = 0;
  int pressed_id_ = 0;
  CanvasLayout layout_;
  editor::EditorLayout panels_;
  editor::ToolbarLayout toolbar_;
  std::vector<RectButton> buttons_;
  std::vector<std::pair<std::string, ui::RectF>> tree_hits_;
  std::vector<editor::InspectorHit> inspector_hits_;
  // 只在显式验收中统计；正常绘制不记录用户正文。
  int images_drawn_ = 0;
  int image_errors_ = 0;
  std::unique_ptr<gfx::ImageAssetService> image_service_;
  std::map<std::string, ImageEntry> image_entries_;
  uint64_t image_epoch_ = 1;
  ID2D1RenderTarget* image_target_ = nullptr;
  bool image_timer_ = false;
  std::unique_ptr<window::WidgetWindow> preview_;
};

}  // namespace dw::app
