// 仅在验收宿主的界面线程运行，沿用宿主窗口和设备的生命周期。
bool App::RunEditorAcceptance(const std::filesystem::path& directory, std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  editor::Document document;
  document.template_id = "acceptance-template";
  document.width = 320;
  document.height = 180;
  editor::Node text;
  text.id = "text-acceptance";
  text.type = editor::NodeType::kText;
  text.x = 20;
  text.y = 20;
  text.width = 280;
  text.height = 48;
  text.text = i18n::T(i18n::S::kAppEditorValidation);
  text.font_size = 24;
  text.color = "#F5F8FF";
  document.nodes.push_back(text);
  editor::Node shape;
  shape.id = "rect-acceptance";
  shape.type = editor::NodeType::kRect;
  shape.x = 20;
  shape.y = 82;
  shape.width = 120;
  shape.height = 56;
  shape.fill = "#2A3A52";
  shape.radius = 10;
  document.nodes.push_back(shape);
  editor::Node data_node;
  data_node.id = "data-acceptance";
  data_node.type = editor::NodeType::kDataText;
  data_node.x = 160;
  data_node.y = 82;
  data_node.width = 140;
  data_node.height = 56;
  data_node.binding = "clock.localTime";
  data_node.font_size = 26;
  document.nodes.push_back(data_node);
  editor::Node image;
  image.id = "image-acceptance";
  image.type = editor::NodeType::kImage;
  image.x = 20;
  image.y = 146;
  image.width = 32;
  image.height = 24;
  image.image = "resources/pixel.png";
  document.nodes.push_back(image);
  if (!editor::ValidateDocument(document, error)) return false;
  const std::string serialized = editor::SerializeDocument(document, error);
  if (serialized.empty()) return false;
  editor::Document roundtrip;
  if (!editor::ParseDocument(serialized, &roundtrip, error)) return false;
  if (editor::SerializeDocument(roundtrip, error) != serialized) {
    if (error) *error = "template round-trip changed the document";
    return false;
  }
  if (!editor::SaveDocument(editor::TemplatesDirectory(options_.data_dir), document, error)) {
    return false;
  }
  editor::Document reopened;
  if (!editor::LoadDocument(
          editor::TemplatesDirectory(options_.data_dir) / (document.template_id + ".json"),
          &reopened, error)) {
    return false;
  }
  if (reopened.nodes.size() != document.nodes.size()) {
    if (error) *error = "reopened template lost nodes";
    return false;
  }
  std::filesystem::path resource_dir = config_.config_dir / L"resources";
  if (!path::EnsureDirectory(resource_dir, error)) return false;
  const std::filesystem::path source =
      options_.schema_dir.parent_path() / L"tests" / L"fixtures" / L"assets" / L"pixel.png";
  if (std::filesystem::exists(source)) {
    std::filesystem::copy_file(source, resource_dir / L"pixel.png",
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
      if (error) *error = "cannot copy editor acceptance image: " + ec.message();
      return false;
    }
  } else {
    // 发行包不包含仓库测试资产；生成一个 8x8 红色 PNG，保证验收不依赖源码树。
    std::vector<uint8_t> pixel(8 * 8 * 4);
    for (size_t i = 0; i + 3 < pixel.size(); i += 4) {
      pixel[i] = 0;
      pixel[i + 1] = 0;
      pixel[i + 2] = 255;
      pixel[i + 3] = 255;
    }
    if (!gfx::EncodeBgraPng(pixel, 8, 8, (resource_dir / L"pixel.png").wstring(), error)) {
      return false;
    }
  }
  if (!DeployTemplate(document, error)) return false;
  config::Widget* deployed = nullptr;
  for (auto& widget : config_.widgets) {
    if (widget.type == config::WidgetType::kTemplate &&
        widget.template_id == document.template_id) {
      deployed = &widget;
      break;
    }
  }
  if (!deployed) {
    if (error) *error = "deployed template instance was not persisted";
    return false;
  }
  window::WidgetWindow* widget_window = FindWindowById(deployed->id);
  if (!widget_window) {
    if (error) *error = "deployed template window was not created";
    return false;
  }
  widget_window->RenderNow();
  std::vector<uint8_t> pixels;
  UINT width = 0;
  UINT height = 0;
  if (!widget_window->CaptureSceneBgra(&pixels, &width, &height, error)) return false;
  if (!gfx::EncodeBgraPng(pixels, width, height,
                          (directory / L"editor-deploy.png").wstring(), error)) {
    return false;
  }
  if (widget_window->present_count() == 0) {
    if (error) *error = "deployed template never presented a frame";
    return false;
  }
  const std::string result =
      "{\"ok\":true,\"template\":\"" + JsonEscape(document.template_id) +
      "\",\"widget\":\"" + JsonEscape(deployed->id) + "\",\"nodes\":" +
      std::to_string(document.nodes.size()) + ",\"frames\":" +
      std::to_string(widget_window->frame_count()) + "}";
  if (!path::WriteFileAtomic(directory / L"editor-acceptance.json", result, error)) {
    return false;
  }
  LogInfo("editor.acceptance.pass",
          {{"template", document.template_id}, {"widget", deployed->id}});
  return true;
}

bool App::RunWinDAcceptance(const std::filesystem::path& directory, std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  struct State {
    size_t total = 0;
    size_t visible = 0;
    size_t iconic = 0;
  };
  const auto snapshot = [this]() {
    State state;
    for (const auto& window : windows_) {
      if (!window->hwnd() || !IsWindow(window->hwnd())) continue;
      ++state.total;
      if (IsWindowVisible(window->hwnd())) ++state.visible;
      if (IsIconic(window->hwnd())) ++state.iconic;
    }
    return state;
  };
  const State before = snapshot();
  if (before.total == 0) {
    if (error) *error = "no widget windows to test";
    return false;
  }
  const auto send_win_d = [] {
    keybd_event(VK_LWIN, 0, 0, 0);
    keybd_event('D', 0, 0, 0);
    keybd_event('D', 0, KEYEVENTF_KEYUP, 0);
    keybd_event(VK_LWIN, 0, KEYEVENTF_KEYUP, 0);
  };
  // 普通顶层探针用于确认 Win+D 真的切换了桌面；工具窗口本身不会被 Win+D
  // 隐藏，不能拿它判断“桌面是否处于显示状态”。
  HWND probe = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40,
                               40, 240, 120, nullptr, nullptr, instance_, nullptr);
  if (probe) {
    ShowWindow(probe, SW_SHOWNOACTIVATE);
    Sleep(300);
    if (!IsWindowVisible(probe) || IsIconic(probe)) {
      send_win_d();
      Sleep(600);
    }
  }
  send_win_d();
  Sleep(1200);
  const bool probe_hidden =
      probe && (!IsWindowVisible(probe) || IsIconic(probe));
  const State after = snapshot();
  bool interactive_after = false;
  for (auto& window : windows_) {
    if (window->config().type != config::WidgetType::kNote || !window->hwnd()) continue;
    RECT client{};
    GetClientRect(window->hwnd(), &client);
    const LPARAM point = MAKELPARAM(client.right / 2, client.bottom / 2);
    SendMessageW(window->hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(window->hwnd(), WM_LBUTTONUP, 0, point);
    Sleep(300);
    interactive_after = notes_window_ && notes_window_->visible();
    break;
  }
  // 再按一次 Win+D 恢复应用窗口，避免测试进程影响桌面状态。
  if (probe_hidden) {
    send_win_d();
    Sleep(700);
  }
  if (probe) {
    ShowWindow(probe, SW_RESTORE);
    Sleep(200);
  }
  const bool desktop_restored =
      !probe || (IsWindowVisible(probe) && !IsIconic(probe));
  if (probe) DestroyWindow(probe);
  const bool ok = probe_hidden && desktop_restored && after.total == before.total &&
                  after.visible == before.visible && after.iconic == 0 &&
                  interactive_after;
  const std::string result =
      "{\"ok\":" + std::string(ok ? "true" : "false") +
      ",\"total\":" + std::to_string(before.total) +
      ",\"visible_after\":" + std::to_string(after.visible) +
      ",\"iconic_after\":" + std::to_string(after.iconic) +
      ",\"interactive_after\":" + std::string(interactive_after ? "true" : "false") +
      ",\"win_d_triggered\":" + std::string(probe_hidden ? "true" : "false") +
      ",\"desktop_restored\":" + std::string(desktop_restored ? "true" : "false") + "}";
  if (!path::WriteFileAtomic(directory / L"win-d-acceptance.json", result, error)) {
    return false;
  }
  LogInfo("wind.acceptance",
          {{"total", std::to_string(before.total)},
           {"visible_after", std::to_string(after.visible)},
           {"iconic_after", std::to_string(after.iconic)},
           {"interactive_after", interactive_after ? "true" : "false"},
           {"win_d_triggered", probe_hidden ? "true" : "false"},
           {"desktop_restored", desktop_restored ? "true" : "false"},
           {"ok", ok ? "true" : "false"}});
  if (!ok) {
    if (error) *error = "Win+D hid or minimized one or more widgets";
    return false;
  }
  return true;
}

bool App::RunEditorInteractionAcceptance(const std::filesystem::path& directory,
                                         std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  EditorShell editor;
  ui::ThemePreference theme = ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme, &theme);
  if (!editor.Show(
          message_window_, &render_device_, theme, settings_.ui_accent, config_.config_dir,
          options_.data_dir, config_.theme,
          [](const editor::Document&, std::string*) { return true; }, error)) {
    return false;
  }
  std::string result;
  const bool ok = editor.RunInteractionAcceptance(directory, &result, error);
  editor.Destroy();
  if (!ok) return false;
  return path::WriteFileAtomic(directory / L"editor-interaction.json", result, error);
}
