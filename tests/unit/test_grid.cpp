#include <cmath>
#include <string>
#include <vector>

#include "ai/ai_service.h"
#include "app/layout_service.h"
#include "config/config.h"
#include "layout/grid.h"
#include "support/test_harness.h"
#include "widget/registry.h"

using namespace dw;
using namespace test;

TEST_CASE(GridSpansMetricsAndPlacementAreBounded) {
  CHECK(layout::LegalSpan({1, 1}));
  CHECK(layout::LegalSpan({4, 4}));
  CHECK(!layout::LegalSpan({3, 3}));
  CHECK(!layout::LegalSpan({0, 1}));
  CHECK(!layout::LegalSpan({5, 1}));

  layout::Region region;
  region.pitch = 0.1;
  region.origin_x = 0.05;
  region.origin_y = 0.05;
  region.columns = 6;
  region.rows = 4;
  region.gap = 12;
  std::string error;
  CHECK(layout::ValidateRegion(region, &error));
  layout::Region bad = region;
  bad.columns = 0;
  CHECK(!layout::ValidateRegion(bad, &error));
  bad = region;
  bad.pitch = 2.0;
  CHECK(!layout::ValidateRegion(bad, &error));

  layout::WorkArea work{0, 0, 1920, 1040};
  const layout::Metrics metrics = layout::ComputeMetrics(region, work);
  CHECK(metrics.valid);
  CHECK(metrics.columns <= 6);
  CHECK(metrics.rows <= 4);
  CHECK(metrics.pitch >= 96.0);
  const layout::Placement placement{0, 0, {2, 2}};
  CHECK(layout::Inside(metrics, placement));
  const layout::RectD rect = layout::CellRect(metrics, placement);
  CHECK_NEAR(rect.width, 2 * metrics.pitch - metrics.gap, 0.01);
  CHECK(!layout::Inside(metrics, {metrics.columns, 0, {1, 1}}));
  const layout::Placement snapped = layout::SnapOrigin(metrics, rect.x + 3, rect.y + 520, {2, 2});
  CHECK(snapped.column >= 0 && snapped.column <= metrics.columns - 2);
  CHECK(snapped.row >= 0 && snapped.row <= metrics.rows - 2);
}

TEST_CASE(GridFirstFitNeverOverlapsAndRejectsFullGrid) {
  layout::Region region;
  region.pitch = 0.12;
  region.columns = 4;
  region.rows = 2;
  region.gap = 12;
  region.origin_x = 0.02;
  region.origin_y = 0.02;
  const layout::Metrics metrics =
      layout::ComputeMetrics(region, layout::WorkArea{0, 0, 1600, 900});
  CHECK(metrics.valid);
  std::vector<layout::Occupant> items;
  const layout::Span span{2, 1};
  for (int i = 0; i < 4; ++i) {
    const auto fit = layout::FirstFit(metrics, items, span);
    CHECK(fit.has_value());
    for (const layout::Occupant& item : items) {
      CHECK(!layout::Overlaps(item.placement, *fit));
    }
    items.push_back(layout::Occupant{"w" + std::to_string(i), *fit, true});
  }
  CHECK(!layout::FirstFit(metrics, items, span).has_value());
  // 移动自身时排除自己的占位。
  const auto moved = layout::NearestFit(metrics, items, span, 0, 0, "w0");
  CHECK(moved.has_value());
  CHECK_EQ(moved->column, 0);
  CHECK_EQ(moved->row, 0);
}

TEST_CASE(WidgetRegistryMatchesSerializedTypeNames) {
  std::string error;
  CHECK(widget::ValidateRegistry(&error));
  CHECK(widget::All().size() >= 40);
  CHECK(widget::Supports(config::WidgetType::kAiChat, {2, 4}));
  CHECK(widget::Supports(config::WidgetType::kAiChat, {4, 4}));
  CHECK(widget::Supports(config::WidgetType::kGlass, {2, 2}));
  CHECK(!widget::Supports(config::WidgetType::kGlass, {4, 2}));
  CHECK(widget::DefaultSpan(config::WidgetType::kCalendar).columns == 4);
  const widget::WidgetDefinition* definition = widget::FindByName("control-center");
  CHECK(definition != nullptr);
  if (definition) CHECK(definition->type == config::WidgetType::kControlCenter);
  CHECK(widget::FindByName("does-not-exist") == nullptr);
}

TEST_CASE(LayoutMigrationPlacesWithoutOverlapAndIsIdempotent) {
  config::AppConfig config;
  config.schema_version = 1;
  config.needs_layout_migration = true;
  config::ScreenLayout screen;
  screen.id = "\\\\.\\DISPLAY1";
  screen.monitor = screen.id;
  screen.region.pitch = 0.12;
  screen.region.origin_x = 0.05;
  screen.region.origin_y = 0.05;
  screen.region.columns = 4;
  screen.region.rows = 4;
  screen.region.gap = 12;
  config.screens.push_back(screen);
  for (int i = 0; i < 6; ++i) {
    config::Widget widget;
    widget.id = "clock-" + std::to_string(i);
    widget.type = config::WidgetType::kClock;
    widget.type_name = "clock";
    widget.monitor = "primary";
    widget.anchor = config::Anchor::kTopLeft;
    widget.offset_x = 40 + i * 90;
    widget.offset_y = 30 + i * 40;
    widget.width = 150;
    widget.height = 150;
    config.widgets.push_back(widget);
  }
  window::MonitorInfo monitor;
  monitor.device_name = L"\\\\.\\DISPLAY1";
  monitor.work = RECT{0, 0, 1920, 1040};
  monitor.bounds = monitor.work;
  monitor.dpi = 96;
  std::string error;
  CHECK(app::layout_service::MigrateLayout(&config, {monitor}, &error));
  CHECK_EQ(config.schema_version, 2);
  CHECK(!config.needs_layout_migration);
  int placed = 0;
  std::vector<layout::Placement> placements;
  for (const config::Widget& widget : config.widgets) {
    if (widget.placement != "placed") continue;
    ++placed;
    CHECK(!widget.screen_id.empty());
    CHECK(widget.width > 0 && widget.height > 0);
    const layout::Placement placement{widget.grid_column, widget.grid_row,
                                      layout::Span{widget.span_columns, widget.span_rows}};
    for (const layout::Placement& other : placements) {
      CHECK(!layout::Overlaps(placement, other));
    }
    placements.push_back(placement);
  }
  CHECK(placed > 0);
  const std::string first = config.widgets.front().screen_id;
  CHECK(!first.empty());
  // 第二次调用不移动已迁移组件。
  std::vector<layout::Placement> before;
  for (const config::Widget& widget : config.widgets) {
    before.push_back({widget.grid_column, widget.grid_row,
                      layout::Span{widget.span_columns, widget.span_rows}});
  }
  CHECK(app::layout_service::MigrateLayout(&config, {monitor}, &error));
  for (size_t i = 0; i < config.widgets.size() && i < before.size(); ++i) {
    if (config.widgets[i].placement != "placed") continue;
    CHECK_EQ(config.widgets[i].grid_column, before[i].column);
    CHECK_EQ(config.widgets[i].grid_row, before[i].row);
  }
}

TEST_CASE(LayoutServiceScalesAt125And150PercentDpi) {
  for (UINT dpi : {120u, 144u}) {
    window::MonitorInfo monitor;
    monitor.device_name = L"s";
    monitor.bounds = RECT{0, 0, 2560, 1440};
    monitor.work = RECT{0, 0, 2560, 1440};
    monitor.dpi = dpi;
    monitor.primary = true;
    config::AppConfig config;
    config::ScreenLayout screen;
    screen.id = "s";
    screen.monitor = "s";
    screen.region = layout::Region{0.1, 0.1, 0.1, 6, 4, 10.0};
    config.screens.push_back(screen);
    config::Widget widget;
    widget.id = "w";
    widget.placement = "placed";
    widget.screen_id = "s";
    widget.region_id = "main";
    widget.grid_column = 1;
    widget.grid_row = 1;
    widget.span_columns = 2;
    widget.span_rows = 2;
    const std::vector<window::MonitorInfo> monitors{monitor};
    layout::RectD dip;
    CHECK(app::layout_service::WidgetRectDip(config, widget, monitors, &dip));
    RECT physical{};
    CHECK(app::layout_service::WidgetWindowRect(config, widget, monitors, &physical));
    const double scale = static_cast<double>(dpi) / 96.0;
    CHECK(physical.left >= 0);
    CHECK(physical.top >= 0);
    CHECK(physical.right <= 2560);
    CHECK(physical.bottom <= 1440);
    CHECK(std::fabs(static_cast<double>(physical.right - physical.left) - dip.width * scale) <=
          2.0);
    CHECK(std::fabs(static_cast<double>(physical.bottom - physical.top) - dip.height * scale) <=
          2.0);
  }
}

TEST_CASE(AiConnectionValidationAndUrlResolution) {
  ai::Connection connection;
  connection.id = "conn-1";
  connection.name = "测试";
  connection.protocol = "openai";
  connection.base_url = "https://api.openai.com/v1";
  connection.model = "gpt-test";
  std::string error;
  CHECK(ai::ValidateConnection(connection, &error));
  std::string url;
  CHECK(ai::ResolveChatUrl(connection, &url, &error));
  CHECK_EQ(url, std::string("https://api.openai.com/v1/chat/completions"));
  CHECK(ai::ResolveModelsUrl(connection, &url, &error));
  CHECK_EQ(url, std::string("https://api.openai.com/v1/models"));
  ai::Connection models_override = connection;
  models_override.models_url = "https://api.openai.com/v1/model-list";
  CHECK(ai::ResolveModelsUrl(models_override, &url, &error));
  CHECK_EQ(url, std::string("https://api.openai.com/v1/model-list"));
  ai::Connection chat_only = connection;
  chat_only.chat_url = "https://api.openai.com/v1/chat/completions";
  CHECK(ai::ResolveModelsUrl(chat_only, &url, &error));
  CHECK_EQ(url, std::string("https://api.openai.com/v1/models"));

  ai::Connection loopback = connection;
  loopback.base_url = "http://127.0.0.1:11434/v1";
  CHECK(ai::ValidateConnection(loopback, &error));
  ai::Connection insecure = connection;
  insecure.base_url = "http://example.com/v1";
  CHECK(!ai::ValidateConnection(insecure, &error));
  ai::Connection userinfo = connection;
  userinfo.base_url = "https://user:pass@example.com/v1";
  CHECK(!ai::ValidateConnection(userinfo, &error));
  ai::Connection bad_scheme = connection;
  bad_scheme.base_url = "ftp://example.com/v1";
  CHECK(!ai::ValidateConnection(bad_scheme, &error));
  ai::Connection bad_protocol = connection;
  bad_protocol.protocol = "unknown";
  CHECK(!ai::ValidateConnection(bad_protocol, &error));
  ai::Connection override_url = connection;
  override_url.chat_url = "https://proxy.example.com/chat";
  CHECK(ai::ResolveChatUrl(override_url, &url, &error));
  CHECK_EQ(url, std::string("https://proxy.example.com/chat"));
}
