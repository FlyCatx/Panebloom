// 布局方案导入导出及组件归属管理。在宿主 UI 线程执行，状态归 App 所有。
#include "app/app.h"
#include "common/strings.h"
#include "common/json.h"
#include "common/path.h"
#include "common/time_util.h"
#include "widget/widget_settings.h"
#include "widget/registry.h"
#include "widget/widget_ui.h"
#include "workspace/shared/input_dialog.h"
#include "cJSON.h"
#include "common/schema.h"

namespace dw::app {
bool App::SaveLayoutScheme(const std::string& name, std::string* error) {
  if (name.empty() || name.size() > 64) {
    if (error) *error = i18n::T(i18n::S::kAppLayoutNamesMustBe1);
    return false;
  }
  for (char c : name) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_' || c == ' ' ||
                    static_cast<unsigned char>(c) >= 0x80;
    if (!ok) {
      if (error) *error = i18n::T(i18n::S::kAppUseLettersNumbersSpacesUnderscores);
      return false;
    }
  }
  if (name == "." || name == "..") {
    if (error) *error = i18n::T(i18n::S::kAppInvalidLayoutName);
    return false;
  }
  const std::filesystem::path directory = options_.data_dir / L"schemes";
  if (!path::EnsureDirectory(directory, error)) return false;
  cJSON* root = cJSON_CreateObject();
  if (!root) {
    if (error) *error = "cannot allocate scheme";
    return false;
  }
  cJSON_AddNumberToObject(root, "version", 1);
  cJSON_AddStringToObject(root, "name", name.c_str());
  cJSON_AddNumberToObject(root, "saved_ms", static_cast<double>(NowUnixMs()));
  cJSON_AddNumberToObject(root, "layout_revision",
                          static_cast<double>(config_.layout_revision));
  cJSON* screens = cJSON_AddArrayToObject(root, "screens");
  for (const auto& screen : config_.screens) {
    cJSON* item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "id", screen.id.c_str());
    cJSON_AddNumberToObject(item, "origin_x", screen.region.origin_x);
    cJSON_AddNumberToObject(item, "origin_y", screen.region.origin_y);
    cJSON_AddNumberToObject(item, "pitch", screen.region.pitch);
    cJSON_AddNumberToObject(item, "columns", screen.region.columns);
    cJSON_AddNumberToObject(item, "rows", screen.region.rows);
    cJSON_AddNumberToObject(item, "gap", screen.region.gap);
    cJSON_AddItemToArray(screens, item);
  }
  cJSON* widgets = cJSON_AddArrayToObject(root, "widgets");
  for (const auto& widget : config_.widgets) {
    cJSON* item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "id", widget.id.c_str());
    cJSON_AddStringToObject(item, "type",
                            widget.type == config::WidgetType::kUnknown
                                ? widget.type_name.c_str()
                                : config::WidgetTypeName(widget.type));
    cJSON_AddStringToObject(item, "placement", widget.placement.c_str());
    cJSON_AddStringToObject(item, "screen", widget.screen_id.c_str());
    cJSON_AddStringToObject(item, "region", widget.region_id.c_str());
    cJSON_AddNumberToObject(item, "column", widget.grid_column);
    cJSON_AddNumberToObject(item, "row", widget.grid_row);
    cJSON_AddNumberToObject(item, "columns", widget.span_columns);
    cJSON_AddNumberToObject(item, "rows", widget.span_rows);
    cJSON_AddItemToArray(widgets, item);
  }
  std::string text = json::PrintUnformatted(root);
  cJSON_Delete(root);
  const std::filesystem::path file = directory / (Utf8ToUtf16(name) + L".json");
  return path::WriteFileAtomic(file, text, error);
}

std::vector<SchemeSummary> App::LayoutSchemes() const {
  std::vector<SchemeSummary> schemes;
  const std::filesystem::path directory = options_.data_dir / L"schemes";
  std::error_code ec;
  if (!std::filesystem::is_directory(directory, ec)) return schemes;
  for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
    if (!entry.is_regular_file(ec) || entry.path().extension() != L".json") continue;
    std::string text;
    if (!path::ReadFileToString(entry.path(), 2 * 1024 * 1024, &text, nullptr)) continue;
    json::Document document;
    if (!json::Document::Parse(text, json::Limits{}, &document, nullptr)) continue;
    const cJSON* root = document.root();
    const cJSON* name = cJSON_GetObjectItemCaseSensitive(root, "name");
    const cJSON* saved = cJSON_GetObjectItemCaseSensitive(root, "saved_ms");
    const cJSON* widgets = cJSON_GetObjectItemCaseSensitive(root, "widgets");
    if (!cJSON_IsString(name) || !name->valuestring) continue;
    SchemeSummary summary;
    summary.name = name->valuestring;
    summary.saved_ms = cJSON_IsNumber(saved) ? static_cast<uint64_t>(saved->valuedouble) : 0;
    summary.widget_count = cJSON_IsArray(widgets) ? cJSON_GetArraySize(widgets) : 0;
    schemes.push_back(std::move(summary));
  }
  std::sort(schemes.begin(), schemes.end(),
            [](const SchemeSummary& a, const SchemeSummary& b) { return a.name < b.name; });
  return schemes;
}

bool App::ApplyLayoutScheme(const std::string& name, std::string* error) {
  const std::filesystem::path file =
      options_.data_dir / L"schemes" / (Utf8ToUtf16(name) + L".json");
  std::string text;
  if (!path::ReadFileToString(file, 2 * 1024 * 1024, &text, error)) return false;
  json::Document document;
  std::string parse_error;
  if (!json::Document::Parse(text, json::Limits{}, &document, &parse_error)) {
    if (error) *error = parse_error;
    return false;
  }
  const cJSON* root = document.root();
  const cJSON* widgets = cJSON_GetObjectItemCaseSensitive(root, "widgets");
  if (!cJSON_IsArray(widgets)) {
    if (error) *error = i18n::T(i18n::S::kAppMissingWidgets);
    return false;
  }
  config::AppConfig candidate = config_;
  std::vector<std::string> missing;
  int applied = 0;
  for (const cJSON* item = widgets->child; item; item = item->next) {
    const cJSON* id = cJSON_GetObjectItemCaseSensitive(item, "id");
    if (!cJSON_IsString(id) || !id->valuestring) continue;
    bool found = false;
    for (auto& widget : candidate.widgets) {
      if (widget.id != id->valuestring) continue;
      found = true;
      const cJSON* placement = cJSON_GetObjectItemCaseSensitive(item, "placement");
      if (!cJSON_IsString(placement) || !placement->valuestring) continue;
      if (std::string(placement->valuestring) != "placed") {
        widget.placement = "unplaced";
        continue;
      }
      const cJSON* screen = cJSON_GetObjectItemCaseSensitive(item, "screen");
      const cJSON* region = cJSON_GetObjectItemCaseSensitive(item, "region");
      const cJSON* column = cJSON_GetObjectItemCaseSensitive(item, "column");
      const cJSON* row = cJSON_GetObjectItemCaseSensitive(item, "row");
      const cJSON* columns = cJSON_GetObjectItemCaseSensitive(item, "columns");
      const cJSON* rows = cJSON_GetObjectItemCaseSensitive(item, "rows");
      if (!cJSON_IsString(screen) || !cJSON_IsString(region) || !cJSON_IsNumber(column) ||
          !cJSON_IsNumber(row) || !cJSON_IsNumber(columns) || !cJSON_IsNumber(rows)) {
        continue;
      }
      widget.placement = "placed";
      widget.screen_id = screen->valuestring;
      widget.region_id = region->valuestring;
      widget.grid_column = static_cast<int>(column->valuedouble);
      widget.grid_row = static_cast<int>(row->valuedouble);
      widget.span_columns = static_cast<int>(columns->valuedouble);
      widget.span_rows = static_cast<int>(rows->valuedouble);
      ++applied;
    }
    if (!found) missing.push_back(id->valuestring);
  }
  if (applied == 0) {
    if (error) *error = i18n::T(i18n::S::kAppNoWidgetsToApply);
    return false;
  }
  // 完整验证：跨度受支持、屏幕存在、占位不重叠；失败不提交。
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  std::map<std::string, std::vector<layout::Occupant>> occupancy;
  for (auto& widget : candidate.widgets) {
    if (widget.placement != "placed") continue;
    if (!widget::Supports(widget.type,
                          layout::Span{widget.span_columns, widget.span_rows})) {
      if (error) *error = i18n::T(i18n::S::kAppUnsupportedWidgetSize) + widget.id;
      return false;
    }
    layout::Metrics metrics;
    if (!layout_service::MetricsForScreen(candidate, widget.screen_id, monitors, &metrics)) {
      if (error) *error = i18n::T(i18n::S::kAppDisplayUnavailable) + widget.screen_id;
      return false;
    }
    const layout::Placement placement{widget.grid_column, widget.grid_row,
                                      layout::Span{widget.span_columns, widget.span_rows}};
    auto& items = occupancy[widget.screen_id + "/" + widget.region_id];
    if (!layout::CanPlace(metrics, items, widget.id, placement)) {
      if (error) *error = i18n::T(i18n::S::kAppOverlappingOrOutOfBounds) + widget.id;
      return false;
    }
    items.push_back(layout::Occupant{widget.id, placement, true});
  }
  if (!missing.empty()) {
    if (error) {
      *error = i18n::T(i18n::S::kSchemeAbsent);
      for (size_t i = 0; i < missing.size() && i < 3; ++i) {
        if (i) *error += ", ";
        *error += missing[i];
      }
    }
    return false;
  }
  ++candidate.layout_revision;
  layout_service::RefreshDerivedSizes(&candidate, monitors);
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::DeleteLayoutScheme(const std::string& name, std::string* error) {
  const std::filesystem::path file =
      options_.data_dir / L"schemes" / (Utf8ToUtf16(name) + L".json");
  if (!path::IsWithin(options_.data_dir / L"schemes", file)) {
    if (error) *error = i18n::T(i18n::S::kAppInvalidLayoutPath);
    return false;
  }
  std::error_code ec;
  if (!std::filesystem::remove(file, ec)) {
    if (error) *error = i18n::T(i18n::S::kAppCouldNotDeleteLayout);
    return false;
  }
  return true;
}

bool App::ExportLayoutScheme(const std::string& name, const std::filesystem::path& path,
                             std::string* error) {
  const std::filesystem::path file =
      options_.data_dir / L"schemes" / (Utf8ToUtf16(name) + L".json");
  std::string text;
  if (!path::ReadFileToString(file, 2 * 1024 * 1024, &text, error)) return false;
  return path::WriteFileAtomic(path, text, error);
}

bool App::ImportLayoutScheme(const std::filesystem::path& path, std::string* error) {
  std::string text;
  if (!path::ReadFileToString(path, 2 * 1024 * 1024, &text, error)) return false;
  json::Document document;
  if (!json::Document::Parse(text, json::Limits{}, &document, error)) return false;
  const cJSON* root = document.root();
  const cJSON* name = cJSON_GetObjectItemCaseSensitive(root, "name");
  const cJSON* widgets = cJSON_GetObjectItemCaseSensitive(root, "widgets");
  if (!cJSON_IsString(name) || !name->valuestring || !cJSON_IsArray(widgets)) {
    if (error) *error = i18n::T(i18n::S::kAppInvalidLayoutFile);
    return false;
  }
  std::string base = name->valuestring;
  if (base.empty() || base.size() > 48) base = "imported";
  std::string unique = base;
  const std::filesystem::path directory = options_.data_dir / L"schemes";
  if (!path::EnsureDirectory(directory, error)) return false;
  for (int i = 2; i < 100; ++i) {
    if (!std::filesystem::exists(directory / (Utf8ToUtf16(unique) + L".json"))) break;
    unique = base + "-" + std::to_string(i);
  }
  cJSON* copy = cJSON_Duplicate(root, 1);
  if (!copy) {
    if (error) *error = "cannot copy scheme";
    return false;
  }
  cJSON_DeleteItemFromObjectCaseSensitive(copy, "name");
  cJSON_AddStringToObject(copy, "name", unique.c_str());
  const std::string output = json::PrintUnformatted(copy);
  cJSON_Delete(copy);
  return path::WriteFileAtomic(directory / (Utf8ToUtf16(unique) + L".json"), output, error);
}

bool App::DuplicateWidget(const std::string& id, std::string* error) {
  const config::Widget* source = config_.FindWidget(id);
  if (!source) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  if (config_.widgets.size() >= 64) {
    if (error) *error = i18n::T(i18n::S::kDeskMaxWidgets);
    return false;
  }
  config::Widget copy = *source;
  copy.id = NewWidgetId(copy.type);
  const std::string base = source->display_name.empty()
                               ? DefaultWidgetName(*source)
                               : source->display_name;
  copy.display_name = base + " " + i18n::T(i18n::S::kDeskDuplicateSuffix);
  copy.placement = "unplaced";
  copy.has_collapse_bookmark = false;
  if (copy.type == config::WidgetType::kNote) {
    const content::Note* note = content_.FindNote(source->note_id);
    std::string note_id;
    const content::Result result =
        content_.CreateNote(note ? note->title : "", note ? note->body : "", &note_id);
    if (!result.ok() && !result.save_failed()) {
      if (error) *error = result.message;
      return false;
    }
    copy.note_id = note_id;
  }
  config::AppConfig candidate = config_;
  candidate.widgets.push_back(std::move(copy));
  const std::string new_id = candidate.widgets.back().id;
  layout::Placement placement;
  std::string fit_error;
  if (!layout_service::FirstFitFor(candidate, source->screen_id, source->region_id,
                                   layout::Span{source->span_columns, source->span_rows},
                                   new_id, &placement, &fit_error)) {
    if (error) *error = fit_error;
    return false;
  }
  if (!ApplyCandidatePlacement(&candidate, new_id, source->screen_id, source->region_id,
                               placement, error)) {
    return false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  NotifyContentChanged();
  return true;
}

bool App::RemoveWidget(const std::string& id, std::string* error) {
  config::AppConfig candidate = config_;
  const auto before = candidate.widgets.size();
  candidate.widgets.erase(
      std::remove_if(candidate.widgets.begin(), candidate.widgets.end(),
                     [&](const config::Widget& widget) { return widget.id == id; }),
      candidate.widgets.end());
  if (candidate.widgets.size() == before) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  ++candidate.layout_revision;
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::SetWidgetVisible(const std::string& id, bool visible, std::string* error) {
  config::AppConfig candidate = config_;
  bool found = false;
  for (auto& widget : candidate.widgets) {
    if (widget.id != id) continue;
    widget.enabled = visible;
    found = true;
  }
  if (!found) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::SetAllWidgetsVisible(bool visible) {
  config::AppConfig candidate = config_;
  for (auto& widget : candidate.widgets) widget.enabled = visible;
  std::string error;
  if (!CommitConfig(candidate, &error)) {
    LogWarn("config.visibility.failed", {{"error", error}});
    return false;
  }
  ApplyConfigDiff(config_);
  return true;
}

bool App::IsWidgetVisible(const std::string& id) const {
  const config::Widget* widget = config_.FindWidget(id);
  return widget && widget->enabled;
}

void App::LocateWidget(const std::string& id) {
  window::WidgetWindow* window = FindWindowById(id);
  if (!window) return;
  const config::Widget* widget = config_.FindWidget(id);
  if (widget && !widget->enabled) SetWidgetVisible(id, true, nullptr);
  window->SetVisible(true);
  window->SetTopmost(true);
  SetForegroundWindow(window->hwnd());
  window->FocusControls();
  FLASHWINFO info{};
  info.cbSize = sizeof(info);
  info.hwnd = window->hwnd();
  info.dwFlags = FLASHW_ALL | FLASHW_TIMERNOFG;
  info.uCount = 3;
  FlashWindowEx(&info);
  LogInfo("widget.locate", {{"widget", id}});
}

bool App::FindOffscreen(std::string* error) {
  const auto monitors = window::EnumerateMonitors();
  if (monitors.empty()) {
    if (error) *error = "no monitors";
    return false;
  }
  const window::MonitorInfo* primary = window::ResolveMonitor("primary", monitors);
  if (!primary) primary = &monitors.front();
  int moved = 0;
  for (auto& window : windows_) {
    if (!window->config().enabled) continue;
    const RECT rect = window->window_rect();
    bool visible = false;
    for (const auto& monitor : monitors) {
      RECT intersection{};
      if (IntersectRect(&intersection, &rect, &monitor.work) &&
          (intersection.right - intersection.left) > 24 &&
          (intersection.bottom - intersection.top) > 24) {
        visible = true;
        break;
      }
    }
    if (visible) continue;
    const RECT target = window::DipToPhysicalRect(40 + moved * 24, 40 + moved * 24,
                                                  window->config().width,
                                                  window->config().height, *primary);
    window->SetRect(window::ClampRectToWorkArea(target, primary->work), primary->dpi, true);
    SavePosition(window.get(), window->window_rect(), true);
    ++moved;
  }
  LogInfo("widgets.find_offscreen", {{"moved", std::to_string(moved)}});
  return true;
}

}  // namespace dw::app
