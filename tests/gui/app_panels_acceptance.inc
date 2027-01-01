// 仅在验收宿主的界面线程运行，沿用宿主窗口和设备的生命周期。
bool App::RunWeatherAcceptance(const std::filesystem::path& directory,
                               std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  const config::Widget* weather = nullptr;
  for (const auto& widget : config_.widgets) {
    if (widget.type == config::WidgetType::kWeather) {
      weather = &widget;
      break;
    }
  }
  if (!weather) {
    if (!AddWidget(config::WidgetType::kWeather, error)) return false;
    for (const auto& widget : config_.widgets) {
      if (widget.type == config::WidgetType::kWeather) weather = &widget;
    }
  }
  if (!weather || !weather_provider_) {
    if (error) *error = "weather provider is unavailable";
    return false;
  }
  const std::string key = data::WeatherProvider::MakeKey(
      weather->weather_latitude, weather->weather_longitude, weather->weather_unit);
  RequestWeatherFor(*weather, true);
  std::shared_ptr<const data::WeatherSnapshot> snapshot;
  for (int i = 0; i < 300; ++i) {
    snapshot = weather_provider_->Get(key);
    if (snapshot && (snapshot->status == data::WeatherStatus::kReady ||
                     snapshot->status == data::WeatherStatus::kError ||
                     snapshot->status == data::WeatherStatus::kStale)) {
      break;
    }
    Sleep(50);
  }
  if (!snapshot || snapshot->status == data::WeatherStatus::kError) {
    const std::string failure =
        snapshot ? snapshot->error : std::string("weather request timed out");
    const std::string json = "{\"ok\":false,\"status\":\"BLOCKED\",\"error\":\"" +
                             JsonEscape(failure) + "\"}";
    path::WriteFileAtomic(directory / L"weather-acceptance.json", json, nullptr);
    if (error) *error = failure;
    return false;
  }
  if (!std::isfinite(snapshot->temperature) || snapshot->temperature < -100.0 ||
      snapshot->temperature > 100.0 || snapshot->hourly.empty() ||
      snapshot->daily.empty()) {
    if (error) *error = "weather snapshot failed validation";
    return false;
  }
  if (window::WidgetWindow* window = FindWindowById(weather->id)) {
    window->RenderNow();
    std::vector<uint8_t> pixels;
    UINT width = 0;
    UINT height = 0;
    std::string capture_error;
    if (window->CaptureSceneBgra(&pixels, &width, &height, &capture_error)) {
      gfx::EncodeBgraPng(pixels, width, height,
                         (directory / L"weather-card.png").wstring(), &capture_error);
    }
  }
  ToggleWeatherPanel(weather->id);
  if (!weather_panel_ || !weather_panel_->CaptureLayouts(render_device_.dwrite_factory(),directory,error))
    return false;
  panel_service_->Close(weather->id,"weather");
  if (weather_panel_->open()) return false;
  const bool fixture=std::filesystem::exists(directory/L"forecast.json",ec);
  const std::string result =
      "{\"ok\":true,\"status\":\"VERIFIED\",\"source\":\"" + std::string(fixture?"fixture":"network")+"\",\"location\":\"" +
      JsonEscape(snapshot->location) + "\",\"temperature\":" +
      FormatDouble(snapshot->temperature, 2) + ",\"code\":" +
      std::to_string(snapshot->code) + ",\"hourly\":" +
      std::to_string(snapshot->hourly.size()) + ",\"daily\":" +
      std::to_string(snapshot->daily.size()) + ",\"timezone\":\"" +
      JsonEscape(snapshot->timezone) + "\",\"stale\":" +
      (snapshot->status == data::WeatherStatus::kStale ? "true" : "false") + "}";
  if (!path::WriteFileAtomic(directory / L"weather-acceptance.json", result, error)) {
    return false;
  }
  LogInfo("weather.acceptance",
          {{"location", snapshot->location},
           {"temperature", FormatDouble(snapshot->temperature, 1)},
           {"hourly", std::to_string(snapshot->hourly.size())},
           {"daily", std::to_string(snapshot->daily.size())}});
  return true;
}

bool App::RunTodoPanelAcceptance(const std::filesystem::path& directory,
                                 std::string* error) {
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  const config::Widget* todo = nullptr;
  for (const auto& widget : config_.widgets) {
    if (widget.type == config::WidgetType::kTodo) {
      todo = &widget;
      break;
    }
  }
  if (!todo) {
    if (!AddWidget(config::WidgetType::kTodo, error)) return false;
    for (const auto& widget : config_.widgets) {
      if (widget.type == config::WidgetType::kTodo) todo = &widget;
    }
  }
  if (!todo) {
    if (error) *error = "no todo widget available";
    return false;
  }
  const std::string widget_id = todo->id;
  // 使用实际呈现场景区分标题和展开图标，并验证拖动取消不会弹出添加框。
  auto* card = FindWindowById(widget_id);
  if (!card) {
    if (error) *error = "todo card is unavailable";
    return false;
  }
  card->RenderNow();
  std::vector<widget::HitRegion> hits;
  BuildSceneForWidget(widget_id, &hits, nullptr);
  const auto point_for = [&](const std::string& action) -> LPARAM {
    const double scale = GetDpiForWindow(card->hwnd()) / 96.0;
    for (const auto& h : hits) {
      if (h.action != action) continue;
      const double x = h.x + h.width * .5, y = h.y + h.height * .5;
      if (card->SceneActionAt(x, y) == action)
        return MAKELPARAM(std::lround(x * scale), std::lround(y * scale));
    }
    return 0;
  };
  const auto title_hit = point_for("todo.details"), icon_hit = point_for("todo.open");
  const auto add_hit = point_for("todo.add");
  if (!title_hit || !icon_hit || !add_hit) {
    if (error) *error = "todo card actions missing from presented scene";
    return false;
  }
  auto click = [&](LPARAM point) {
    SendMessageW(card->hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, point);
    SendMessageW(card->hwnd(), WM_LBUTTONUP, 0, point);
  };
  auto opened = [&] { return todo_window_ && IsWindowVisible(todo_window_->hwnd()); };
  SendMessageW(card->hwnd(), WM_LBUTTONDOWN, MK_LBUTTON, add_hit);
  SendMessageW(card->hwnd(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(LOWORD(add_hit)+24, HIWORD(add_hit)));
  SendMessageW(card->hwnd(), WM_CANCELMODE, 0, 0);
  SendMessageW(card->hwnd(), WM_LBUTTONUP, 0, add_hit);
  click(title_hit);
  if (opened()) {
    if (error) *error = "todo title opened on a single click";
    return false;
  }
  click(title_hit);
  if (!opened()) {
    if (error) *error = "todo title did not open on double click";
    return false;
  }
  todo_window_->Destroy();
  click(icon_hit);
  if (!opened()) {
    if (error) *error = "todo icon did not open on a single click";
    return false;
  }
  todo_window_->Destroy();
  click(icon_hit);
  if (opened()) {
    if (error) *error = "todo icon opened twice on double click";
    return false;
  }
  std::string list_id = todo->list_id;
  if (!content_.FindList(list_id)) {
    if (const content::TaskList* fallback = content_.DefaultList()) {
      list_id = fallback->id;
    } else {
      const content::Result created =
          content_.CreateList(i18n::T(i18n::S::kTodoDefaultList), &list_id);
      if (!created.ok()) {
        if (error) *error = created.message;
        return false;
      }
    }
  }
  std::string task_id;
  const std::string title =
      "panel-acceptance-" + std::to_string(static_cast<long long>(NowUnixMs()));
  const content::Result created = content_.CreateTask(list_id, title, "", &task_id);
  if (!created.ok()) {
    if (error) *error = created.message;
    return false;
  }
  NotifyContentChanged();
  ToggleTodoPanel(widget_id);
  if (!todo_panel_ || !todo_panel_->hwnd() || !IsWindow(todo_panel_->hwnd())) {
    if (error) *error = "todo detail panel did not open";
    return false;
  }
  const HWND first_panel = todo_panel_->hwnd();
  const UINT dpi = GetDpiForWindow(first_panel);
  ui::RectF row;
  bool found = false;
  for (int attempt = 0; attempt < 50 && !found; ++attempt) {
    UpdateWindow(first_panel);
    found = todo_panel_->TaskHitForTesting(task_id, &row);
    if (!found) Sleep(10);
  }
  if (!found) {
    if (error) *error = "todo task row is not visible in the panel";
    return false;
  }
  std::string capture_error;
  CaptureGdiWindowPng(first_panel, directory / L"todo-panel.png", &capture_error);
  const LPARAM click_point = MAKELPARAM(
      static_cast<WORD>(std::lround(row.Center().x * dpi / 96.0)),
      static_cast<WORD>(std::lround(row.Center().y * dpi / 96.0)));
  SendMessageW(first_panel, WM_LBUTTONDOWN, MK_LBUTTON, click_point);
  SendMessageW(first_panel, WM_LBUTTONUP, 0, click_point);
  const content::Task* toggled = content_.FindTask(task_id);
  if (!toggled || !toggled->done) {
    if (error) *error = "panel click did not toggle the task";
    return false;
  }
  if (content_.saved_revision() != content_.revision()) {
    if (error) *error = "content was not atomically saved after the panel click";
    return false;
  }
  SendMessageW(first_panel, WM_CLOSE, 0, 0);
  Sleep(300);
  ToggleTodoPanel(widget_id);
  if (!todo_panel_ || !todo_panel_->hwnd() || !IsWindow(todo_panel_->hwnd())) {
    if (error) *error = "todo panel did not reopen";
    return false;
  }
  const HWND second_panel = todo_panel_->hwnd();
  const content::Task* reopened = content_.FindTask(task_id);
  if (!reopened || !reopened->done) {
    if (error) *error = "task state was not preserved after reopening the panel";
    return false;
  }
  // Esc 走统一关闭路径。
  SendMessageW(second_panel, WM_KEYDOWN, VK_ESCAPE, 0);
  const bool esc_closed = !IsWindow(second_panel);
  Sleep(300);
  ToggleTodoPanel(widget_id);
  if (!todo_panel_ || !todo_panel_->hwnd()) {
    if (error) *error = "todo panel did not open for the deactivation check";
    return false;
  }
  const HWND third_panel = todo_panel_->hwnd();
  SendMessageW(third_panel, WM_ACTIVATE, MAKEWPARAM(WA_INACTIVE, 0), 0);
  for (int i = 0; i < 20 && IsWindow(third_panel); ++i) {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    Sleep(10);
  }
  const bool outside_closed = !IsWindow(third_panel);
  const std::string result =
      "{\"ok\":true,\"widget\":\"" + JsonEscape(widget_id) + "\",\"task\":\"" +
      JsonEscape(task_id) + "\",\"done\":true,\"esc_closed\":" +
      (esc_closed ? "true" : "false") + ",\"outside_closed\":" +
      (outside_closed ? "true" : "false") + ",\"saved_revision\":" +
      std::to_string(content_.saved_revision()) + "}";
  if (!path::WriteFileAtomic(directory / L"todo-panel-acceptance.json", result, error)) {
    return false;
  }
  LogInfo("todo.panel.acceptance",
          {{"widget", widget_id},
           {"task", task_id},
           {"esc_closed", esc_closed ? "true" : "false"},
           {"outside_closed", outside_closed ? "true" : "false"}});
  if (!esc_closed || !outside_closed) {
    if (error) *error = "panel close paths did not close the window";
    return false;
  }
  return true;
}
