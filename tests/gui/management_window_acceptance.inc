// 仅在验收宿主的界面线程运行，沿用宿主窗口和设备的生命周期。
bool ManagementWindow::RunInteractionSelfTest(std::string* error) {
  if (!host_ || !hwnd_) {
    if (error) *error = "management host is not ready";
    return false;
  }
  SetPage(0);
  const auto saved_pattern=glass_pattern_;
  const auto saved_band=host_->Settings().glass.band_dip;
  for (const int index : {1,2,0}) {
    Activate(kGlassPatternBase+index);
    if (static_cast<int>(glass_pattern_)!=index || host_->Settings().glass.band_dip!=saved_band) {
      if (error) *error="preview selection changed material or selected wrong source";
      return false;
    }
  }
  glass_pattern_=saved_pattern;
  // 选项字符串原先随弹出层被清空，覆盖鼠标和键盘共享的选择回调。
  for (const std::string engine:{"model","offline","dictionary"}) {
    std::string picked;
    OpenPopup(kComponentFieldBase,RectF{},{{L"引擎",engine,false}},0,
              [&](const std::string& value){ picked=value; });
    SelectPopupValue(popup_.entries.front().value);
    if (picked!=engine || popup_.owner) {
      if (error) *error="translation selector lost its value";
      return false;
    }
  }
  // 用实际窗口消息验收绿键菜单，随后恢复测试窗口。
  RECT before{},after{},expected{};
  MONITORINFO monitor{};
  monitor.cbSize=sizeof(monitor);
  const int scale=static_cast<int>(dpi());
  if (GetMonitorInfoW(MonitorFromWindow(hwnd_,MONITOR_DEFAULTTONEAREST),&monitor) &&
      ui::TileBounds(monitor.rcWork,0,MulDiv(800,scale,96),MulDiv(560,scale,96),&expected)) {
    GetWindowRect(hwnd_,&before);
    auto point=[&](int x,int y){return MAKELPARAM(MulDiv(x,scale,96),MulDiv(y,scale,96));};
    SendMessageW(hwnd_,WM_MOUSEMOVE,0,point(73,26));
    SendMessageW(hwnd_,WM_TIMER,0x9401,0);
    SendMessageW(hwnd_,WM_MOUSEMOVE,0,point(76,90));
    SendMessageW(hwnd_,WM_LBUTTONDOWN,MK_LBUTTON,point(76,90));
    SendMessageW(hwnd_,WM_LBUTTONUP,0,point(76,90));
    GetWindowRect(hwnd_,&after);
    SetWindowPos(hwnd_,nullptr,before.left,before.top,before.right-before.left,before.bottom-before.top,
                 SWP_NOZORDER|SWP_NOACTIVATE);
    if (!EqualRect(&after,&expected)) {
      if (error) *error="green button did not tile to the left work area";
      return false;
    }
    LogInfo("management.tile.verified",{{"width",std::to_string(after.right-after.left)}});
  }
  past_.clear();
  future_.clear();
  SetPage(1);
  library_search_=i18n::T(i18n::S::kAddWeatherTitle);
  scroll_[1]=48;
  sidebar_scroll_=92;
  last_focus_=kLibSearchEdit;
  SetPage(1);
  SetPage(5);
  SetPage(4);
  SendMessageW(hwnd_,WM_SYSKEYDOWN,VK_LEFT,1L<<29);
  if (page_!=5 || past_.size()!=2 ||
      !SendMessageW(hwnd_,WM_XBUTTONUP,MAKEWPARAM(0,XBUTTON1),0) ||
      page_!=1 || library_search_!=i18n::T(i18n::S::kAddWeatherTitle) || scroll_[1]!=48 ||
      sidebar_scroll_!=92 || focus_id_!=kLibSearchEdit || !Travel(true) || page_!=5) {
    if (error) *error="navigation state did not survive history traversal";
    return false;
  }
  SetPage(8);
  if (!future_.empty() || Travel(true)) {
    if (error) *error="forward history survived a branch";
    return false;
  }
  library_search_.clear();
  scroll_[1]=0;
  SetPage(0);
  past_.clear();
  const config::Widget* link = nullptr;
  for (const config::Widget& widget : host_->Config().widgets) {
    if (widget.type == config::WidgetType::kLinks) link = &widget;
  }
  if (!link) {
    std::string add_error;
    if (!host_->AddWidget(config::WidgetType::kLinks, &add_error)) {
      if (error) *error = add_error;
      return false;
    }
    for (const config::Widget& widget : host_->Config().widgets) {
      if (widget.type == config::WidgetType::kLinks) link = &widget;
    }
  }
  if (!link) {
    if (error) *error = "cannot create links widget";
    return false;
  }
  const std::string widget_id = link->id;
  SelectWidget(widget_id);
  FocusContentTab();
  RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  const auto click = [this](int id) {
    const HitTarget* target = nullptr;
    for (const HitTarget& hit : hits_) {
      if (hit.id == id) {
        target = &hit;
        break;
      }
    }
    if (!target) return false;
    const HitTarget* verify = HitTest(target->rect.Center().x, target->rect.Center().y);
    if (!verify || verify->id != id) {
      LogInfo("ui.self_test.hit_mismatch",
              {{"wanted", std::to_string(id)},
               {"actual", verify ? std::to_string(verify->id) : std::string("none")}});
      return false;
    }
    // 命中区域已确认后发送真实鼠标消息，验证“命中 → 按下/抬起 → Activate”整条链路。
    const float scale = static_cast<float>(GetDpiForWindow(hwnd_)) / 96.0f;
    const int x = static_cast<int>(std::lround(target->rect.Center().x * scale));
    const int y = static_cast<int>(std::lround(target->rect.Center().y * scale));
    const LPARAM position = MAKELPARAM(x, y);
    SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, position);
    SendMessageW(hwnd_, WM_LBUTTONUP, 0, position);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    return true;
  };
  // 功能：演示配置包含真实组件时，从设置控件走到同一份保存配置并重开。
  const auto check_showcase = [&](std::string_view id) {
    if (!host_->Config().FindWidget(std::string(id))) return true;
    SelectWidget(std::string(id));
    FocusContentTab();
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (id == "demo-clock" || id == "clock") {
      if (!click(kClockFaceSelect)) return false;
      SelectPopupValue("analog");
      RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
      if (!click(kClockNumbersToggle)) return false;
    } else if (id == "demo-system" || id == "sysmon") {
      if (!click(kDataRowDownBase)) return false;
    } else {
      if (!click(kComponentFieldBase)) return false;
      SelectPopupValue("plain");
      RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
      if (std::any_of(hits_.begin(), hits_.end(),
                      [](const HitTarget& hit) { return hit.id == kComponentFieldBase + 3; })) {
        return false;
      }
    }
    WidgetDraft* staged = CurrentDraft();
    if (!staged || !CommitDraft(*staged, error)) return false;
    SelectWidget(std::string(id));
    const auto* saved = SelectedWidget();
    if (!saved) return false;
    if (id == "demo-clock" || id == "clock") {
      if (saved->clock_face != "analog" || !saved->clock_hide_numbers) return false;
      if (id != "clock") return true;
      // 主程序默认配置验证位置页绑定网格，而不是旧版像素偏移。
      if (!click(kPropTabBase + 2)) return false;
      layout::Metrics metrics;
      const std::string screen = saved->screen_id;
      const auto monitors = window::EnumerateMonitors();
      if (!layout_service::MetricsForScreen(host_->Config(), screen, monitors, &metrics)) return false;
      const auto occupied = layout_service::OccupantsFor(host_->Config(), screen, saved->region_id);
      const auto fit = layout::FirstFit(metrics, occupied, {2, 2});
      if (!fit) return false;
      WidgetDraft* grid_draft = CurrentDraft();
      if (!grid_draft) return false;
      grid_draft->fields[kGridColumnEdit] = std::to_string(fit->column + 1);
      grid_draft->fields[kGridRowEdit] = std::to_string(fit->row + 1);
      if (!CommitDraft(*grid_draft, error)) return false;
      const auto* moved = host_->Config().FindWidget(std::string(id));
      if (!moved || moved->grid_column != fit->column || moved->grid_row != fit->row) return false;
      LogInfo("ui.self_test.grid", {{"widget", std::string(id)}});
      return true;
    }
    if (id == "demo-system" || id == "sysmon") return !saved->rows.empty() && saved->rows[0] == "memory.usage";
    return widget::FieldValue(*saved, widget::Fields(saved->type).front()) == "plain";
  };
  for (const std::string_view id : {"clock", "sysmon", "liquid-glass",
                                   "demo-clock", "demo-system", "demo-glass"}) {
    if (!check_showcase(id)) {
      if (error && error->empty()) *error = "showcase settings failed: " + std::string(id);
      return false;
    }
    if (host_->Config().FindWidget(std::string(id))) {
      LogInfo("ui.self_test.showcase", {{"widget", std::string(id)}});
    }
  }
  SelectWidget(widget_id);
  FocusContentTab();
  RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  const auto item_count = [&]() -> int {
    const config::Widget* current = host_->Config().FindWidget(widget_id);
    if (!current) return -1;
    json::Document document;
    if (!json::Document::Parse(current->settings_json.empty() ? "{}" : current->settings_json,
                               json::Limits{}, &document, nullptr) ||
        !document.root()) {
      return -1;
    }
    const cJSON* items = cJSON_GetObjectItemCaseSensitive(document.root(), "items");
    return items && cJSON_IsArray(items) ? cJSON_GetArraySize(items) : 0;
  };
  if (item_count() != 0) {
    if (error) *error = "links self-test requires an empty list";
    return false;
  }
  if (!click(kListAdd)) {
    if (error) *error = "add-item hit region is missing";
    return false;
  }
  if (item_count() != 1) {
    const config::Widget* current = host_->Config().FindWidget(widget_id);
    LogInfo("ui.self_test.debug",
            {{"draft", CurrentDraft() ? "1" : "0"},
             {"selected", selected_widget_id_},
             {"type", current ? current->type_name : std::string("missing")},
             {"status", page_status_},
             {"status_error", page_status_error_ ? "1" : "0"},
             {"items", std::to_string(item_count())}});
    if (error) *error = "clicking add did not create an item";
    return false;
  }
  if (!click(kListRemoveBase)) {
    if (error) *error = "remove-item hit region is missing";
    return false;
  }
  if (item_count() != 0) {
    if (error) *error = "clicking remove did not delete the item";
    return false;
  }

  // 页面动作回归：屏幕页调整列数并应用，确认按钮确实进入 ManagementHost 写入，
  // 而不是被弹窗/其它 ID 区间提前吞掉。
  if (!host_->Config().screens.empty()) {
    const std::string screen_id = host_->Config().screens.front().id;
    const double original_gap = host_->Config().screens.front().region.gap;
    SetPage(2);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (!click(kScreenGapMinus)) {
      if (error) *error = "gap-minus hit region is missing";
      return false;
    }
    if (!click(kScreenApply)) {
      if (error) *error = "screen-apply hit region is missing";
      return false;
    }
    const config::ScreenLayout* screen = host_->Config().FindScreen(screen_id);
    if (!screen || std::fabs(screen->region.gap - (original_gap - 2.0)) > 0.01) {
      LogInfo("ui.self_test.screen_debug",
              {{"screens", std::to_string(host_->Config().screens.size())},
               {"draft_id", screen_draft_id_},
               {"draft_gap", std::to_string(screen_draft_.gap)},
               {"popup", std::to_string(popup_.owner)},
               {"saved_gap", screen ? std::to_string(screen->region.gap)
                                    : std::string("missing")},
               {"status", page_status_}});
      if (error) *error = "screen apply did not persist the new gap";
      return false;
    }
    SetPage(2);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (!click(kScreenGapPlus)) {
      if (error) *error = "gap-plus hit region is missing";
      return false;
    }
    if (!click(kScreenApply)) {
      if (error) *error = "screen-apply restore hit region is missing";
      return false;
    }
    screen = host_->Config().FindScreen(screen_id);
    if (!screen || std::fabs(screen->region.gap - original_gap) > 0.01) {
      if (error) *error = "screen apply restore failed";
      return false;
    }
  }

  // 快捷启动行按钮回归：第二行删除必须映射到索引 1，而不是只响应索引 0。
  const config::Widget* launch = nullptr;
  for (const config::Widget& widget : host_->Config().widgets) {
    if (widget.type == config::WidgetType::kQuickLaunch) launch = &widget;
  }
  if (!launch) {
    std::string add_error;
    if (!host_->AddWidget(config::WidgetType::kQuickLaunch, &add_error)) {
      if (error) *error = add_error;
      return false;
    }
    for (const config::Widget& widget : host_->Config().widgets) {
      if (widget.type == config::WidgetType::kQuickLaunch) launch = &widget;
    }
  }
  if (launch) {
    config::Widget updated = *launch;
    updated.launches.clear();
    for (int i = 0; i < 2; ++i) {
      config::LaunchItem item;
      item.id = "self-test-" + std::to_string(i);
      item.name = "Item " + std::to_string(i);
      item.target = "C:\\Windows\\notepad.exe";
      item.kind = "app";
      updated.launches.push_back(item);
    }
    std::string apply_error;
    if (!host_->ApplyWidget(updated, &apply_error)) {
      if (error) *error = apply_error;
      return false;
    }
    SelectWidget(updated.id);
    SetPage(0);
    property_tab_ = 0;
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (!click(kLaunchDeleteBase + 1)) {
      const config::Widget* current = host_->Config().FindWidget(updated.id);
      std::string ids;
      for (const HitTarget& hit : hits_) {
        if (hit.id >= 780 && hit.id < 910) {
          if (!ids.empty()) ids += ",";
          ids += std::to_string(hit.id);
        }
      }
      LogInfo("ui.self_test.launch_debug",
              {{"launches", std::to_string(current ? current->launches.size() : 0)},
               {"draft_launches",
                std::to_string(DraftWidget() ? DraftWidget()->launches.size() : 0)},
               {"hits", std::to_string(hits_.size())},
               {"ids", ids},
               {"tab", std::to_string(property_tab_)}});
      if (error) *error = "second launch-row delete hit is missing";
      return false;
    }
    if (!click(kDraftApply)) {
      if (error) *error = "apply-properties hit is missing";
      return false;
    }
    const config::Widget* applied = host_->Config().FindWidget(updated.id);
    if (!applied || applied->launches.size() != 1 ||
        applied->launches.front().id != "self-test-0") {
      if (error) *error = "launch-row delete did not remove index 1";
      return false;
    }
  }

  // 组件库首张类型卡的添加按钮回归：必须进入 AddWidgetOnScreen 并增加组件。
  const size_t widgets_before = host_->Config().widgets.size();
  SetPage(1);
  RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  const auto categories = widget::Categories();
  for (int category : {0, 2, -1}) {
    if (!click(kLibCategoryBase + category + 1) || library_category_ != category) {
      if (error) *error = "library category did not change";
      return false;
    }
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (library_visible_.empty() ||
        (category >= 0 && std::any_of(library_visible_.begin(), library_visible_.end(),
                                     [&](config::WidgetType type) {
                                       const auto* entry = widget::Find(type);
                                       return !entry ||
                                           entry->category != categories[static_cast<size_t>(category)];
                                     }))) {
      if (error) *error = "library result did not follow selected category";
      return false;
    }
  }
  if (!click(kLibTypeBase)) {
    if (error) *error = "library type card hit is missing";
    return false;
  }
  const auto preview_matches = [this](layout::Span expected) {
    const auto it = library_previews_.find(library_visible_.front());
    if (it == library_previews_.end() || !(it->second.first == expected)) return false;
    const auto& sample = it->second.second;
    return sample.width > 0 && sample.height > 0 && !sample.scene.commands.empty() &&
           (expected.columns > expected.rows ? sample.width > sample.height : sample.width == sample.height);
  };
  if (!click(kLibSizeBase + 5) || !preview_matches({4, 2}) ||
      !click(kLibCardSizeBase) || !preview_matches({1, 1}) || !(library_size_ == layout::Span{4, 2}) ||
      !(LibrarySpan(config::WidgetType::kTranslate) == layout::Span{4, 2})) {
    if (error) *error = "library global, card, or fallback size did not synchronize";
    return false;
  }
  if (!click(kLibAdd)) {
    if (error) *error = "library add hit is missing";
    return false;
  }
  if (host_->Config().widgets.size() != widgets_before + 1) {
    if (error) *error = "library add did not create a widget";
    return false;
  }

  const config::Widget& added = host_->Config().widgets.back();
  if (added.span_columns != 1 || added.span_rows != 1 || !(library_size_ == layout::Span{4, 2})) {
    if (error) *error = "library did not place its selected span";
    return false;
  }

  // AI 连接页“新建 → 保存”回归：保存必须真正写入 ai.json 配置。
  if (ai::Service* service = host_->Ai()) {
    const size_t connections_before = service->Config().config().connections.size();
    SetPage(4);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    // 空配置直接录入时也必须分配连接 ID，再次保存更新同一条记录。
    if (!connections_before) {
      ai_draft_={};
      ai_draft_.name=i18n::T(i18n::S::kManagementWindowFirstEntry);
      ai_draft_.base_url="https://api.deepseek.com";
      ai_draft_.model="deepseek-flash";
      if (!HandlePageAction(kAiSave) || ai_selected_id_.empty() ||
          !HandlePageAction(kAiSave) || service->Config().config().connections.size()!=1) {
        if (error) *error="AI initial connection save failed";
        return false;
      }
    }
    // Saving changes the connection list and invalidates its hit rectangles.
    scroll_[4]=0;
    RedrawWindow(hwnd_,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN);
    if (!click(kAiAdd)) {
      if (error) *error = "AI add hit is missing";
      return false;
    }
    scroll_[4] = 10000.0f;
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    if (!click(kAiSave)) {
      if (error) *error = "AI save hit is missing";
      return false;
    }
    if (service->Config().config().connections.size() != std::max<size_t>(1,connections_before) + 1) {
      if (error) *error = "AI save did not create a connection";
      return false;
    }
    if (!click(kAiTest)) {
      if (error) *error = "AI test hit is missing";
      return false;
    }
    if (!page_status_error_ || page_status_.empty()) {
      if (error) *error = "AI test without a key did not report an error";
      return false;
    }
  }

  // 配置方案保存/删除回归：保存按钮必须写盘，删除按钮必须移除对应方案。
  const std::vector<SchemeSummary> schemes_before = host_->LayoutSchemes();
  SetPage(6);
  scheme_name_ = "self-test-scheme";
  RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  if (!click(kSchemeSave)) {
    if (error) *error = "scheme save hit is missing";
    return false;
  }
  if (host_->LayoutSchemes().size() != schemes_before.size() + 1) {
    if (error) *error = "scheme save did not create a scheme";
    return false;
  }
  const std::filesystem::path export_path =
      host_->Config().config_dir / L"self-test-scheme-export.json";
  std::string scheme_error;
  if (!host_->ExportLayoutScheme("self-test-scheme", export_path, &scheme_error)) {
    if (error) *error = "scheme export failed: " + scheme_error;
    return false;
  }
  RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
  if (!click(kSchemeDeleteBase)) {
    if (error) *error = "scheme delete hit is missing";
    return false;
  }
  if (host_->LayoutSchemes().size() != schemes_before.size()) {
    if (error) *error = "scheme delete did not remove the scheme";
    return false;
  }
  if (!host_->ImportLayoutScheme(export_path, &scheme_error)) {
    if (error) *error = "scheme import failed: " + scheme_error;
    return false;
  }
  if (host_->LayoutSchemes().size() != schemes_before.size() + 1) {
    if (error) *error = "scheme import did not restore the scheme";
    return false;
  }
  host_->DeleteLayoutScheme("self-test-scheme", &scheme_error);
  std::error_code cleanup_error;
  std::filesystem::remove(export_path, cleanup_error);
  return true;
}
