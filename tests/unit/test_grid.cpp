#include <cmath>
#include <string>
#include <vector>

#include "ai/ai_service.h"
#include "app/desktop/layout_service.h"
#include "config/config.h"
#include "gfx/wallpaper.h"
#include "layout/grid.h"
#include "support/test_harness.h"
#include "widget/registry.h"

using namespace dw;
using namespace test;

TEST_CASE(LayoutMonitorChoicesKeepExtendedUsbOutputs) {
  const auto all=window::EnumerateMonitors();
  const auto choices=window::LayoutMonitors();
  CHECK(!choices.empty());
  for (const auto& screen:all) {
    bool found=false;
    for (const auto& option:choices) if (option.device_name==screen.device_name) found=true;
    if (screen.primary) CHECK(found);
    DISPLAY_DEVICEW adapter{};
    adapter.cb=sizeof(adapter);
    for (DWORD i=0;EnumDisplayDevicesW(nullptr,i,&adapter,0);++i) {
      if (screen.device_name!=adapter.DeviceName || screen.primary) continue;
      CHECK(found == ((adapter.StateFlags&DISPLAY_DEVICE_MIRRORING_DRIVER)==0));
    }
  }
}

TEST_CASE(DisplayLabelUsesFullResolutionAndHidesDevicePath) {
  window::MonitorInfo screen;
  screen.device_name=LR"(\\.\DISPLAY17)";
  screen.bounds={-2560,0,0,1440};
  screen.work={-2560,0,0,1400};
  auto label=window::DisplayLabel(screen);
  CHECK(label.find(L"DISPLAY")==std::wstring::npos);
  CHECK(label.find(L"17")!=std::wstring::npos);
  CHECK(label.find(L"2560 × 1440")!=std::wstring::npos);
  screen.primary=true;
  CHECK(window::DisplayLabel(screen).size()>label.size());
}

TEST_CASE(GridSpansMetricsAndPlacementAreBounded) {
  CHECK(layout::LegalSpan({1, 1}));
  CHECK(layout::LegalSpan({4, 4}));
  CHECK(!layout::LegalSpan({1, 3}));
  for (auto type : {config::WidgetType::kStocks, config::WidgetType::kMap}) {
    CHECK(widget::Find(type)->spans.size() == 9u);
    for (int w=2; w<=4; ++w) for (int h=2; h<=4; ++h)
      CHECK(widget::Supports(type, {w,h}) && layout::LegalSpan({w,h}));
  }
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

TEST_CASE(WidgetUsesItsFullGridSpanAndReleasesCellsWhenShrunk) {
  const layout::Region region{0.0, 0.0, 0.10, 10, 8, 20.0};
  const auto metrics = layout::ComputeMetrics(region, {0, 0, 1000, 800});
  const auto single = app::layout_service::WidgetVisualRect(metrics, {0, 0, {1, 1}});
  const auto wide = app::layout_service::WidgetVisualRect(metrics, {0, 0, {2, 1}});
  const auto tall = app::layout_service::WidgetVisualRect(metrics, {0, 0, {1, 2}});
  const auto next = app::layout_service::WidgetVisualRect(metrics, {1, 0, {1, 1}});
  CHECK_NEAR(single.width, 80.0, 0.01);
  CHECK_NEAR(single.height, 80.0, 0.01);
  CHECK_NEAR(wide.width, 180.0, 0.01);
  CHECK_NEAR(tall.height, 180.0, 0.01);
  CHECK_NEAR(next.x - (single.x + single.width), 20.0, 0.01);
  std::vector<layout::Occupant> items{{"first", {0, 0, {2, 1}}, true}};
  CHECK(!layout::CanPlace(metrics, items, "second", {1, 0, {1, 1}}));
  items.front().placement.span = {1, 1};
  CHECK(layout::CanPlace(metrics, items, "second", {1, 0, {1, 1}}));
}

TEST_CASE(GridReflowKeepsValidCardsAndMovesDisplacedCards) {
  const auto metrics = layout::ComputeMetrics({0, 0, 0.125, 3, 2, 8}, {0, 0, 800, 600});
  config::AppConfig config;
  config.widgets.resize(4);
  for (size_t i = 0; i < config.widgets.size(); ++i) {
    auto& widget = config.widgets[i];
    widget.id = std::to_string(i);
    widget.type = config::WidgetType::kClock;
    widget.screen_id = "display";
    widget.placement = "placed";
    widget.span_columns = 2;
    widget.span_rows = 1;
  }
  config.widgets[0].grid_column = 3;
  config.widgets[1].grid_column = 1;
  config.widgets[2].grid_column = 4;
  config.widgets[3].screen_id = "offline";
  config.widgets[3].grid_column = 9;

  app::layout_service::ReflowRegion(&config, "display", metrics);
  CHECK_EQ(config.widgets[1].grid_column, 1);
  CHECK_EQ(config.widgets[1].grid_row, 0);
  CHECK_EQ(config.widgets[0].placement, std::string("placed"));
  CHECK_EQ(config.widgets[0].grid_row, 1);
  CHECK_EQ(config.widgets[2].placement, std::string("unplaced"));
  CHECK_EQ(config.widgets[3].grid_column, 9);
}

TEST_CASE(GridEdgesStayAlignedAtFractionalDpi) {
  window::MonitorInfo monitor;
  monitor.dpi = 120;
  const auto left = window::DipToPhysicalRect(-400.4, 7.3, 60.4, 49.6, monitor);
  const auto right = window::DipToPhysicalRect(-340.0, 7.3, 60.4, 49.6, monitor);
  CHECK_EQ(left.right, right.left);
  CHECK_EQ(left.top, right.top);
  CHECK_EQ(left.bottom, right.bottom);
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

TEST_CASE(GridDropUsesExactCenterAndStableTieOrder) {
  const layout::Region region{0, 0, 0.10, 5, 5, 20};
  const auto metrics = layout::ComputeMetrics(region, {-1000, -500, 1000, 500});
  const layout::Span span{1, 1};
  const auto middle = layout::CellRect(metrics, {2, 2, span});
  const double x = middle.x + middle.width / 2;
  const double y = middle.y + middle.height / 2;
  const std::vector<layout::Occupant> blocked{{"other", {2, 2, span}, true}};
  const auto tie = layout::NearestFitToCenter(metrics, blocked, span, x, y, "dragged");
  CHECK(tie.has_value());
  CHECK_EQ(tie->column, 2);
  CHECK_EQ(tie->row, 1);
  const auto lower_right = layout::NearestFitToCenter(
      metrics, blocked, span, x + 35, y + 45, "dragged");
  CHECK(lower_right.has_value());
  CHECK_EQ(lower_right->column, 2);
  CHECK_EQ(lower_right->row, 3);
  const auto self = layout::NearestFitToCenter(metrics, blocked, span, x, y, "other");
  CHECK(self.has_value());
  CHECK_EQ(self->row, 2);
  CHECK_EQ(self->column, 2);

  std::vector<layout::Occupant> almost_full;
  for (int row = 0; row < metrics.rows; ++row) {
    for (int col = 0; col < metrics.columns; ++col) {
      if ((col == 0 && row == 2) || (col == 4 && row == 4)) continue;
      almost_full.push_back({"occupied", {col, row, span}, true});
    }
  }
  const auto nearest = layout::NearestFitToCenter(
      metrics, almost_full, span, x + 45, y + 45, "dragged");
  CHECK(nearest.has_value());
  CHECK_EQ(nearest->column, 4);
  CHECK_EQ(nearest->row, 4);
  CHECK(!layout::NearestFitToCenter(metrics, almost_full, {2, 1}, x, y, "dragged"));
}

TEST_CASE(WidgetRegistryMatchesSerializedTypeNames) {
  std::string error;
  CHECK(widget::ValidateRegistry(&error));
  CHECK(widget::All().size() >= 40);
  CHECK(widget::Supports(config::WidgetType::kAiChat, {2, 2}));
  CHECK(widget::Supports(config::WidgetType::kAiChat, {4, 2}));
  CHECK(!widget::Supports(config::WidgetType::kAiChat, {1, 1}));
  CHECK(!widget::Supports(config::WidgetType::kAiChat, {1, 2}));
  CHECK(!widget::Supports(config::WidgetType::kAiChat, {2, 1}));
  CHECK(!widget::Supports(config::WidgetType::kAiChat, {2, 4}));
  CHECK(!widget::Supports(config::WidgetType::kAiChat, {4, 4}));
  CHECK(widget::Supports(config::WidgetType::kGlass, {2, 2}));
  CHECK(widget::Supports(config::WidgetType::kGlass, {4, 2}));
  CHECK(widget::Supports(config::WidgetType::kGlass, {4, 4}));
  CHECK(widget::DefaultSpan(config::WidgetType::kCalendar).columns == 4);
  const widget::WidgetDefinition* definition = widget::FindByName("control-center");
  CHECK(definition != nullptr);
  if (definition) CHECK(definition->type == config::WidgetType::kControlCenter);
  CHECK(widget::FindByName("does-not-exist") == nullptr);
}

TEST_CASE(GridAutoWorkAreaKeepsFixedDipAcrossResolutions) {
  const layout::WorkArea works[] = {
      {0, 0, 1920, 1040}, {0, 0, 2560, 1400}, {0, 0, 3840, 2120},
      {-1080, 0, 1080, 1880}, {0, 0, 1536, 832},
  };
  for (const layout::WorkArea& work : works) {
    const layout::Region region = layout::AutoWorkAreaRegion(work);
    layout::Metrics metrics = layout::ComputeMetrics(region, work);
    CHECK(metrics.valid);
    CHECK(metrics.columns >= 4);
    CHECK(metrics.columns<=region.columns);
    CHECK_EQ(metrics.rows,region.rows);
    CHECK_NEAR(metrics.pitch,67.,.001);
    CHECK_NEAR(metrics.gap,8.,.001);
    CHECK_NEAR(metrics.origin_x,work.width*.01,.001);
    CHECK_NEAR(metrics.origin_y,work.height*.01,.001);
    const double right=metrics.origin_x+metrics.columns*metrics.pitch-metrics.gap;
    const double bottom=metrics.origin_y+metrics.rows*metrics.pitch-metrics.gap;
    CHECK(right<=work.width+.01 && right+metrics.pitch>work.width);
    CHECK(bottom<=work.height+.01 && bottom+metrics.pitch>work.height);
    auto larger=layout::ComputeMetrics(layout::AutoWorkAreaRegion(work,1.25),work);
    CHECK_NEAR(larger.pitch,83.75,.001);
    CHECK_NEAR(larger.gap,10.,.001);
    // 旧默认仍然可识别，但不能再作为新默认使用。
    const layout::Region legacy = layout::LegacyDefaultRegion(work);
    CHECK(!(legacy.columns == region.columns && legacy.rows == region.rows &&
            std::fabs(legacy.pitch - region.pitch) < 0.001 &&
            std::fabs(legacy.origin_x - region.origin_x) < 0.001));
  }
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
  CHECK_EQ(config.schema_version, 3);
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

TEST_CASE(LayoutMigrationUpgradesOldDefaultButPreservesCustom) {
  window::MonitorInfo monitor;
  monitor.device_name = L"\\\\.\\DISPLAY1";
  monitor.work = RECT{0, 0, 1920, 1040};
  monitor.bounds = monitor.work;
  monitor.dpi = 96;
  monitor.primary = true;
  const layout::WorkArea work = app::layout_service::WorkAreaDip(monitor);
  const layout::Region legacy = layout::LegacyDefaultRegion(work);
  const layout::Region automatic = layout::AutoWorkAreaRegion(work);

  config::AppConfig config;
  config.schema_version = 2;
  config.needs_layout_migration = true;
  config::ScreenLayout screen;
  screen.id = "\\\\.\\DISPLAY1";
  screen.monitor = screen.id;
  screen.mode = "custom";
  screen.region = legacy;
  config.screens.push_back(screen);
  config::Widget widget;
  widget.id = "clock";
  widget.type = config::WidgetType::kClock;
  widget.type_name = "clock";
  widget.placement = "placed";
  widget.screen_id = screen.id;
  widget.region_id = "main";
  widget.grid_column = 1;
  widget.grid_row = 1;
  widget.span_columns = 2;
  widget.span_rows = 2;
  config.widgets.push_back(widget);
  std::string error;
  CHECK(app::layout_service::MigrateLayout(&config, {monitor}, &error));
  CHECK_EQ(config.schema_version, 3);
  CHECK_EQ(config.screens.front().mode, std::string("auto"));
  CHECK_EQ(config.screens.front().region.columns, automatic.columns);
  CHECK_NEAR(config.screens.front().region.pitch, automatic.pitch, 0.0001);
  CHECK_EQ(config.widgets.front().placement, std::string("placed"));
  const int migrated_column = config.widgets.front().grid_column;
  const int migrated_row = config.widgets.front().grid_row;
  // 二次启动不重复迁移，不移动已迁移组件。
  CHECK(app::layout_service::MigrateLayout(&config, {monitor}, &error));
  CHECK_EQ(config.widgets.front().grid_column, migrated_column);
  CHECK_EQ(config.widgets.front().grid_row, migrated_row);

  // 用户自定义局部区域必须原样保留，不能被自动铺满覆盖。
  config::AppConfig custom;
  custom.schema_version = 2;
  custom.needs_layout_migration = true;
  config::ScreenLayout custom_screen;
  custom_screen.id = "\\\\.\\DISPLAY1";
  custom_screen.monitor = custom_screen.id;
  custom_screen.mode = "custom";
  custom_screen.region = layout::Region{0.05, 0.05, 0.1, 4, 4, 10.0};
  custom.screens.push_back(custom_screen);
  custom.widgets.push_back(widget);
  CHECK(app::layout_service::MigrateLayout(&custom, {monitor}, &error));
  CHECK_EQ(custom.schema_version, 3);
  CHECK_EQ(custom.screens.front().mode, std::string("custom"));
  CHECK_NEAR(custom.screens.front().region.pitch, 0.1, 0.0001);
  CHECK_EQ(custom.screens.front().region.columns, 4);
  CHECK_EQ(custom.widgets.front().grid_column, 1);
  CHECK_EQ(custom.widgets.front().grid_row, 1);
}

TEST_CASE(DisconnectedScreenKeepsPlacementAndDoesNotFallBackToPrimary) {
  window::MonitorInfo primary;
  primary.device_name = L"\\\\.\\DISPLAY1";
  primary.work = RECT{0, 0, 1920, 1040};
  primary.bounds = primary.work;
  primary.dpi = 96;
  primary.primary = true;
  config::AppConfig config;
  config.schema_version = 2;
  config.needs_layout_migration = true;
  config::ScreenLayout offline;
  offline.id = "\\\\.\\DISPLAY2";
  offline.monitor = offline.id;
  offline.mode = "custom";
  offline.region = layout::Region{0.1, 0.1, 0.1, 4, 4, 10.0};
  config.screens.push_back(offline);
  config::Widget widget;
  widget.id = "offline-clock";
  widget.type = config::WidgetType::kClock;
  widget.type_name = "clock";
  widget.placement = "placed";
  widget.screen_id = offline.id;
  widget.region_id = "main";
  widget.grid_column = 1;
  widget.grid_row = 1;
  widget.span_columns = 2;
  widget.span_rows = 2;
  config.widgets.push_back(widget);
  std::string error;
  CHECK(app::layout_service::MigrateLayout(&config, {primary}, &error));
  layout::Metrics metrics;
  CHECK(!app::layout_service::MetricsForScreen(config, offline.id, {primary}, &metrics));
  CHECK_EQ(config.widgets.front().placement, std::string("placed"));
  CHECK_EQ(config.widgets.front().screen_id, offline.id);
  const auto occupants = app::layout_service::OccupantsFor(config, offline.id, "main");
  CHECK_EQ(occupants.size(), static_cast<size_t>(1));
  const auto primary_occupants =
      app::layout_service::OccupantsFor(config, "\\\\.\\DISPLAY1", "main");
  CHECK(primary_occupants.empty());
}

TEST_CASE(FirstRunCreatesAutoWorkAreaRegion) {
  window::MonitorInfo monitor;
  monitor.device_name = L"\\\\.\\DISPLAY1";
  monitor.work = RECT{0, 0, 2560, 1400};
  monitor.bounds = monitor.work;
  monitor.dpi = 144;
  monitor.primary = true;
  config::AppConfig config;
  app::layout_service::EnsureScreens(&config, {monitor});
  CHECK_EQ(config.screens.size(), static_cast<size_t>(1));
  if (!config.screens.empty()) {
    CHECK_EQ(config.screens.front().mode, std::string("auto"));
    CHECK(config.screens.front().region.columns >= 6);
    CHECK(config.screens.front().region.origin_x <= 0.02);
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

TEST_CASE(GlassEdgeWeightsFollowLightDirection) {
  const gfx::GlassEdgeWeights right = gfx::ComputeGlassEdgeWeights(0.0f);
  CHECK_NEAR(right.right, 1.0f, 1e-4);
  CHECK_NEAR(right.left, 0.0f, 1e-4);
  CHECK_NEAR(right.top, 0.0f, 1e-4);
  CHECK_NEAR(right.bottom, 0.0f, 1e-4);
  const gfx::GlassEdgeWeights bottom = gfx::ComputeGlassEdgeWeights(90.0f);
  CHECK_NEAR(bottom.bottom, 1.0f, 1e-4);
  CHECK_NEAR(bottom.right, 0.0f, 1e-4);
  const gfx::GlassEdgeWeights left = gfx::ComputeGlassEdgeWeights(180.0f);
  CHECK_NEAR(left.left, 1.0f, 1e-4);
  const gfx::GlassEdgeWeights top = gfx::ComputeGlassEdgeWeights(270.0f);
  CHECK_NEAR(top.top, 1.0f, 1e-4);
  const gfx::GlassEdgeWeights diagonal = gfx::ComputeGlassEdgeWeights(45.0f);
  CHECK_NEAR(diagonal.right, 0.7071f, 1e-3);
  CHECK_NEAR(diagonal.bottom, 0.7071f, 1e-3);
  CHECK_NEAR(diagonal.left, 0.0f, 1e-4);
  CHECK_NEAR(diagonal.top, 0.0f, 1e-4);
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

TEST_CASE(DockWorkAreaDoesNotRewriteGrid) {
  window::MonitorInfo m;
  m.handle=reinterpret_cast<HMONITOR>(1);m.device_name=L"Dock-test";m.primary=true;
  m.work=RECT{0,0,1920,1040};m.bounds=RECT{0,0,1920,1080};
  config::AppConfig cfg;
  app::layout_service::EnsureScreens(&cfg,{m});
  auto initial=cfg.screens.front().region;
  for(int i:{1080,950,1040,1080}){
    m.work=RECT{0,32,1920,i};
    app::layout_service::EnsureScreens(&cfg,{m});
    auto region=cfg.screens.front().region;
    CHECK_EQ(region.rows,initial.rows);CHECK_EQ(region.columns,initial.columns);
    CHECK_EQ(region.pitch,initial.pitch);
  }
  cfg.screens.front().mode="custom";cfg.screens.front().region.columns=21;
  m.work=m.bounds;
  app::layout_service::EnsureScreens(&cfg,{m});
  CHECK_EQ(cfg.screens.front().region.columns,21);
  m.dpi=144;
  CHECK_EQ(app::layout_service::WorkAreaDip(m).width,1280.);
}
