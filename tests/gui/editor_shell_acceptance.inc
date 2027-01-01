// 仅在验收宿主的界面线程运行，沿用宿主窗口和设备的生命周期。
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
  text.text = i18n::T(i18n::S::kEditorShellDragTest);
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
