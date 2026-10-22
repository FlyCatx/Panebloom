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
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

#include "app/input_dialog.h"
#include "common/path.h"
#include "common/strings.h"
#include "common/time_util.h"
#include "i18n/localization.h"
#include "ui/controls.h"
#include "ui/geometry.h"

namespace dw::app {
namespace {

constexpr wchar_t kWindowClass[] = L"DesktopWidget.EditorShell.UI";
constexpr int kBtnNew = 1;
constexpr int kBtnOpen = 2;
constexpr int kBtnSave = 3;
constexpr int kBtnUndo = 4;
constexpr int kBtnRedo = 5;
constexpr int kBtnPreview = 6;
constexpr int kBtnDeploy = 7;
constexpr int kBtnZoomOut = 8;
constexpr int kBtnZoomIn = 9;
constexpr int kBtnAddText = 30;
constexpr int kBtnAddRect = 31;
constexpr int kBtnAddImage = 32;
constexpr int kBtnAddData = 33;

constexpr int kInspectorX = 0;
constexpr int kInspectorY = 1;
constexpr int kInspectorW = 2;
constexpr int kInspectorH = 3;
constexpr int kInspectorText = 4;
constexpr int kInspectorFontSize = 5;
constexpr int kInspectorColor = 6;
constexpr int kInspectorFill = 7;
constexpr int kInspectorBinding = 8;
constexpr int kInspectorImage = 9;

std::wstring WF(i18n::S id) { return Utf8ToUtf16(std::string(i18n::T(id))); }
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

EditorShell::~EditorShell() { ClosePreview(); }

bool EditorShell::Show(HWND owner, gfx::RenderDevice* render_device, ui::ThemePreference theme,
                       const std::string& accent, const std::filesystem::path& config_dir,
                       const std::filesystem::path& data_dir, const config::Theme& scene_theme,
                       DeployCallback deploy, std::string* error) {
  render_device_ = render_device;
  config_dir_ = config_dir;
  data_dir_ = data_dir;
  scene_theme_ = scene_theme;
  deploy_ = std::move(deploy);
  if (hwnd()) {
    ShowWindow(hwnd(), SW_SHOWNORMAL);
    SetForegroundWindow(hwnd());
    return true;
  }
  ui::Window::Options options;
  options.class_name = kWindowClass;
  options.title = WF(i18n::S::kEditorShellTitle);
  options.width_dip = 1200;
  options.height_dip = 800;
  options.min_width_dip = 900;
  options.min_height_dip = 600;
  options.close_hides = false;
  options.render_device = render_device;
  if (!Create(owner, options, error)) return false;
  SetTheme(theme, accent);
  NewTemplate();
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
  text.width = 240;
  text.height = 48;
  text.text = "拖拽验收";
  text.font_size = 24;
  text.color = "#F5F8FF";
  document_.nodes.push_back(text);
  selected_id_ = text.id;
  history_.clear();
  history_.push_back(document_);
  history_index_ = 0;
  save_index_ = 0;
  zoom_ = 1.0;
  Invalidate();
  if (!CaptureToPng(directory / L"editor-interaction-before.png", error)) return false;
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
  const std::filesystem::path templates = directory / L"templates";
  if (!editor::SaveDocument(templates, document_, error)) return false;
  editor::Document reopened;
  if (!editor::LoadDocument(templates / "interaction-template.json", &reopened, error)) {
    return false;
  }
  if (reopened.nodes.empty() || std::abs(reopened.nodes.front().x - after_x) > 0.01) {
    if (error) *error = "reopened template lost the dragged position";
    return false;
  }
  if (!CaptureToPng(directory / L"editor-interaction-after.png", error)) return false;
  if (result) {
    *result = "{\"ok\":true,\"before_x\":" + std::to_string(before_x) +
              ",\"after_x\":" + std::to_string(after_x) +
              ",\"undo_x\":" + std::to_string(undo_x) +
              ",\"redo_x\":" + std::to_string(redo_x) + ",\"reload\":true}";
  }
  return true;
}

bool EditorShell::HasUnsavedChanges() const { return Dirty(); }

bool EditorShell::SaveForExit(std::string* error) {
  if (!Dirty()) return true;
  if (!editor::SaveDocument(editor::TemplatesDirectory(data_dir_), document_, error)) {
    return false;
  }
  save_index_ = history_index_;
  return true;
}

bool EditorShell::Dirty() const {
  return save_index_ >= history_.size() || history_index_ != save_index_;
}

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
    if (save_index_ > history_index_) save_index_ = history_.size();
  }
  history_.push_back(document_);
  if (history_.size() > 100) {
    history_.erase(history_.begin());
    if (save_index_ > 0) --save_index_;
  }
  history_index_ = history_.size() - 1;
}

void EditorShell::RestoreHistory(size_t index) {
  if (index >= history_.size()) return;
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
  save_index_ = history_.size();
  status_ = "已新建模板";
  status_error_ = false;
  SetTitle(WF(i18n::S::kEditorShellTitle));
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
  document_ = std::move(loaded);
  selected_id_.clear();
  zoom_ = 1.0;
  history_.clear();
  history_index_ = 0;
  PushHistory();
  save_index_ = history_.size() - 1;
  SetTitle(Utf8ToUtf16(std::string(i18n::T(i18n::S::kEditorShellTitle)) + " - " +
                       document_.template_id));
  ShowStatus("已打开模板", false);
}

void EditorShell::SaveTemplate() {
  std::string error;
  if (!editor::SaveDocument(editor::TemplatesDirectory(data_dir_), document_, &error)) {
    ShowStatus(error, true);
    return;
  }
  save_index_ = history_index_;
  ShowStatus("模板已保存", false);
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
  save_index_ = history_index_;
  if (!deploy_(document_, &error)) {
    ShowStatus(error, true);
    return;
  }
  ShowStatus("已部署为桌面组件", false);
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
  preview->SetSceneProvider([this] {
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
  node.id = "node-" + std::to_string(document_.nodes.size() + 1);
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
  if (field == kInspectorX) {
    value = &node->x;
    label = L"X";
  } else if (field == kInspectorY) {
    value = &node->y;
    label = L"Y";
  } else if (field == kInspectorW) {
    value = &node->width;
    label = L"宽度";
  } else if (field == kInspectorH) {
    value = &node->height;
    label = L"高度";
  } else if (field == kInspectorFontSize) {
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
  Invalidate();
}

void EditorShell::DrawToolbar(ui::Canvas& canvas, const ui::RectF& body) {
  const ui::Palette& palette = theme().palette;
  const float toolbar_bottom = body.top + 52.0f;
  canvas.FillRect(ui::RectF{body.left, body.top, body.right, toolbar_bottom}, palette.sidebar);
  canvas.DrawLine(body.left, toolbar_bottom - 0.5f, body.right, toolbar_bottom - 0.5f,
                  palette.divider, 1.0f);
  buttons_.clear();
  const struct {
    int id;
    i18n::S label;
    bool enabled;
  } actions[] = {
      {kBtnNew, i18n::S::kEditorNew, true},
      {kBtnOpen, i18n::S::kEditorOpenTemplate, true},
      {kBtnSave, i18n::S::kBtnSave, true},
      {kBtnUndo, i18n::S::kEditorUndo, history_index_ > 0},
      {kBtnRedo, i18n::S::kEditorRedo, history_index_ + 1 < history_.size()},
      {kBtnPreview, preview_ ? i18n::S::kEditorPreviewStop : i18n::S::kEditorPreview, true},
      {kBtnDeploy, i18n::S::kEditorDeploy, true},
  };
  float x = body.left + 16.0f;
  for (const auto& action : actions) {
    const ui::RectF rect{x, body.top + 10.0f, x + 84.0f, body.top + 42.0f};
    const bool hover = hover_id_ == action.id;
    const bool pressed = pressed_id_ == action.id;
    ui::DrawButton(canvas, palette, rect, WF(action.label),
                   StateFor(hover, pressed, false, !action.enabled),
                   action.id == kBtnDeploy ? ui::ButtonKind::kPrimary
                                           : ui::ButtonKind::kSecondary,
                   tokens().radii.control);
    buttons_.push_back({action.id, rect, WF(action.label), false, !action.enabled});
    x += 90.0f;
  }
  const ui::RectF zoom_out{body.right - 112.0f, body.top + 10.0f, body.right - 84.0f,
                           body.top + 42.0f};
  const ui::RectF zoom_in{body.right - 76.0f, body.top + 10.0f, body.right - 48.0f,
                          body.top + 42.0f};
  ui::DrawButton(canvas, palette, zoom_out, L"-", StateFor(hover_id_ == kBtnZoomOut,
                                                          pressed_id_ == kBtnZoomOut, false),
                 ui::ButtonKind::kSecondary, tokens().radii.control);
  ui::DrawButton(canvas, palette, zoom_in, L"+", StateFor(hover_id_ == kBtnZoomIn,
                                                         pressed_id_ == kBtnZoomIn, false),
                 ui::ButtonKind::kSecondary, tokens().radii.control);
  buttons_.push_back({kBtnZoomOut, zoom_out, L"-", false, false});
  buttons_.push_back({kBtnZoomIn, zoom_in, L"+", false, false});
  ui::TextStyle caption = ui::CaptionStyle(tokens());
  canvas.DrawText(std::to_wstring(static_cast<int>(zoom_ * 100)) + L"%",
                  ui::RectF{body.right - 158.0f, body.top + 16.0f, body.right - 116.0f,
                            body.top + 38.0f},
                  caption, palette.secondary);
  if (!status_.empty()) {
    canvas.DrawText(Utf8ToUtf16(status_),
                    ui::RectF{body.left + 660.0f, body.top + 16.0f, body.right - 180.0f,
                              body.top + 38.0f},
                    caption, status_error_ ? palette.error : palette.secondary);
  }
}

void EditorShell::DrawPalette(ui::Canvas& canvas, const ui::RectF& tree) {
  const ui::Palette& palette = theme().palette;
  const struct {
    int id;
    i18n::S label;
  } items[] = {
      {kBtnAddText, i18n::S::kEditorAddText},
      {kBtnAddRect, i18n::S::kEditorAddShape},
      {kBtnAddImage, i18n::S::kEditorAddImage},
      {kBtnAddData, i18n::S::kEditorAddData},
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
                           const CanvasLayout& layout, bool selected) const {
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
    canvas.FillRect(rect, fill);
    canvas.StrokeRoundRect(rect, 4.0f, palette.border, 1.0f);
    ui::TextStyle style = ui::CaptionStyle(tokens());
    style.align = ui::TextAlign::kCenter;
    canvas.DrawText(L"图片", rect, style, palette.secondary);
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
      {kInspectorX, L"X", Utf8ToUtf16(FormatDouble(node->x, 1))},
      {kInspectorY, L"Y", Utf8ToUtf16(FormatDouble(node->y, 1))},
      {kInspectorW, L"宽度", Utf8ToUtf16(FormatDouble(node->width, 1))},
      {kInspectorH, L"高度", Utf8ToUtf16(FormatDouble(node->height, 1))},
      {kInspectorText, L"文字", Utf8ToUtf16(node->text)},
      {kInspectorFontSize, L"字号", Utf8ToUtf16(FormatDouble(node->font_size, 1))},
      {kInspectorColor, L"文字色",
       Utf8ToUtf16(node->color.empty() ? "#F5F8FF" : node->color)},
      {kInspectorFill, L"填充", Utf8ToUtf16(node->fill.empty() ? "无" : node->fill)},
      {kInspectorBinding, L"绑定",
       Utf8ToUtf16(node->binding.empty() ? "无" : node->binding)},
      {kInspectorImage, L"图片", Utf8ToUtf16(node->image.empty() ? "无" : node->image)},
  };
  float y = inspector.top + 50.0f;
  for (const auto& row : rows) {
    if (y + 40.0f > inspector.bottom) break;
    canvas.DrawText(row.label,
                    ui::RectF{inspector.left + 16.0f, y, inspector.right - 16.0f, y + 16.0f},
                    caption, palette.secondary);
    const ui::RectF value_rect{inspector.left + 16.0f, y + 18.0f, inspector.right - 16.0f,
                               y + 42.0f};
    if (hover_id_ == row.id) canvas.FillRoundRect(value_rect, 6.0f, palette.hover);
    else canvas.FillRoundRect(value_rect, 6.0f, palette.control);
    canvas.DrawText(row.value,
                    ui::RectF{value_rect.left + 8.0f, value_rect.top, value_rect.right - 8.0f,
                              value_rect.bottom},
                    caption, palette.text);
    inspector_hits_.push_back({row.id, value_rect});
    y += 46.0f;
  }
}

void EditorShell::OnPaint(ui::Canvas& canvas) {
  const ui::Palette& palette = theme().palette;
  const ui::RectF body = body_rect();
  DrawToolbar(canvas, body);
  const float content_top = body.top + 64.0f;
  const float content_bottom = body.bottom - 16.0f;
  const float left_width = 224.0f;
  const ui::RectF tree{body.left + 16.0f, content_top, body.left + 16.0f + left_width,
                       content_bottom};
  const bool show_inspector = body.Width() >= 1000.0f;
  const float inspector_width = 280.0f;
  const ui::RectF inspector{body.right - 16.0f - inspector_width, content_top,
                            body.right - 16.0f, content_bottom};
  const ui::RectF center{tree.right + 12.0f, content_top,
                         (show_inspector ? inspector.left : body.right - 16.0f) - 12.0f,
                         content_bottom};
  ui::DrawCard(canvas, palette, tree, tokens().radii.card, false);
  ui::DrawCard(canvas, palette, center, tokens().radii.card, false);
  if (show_inspector) ui::DrawCard(canvas, palette, inspector, tokens().radii.card, false);
  canvas.DrawText(WF(i18n::S::kEditorCanvasTitle),
                  ui::RectF{center.left + 16.0f, center.top + 12.0f, center.right - 16.0f,
                            center.top + 36.0f},
                  ui::SectionStyle(tokens()), palette.text);
  DrawCanvas(canvas, center);
  DrawTree(canvas, tree);
  if (show_inspector) DrawInspector(canvas, inspector);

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
  for (const auto& row : inspector_hits_) {
    if (SameRect(row.second, x, y)) {
      switch (row.first) {
        case kInspectorX: EditNodeNumber(kInspectorX); break;
        case kInspectorY: EditNodeNumber(kInspectorY); break;
        case kInspectorW: EditNodeNumber(kInspectorW); break;
        case kInspectorH: EditNodeNumber(kInspectorH); break;
        case kInspectorText: EditNodeText(); break;
        case kInspectorFontSize: EditNodeNumber(kInspectorFontSize); break;
        case kInspectorColor: EditNodeColor(false); break;
        case kInspectorFill: EditNodeColor(true); break;
        case kInspectorBinding: EditNodeBinding(); break;
        case kInspectorImage: EditNodeImage(); break;
        default: break;
      }
      return true;
    }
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
  int hover = 0;
  for (const auto& hit : buttons_) {
    if (!hit.disabled && SameRect(hit.rect, x, y)) hover = hit.id;
  }
  for (const auto& row : inspector_hits_) {
    if (SameRect(row.second, x, y)) hover = row.first;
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
  switch (pressed) {
    case kBtnNew: NewTemplate(); break;
    case kBtnOpen: OpenTemplate(); break;
    case kBtnSave: SaveTemplate(); break;
    case kBtnUndo:
      if (history_index_ > 0) RestoreHistory(history_index_ - 1);
      break;
    case kBtnRedo:
      if (history_index_ + 1 < history_.size()) RestoreHistory(history_index_ + 1);
      break;
    case kBtnPreview: TogglePreview(); break;
    case kBtnDeploy: DeployTemplate(); break;
    case kBtnZoomOut: zoom_ = std::max(0.25, zoom_ - 0.1); Invalidate(); break;
    case kBtnZoomIn: zoom_ = std::min(3.0, zoom_ + 0.1); Invalidate(); break;
    case kBtnAddText: AddNode(editor::NodeType::kText); break;
    case kBtnAddRect: AddNode(editor::NodeType::kRect); break;
    case kBtnAddImage: AddNode(editor::NodeType::kImage); break;
    case kBtnAddData: AddNode(editor::NodeType::kDataText); break;
    default: break;
  }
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
