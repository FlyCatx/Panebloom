/*
 * 功能：原生组件模板设计器的窗口、画布、图层树、属性面板与命令历史。
 * 结构：EditorShell 拥有模板工作副本与历史；预览创建独立 WidgetWindow，
 * 部署通过宿主回调提交，不直接改正在运行的桌面实例。
 * 主要函数：Show、OnPaint、OnMouseDown/Move/Up、SaveTemplate、DeployTemplate。
 * 生命周期：文档和工作副本只在本窗口；窗口销毁时关闭预览并保留磁盘模板。
 */
#include "app/editor_shell.h"

#include <commdlg.h>
#include <windowsx.h>
#include <wincodec.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

#include "app/input_dialog.h"
#include "common/log.h"
#include "common/path.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "gfx/window_capture.h"
#include "i18n/localization.h"
#include "ui/controls.h"
#include "ui/geometry.h"
#include "ui/menu.h"

namespace dw::app {
namespace {

constexpr wchar_t kWindowClass[] = L"DesktopWidget.EditorShell.UI";

std::wstring WF(i18n::S id) { return Utf8ToUtf16(std::string(i18n::T(id))); }

int64_t ElapsedMs(std::chrono::steady_clock::time_point started) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now() - started)
      .count();
}
std::wstring W(const char* text) { return Utf8ToUtf16(std::string(text)); }

bool SameRect(const ui::RectF& rect, float x, float y) { return rect.Contains(x, y); }

ui::ControlState StateFor(bool hover, bool pressed, bool selected, bool disabled = false) {
  ui::ControlState state;
  state.hover = hover;
  state.pressed = pressed;
  state.selected = selected;
  state.disabled = disabled;
  return state;
}

}  // namespace

EditorShell::~EditorShell() {
  ClosePreview();
  if (image_service_) image_service_->Stop();
}

bool EditorShell::Show(HWND owner, gfx::RenderDevice* render_device, ui::ThemePreference theme,
                       const std::string& accent, const std::filesystem::path& config_dir,
                       const std::filesystem::path& data_dir, const config::Theme& scene_theme,
                       DeployCallback deploy, std::string* error) {
  render_device_ = render_device;
  owner_ = owner;
  theme_preference_ = theme;
  accent_ = accent;
  config_dir_ = config_dir;
  data_dir_ = data_dir;
  scene_theme_ = scene_theme;
  deploy_ = std::move(deploy);
  if (!image_service_) image_service_ = std::make_unique<gfx::ImageAssetService>();
  image_service_->Start();
  if (hwnd()) {
    ShowWindow(hwnd(), SW_SHOWNORMAL);
    SetForegroundWindow(hwnd());
    LogInfo("editor.open.reuse");
    return true;
  }
  const auto started = std::chrono::steady_clock::now();
  LogInfo("editor.open.begin");
  ui::Window::Options options;
  options.class_name = kWindowClass;
  options.title = WF(i18n::S::kEditorShellTitle);
  options.width_dip = 1200;
  options.height_dip = 800;
  options.min_width_dip = 900;
  options.min_height_dip = 600;
  options.close_hides = false;
  options.render_device = render_device;
  // 功能：Create 内部会同步触发首帧绘制，先准备文档与历史，避免绘制半初始化状态。
  // 每一步记录耗时与状态码，不记录用户正文；卡死时可定位最后一个完成步骤。
  NewTemplate();
  LogInfo("editor.open.step",
          {{"step", "document"}, {"ms", std::to_string(ElapsedMs(started))}});
  if (!Create(owner, options, error)) {
    LogError("editor.open.failed",
             {{"step", "create"}, {"ms", std::to_string(ElapsedMs(started))}});
    return false;
  }
  LogInfo("editor.open.step",
          {{"step", "window"}, {"ms", std::to_string(ElapsedMs(started))}});
  SetTheme(theme, accent);
  LogInfo("editor.open.step",
          {{"step", "theme"}, {"ms", std::to_string(ElapsedMs(started))}});
  LogInfo("editor.open.ready",
          {{"ms", std::to_string(ElapsedMs(started))}, {"backend", backend_name()}});
  return true;
}

void EditorShell::ApplyPreferences(ui::ThemePreference theme, const std::string& accent) {
  if (!hwnd()) return;
  SetTheme(theme, accent);
}

void EditorShell::OnLanguageChanged() {
  if (!hwnd()) return;
  SetTitle(WF(i18n::S::kEditorShellTitle));
  Invalidate();
}

bool EditorShell::CaptureToPng(const std::filesystem::path& path, std::string* error) {
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  std::string capture_error;
  if (!CaptureFrame(&pixels, &width, &height, &capture_error)) {
    if (error) *error = capture_error;
    return false;
  }
  Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
  HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&wic));
  if (FAILED(hr)) {
    if (error) *error = "WIC factory creation failed";
    return false;
  }
  Microsoft::WRL::ComPtr<IWICBitmap> bitmap;
  hr = wic->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppPBGRA, width * 4,
                                   static_cast<UINT>(pixels.size()), pixels.data(), &bitmap);
  if (FAILED(hr)) {
    if (error) *error = "WIC bitmap creation failed";
    return false;
  }
  Microsoft::WRL::ComPtr<IWICStream> stream;
  if (FAILED(wic->CreateStream(&stream)) ||
      FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) {
    if (error) *error = "cannot open editor capture output";
    return false;
  }
  Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
  if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
      FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) {
    if (error) *error = "PNG encoder initialization failed";
    return false;
  }
  Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
  if (FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
      FAILED(frame->SetSize(width, height)) ||
      FAILED(frame->WriteSource(bitmap.Get(), nullptr)) || FAILED(frame->Commit()) ||
      FAILED(encoder->Commit())) {
    if (error) *error = "PNG commit failed";
    return false;
  }
  return true;
}

bool EditorShell::OnClose() {
  if (Dirty()) {
    const int choice =
        MessageBoxW(hwnd(), L"模板有未保存的修改。选择“是”保存后关闭，"
                            L"“否”放弃修改，“取消”返回编辑。",
                    WF(i18n::S::kEditorShellTitle).c_str(),
                    MB_YESNOCANCEL | MB_ICONWARNING | MB_DEFBUTTON3);
    if (choice == IDCANCEL) return true;
    if (choice == IDYES) {
      SaveTemplate();
      if (Dirty()) return true;
    }
  }
  ClosePreview();
  Destroy();
  return true;
}

void EditorShell::OnDestroyed() {
  ClosePreview();
  if (hwnd()) KillTimer(hwnd(), 2);
  image_timer_ = false;
  if (image_service_) image_service_->Stop();
  ClearImageAssets();
  buttons_.clear();
  tree_hits_.clear();
  inspector_hits_.clear();
}

bool EditorShell::RunInteractionAcceptance(const std::filesystem::path& directory,
                                           std::string* result, std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  document_.template_id = "interaction-template";
  document_.width = 320;
  document_.height = 180;
  document_.nodes.clear();
  editor::Node text;
  text.id = "text-interaction";
  text.type = editor::NodeType::kText;
  text.x = 20;
  text.y = 20;
  text.width = 200;
  text.height = 48;
  text.text = "拖拽验收";
  text.font_size = 24;
  text.color = "#F5F8FF";
  document_.nodes.push_back(text);
  // 图片节点使用与部署相同的受限相对路径，验收会检查真实解码绘制次数。
  const std::filesystem::path asset_dir = config_dir_ / L"templates" / document_.template_id;
  std::string asset_error;
  if (!path::EnsureDirectory(asset_dir, &asset_error)) {
    if (error) *error = asset_error;
    return false;
  }
  std::vector<uint8_t> image_pixels(16 * 16 * 4);
  for (size_t i = 0; i + 3 < image_pixels.size(); i += 4) {
    const bool checker = ((i / 4) % 16 + (i / 4) / 16) % 2 == 0;
    image_pixels[i] = checker ? 40 : 230;
    image_pixels[i + 1] = checker ? 120 : 120;
    image_pixels[i + 2] = checker ? 220 : 40;
    image_pixels[i + 3] = 255;
  }
  if (!gfx::EncodeBgraPng(image_pixels, 16, 16, (asset_dir / L"pixel.png").wstring(),
                          &asset_error)) {
    if (error) *error = asset_error;
    return false;
  }
  editor::Node image_node;
  image_node.id = "image-interaction";
  image_node.type = editor::NodeType::kImage;
  image_node.x = 236;
  image_node.y = 116;
  image_node.width = 64;
  image_node.height = 48;
  image_node.image = "templates/" + document_.template_id + "/pixel.png";
  document_.nodes.push_back(image_node);
  selected_id_ = text.id;
  history_.clear();
  history_.push_back(document_);
  history_index_ = 0;
  dirty_.Reset();
  images_drawn_ = 0;
  image_errors_ = 0;
  zoom_ = 1.0;
  Invalidate();
  // 首帧触发异步请求；等待后台解码完成后再截取带图片的最终基线。
  if (!CaptureToPng(directory / L"editor-interaction-before.png", error)) return false;
  if (!WaitForImages(2000)) {
    if (error) *error = "editor image decode did not finish within 2 seconds";
    return false;
  }
  if (!CaptureToPng(directory / L"editor-interaction-before.png", error)) return false;
  // 真实图片节点必须经过后台解码 + 图形线程上传；至少成功绘制一次。
  if (images_drawn_ < 1) {
    if (error) *error = "editor did not draw the image node through the asset service";
    return false;
  }
  if (image_errors_ != 0) {
    if (error) *error = "editor image node failed to decode";
    return false;
  }
  if (layout_.scale <= 0.0f || layout_.document.Width() <= 0.0f) {
    if (error) *error = "editor canvas layout is unavailable";
    return false;
  }
  editor::Node* node = SelectedNode();
  if (!node) {
    if (error) *error = "editor selection was lost";
    return false;
  }
  const double before_x = node->x;
  const double before_y = node->y;
  const float start_x =
      layout_.document.left + static_cast<float>(node->x + node->width * 0.5) * layout_.scale;
  const float start_y =
      layout_.document.top + static_cast<float>(node->y + node->height * 0.5) * layout_.scale;
  OnMouseDown(start_x, start_y, 0);
  OnMouseMove(start_x + 36.0f, start_y + 24.0f, true);
  OnMouseUp(start_x + 36.0f, start_y + 24.0f, 0);
  node = SelectedNode();
  if (!node) {
    if (error) *error = "editor selection disappeared after drag";
    return false;
  }
  const double after_x = node->x;
  const double after_y = node->y;
  if (std::abs(after_x - before_x) < 1.0 && std::abs(after_y - before_y) < 1.0) {
    if (error) *error = "canvas drag did not move the node";
    return false;
  }
  BYTE keyboard[256] = {};
  GetKeyboardState(keyboard);
  keyboard[VK_CONTROL] = 0x80;
  SetKeyboardState(keyboard);
  OnKeyDown('Z', 1, 0);
  keyboard[VK_CONTROL] = 0;
  SetKeyboardState(keyboard);
  node = SelectedNode();
  const double undo_x = node ? node->x : -1.0;
  if (!node || std::abs(undo_x - before_x) > 0.01) {
    if (error) *error = "Ctrl+Z did not restore the drag";
    return false;
  }
  GetKeyboardState(keyboard);
  keyboard[VK_CONTROL] = 0x80;
  SetKeyboardState(keyboard);
  OnKeyDown('Y', 1, 0);
  keyboard[VK_CONTROL] = 0;
  SetKeyboardState(keyboard);
  node = SelectedNode();
  const double redo_x = node ? node->x : -1.0;
  if (!node || std::abs(redo_x - after_x) > 0.01) {
    if (error) *error = "Ctrl+Y did not restore the dragged position";
    return false;
  }
  // 撤销再重做后仍应处于“有修改”状态；脏标记由内容签名而不是历史索引决定。
  if (!Dirty()) {
    if (error) *error = "editor did not report unsaved changes after editing";
    return false;
  }
  const std::filesystem::path templates = directory / L"templates";
  if (!editor::SaveDocument(templates, document_, error)) return false;
  dirty_.MarkSaved(document_);
  if (Dirty()) {
    if (error) *error = "editor still reported unsaved changes after a successful save";
    return false;
  }
  editor::Document reopened;
  if (!editor::LoadDocument(templates / "interaction-template.json", &reopened, error)) {
    return false;
  }
  if (reopened.nodes.size() != document_.nodes.size() ||
      std::abs(reopened.nodes.front().x - after_x) > 0.01) {
    if (error) *error = "reopened template lost the dragged position";
    return false;
  }
  if (reopened.nodes.back().image != image_node.image) {
    if (error) *error = "reopened template lost the image resource reference";
    return false;
  }
  // 撤销/重做会重建文档资源；触发请求并等待后再截取 after，避免把加载占位当成结果。
  if (!CaptureToPng(directory / L"editor-interaction-after.png", error)) return false;
  if (!WaitForImages(2000)) {
    if (error) *error = "editor image decode after history restore did not finish";
    return false;
  }
  if (!CaptureToPng(directory / L"editor-interaction-after.png", error)) return false;

  // 关闭并重开一次：验证窗口销毁后状态清理，以及新窗口首帧前文档已就绪。
  LogState("editor.close_reopen.begin");
  Destroy();
  if (hwnd()) {
    if (error) *error = "editor window was not destroyed";
    return false;
  }
  if (!Show(owner_, render_device_, theme_preference_, accent_, config_dir_, data_dir_,
            scene_theme_, deploy_, error)) {
    return false;
  }
  if (!editor::LoadDocument(templates / "interaction-template.json", &document_, error)) {
    return false;
  }
  selected_id_.clear();
  history_.clear();
  history_index_ = 0;
  PushHistory();
  dirty_.MarkSaved(document_);
  zoom_ = 1.0;
  Invalidate();
  // 首帧触发重开后的异步请求，等待完成后再截取稳定画面。
  if (!CaptureToPng(directory / L"editor-interaction-reopened.png", error)) return false;
  if (!WaitForImages(2000)) {
    if (error) *error = "reopened editor image decode did not finish";
    return false;
  }
  if (Dirty() || document_.nodes.size() != reopened.nodes.size()) {
    if (error) *error = "reopened editor did not restore the saved template";
    return false;
  }
  if (!CaptureToPng(directory / L"editor-interaction-reopened.png", error)) return false;
  LogState("editor.close_reopen.done");
  if (result) {
    *result = "{\"ok\":true,\"before_x\":" + std::to_string(before_x) +
              ",\"after_x\":" + std::to_string(after_x) +
              ",\"undo_x\":" + std::to_string(undo_x) +
              ",\"redo_x\":" + std::to_string(redo_x) +
              ",\"nodes\":" + std::to_string(document_.nodes.size()) +
              ",\"images_drawn\":" + std::to_string(images_drawn_) +
              ",\"reload\":true,\"reopen\":true}";
  }
  return true;
}

bool EditorShell::HasUnsavedChanges() const { return Dirty(); }

bool EditorShell::SaveForExit(std::string* error) {
  if (!Dirty()) return true;
  if (!editor::SaveDocument(editor::TemplatesDirectory(data_dir_), document_, error)) {
    return false;
  }
  dirty_.MarkSaved(document_);
  return true;
}

bool EditorShell::Dirty() const { return dirty_.Dirty(document_); }

editor::Node* EditorShell::SelectedNode() {
  for (auto& node : document_.nodes) {
    if (node.id == selected_id_) return &node;
  }
  return nullptr;
}

const editor::Node* EditorShell::SelectedNode() const {
  for (const auto& node : document_.nodes) {
    if (node.id == selected_id_) return &node;
  }
  return nullptr;
}

void EditorShell::PushHistory() {
  if (!history_.empty() && history_index_ + 1 < history_.size()) {
    history_.erase(history_.begin() + static_cast<ptrdiff_t>(history_index_ + 1),
                   history_.end());
  }
  history_.push_back(document_);
  if (history_.size() > 100) history_.erase(history_.begin());
  history_index_ = history_.size() - 1;
}

void EditorShell::RestoreHistory(size_t index) {
  if (index >= history_.size()) return;
  ClearImageAssets();
  history_index_ = index;
  document_ = history_[index];
  if (!SelectedNode()) selected_id_.clear();
  Invalidate();
}

void EditorShell::ShowStatus(const std::string& text, bool error) {
  status_ = text;
  status_error_ = error;
  Invalidate();
}

void EditorShell::NewTemplate() {
  ClearImageAssets();
  document_ = editor::Document{};
  document_.template_id = editor::NewTemplateId();
  document_.width = 320;
  document_.height = 180;
  editor::Node node;
  node.id = "text-1";
  node.type = editor::NodeType::kText;
  node.x = 24;
  node.y = 24;
  node.width = 272;
  node.height = 48;
  node.text = "选择节点后在右侧编辑内容";
  node.font_size = 22;
  node.color = "#F5F8FF";
  document_.nodes.push_back(node);
  selected_id_ = node.id;
  history_.clear();
  history_index_ = 0;
  PushHistory();
  // 新建模板尚未写入磁盘，脏状态从头开始；保存成功后由内容签名清除。
  dirty_.Reset();
  status_ = "已新建模板";
  status_error_ = false;
  SetTitle(WF(i18n::S::kEditorShellTitle));
  LogState("editor.state.new");
  Invalidate();
}

void EditorShell::OpenTemplate() {
  const auto ids = editor::ListTemplateIds(editor::TemplatesDirectory(data_dir_));
  if (ids.empty()) {
    ShowStatus("模板目录中没有可打开的模板", true);
    return;
  }
  std::vector<InputField> fields;
  std::vector<std::wstring> choices;
  for (const auto& id : ids) choices.push_back(Utf8ToUtf16(id));
  fields.push_back({L"模板", Utf8ToUtf16(ids.front()), false, choices});
  if (!ShowInputDialog(hwnd(), L"打开模板", &fields)) return;
  const std::string id = Utf16ToUtf8(fields[0].value);
  editor::Document loaded;
  std::string error;
  if (!editor::LoadDocument(editor::TemplatesDirectory(data_dir_) / (id + ".json"), &loaded,
                            &error)) {
    ShowStatus(error, true);
    return;
  }
  ClearImageAssets();
  document_ = std::move(loaded);
  selected_id_.clear();
  zoom_ = 1.0;
  history_.clear();
  history_index_ = 0;
  PushHistory();
  dirty_.MarkSaved(document_);
  SetTitle(Utf8ToUtf16(std::string(i18n::T(i18n::S::kEditorShellTitle)) + " - " +
                       document_.template_id));
  ShowStatus("已打开模板", false);
  LogState("editor.state.open");
}

void EditorShell::SaveTemplate() {
  std::string error;
  if (!editor::SaveDocument(editor::TemplatesDirectory(data_dir_), document_, &error)) {
    ShowStatus(error, true);
    return;
  }
  dirty_.MarkSaved(document_);
  ShowStatus("模板已保存", false);
  LogState("editor.state.save");
}

void EditorShell::DeployTemplate() {
  if (!deploy_) {
    ShowStatus("当前宿主未提供部署接口", true);
    return;
  }
  std::string error;
  if (!editor::SaveDocument(editor::TemplatesDirectory(data_dir_), document_, &error)) {
    ShowStatus(error, true);
    return;
  }
  dirty_.MarkSaved(document_);
  if (!deploy_(document_, &error)) {
    ShowStatus(error, true);
    return;
  }
  ShowStatus("已部署为桌面组件", false);
  LogState("editor.state.deploy");
}

void EditorShell::TogglePreview() {
  if (preview_) {
    ClosePreview();
    ShowStatus("预览已结束", false);
    return;
  }
  std::string error;
  if (CreatePreview(&error)) {
    ShowStatus("预览窗口已打开；再次点击结束预览", false);
  } else {
    ShowStatus(error, true);
  }
}

bool EditorShell::CreatePreview(std::string* error) {
  ClosePreview();
  if (!render_device_) {
    if (error) *error = "preview requires a render device";
    return false;
  }
  // 预览使用独立的临时 WidgetWindow；不写配置、不修改桌面实例。
  window::WidgetWindow::RegisterWindowClasses();
  config::Widget widget;
  widget.id = "editor-preview";
  widget.type = config::WidgetType::kTemplate;
  widget.template_id = document_.template_id;
  widget.width = document_.width;
  widget.height = document_.height;
  widget.layer = config::LayerMode::kOverlay;
  widget.topmost = true;
  widget.no_activate = false;
  widget.input = config::InputMode::kInteractive;
  widget.draggable = false;
  widget.panel = false;
  const UINT dpi = GetDpiForWindow(hwnd());
  RECT work{};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  const int width = static_cast<int>(std::lround(document_.width * dpi / 96.0));
  const int height = static_cast<int>(std::lround(document_.height * dpi / 96.0));
  RECT rect{work.left + (work.right - work.left - width) / 2,
            work.top + (work.bottom - work.top - height) / 2,
            work.left + (work.right - work.left - width) / 2 + width,
            work.top + (work.bottom - work.top - height) / 2 + height};
  auto preview = std::make_unique<window::WidgetWindow>();
  window::WindowCallbacks callbacks;
  if (!preview->Create(render_device_, widget, scene_theme_, rect, dpi, callbacks, error)) {
    return false;
  }
  preview->SetSceneProvider([this](std::vector<widget::HitRegion>*, int64_t* refresh) {
    if (refresh) *refresh = editor::NeedsClockRefresh(document_) ? 1000 : 0;
    scene::Scene scene;
    editor::BuildTemplateScene(document_, nullptr, NowUnixMs(), scene_theme_, &scene);
    return scene;
  });
  preview->SetTopmost(true);
  preview->RequestRender(0);
  preview_ = std::move(preview);
  return true;
}

void EditorShell::ClosePreview() {
  if (preview_) {
    preview_->Destroy();
    preview_.reset();
  }
}

void EditorShell::AddNode(editor::NodeType type) {
  editor::Node node;
  // 稳定唯一 ID：删除节点后再次新增不会复用可能仍被撤销历史引用的编号。
  node.id = editor::AllocateNodeId(document_, type);
  node.type = type;
  node.x = 24;
  node.y = 24;
  node.width = 160;
  node.height = 48;
  if (type == editor::NodeType::kRect) {
    node.fill = "#2A3A52";
    node.radius = 10;
  } else if (type == editor::NodeType::kText) {
    node.text = "文字";
    node.font_size = 20;
    node.color = "#F5F8FF";
  } else if (type == editor::NodeType::kDataText) {
    node.binding = "clock.localTime";
    node.font_size = 28;
    node.color = "#F5F8FF";
  } else {
    node.image = "resources/sample.png";
  }
  document_.nodes.push_back(node);
  selected_id_ = node.id;
  PushHistory();
  Invalidate();
}

void EditorShell::DeleteSelected() {
  if (selected_id_.empty()) return;
  auto& nodes = document_.nodes;
  nodes.erase(std::remove_if(nodes.begin(), nodes.end(),
                             [&](const editor::Node& node) { return node.id == selected_id_; }),
              nodes.end());
  selected_id_.clear();
  PushHistory();
  Invalidate();
}

void EditorShell::EditNodeText() {
  editor::Node* node = SelectedNode();
  if (!node) {
    ShowStatus("请先选择节点", true);
    return;
  }
  std::vector<InputField> fields;
  fields.push_back({L"文字", Utf8ToUtf16(node->text), true});
  if (!ShowInputDialog(hwnd(), L"编辑文字", &fields)) return;
  node->text = Utf16ToUtf8(fields[0].value);
  PushHistory();
  Invalidate();
}

void EditorShell::EditNodeNumber(int field) {
  editor::Node* node = SelectedNode();
  if (!node) {
    ShowStatus("请先选择节点", true);
    return;
  }
  double* value = nullptr;
  const wchar_t* label = L"";
  if (field == editor::kInspectorX) {
    value = &node->x;
    label = L"X";
  } else if (field == editor::kInspectorY) {
    value = &node->y;
    label = L"Y";
  } else if (field == editor::kInspectorWidth) {
    value = &node->width;
    label = L"宽度";
  } else if (field == editor::kInspectorHeight) {
    value = &node->height;
    label = L"高度";
  } else if (field == editor::kInspectorFontSize) {
    value = &node->font_size;
    label = L"字号";
  } else {
    return;
  }
  std::vector<InputField> fields;
  fields.push_back({label, Utf8ToUtf16(FormatDouble(*value, 2)), false});
  if (!ShowInputDialog(hwnd(), L"编辑属性", &fields)) return;
  const std::wstring text = fields[0].value;
  wchar_t* end = nullptr;
  const double parsed = std::wcstod(text.c_str(), &end);
  if (!end || *end != L'\0' || !std::isfinite(parsed)) {
    ShowStatus("请输入有效数字", true);
    return;
  }
  *value = parsed;
  if (node->width < 1) node->width = 1;
  if (node->height < 1) node->height = 1;
  if (node->x < 0) node->x = 0;
  if (node->y < 0) node->y = 0;
  if (node->x + node->width > document_.width) {
    node->width = std::max(1.0, document_.width - node->x);
  }
  if (node->y + node->height > document_.height) {
    node->height = std::max(1.0, document_.height - node->y);
  }
  PushHistory();
  Invalidate();
}

void EditorShell::EditNodeColor(bool fill) {
  editor::Node* node = SelectedNode();
  if (!node) {
    ShowStatus("请先选择节点", true);
    return;
  }
  std::vector<InputField> fields;
  fields.push_back({fill ? L"填充色" : L"文字色",
                    Utf8ToUtf16(fill ? node->fill : node->color),
                    false});
  if (!ShowInputDialog(hwnd(), L"编辑颜色", &fields)) return;
  const std::string text = Utf16ToUtf8(fields[0].value);
  config::Color parsed;
  if (!text.empty() && !config::ParseColorHex(text, &parsed)) {
    ShowStatus("颜色必须为 #RRGGBB 或 #RRGGBBAA", true);
    return;
  }
  if (fill) {
    node->fill = text;
  } else {
    node->color = text;
  }
  PushHistory();
  Invalidate();
}

void EditorShell::EditNodeBinding() {
  editor::Node* node = SelectedNode();
  if (!node) {
    ShowStatus("请先选择节点", true);
    return;
  }
  const std::vector<std::wstring> choices = {
      L"clock.localTime", L"clock.localDate", L"data.cpu", L"data.memory", L"data.netRx"};
  std::vector<InputField> fields;
  fields.push_back({L"数据绑定",
                    node->binding.empty() ? choices.front() : Utf8ToUtf16(node->binding),
                    false, choices});
  if (!ShowInputDialog(hwnd(), L"编辑数据绑定", &fields)) return;
  node->binding = Utf16ToUtf8(fields[0].value);
  PushHistory();
  Invalidate();
}

void EditorShell::EditNodeImage() {
  editor::Node* node = SelectedNode();
  if (!node) {
    ShowStatus("请先选择节点", true);
    return;
  }
  wchar_t file[MAX_PATH] = {};
  OPENFILENAMEW dialog{};
  dialog.lStructSize = sizeof(dialog);
  dialog.hwndOwner = hwnd();
  dialog.lpstrFilter = L"图片\0*.png;*.jpg;*.jpeg;*.bmp\0所有文件\0*.*\0";
  dialog.lpstrFile = file;
  dialog.nMaxFile = MAX_PATH;
  dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
  if (!GetOpenFileNameW(&dialog)) return;
  const std::filesystem::path source(file);
  const std::filesystem::path target_dir = config_dir_ / L"templates" / document_.template_id;
  std::string error;
  if (!path::EnsureDirectory(target_dir, &error)) {
    ShowStatus(error, true);
    return;
  }
  const std::filesystem::path target = target_dir / source.filename();
  std::error_code ec;
  std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing,
                             ec);
  if (ec) {
    ShowStatus("无法复制图片: " + ec.message(), true);
    return;
  }
  node->image = "templates/" + document_.template_id + "/" + Utf16ToUtf8(source.filename().wstring());
  PushHistory();
  RefreshNodeImage(node);
  Invalidate();
}

std::wstring EditorShell::CommandLabel(int command) const {
  switch (command) {
    case editor::kCommandNew: return WF(i18n::S::kEditorNew);
    case editor::kCommandOpen: return WF(i18n::S::kEditorOpenTemplate);
    case editor::kCommandSave: return WF(i18n::S::kBtnSave);
    case editor::kCommandUndo: return WF(i18n::S::kEditorUndo);
    case editor::kCommandRedo: return WF(i18n::S::kEditorRedo);
    case editor::kCommandPreview:
      return WF(preview_ ? i18n::S::kEditorPreviewStop : i18n::S::kEditorPreview);
    case editor::kCommandDeploy: return WF(i18n::S::kEditorDeploy);
    case editor::kCommandOverflow: return WF(i18n::S::kEditorMore);
    case editor::kCommandZoomOut: return L"-";
    case editor::kCommandZoomIn: return L"+";
    case editor::kCommandAddText: return WF(i18n::S::kEditorAddText);
    case editor::kCommandAddRect: return WF(i18n::S::kEditorAddShape);
    case editor::kCommandAddImage: return WF(i18n::S::kEditorAddImage);
    case editor::kCommandAddData: return WF(i18n::S::kEditorAddData);
    default: return {};
  }
}

bool EditorShell::CommandEnabled(int command) const {
  if (command == editor::kCommandUndo) return history_index_ > 0;
  if (command == editor::kCommandRedo) return history_index_ + 1 < history_.size();
  return true;
}

bool EditorShell::CommandPrimary(int command) const {
  return command == editor::kCommandDeploy;
}

void EditorShell::DrawToolbar(ui::Canvas& canvas, const ui::RectF& body) {
  const ui::Palette& palette = theme().palette;
  const float toolbar_bottom = body.top + 52.0f;
  canvas.FillRect(ui::RectF{body.left, body.top, body.right, toolbar_bottom}, palette.sidebar);
  canvas.DrawLine(body.left, toolbar_bottom - 0.5f, body.right, toolbar_bottom - 0.5f,
                  palette.divider, 1.0f);
  buttons_.clear();
  editor::ToolbarState state;
  state.can_undo = history_index_ > 0;
  state.can_redo = history_index_ + 1 < history_.size();
  state.previewing = preview_ != nullptr;
  toolbar_ = editor::ComputeToolbarLayout(body, state);
  // 布局保证窄窗口下按钮与缩放区不重叠；放不下的命令进入“更多”菜单。
  for (const auto& button : toolbar_.buttons) {
    const bool disabled = !CommandEnabled(button.id);
    ui::DrawButton(canvas, palette, button.rect, CommandLabel(button.id),
                   StateFor(hover_id_ == button.id, pressed_id_ == button.id, false,
                            disabled),
                   CommandPrimary(button.id) ? ui::ButtonKind::kPrimary
                                             : ui::ButtonKind::kSecondary,
                   tokens().radii.control);
  }
  if (toolbar_.has_overflow) {
    ui::DrawButton(canvas, palette, toolbar_.overflow_button,
                   CommandLabel(editor::kCommandOverflow),
                   StateFor(hover_id_ == editor::kCommandOverflow,
                            pressed_id_ == editor::kCommandOverflow, false),
                   ui::ButtonKind::kSecondary, tokens().radii.control);
  }
  ui::DrawButton(canvas, palette, toolbar_.zoom_out, L"-",
                 StateFor(hover_id_ == editor::kCommandZoomOut,
                          pressed_id_ == editor::kCommandZoomOut, false),
                 ui::ButtonKind::kSecondary, tokens().radii.control);
  ui::DrawButton(canvas, palette, toolbar_.zoom_in, L"+",
                 StateFor(hover_id_ == editor::kCommandZoomIn,
                          pressed_id_ == editor::kCommandZoomIn, false),
                 ui::ButtonKind::kSecondary, tokens().radii.control);
  ui::TextStyle caption = ui::CaptionStyle(tokens());
  canvas.DrawText(std::to_wstring(static_cast<int>(zoom_ * 100)) + L"%",
                  toolbar_.zoom_text, caption, palette.secondary);
  if (toolbar_.status_visible && !status_.empty()) {
    canvas.DrawText(Utf8ToUtf16(status_), toolbar_.status, caption,
                    status_error_ ? palette.error : palette.secondary);
  }
}

void EditorShell::ShowToolbarOverflow() {
  if (!toolbar_.has_overflow || toolbar_.overflow.empty()) return;
  std::vector<ui::MenuItem> items;
  items.reserve(toolbar_.overflow.size());
  for (int command : toolbar_.overflow) {
    ui::MenuItem item;
    item.label = CommandLabel(command);
    item.command = command;
    item.disabled = !CommandEnabled(command);
    items.push_back(std::move(item));
  }
  POINT point{};
  GetCursorPos(&point);
  ui::PopupMenu menu;
  const int command = menu.Show(hwnd(), point, std::move(items), theme().dark);
  if (command != 0) DispatchCommand(command);
}

void EditorShell::DispatchCommand(int command) {
  switch (command) {
    case editor::kCommandNew: NewTemplate(); break;
    case editor::kCommandOpen: OpenTemplate(); break;
    case editor::kCommandSave: SaveTemplate(); break;
    case editor::kCommandUndo:
      if (history_index_ > 0) RestoreHistory(history_index_ - 1);
      break;
    case editor::kCommandRedo:
      if (history_index_ + 1 < history_.size()) RestoreHistory(history_index_ + 1);
      break;
    case editor::kCommandPreview: TogglePreview(); break;
    case editor::kCommandDeploy: DeployTemplate(); break;
    case editor::kCommandZoomOut: zoom_ = std::max(0.25, zoom_ - 0.1); Invalidate(); break;
    case editor::kCommandZoomIn: zoom_ = std::min(3.0, zoom_ + 0.1); Invalidate(); break;
    case editor::kCommandAddText: AddNode(editor::NodeType::kText); break;
    case editor::kCommandAddRect: AddNode(editor::NodeType::kRect); break;
    case editor::kCommandAddImage: AddNode(editor::NodeType::kImage); break;
    case editor::kCommandAddData: AddNode(editor::NodeType::kDataText); break;
    default: break;
  }
}

void EditorShell::DrawPalette(ui::Canvas& canvas, const ui::RectF& tree) {
  const ui::Palette& palette = theme().palette;
  const struct {
    int id;
    i18n::S label;
  } items[] = {
      {editor::kCommandAddText, i18n::S::kEditorAddText},
      {editor::kCommandAddRect, i18n::S::kEditorAddShape},
      {editor::kCommandAddImage, i18n::S::kEditorAddImage},
      {editor::kCommandAddData, i18n::S::kEditorAddData},
  };
  float y = tree.top + 178.0f;
  for (const auto& item : items) {
    const ui::RectF rect{tree.left + 16.0f, y, tree.right - 16.0f, y + 32.0f};
    ui::DrawButton(canvas, palette, rect, WF(item.label),
                   StateFor(hover_id_ == item.id, pressed_id_ == item.id, false),
                   ui::ButtonKind::kSecondary, tokens().radii.control);
    buttons_.push_back({item.id, rect, WF(item.label), false, false});
    y += 38.0f;
  }
}

void EditorShell::DrawTree(ui::Canvas& canvas, const ui::RectF& tree) {
  const ui::Palette& palette = theme().palette;
  ui::TextStyle section = ui::SectionStyle(tokens());
  ui::TextStyle caption = ui::CaptionStyle(tokens());
  canvas.DrawText(WF(i18n::S::kEditorTreeTitle),
                  ui::RectF{tree.left + 16.0f, tree.top + 12.0f, tree.right - 16.0f,
                            tree.top + 36.0f},
                  section, palette.text);
  tree_hits_.clear();
  float y = tree.top + 44.0f;
  for (const auto& node : document_.nodes) {
    const ui::RectF row{tree.left + 12.0f, y, tree.right - 12.0f, y + 30.0f};
    if (node.id == selected_id_) {
      canvas.FillRoundRect(row, 7.0f, palette.selected);
    } else if (hover_id_ == static_cast<int>(tree_hits_.size()) + 1000) {
      canvas.FillRoundRect(row, 7.0f, palette.hover);
    }
    canvas.DrawText(DisplayName(node),
                    ui::RectF{row.left + 10.0f, row.top, row.right - 8.0f, row.bottom},
                    caption, palette.text);
    tree_hits_.push_back({node.id, row});
    y += 34.0f;
    if (y > tree.bottom - 160.0f) break;
  }
  DrawPalette(canvas, tree);
}

void EditorShell::DrawNode(ui::Canvas& canvas, const editor::Node& node,
                           const CanvasLayout& layout, bool selected) {
  const ui::Palette& palette = theme().palette;
  const auto map = [&](double x, double y) {
    return D2D1::Point2F(static_cast<float>(layout.document.left + x * layout.scale),
                         static_cast<float>(layout.document.top + y * layout.scale));
  };
  const ui::RectF rect{map(node.x, node.y).x, map(node.x, node.y).y,
                       map(node.x + node.width, node.y + node.height).x,
                       map(node.x + node.width, node.y + node.height).y};
  ui::Color fill{0.1f, 0.15f, 0.22f, 1.0f};
  ui::Color text{0.95f, 0.96f, 1.0f, 1.0f};
  if (!node.fill.empty()) ui::ParseColor(node.fill, &fill);
  if (!node.color.empty()) ui::ParseColor(node.color, &text);
  if (node.type == editor::NodeType::kRect) {
    if (node.radius > 0) {
      canvas.FillRoundRect(rect, static_cast<float>(node.radius * layout.scale), fill);
    } else {
      canvas.FillRect(rect, fill);
    }
  } else if (node.type == editor::NodeType::kImage) {
    // 绘制只读取已上传位图或占位状态；文件检查、WIC 解码在后台服务完成。
    EnsureImageAsset(node);
    const auto entry = image_entries_.find(node.id);
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    std::string image_error;
    if (entry != image_entries_.end() && entry->second.asset &&
        entry->second.epoch == image_epoch_ && entry->second.path == node.image) {
      bitmap = image_service_->AcquireBitmap(entry->second.asset, canvas.target(),
                                             &image_error);
    }
    if (bitmap && canvas.DrawBitmap(bitmap.Get(), rect, "contain", 1.0f)) {
      ++images_drawn_;
    } else {
      const bool pending =
          entry != image_entries_.end() && entry->second.asset &&
          entry->second.asset->status() == gfx::ImageAssetState::kPending;
      // 加载中不是错误；只有失败状态计入错误统计。
      if (!pending) ++image_errors_;
      canvas.FillRect(rect, fill);
      canvas.StrokeRoundRect(rect, 4.0f, palette.border, 1.0f);
      ui::TextStyle style = ui::CaptionStyle(tokens());
      style.align = ui::TextAlign::kCenter;
      canvas.DrawText(WF(pending ? i18n::S::kEditorImageLoading
                                 : i18n::S::kEditorImageMissing),
                      rect, style, palette.secondary);
    }
  } else {
    if (!node.fill.empty()) {
      canvas.FillRoundRect(rect, static_cast<float>(node.radius * layout.scale), fill);
    }
    ui::TextStyle style = ui::BodyStyle(tokens());
    style.size = static_cast<float>(node.font_size * layout.scale);
    style.weight = node.font_weight;
    style.valign = ui::TextVAlign::kCenter;
    style.wrap = true;
    style.align = node.align == "center" ? ui::TextAlign::kCenter
                                        : (node.align == "right" ? ui::TextAlign::kRight
                                                                 : ui::TextAlign::kLeft);
    std::wstring label = Utf8ToUtf16(node.text);
    if (node.type == editor::NodeType::kDataText) {
      label = node.binding.empty() ? L"--" : Utf8ToUtf16(node.binding);
    }
    canvas.DrawText(label, rect, style, text);
  }
  if (selected) {
    canvas.StrokeRoundRect(rect.Inset(-2.0f), 5.0f, palette.accent, 1.5f);
    canvas.FillCircle(rect.right + 2.0f, rect.bottom + 2.0f, 4.0f, palette.accent);
  }
}

void EditorShell::EnsureImageAsset(const editor::Node& node) {
  if (!image_service_ || node.image.empty()) return;
  auto existing = image_entries_.find(node.id);
  if (existing != image_entries_.end() && existing->second.path == node.image &&
      existing->second.epoch == image_epoch_ && existing->second.asset) {
    return;
  }
  std::filesystem::path resolved;
  std::string error;
  if (!editor::ResolveTemplateRelative(config_dir_, node.image, &resolved, &error)) {
    ImageEntry entry;
    entry.path = node.image;
    entry.epoch = image_epoch_;
    image_entries_[node.id] = std::move(entry);
    return;
  }
  ImageEntry entry;
  entry.path = node.image;
  entry.epoch = image_epoch_;
  entry.asset = image_service_->Request(resolved, 4096);
  image_entries_[node.id] = std::move(entry);
  if (entry.asset && entry.asset->status() == gfx::ImageAssetState::kPending &&
      !image_timer_ && hwnd()) {
    SetTimer(hwnd(), 2, 50, nullptr);
    image_timer_ = true;
  }
}

void EditorShell::RefreshNodeImage(editor::Node* node) {
  if (!node || !image_service_) return;
  image_entries_.erase(node->id);
  std::filesystem::path resolved;
  std::string error;
  if (!editor::ResolveTemplateRelative(config_dir_, node->image, &resolved, &error)) {
    return;
  }
  ImageEntry entry;
  entry.path = node->image;
  entry.epoch = image_epoch_;
  entry.asset = image_service_->Request(resolved, 4096, true);
  image_entries_[node->id] = std::move(entry);
  if (hwnd() && !image_timer_) {
    SetTimer(hwnd(), 2, 50, nullptr);
    image_timer_ = true;
  }
  Invalidate();
}

void EditorShell::PollImageAssets() {
  if (!image_service_) return;
  bool pending = false;
  for (const auto& item : image_entries_) {
    if (item.second.asset &&
        item.second.asset->status() == gfx::ImageAssetState::kPending) {
      pending = true;
      break;
    }
  }
  if (!pending) {
    if (hwnd() && image_timer_) KillTimer(hwnd(), 2);
    image_timer_ = false;
  }
  Invalidate();
}

void EditorShell::ClearImageAssets() {
  if (hwnd() && image_timer_) KillTimer(hwnd(), 2);
  image_timer_ = false;
  if (image_service_ && image_target_) image_service_->ReleaseTarget(image_target_);
  image_entries_.clear();
  image_target_ = nullptr;
  ++image_epoch_;
}

bool EditorShell::WaitForImages(int timeout_ms) {
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(std::max(0, timeout_ms));
  for (;;) {
    bool pending = false;
    for (const auto& item : image_entries_) {
      if (item.second.asset &&
          item.second.asset->status() == gfx::ImageAssetState::kPending) {
        pending = true;
        break;
      }
    }
    if (!pending) return true;
    if (std::chrono::steady_clock::now() >= deadline) return false;
    Sleep(10);
  }
}

void EditorShell::DrawCanvas(ui::Canvas& canvas, const ui::RectF& center) {
  const ui::Palette& palette = theme().palette;
  const ui::RectF region = center.Inset(16.0f).Offset(0.0f, 32.0f);
  const float available_w = std::max(1.0f, region.Width() - 80.0f);
  const float available_h = std::max(1.0f, region.Height() - 80.0f);
  const float fit = std::min(available_w / static_cast<float>(document_.width),
                             available_h / static_cast<float>(document_.height));
  layout_.region = region;
  layout_.scale = std::clamp(fit * static_cast<float>(zoom_), 0.1f, 4.0f);
  const float doc_w = static_cast<float>(document_.width) * layout_.scale;
  const float doc_h = static_cast<float>(document_.height) * layout_.scale;
  layout_.document = ui::RectF{region.Center().x - doc_w * 0.5f,
                               region.Center().y - doc_h * 0.5f,
                               region.Center().x + doc_w * 0.5f,
                               region.Center().y + doc_h * 0.5f};
  for (float x = region.left + 12.0f; x < region.right; x += 24.0f) {
    for (float y = region.top + 12.0f; y < region.bottom; y += 24.0f) {
      canvas.FillCircle(x, y, 0.9f, ui::WithAlpha(palette.border, 0.45f));
    }
  }
  canvas.FillRoundRect(layout_.document, 10.0f, palette.card);
  canvas.StrokeRoundRect(layout_.document, 10.0f, palette.border, 1.0f);
  canvas.PushRoundClip(layout_.document, 10.0f);
  for (const auto& node : document_.nodes) {
    DrawNode(canvas, node, layout_, node.id == selected_id_);
  }
  canvas.PopRoundClip();
}

void EditorShell::DrawInspector(ui::Canvas& canvas, const ui::RectF& inspector) {
  const ui::Palette& palette = theme().palette;
  ui::TextStyle section = ui::SectionStyle(tokens());
  ui::TextStyle caption = ui::CaptionStyle(tokens());
  canvas.DrawText(WF(i18n::S::kEditorInspectorTitle),
                  ui::RectF{inspector.left + 16.0f, inspector.top + 12.0f,
                            inspector.right - 16.0f, inspector.top + 36.0f},
                  section, palette.text);
  inspector_hits_.clear();
  const editor::Node* node = SelectedNode();
  if (!node) {
    canvas.DrawText(L"选择画布或图层中的节点查看属性。",
                    ui::RectF{inspector.left + 16.0f, inspector.top + 52.0f,
                              inspector.right - 16.0f, inspector.top + 100.0f},
                    caption, palette.secondary);
    return;
  }
  struct Row {
    int id;
    std::wstring label;
    std::wstring value;
  };
  std::vector<Row> rows = {
      {editor::kInspectorX, L"X", Utf8ToUtf16(FormatDouble(node->x, 1))},
      {editor::kInspectorY, L"Y", Utf8ToUtf16(FormatDouble(node->y, 1))},
      {editor::kInspectorWidth, L"宽度", Utf8ToUtf16(FormatDouble(node->width, 1))},
      {editor::kInspectorHeight, L"高度", Utf8ToUtf16(FormatDouble(node->height, 1))},
      {editor::kInspectorText, L"文字", Utf8ToUtf16(node->text)},
      {editor::kInspectorFontSize, L"字号", Utf8ToUtf16(FormatDouble(node->font_size, 1))},
      {editor::kInspectorColor, L"文字色",
       Utf8ToUtf16(node->color.empty() ? "#F5F8FF" : node->color)},
      {editor::kInspectorFill, L"填充", Utf8ToUtf16(node->fill.empty() ? "无" : node->fill)},
      {editor::kInspectorBinding, L"绑定",
       Utf8ToUtf16(node->binding.empty() ? "无" : node->binding)},
      {editor::kInspectorImage, L"图片", Utf8ToUtf16(node->image.empty() ? "无" : node->image)},
  };
  // 命中矩形由布局模块统一生成，绘制和点击不会使用两套几何。
  inspector_hits_ =
      editor::ComputeInspectorHits(inspector, true, static_cast<int>(rows.size()));
  for (const auto& hit : inspector_hits_) {
    const Row& row = rows[static_cast<size_t>(hit.id)];
    const ui::RectF label_rect{inspector.left + 16.0f, hit.rect.top - 18.0f,
                               inspector.right - 16.0f, hit.rect.top - 2.0f};
    canvas.DrawText(row.label, label_rect, caption, palette.secondary);
    if (hover_id_ == row.id) canvas.FillRoundRect(hit.rect, 6.0f, palette.hover);
    else canvas.FillRoundRect(hit.rect, 6.0f, palette.control);
    canvas.DrawText(row.value,
                    ui::RectF{hit.rect.left + 8.0f, hit.rect.top, hit.rect.right - 8.0f,
                              hit.rect.bottom},
                    caption, palette.text);
  }
}

void EditorShell::OnPaint(ui::Canvas& canvas) {
  if (canvas.target() != image_target_) {
    if (image_service_) image_service_->ReleaseTarget(image_target_);
    image_target_ = canvas.target();
  }
  const ui::Palette& palette = theme().palette;
  const ui::RectF body = body_rect();
  DrawToolbar(canvas, body);
  panels_ = editor::ComputeEditorLayout(body);
  ui::DrawCard(canvas, palette, panels_.tree, tokens().radii.card, false);
  ui::DrawCard(canvas, palette, panels_.center, tokens().radii.card, false);
  if (panels_.inspector_visible) {
    ui::DrawCard(canvas, palette, panels_.inspector, tokens().radii.card, false);
  } else {
    // 窄窗口隐藏属性面板时必须同步清除命中区域，避免旧区域仍能打开对话框。
    inspector_hits_.clear();
  }
  canvas.DrawText(WF(i18n::S::kEditorCanvasTitle),
                  ui::RectF{panels_.center.left + 16.0f, panels_.center.top + 12.0f,
                            panels_.center.right - 16.0f, panels_.center.top + 36.0f},
                  ui::SectionStyle(tokens()), palette.text);
  DrawCanvas(canvas, panels_.center);
  DrawTree(canvas, panels_.tree);
  if (panels_.inspector_visible) DrawInspector(canvas, panels_.inspector);

  // 编辑器底部不再保留常驻状态栏；模板是否保存显示在顶部工具条。
}

std::wstring EditorShell::DisplayName(const editor::Node& node) const {
  switch (node.type) {
    case editor::NodeType::kText: return L"文字 · " + Utf8ToUtf16(node.text);
    case editor::NodeType::kRect: return L"形状 · 矩形";
    case editor::NodeType::kImage: return L"图片";
    case editor::NodeType::kDataText: return L"数据 · " + Utf8ToUtf16(node.binding);
  }
  return L"节点";
}

bool EditorShell::OnMouseDown(float x, float y, int button) {
  if (button != 0) return false;
  pressed_id_ = 0;
  const int toolbar_command = editor::HitTestToolbar(toolbar_, x, y);
  if (toolbar_command != 0) {
    if (CommandEnabled(toolbar_command)) {
      pressed_id_ = toolbar_command;
      return true;
    }
    return false;
  }
  for (const auto& hit : buttons_) {
    if (!hit.disabled && SameRect(hit.rect, x, y)) {
      pressed_id_ = hit.id;
      return true;
    }
  }
  for (const auto& row : tree_hits_) {
    if (SameRect(row.second, x, y)) {
      selected_id_ = row.first;
      Invalidate();
      return true;
    }
  }
  const int inspector_id = editor::HitTestInspector(inspector_hits_, x, y);
  if (inspector_id >= 0) {
    switch (inspector_id) {
      case editor::kInspectorX: EditNodeNumber(editor::kInspectorX); break;
      case editor::kInspectorY: EditNodeNumber(editor::kInspectorY); break;
      case editor::kInspectorWidth: EditNodeNumber(editor::kInspectorWidth); break;
      case editor::kInspectorHeight: EditNodeNumber(editor::kInspectorHeight); break;
      case editor::kInspectorText: EditNodeText(); break;
      case editor::kInspectorFontSize: EditNodeNumber(editor::kInspectorFontSize); break;
      case editor::kInspectorColor: EditNodeColor(false); break;
      case editor::kInspectorFill: EditNodeColor(true); break;
      case editor::kInspectorBinding: EditNodeBinding(); break;
      case editor::kInspectorImage: EditNodeImage(); break;
      default: break;
    }
    return true;
  }
  if (layout_.document.Contains(x, y)) {
    const double doc_x = (x - layout_.document.left) / layout_.scale;
    const double doc_y = (y - layout_.document.top) / layout_.scale;
    editor::Node* hit_node = nullptr;
    for (auto it = document_.nodes.rbegin(); it != document_.nodes.rend(); ++it) {
      if (doc_x >= it->x && doc_x <= it->x + it->width && doc_y >= it->y &&
          doc_y <= it->y + it->height) {
        hit_node = &*it;
        break;
      }
    }
    if (hit_node) {
      selected_id_ = hit_node->id;
      const bool on_handle =
          doc_x >= hit_node->x + hit_node->width - 16.0 / layout_.scale &&
          doc_y >= hit_node->y + hit_node->height - 16.0 / layout_.scale;
      drag_start_ = POINT{static_cast<LONG>(x), static_cast<LONG>(y)};
      drag_start_node_ = *hit_node;
      moving_node_ = !on_handle;
      resizing_node_ = on_handle;
      Invalidate();
      return true;
    }
    selected_id_.clear();
    Invalidate();
    return true;
  }
  selected_id_.clear();
  Invalidate();
  return true;
}

void EditorShell::OnMouseMove(float x, float y, bool down) {
  int hover = editor::HitTestToolbar(toolbar_, x, y);
  if (hover == 0) {
    for (const auto& hit : buttons_) {
      if (!hit.disabled && SameRect(hit.rect, x, y)) hover = hit.id;
    }
  }
  if (hover == 0) {
    const int inspector_id = editor::HitTestInspector(inspector_hits_, x, y);
    if (inspector_id >= 0) hover = inspector_id;
  }
  if (hover != hover_id_) {
    hover_id_ = hover;
    Invalidate();
  }
  if (!down) return;
  editor::Node* node = SelectedNode();
  if (!node) return;
  if (moving_node_) {
    const double dx = (x - drag_start_.x) / layout_.scale;
    const double dy = (y - drag_start_.y) / layout_.scale;
    node->x = std::clamp(drag_start_node_.x + dx, 0.0,
                         std::max(0.0, document_.width - node->width));
    node->y = std::clamp(drag_start_node_.y + dy, 0.0,
                         std::max(0.0, document_.height - node->height));
    Invalidate();
  } else if (resizing_node_) {
    node->width = std::clamp(drag_start_node_.width + (x - drag_start_.x) / layout_.scale,
                             8.0, std::max(8.0, document_.width - node->x));
    node->height = std::clamp(drag_start_node_.height + (y - drag_start_.y) / layout_.scale,
                              8.0, std::max(8.0, document_.height - node->y));
    Invalidate();
  }
}

void EditorShell::OnMouseUp(float x, float y, int button) {
  (void)x;
  (void)y;
  (void)button;
  const int pressed = pressed_id_;
  pressed_id_ = 0;
  const bool edited = moving_node_ || resizing_node_;
  moving_node_ = false;
  resizing_node_ = false;
  if (edited) {
    PushHistory();
    Invalidate();
  }
  if (pressed == 0) return;
  if (pressed == editor::kCommandOverflow) {
    ShowToolbarOverflow();
    return;
  }
  DispatchCommand(pressed);
}

void EditorShell::LogState(const char* event) const {
  // 稳定状态事件只记录文档结构，不包含用户正文。
  LogInfo(event, {{"template", document_.template_id},
                  {"nodes", std::to_string(document_.nodes.size())},
                  {"dirty", Dirty() ? "true" : "false"}});
}

LRESULT EditorShell::OnMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  (void)lparam;
  if (message == WM_TIMER && wparam == 2) {
    PollImageAssets();
    return 1;
  }
  return 0;
}

bool EditorShell::OnKeyDown(UINT virtual_key, UINT repeat_count, UINT flags) {
  (void)repeat_count;
  const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  if (ctrl && virtual_key == 'Z') {
    if (history_index_ > 0) RestoreHistory(history_index_ - 1);
    return true;
  }
  if (ctrl && virtual_key == 'Y') {
    if (history_index_ + 1 < history_.size()) RestoreHistory(history_index_ + 1);
    return true;
  }
  if (ctrl && (virtual_key == 'S' || virtual_key == 's')) {
    SaveTemplate();
    return true;
  }
  if (virtual_key == VK_DELETE || virtual_key == VK_BACK) {
    DeleteSelected();
    return true;
  }
  editor::Node* node = SelectedNode();
  if (!node) return false;
  const double step = (flags & 0x0001) ? 10.0 : 1.0;
  double dx = 0;
  double dy = 0;
  if (virtual_key == VK_LEFT) dx = -step;
  if (virtual_key == VK_RIGHT) dx = step;
  if (virtual_key == VK_UP) dy = -step;
  if (virtual_key == VK_DOWN) dy = step;
  if (dx == 0 && dy == 0) return false;
  node->x = std::clamp(node->x + dx, 0.0, std::max(0.0, document_.width - node->width));
  node->y = std::clamp(node->y + dy, 0.0, std::max(0.0, document_.height - node->height));
  PushHistory();
  Invalidate();
  return true;
}

}  // namespace dw::app
