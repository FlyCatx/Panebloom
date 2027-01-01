#include "workspace/tools/calculator_model.h"
#include "widget/offline_translation.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <cmath>
#include <ctime>
#include <string>

#include "ai/ai_service.h"
#include "widget/scene_builder.h"
#include "widget/atlas/atlas.h"
#include "common/path.h"
#include "common/time_util.h"
#include "common/json.h"
#include "config/config.h"
#include "i18n/localization.h"
#include "cJSON.h"
#include "support/test_harness.h"
#include "system/system_snapshots.h"
#include "widget/widget_ui.h"
#include "widget/registry.h"
#include "window/card_material.h"
#include "widget/lunar.h"

using namespace dw;
using namespace test;

TEST_CASE(CalculatorExpressionAndHistory) {
  calc::Model m;
  for(auto k:{"2","+","3","*","4","="})m.press(k);
  CHECK_EQ(m.entry,"14");CHECK_EQ(m.history.front().first,"2+3*4");
  CHECK_EQ(calc::Expression{}.evaluate("(2+3)*4"),20.);
  for(auto k:{"1","/","0","="})m.press(k);
  CHECK(!m.error.empty());
  m.press("AC");CHECK(m.error.empty());
  m.press("3");m.press("0");m.press("sin");
  CHECK(std::abs(m.value()-.5)<1e-12);
  for(auto k:{"AC","2","0","0","+","1","0","%","="})m.press(k);
  CHECK_EQ(m.entry,"220");
  CHECK_EQ(calc::Convert(0,0,false),32.);
  CHECK_EQ(calc::Convert(32,0,true),0.);
}
TEST_CASE(CalculatorIntegerAndPostfix) {
  calc::Model m;m.change(2,false,false);
  m.press("F");m.press("F");m.press("10进制");CHECK_EQ(m.entry,"255");
  m.press("8进制");CHECK_EQ(m.entry,"377");
  m.press("16进制");m.press("bit63");CHECK_EQ(m.entry,"80000000000000FF");
  m.press("XOR");m.press("F");m.press("=");CHECK_EQ(m.entry,"80000000000000F0");
  m.change(0,true,false);m.press("8");m.press("=");m.press("2");m.press("/");
  CHECK_EQ(m.entry,"4");m.press("/");CHECK(!m.error.empty());
  m.change(2,false,false);CHECK_EQ(m.entry,"80000000000000F0");
}

namespace {

std::filesystem::path MakeConfigDir(const char* name) {
  const std::filesystem::path directory = test::WorkDir() / name;
  std::error_code ec;
  std::filesystem::remove_all(directory, ec);
  test::Check(path::EnsureDirectory(directory, nullptr), "create config dir", __FILE__, __LINE__);
  std::filesystem::copy_file(test::SourceDir() / "config" / "theme.json",
                             directory / "theme.json",
                             std::filesystem::copy_options::overwrite_existing, ec);
  test::Check(!ec, "copy theme", __FILE__, __LINE__);
  return directory;
}

bool LoadBody(const std::filesystem::path& directory, const std::string& body,
              config::AppConfig* config) {
  if (!path::WriteFileAtomic(
          directory / "widget.json",
          "{\"schema_version\":1,\"theme\":\"theme.json\",\"widgets\":[" + body + "]}",
          nullptr)) {
    return false;
  }
  return config::Load(directory, test::SourceDir() / "schemas", config).ok;
}

}  // namespace

TEST_CASE(AtlasCardsPersistSettingsAndCoverEveryGridSize) {
  const auto dir = MakeConfigDir("atlas");
  config::AppConfig cfg;
  CHECK(LoadBody(dir,R"({"id":"ticker","size":{"width":128,"height":128},"type":"stocks","alternate_style":true,"settings":{}},{"id":"atlas","size":{"width":128,"height":128},"type":"map","settings":{}})",&cfg));
  CHECK(cfg.widgets.front().alternate_style);
  auto& state=app::atlas::Model();
  state.Watch()={"TEST"};
  auto& q=state.quotes["TEST"];
  q.price=12; q.base=10; q.prices={10,11,9,12}; q.times={"09","10","11","12"};
  config::Theme theme;
  app::SceneContext context;
  context.theme=&theme;
  for(auto& card:cfg.widgets) {
    context.widget=&card;
    for (auto span:widget::Find(card.type)->spans) for(bool alt:{false,true}) {
      card.alternate_style=alt;
      card.width=span.columns*68-8;card.height=span.rows*68-8;
      card.span_columns=span.columns;card.span_rows=span.rows;
      std::vector<widget::HitRegion> hits;
      auto scene=app::BuildWidgetScene(context,&hits);
      CHECK(!hits.empty());
      CHECK(hits.front().action==(card.type==config::WidgetType::kMap?"atlas.open":"quote:TEST"));
      for(auto& cmd:scene.commands) if(cmd.op==scene::Op::kText) {
        CHECK(cmd.x>=0 && cmd.y>=0 && cmd.x+cmd.width<=card.width+.01 && cmd.y+cmd.height<=card.height+.01);
      }
    }
  }
  auto place=app::atlas::View{}.place;
  auto back=app::atlas::Shift(app::atlas::Shift(place,13,130,-45),13,-130,45);
  CHECK(std::abs(place.lat-back.lat)<1e-7 && std::abs(place.lon-back.lon)<1e-7);
  state=app::atlas::State{};
}

TEST_CASE(TimeUtilParsesLocalDateTimeAndDuration) {
  int64_t value = 0;
  CHECK(dw::ParseLocalDateTimeMs("2026-10-22 12:34", &value));
  CHECK(value > 0);
  CHECK_EQ(dw::FormatLocalDateTimeMs(value, false), std::string("2026-10-22 12:34"));
  CHECK(dw::ParseLocalDateTimeMs("2026-10-22T12:34:56", &value));
  CHECK_EQ(dw::FormatLocalDateTimeMs(value, true), std::string("2026-10-22 12:34:56"));
  CHECK(!dw::ParseLocalDateTimeMs("2026-13-01 00:00", &value));
  CHECK(!dw::ParseLocalDateTimeMs("2026-02-30 00:00", &value));
  CHECK(!dw::ParseLocalDateTimeMs("not a date", &value));
  CHECK_EQ(dw::FormatDurationHms(0), std::string("00:00:00"));
  CHECK_EQ(dw::FormatDurationHms(90061000), std::string("1d 01:01:01"));
  CHECK_EQ(dw::FormatDurationHms(-500), std::string("00:00:00"));
}

TEST_CASE(RegisteredWidgetSpansProduceBoundedScenesAndActions) {
  config::Theme theme;
  config::UserSettings settings;
  content::Store content;
  data::Snapshot sample;
  sample.values[data::Key::kBatteryPercent] = {true, 81, "%", 0, "ok"};
  sample.values[data::Key::kBatteryCharging] = {true, 1, "", 0, "ok"};
  system::FolderSnapshot folder;
  folder.generation = 2;
  folder.path = "C:\\Fixture";
  folder.entries = {{"Alpha.txt", "C:\\Fixture\\Alpha.txt", false, 90},
                    {"Beta", "C:\\Fixture\\Beta", true, 0},
                    {"Gamma", "C:\\Fixture\\Gamma", true, 0}};
  size_t count = 0;
  std::string defects;
  const auto initial_locale = i18n::CurrentLocale();
  std::string report;
  for (auto locale : {i18n::Locale::kZhCN, i18n::Locale::kEnUS}) {
    i18n::SetLocale(locale);
    for (const auto& definition : widget::All()) {
      for (const auto& span : definition.spans) {
        ++count;
        config::Widget card;
        if (definition.type == config::WidgetType::kSmartStack)
          card.settings_json = R"({"children":[{"type":"clock"},{"type":"date"}]})";
        card.id = definition.type_name;
        card.type = definition.type;
        card.type_name = definition.type_name;
        card.span_columns = span.columns;
        card.span_rows = span.rows;
        card.width = 68 * span.columns - 8;
        card.height = 68 * span.rows - 8;
        card.panel = true;
        app::SceneContext context;
        context.widget = &card;
        context.theme = &theme;
        context.settings = &settings;
        context.content = &content;
        context.data_snapshot = &sample;
        if (card.type == config::WidgetType::kFolder) {
          card.settings_json = R"({"path":"C:\\Fixture"})";
          context.folder_snapshot = &folder;
        }
        context.now_unix_ms = 1796947200000LL;
        std::vector<widget::HitRegion> hits;
        const auto rendered = app::BuildWidgetScene(context, &hits);
        bool valid = !rendered.commands.empty();
        report += std::string(i18n::LocaleCode(locale)) + "\t" + card.id + "\t" +
                  layout::SpanName(span) + "\t" + i18n::T(definition.name);
        auto check_text = [&](const std::string& text) {
          valid &= text.find("missing-string") == std::string::npos;
          valid &= text.find("{0}") == std::string::npos;
          report += "\t" + text;
        };
        for (const auto& command : rendered.commands) {
          if (command.op != scene::Op::kText) continue;
          check_text(command.text);
          valid &= command.x >= 0 && command.y >= 0 && command.width > 0 && command.height > 0 &&
                   command.x + command.width <= card.width + 0.01 &&
                   command.y + command.height <= card.height + 0.01;
        }
        for (const auto& hit : hits) {
          check_text(hit.label);
          valid &= !hit.action.empty() && !hit.label.empty() && hit.width > 0 && hit.height > 0 &&
                   hit.x >= 0 && hit.y >= 0 && hit.x + hit.width <= card.width + 0.01 &&
                   hit.y + hit.height <= card.height + 0.01;
        }
        report += "\n";
        if (!valid) defects += card.id + " " + layout::SpanName(span) + "\n";
      }
    }
  }
  i18n::SetLocale(initial_locale);
  CHECK(path::WriteFileAtomic(test::WorkDir() / "widget-locales.tsv", report, nullptr));
  // 每种注册预设都必须覆盖简体中文和英语。收纳可自由缩放的尺寸不属于预设。
  size_t expected=0;
  for(const auto& definition:widget::All()){
    CHECK(!definition.spans.empty());
    for(auto span:layout::kSpans)if(widget::Preset(definition.type,span))++expected;
  }
  CHECK_EQ(count, expected*2);
  CHECK_EQ(expected,static_cast<size_t>(211));
  CHECK_EQ(defects, std::string());
}

TEST_CASE(StackPomodoroExposesAndPersistsOnlyTheActiveChildAction) {
  config::Widget stack;
  stack.id = "timers";
  stack.type = config::WidgetType::kStack;
  stack.width = 264;
  stack.height = 128;
  stack.span_columns = 4;
  stack.span_rows = 2;
  stack.settings_json = R"({"children":[
    {"id":"focus","type":"pomodoro","columns":2,"rows":1,"settings":{"focus_minutes":10}},
    {"id":"later","type":"pomodoro","columns":2,"rows":1,"settings":{"focus_minutes":20}}]})";
  config::Theme theme;
  content::Store content;
  config::UserSettings settings;
  app::SceneContext context;
  context.widget = &stack;
  context.theme = &theme;
  context.content = &content;
  context.settings = &settings;
  context.now_unix_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
  std::vector<widget::HitRegion> hits;
  app::BuildWidgetScene(context, &hits);
  const auto actionable = [&hits](const char* name) {
    return std::any_of(hits.begin(), hits.end(), [name](const widget::HitRegion& hit) {
      return hit.action == name && !hit.label.empty();
    });
  };
  CHECK(actionable("stack.child:0:focus:pomodoro.toggle"));
  CHECK(!actionable("stack.child:1:later:pomodoro.toggle"));
  CHECK(widget::ApplyStateAction(&stack, "stack.child:0:focus:pomodoro.toggle", nullptr));
  config::Widget child;
  std::string action;
  CHECK(widget::ResolveContainerChild(stack, "stack.child:0:focus:pomodoro.toggle", &child, &action,
                                      nullptr));
  CHECK(child.pomodoro_running);
  CHECK(child.pomodoro_deadline_unix_ms >= context.now_unix_ms + 600000);
  CHECK(widget::ApplyStateAction(&stack, "stack.child:0:focus:pomodoro.toggle", nullptr));
  CHECK(widget::ResolveContainerChild(stack, "stack.child:0:focus:pomodoro.toggle", &child, &action,
                                      nullptr));
  CHECK(!child.pomodoro_running && child.pomodoro_remaining_ms > 0);
  CHECK(!widget::ApplyStateAction(&stack, "stack.child:0:later:pomodoro.toggle", nullptr));
  CHECK(widget::ApplyStateAction(&stack, "stack.child:0:focus:pomodoro.toggle", nullptr));
  CHECK(widget::AdvanceContainerTimers(stack, context.now_unix_ms + 601000));
  CHECK(widget::ResolveContainerChild(stack, "stack.child:0:focus:pomodoro.toggle", &child, &action,
                                      nullptr));
  CHECK_EQ(child.pomodoro_phase, std::string("short"));
  CHECK(!child.pomodoro_running);
  CHECK(!widget::AdvanceContainerTimers(stack, context.now_unix_ms + 602000));
}

TEST_CASE(MiddleFlagChangesOnlyTheChosenCell) {
  config::Widget game;
  game.type=config::WidgetType::kMinesweeper;
  game.settings_json="{}";
  for(int expected:{1,0}){
    CHECK(widget::ApplyStateAction(&game,"mine.flag:0,0",nullptr));
    json::Document state;
    CHECK(json::Document::Parse(game.settings_json,json::Limits{},&state,nullptr));
    CHECK_EQ(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(state.root(),"flags"),0)->valueint,expected);
    CHECK_EQ(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(state.root(),"revealed"),0)->valueint,0);
    CHECK(!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(state.root(),"flag_mode")));
  }
}
TEST_CASE(TicTacToeDefendsOppositeCornerFork) {
  config::Widget game;
  game.type=config::WidgetType::kTicTacToe;
  game.settings_json=R"({"board":[1,0,0,0,2,0,0,0,0],"turn":1,"vs_ai":true})";
  CHECK(widget::ApplyStateAction(&game,"ttt.cell:8",nullptr));
  json::Document state;
  CHECK(json::Document::Parse(game.settings_json,json::Limits{},&state,nullptr));
  auto board=cJSON_GetObjectItemCaseSensitive(state.root(),"board");
  int edges=0;
  for(int i:{1,3,5,7}) edges+=cJSON_GetArrayItem(board,i)->valueint;
  CHECK_EQ(edges,2);
}

TEST_CASE(Game2048MovesRightInsteadOfReversingTheDirectionTwice) {
  config::Widget game;
  game.type = config::WidgetType::kGame2048;
  game.settings_json = R"({"board":[2,2,0,0,0,0,0,0,0,0,0,0,0,0,0,0]})";
  CHECK(widget::ApplyStateAction(&game, "g2048.right", nullptr));
  json::Document document;
  CHECK(json::Document::Parse(game.settings_json, json::Limits{}, &document, nullptr));
  const auto* board = cJSON_GetObjectItemCaseSensitive(document.root(), "board");
  CHECK_EQ(cJSON_GetArrayItem(board, 3)->valueint, 4);
}

TEST_CASE(ConverterUnitButtonsSwapAndPreservePhysicalQuantity) {
  config::Widget widget;
  widget.type = config::WidgetType::kConverter;
  widget.type_name = "converter";
  widget.settings_json =
      "{\"category\":\"length\",\"from\":\"m\",\"to\":\"km\",\"value\":1000}";
  std::string error;
  CHECK(widget::ApplyStateAction(&widget, "conv.to", &error));
  json::Document document;
  CHECK(json::Document::Parse(widget.settings_json, json::Limits{}, &document, &error));
  const cJSON* to = cJSON_GetObjectItemCaseSensitive(document.root(), "to");
  CHECK(cJSON_IsString(to));
  const std::string first_to = to && to->valuestring ? to->valuestring : "";
  CHECK(first_to != "km");
  CHECK(widget::ApplyStateAction(&widget, "conv.from", &error));
  CHECK(json::Document::Parse(widget.settings_json, json::Limits{}, &document, &error));
  const cJSON* changed_from = cJSON_GetObjectItemCaseSensitive(document.root(), "from");
  CHECK(cJSON_IsString(changed_from));
  CHECK(std::string(changed_from && changed_from->valuestring ? changed_from->valuestring : "") !=
        "m");

  config::Widget swap;
  swap.type = config::WidgetType::kConverter;
  swap.type_name = "converter";
  swap.settings_json =
      "{\"category\":\"length\",\"from\":\"m\",\"to\":\"km\",\"value\":1000}";
  CHECK(widget::ApplyStateAction(&swap, "conv.swap", &error));
  CHECK(json::Document::Parse(swap.settings_json, json::Limits{}, &document, &error));
  const cJSON* from = cJSON_GetObjectItemCaseSensitive(document.root(), "from");
  const cJSON* after_to = cJSON_GetObjectItemCaseSensitive(document.root(), "to");
  const cJSON* value = cJSON_GetObjectItemCaseSensitive(document.root(), "value");
  CHECK(cJSON_IsString(from));
  CHECK(cJSON_IsString(after_to));
  CHECK(cJSON_IsNumber(value));
  CHECK_EQ(std::string(from && from->valuestring ? from->valuestring : ""), std::string("km"));
  CHECK_EQ(std::string(after_to && after_to->valuestring ? after_to->valuestring : ""),
           std::string("m"));
  // 1000 m = 1 km；交换后把 1 作为新输入，输出仍为 1000 m。
  CHECK(std::fabs((value ? value->valuedouble : 0.0) - 1.0) < 1e-9);
}

TEST_CASE(ConverterAcceptsInputFromEitherUnitSide) {
  config::Widget widget;
  widget.type = config::WidgetType::kConverter;
  widget.type_name = "converter";
  widget.settings_json =
      "{\"category\":\"length\",\"from\":\"m\",\"to\":\"km\",\"value\":1}";
  std::string error;
  CHECK(widget::ApplyStateAction(&widget, "conv.set-input:1250", &error));
  json::Document document;
  CHECK(json::Document::Parse(widget.settings_json, json::Limits{}, &document, &error));
  const cJSON* value = cJSON_GetObjectItemCaseSensitive(document.root(), "value");
  CHECK(cJSON_IsNumber(value));
  CHECK(std::fabs((value ? value->valuedouble : 0.0) - 1250.0) < 1e-9);

  CHECK(widget::ApplyStateAction(&widget, "conv.set-output:3", &error));
  CHECK(json::Document::Parse(widget.settings_json, json::Limits{}, &document, &error));
  value = cJSON_GetObjectItemCaseSensitive(document.root(), "value");
  CHECK(cJSON_IsNumber(value));
  CHECK(std::fabs((value ? value->valuedouble : 0.0) - 3000.0) < 1e-9);
  CHECK(!widget::ApplyStateAction(&widget, "conv.set-output:nan", &error));
}

TEST_CASE(WeatherCardViewRoundTrips) {
  const auto dir = MakeConfigDir("weather-layout");
  config::AppConfig cfg;
  CHECK(LoadBody(dir,R"({"id":"wx","type":"weather","size":{"width":264,"height":128},"settings":{"view":"rain","location":"成都"}})", &cfg));
  cfg.config_dir = dir;
  cfg.schema_dir = test::SourceDir() / "schemas";
  std::string error;
  CHECK(config::Save(cfg, &error));
  config::AppConfig restored;
  CHECK(config::Load(dir,cfg.schema_dir,&restored).ok);
  CHECK(restored.widgets.front().weather_view == "rain");
  CHECK(!LoadBody(dir,R"({"id":"wx","type":"weather","size":{"width":264,"height":128},"settings":{"view":"bogus"}})", &cfg));
}

TEST_CASE(SmartStackPinAndManualPageSurviveRebuild) {
  config::Widget smart;
  smart.type = config::WidgetType::kSmartStack;
  smart.type_name = "smart-stack";
  smart.settings_json = R"({"index":0,"pinned":true,"children":[{"type":"clock"},{"type":"date"}]})";
  CHECK(widget::FindByName("smart-stack") != nullptr);
  const auto first = widget::VisibleContainerChildren(smart, 1893456000000LL);
  CHECK(first.size() == 1 && first.front().type == config::WidgetType::kClock);
  CHECK(widget::ApplyStateAction(&smart, "stack.next", nullptr));
  const auto second = widget::VisibleContainerChildren(smart, 1893499200000LL);
  CHECK(second.size() == 1 && second.front().type == config::WidgetType::kDate);
  CHECK(widget::ApplyStateAction(&smart, "stack.pin", nullptr));
  CHECK(smart.settings_json.find("false") != std::string::npos);
  smart.settings_json = R"({"children":[{"type":"clock"},{"type":"media"}]})";
  smart.stack_media_playing = true;
  const auto playing = widget::VisibleContainerChildren(smart, 1893456000000LL);
  CHECK(playing.size() == 1 && playing.front().type == config::WidgetType::kMedia);
}

TEST_CASE(ContainerChildrenKeepStableIdsSpansAndRotationDeadline) {
  config::Widget stack;
  stack.id = "stack-1";
  stack.type = config::WidgetType::kStack;
  stack.type_name = "stack";
  stack.span_columns = 4;
  stack.span_rows = 2;
  stack.width = 400;
  stack.height = 200;
  const int64_t now = 1893456000000LL;
  stack.settings_json =
      "{\"index\":0,\"rotate_seconds\":10,\"last_rotate_ms\":" +
      std::to_string(now - 10000) +
      ",\"children\":[{\"id\":\"child-clock\",\"type\":\"clock\",\"columns\":2,\"rows\":2,"
      "\"settings\":{\"format\":\"%H:%M\",\"show_seconds\":false}},"
      "{\"id\":\"child-dice\",\"type\":\"dice\",\"columns\":4,\"rows\":2,"
      "\"settings\":{}}]}";
  config::Widget child;
  std::string child_action;
  std::string error;
  CHECK(widget::ResolveContainerChild(stack, "stack.child:0:child-clock:dice.roll", &child,
                                      &child_action, &error));
  CHECK_EQ(child.id, std::string("child-clock"));
  CHECK_EQ(child.span_columns, 2);
  CHECK_EQ(child.span_rows, 2);
  CHECK_EQ(child_action, std::string("dice.roll"));

  widget::UiContext context;
  context.widget = &stack;
  context.now_ms = now;
  context.width = 400;
  context.height = 200;
  context.columns = 4;
  context.rows = 2;
  const widget::BuildResult built = widget::Build(context);
  CHECK(!built.hits.empty());
  bool rendered_second = false;
  for (const widget::HitRegion& hit : built.hits) {
    if (hit.action.rfind("stack.child:1:", 0) == 0) rendered_second = true;
  }
  CHECK(rendered_second);
  CHECK(built.next_update_ms > 0 && built.next_update_ms <= 10000);
  CHECK(widget::ApplyStateAction(&stack, "stack.next", &error));
  CHECK(stack.settings_json.find("\"index\":1") != std::string::npos);

  // 新容器 last_rotate_ms=0 时从保存索引开始，不把 Unix 纪元当起点。
  config::Widget fresh = stack;
  fresh.settings_json =
      "{\"index\":0,\"rotate_seconds\":10,\"last_rotate_ms\":0,"
      "\"children\":[{\"id\":\"a\",\"type\":\"dice\",\"settings\":{}},"
      "{\"id\":\"b\",\"type\":\"dice\",\"settings\":{}}]}";
  context.widget = &fresh;
  const widget::BuildResult first = widget::Build(context);
  bool first_child = false;
  for (const widget::HitRegion& hit : first.hits) {
    if (hit.action.rfind("stack.child:0:", 0) == 0) first_child = true;
  }
  CHECK(first_child);
}

TEST_CASE(NewWidgetBuildDrawsPanelBeforeContent) {
  config::Widget widget;
  widget.type = config::WidgetType::kAiChat;
  widget.type_name = "ai-chat";
  widget.width = 600;
  widget.height = 300;
  widget.span_columns = 4;
  widget.span_rows = 2;
  widget.panel = true;
  widget.settings_json = "{}";
  config::Theme theme;
  widget::UiContext context;
  context.widget = &widget;
  context.theme = &theme;
  context.width = 600;
  context.height = 300;
  context.columns = 4;
  context.rows = 2;
  const widget::BuildResult built = widget::Build(context);
  CHECK(!built.scene.commands.empty());
  if (!built.scene.commands.empty()) {
    CHECK(built.scene.commands.front().op == scene::Op::kRoundRect);
    CHECK(built.scene.commands.front().color.a > 0.1f);
    CHECK(built.scene.commands.front().width > 500.0);
  }
  CHECK(!built.hits.empty());
  bool has_icon_or_input = false;
  for (const widget::HitRegion& hit : built.hits) {
    if (hit.action == "ai.input" || hit.action == "ai.click" || hit.action == "ai.open") {
      has_icon_or_input = true;
    }
  }
  CHECK(has_icon_or_input);
  for(auto action:{"ai.rotate","ai.fresh"}) {
    CHECK(std::any_of(built.hits.begin(),built.hits.end(),[&](const auto& hit){return hit.action==action;}));
  }
}

TEST_CASE(SearchDisplaysRegisteredLabelsAndPreservesOpenTargets) {
  config::Widget widget;
  widget.id = "search-model-test";
  widget.type = config::WidgetType::kSearch;
  widget.type_name = "search";
  widget.span_columns = 4;
  widget.span_rows = 2;
  widget.settings_json =
      "{\"query\":\"note\",\"items\":["
      "{\"label\":\"Notepad\",\"target\":\"notepad.exe\"},"
      "{\"label\":\"Calculator\",\"target\":\"calc.exe\"}]}";
  config::Theme theme;
  widget::UiContext context;
  context.widget = &widget;
  context.theme = &theme;
  context.width = 480;
  context.height = 180;
  context.columns = 4;
  context.rows = 2;
  const widget::BuildResult built = widget::Build(context);
  bool displayed_label = false;
  bool correct_target = false;
  bool excluded_non_match = true;
  for (const scene::Command& command : built.scene.commands) {
    if (command.text == "Notepad") displayed_label = true;
    if (command.text == "notepad.exe") displayed_label = false;
  }
  for (const widget::HitRegion& hit : built.hits) {
    if (hit.action == "open:notepad.exe" && hit.label == "Notepad") correct_target = true;
    if (hit.label == "Calculator") excluded_non_match = false;
  }
  CHECK(displayed_label);
  CHECK(correct_target);
  CHECK(excluded_non_match);
}

TEST_CASE(AutomaticMaterialHonorsWidgetOverrideAndOldGlobalSettings) {
  config::Widget w;
  using T = config::WidgetType;
  w.type = T::kWeather;
  for (const auto& def : widget::All()) {
    if (!config::UsesNativeSurface(def.type)) continue;
    w.type = def.type;
    for (const auto* mode : {"follow", "auto", "tinted", "glass", "plain", "solid"}) {
      w.material = mode;
      CHECK(config::ResolveMaterial(w, "glass") == "solid");
      CHECK(config::ResolveMaterial(w, "auto") == "solid");
    }
  }
  w.material = "follow";
  w.type = T::kBattery;
  CHECK(config::ResolveMaterial(w, "auto") == "glass");
  w.type = T::kAnalogClock;
  CHECK(config::ResolveMaterial(w, "auto") == "solid");
  w.material = "auto";
  CHECK(config::ResolveMaterial(w, "plain") == "solid");
  w.material = "plain";
  CHECK(config::ResolveMaterial(w, "solid") == "plain");
  const auto dir = MakeConfigDir("material-override");
  config::AppConfig cfg;
  CHECK(LoadBody(
      dir,
      R"({"id":"sticky","type":"note","size":{"width":264,"height":128},"material":"tinted","alternate_style":true,"recent_notes":true,"focus_glass":false,"background_color":"#234567AA","background_opacity":0.5})",
      &cfg));
  cfg.config_dir = dir;
  cfg.schema_dir = test::SourceDir() / "schemas";
  std::string error;
  CHECK(config::Save(cfg, &error));
  config::AppConfig restored;
  CHECK(config::Load(dir, cfg.schema_dir, &restored).ok);
  const auto& saved = restored.widgets.front();
  CHECK(saved.material == "tinted" && saved.recent_notes && !saved.focus_glass && saved.alternate_style);
  CHECK(saved.background_color == "#234567AA" && saved.background_opacity == 0.5);
}

TEST_CASE(RecentNoteRowsOpenNewestFirstAndKeepBoundNote) {
  config::Theme theme;
  config::Widget w;
  w.type = config::WidgetType::kNote;
  w.width = 264;
  w.height = 128;
  w.note_id = "first";
  content::Store store({{"first","One","Body",1,2},{"second","Two","Body",1,3}}, {}, {});
  app::SceneContext ctx;
  ctx.widget = &w;
  ctx.theme = &theme;
  ctx.content = &store;
  std::vector<widget::HitRegion> hits;
  w.recent_notes = true;
  app::BuildWidgetScene(ctx, &hits);
  CHECK(hits.size() == 2);
  CHECK(hits[0].action == "note.open:second");
  CHECK(hits[1].action == "note.open:first");
  CHECK(hits[0].y + hits[0].height <= hits[1].y);
  hits.clear();
  w.recent_notes = false;
  app::BuildWidgetScene(ctx, &hits);
  CHECK(hits.size() == 1 && hits.front().action == "note.edit");
}

TEST_CASE(ConfigRoundTripsCountdownPomodoroAndLauncher) {
  const std::filesystem::path directory = MakeConfigDir("widget-models");
  config::AppConfig config;
  CHECK(LoadBody(
      directory,
      "{\"id\":\"countdown-1\",\"type\":\"countdown\",\"size\":{\"width\":320,\"height\":160},"
      "\"settings\":{\"title\":\"发布\",\"target\":1893456000000,\"duration_ms\":60000,"
      "\"remind\":true,\"reminded_target\":0}},"
      "{\"id\":\"pomodoro-1\",\"type\":\"pomodoro\",\"size\":{\"width\":300,\"height\":190},"
      "\"settings\":{\"focus_minutes\":25,\"short_minutes\":5,\"long_minutes\":15,"
      "\"rounds_before_long\":4,\"auto_start\":false,\"phase\":\"focus\","
      "\"completed_rounds\":2,\"running\":true,\"deadline\":1893456000000,"
      "\"remaining_ms\":1500000,\"notified_phase\":\"focus:2\"}},"
      "{\"id\":\"launch-1\",\"type\":\"quick-launch\",\"size\":{\"width\":330,\"height\":220},"
      "\"settings\":{\"items\":[{\"id\":\"launch-a\",\"name\":\"记事本\","
      "\"target\":\"C:\\\\Windows\\\\System32\\\\notepad.exe\",\"args\":\"\","
      "\"kind\":\"app\",\"icon\":\"app\"},{\"id\":\"launch-b\",\"name\":\"网页\","
      "\"target\":\"https://example.com\",\"args\":\"--new-window\","
      "\"kind\":\"url\",\"icon\":\"web\"}]}}",
      &config));
  CHECK_EQ(config.widgets.size(), static_cast<size_t>(3));
  CHECK_EQ(config.widgets[0].countdown_target_unix_ms, static_cast<int64_t>(1893456000000LL));
  CHECK_EQ(config.widgets[0].text, std::string("发布"));
  CHECK_EQ(config.widgets[1].pomodoro_completed_rounds, 2);
  CHECK_EQ(config.widgets[1].pomodoro_notified_phase, std::string("focus:2"));
  CHECK_EQ(config.widgets[2].launches.size(), static_cast<size_t>(2));
  CHECK_EQ(config.widgets[2].launches[1].kind, std::string("url"));
  // Save and reload to verify the new settings are serialized, not only parsed.
  config.config_dir = directory;
  config.schema_dir = test::SourceDir() / "schemas";
  std::string error;
  CHECK(config::Save(config, &error));
  config::AppConfig reloaded;
  CHECK(config::Load(directory, test::SourceDir() / "schemas", &reloaded).ok);
  CHECK_EQ(reloaded.widgets.size(), static_cast<size_t>(3));
  CHECK_EQ(reloaded.widgets[0].countdown_target_unix_ms,
           static_cast<int64_t>(1893456000000LL));
  CHECK_EQ(reloaded.widgets[1].pomodoro_phase, std::string("focus"));
  CHECK_EQ(reloaded.widgets[2].launches[0].name, std::string("记事本"));
  CHECK_EQ(reloaded.widgets[2].launches[1].arguments, std::string("--new-window"));
}

TEST_CASE(ConfigRejectsUnsafeLauncherTargets) {
  const std::filesystem::path directory = MakeConfigDir("launcher-invalid");
  config::AppConfig config;
  CHECK(!LoadBody(
      directory,
      "{\"id\":\"launch-1\",\"type\":\"quick-launch\",\"size\":{\"width\":200,\"height\":200},"
      "\"settings\":{\"items\":[{\"id\":\"bad\",\"name\":\"危险\","
      "\"target\":\"file:///C:/Windows/System32/cmd.exe\",\"args\":\"/c calc\","
      "\"kind\":\"url\",\"icon\":\"web\"}]}}",
      &config));
  CHECK(!LoadBody(
      directory,
      "{\"id\":\"launch-1\",\"type\":\"quick-launch\",\"size\":{\"width\":200,\"height\":200},"
      "\"settings\":{\"items\":[{\"id\":\"same\",\"name\":\"A\",\"target\":\"a.exe\","
      "\"args\":\"\",\"kind\":\"app\",\"icon\":\"app\"},"
      "{\"id\":\"same\",\"name\":\"B\",\"target\":\"b.exe\",\"args\":\"\","
      "\"kind\":\"app\",\"icon\":\"app\"}]}}",
      &config));
}

TEST_CASE(ClockAndSystemCardsKeepCompleteValuesAtSmallSpans) {
  config::Widget widget;
  config::Theme theme;
  app::SceneContext context;
  context.widget = &widget;
  context.theme = &theme;
  CHECK(ParseLocalDateTimeMs("2026-12-09 23:59:58", &context.now_unix_ms));
  widget.type = config::WidgetType::kClock;
  widget.clock_show_seconds = true;
  widget.clock_show_date = true;
  widget.clock_24h = true;
  const auto contains = [](const scene::Scene& card, const char* text) {
    return std::any_of(card.commands.begin(), card.commands.end(),
                       [text](const scene::Command& cmd) { return cmd.text == text; });
  };
  widget.span_columns = 2;
  widget.span_rows = 1;
  widget.width = 126;
  widget.height = 59;
  CHECK(contains(app::BuildWidgetScene(context), "23:59"));
  CHECK_EQ(app::NextWidgetDeadlineMs(widget, context.now_unix_ms), 2000);
  widget.span_columns = 1;
  widget.span_rows = 2;
  widget.width = 59;
  widget.height = 126;
  const auto tall = app::BuildWidgetScene(context);
  CHECK(contains(tall, "23"));
  CHECK(contains(tall, "59"));
  CHECK_EQ(app::NextWidgetDeadlineMs(widget, context.now_unix_ms), 2000);
  widget.span_rows = 1;
  widget.height = 59;
  const auto dial = app::BuildWidgetScene(context);
  CHECK_EQ(app::NextWidgetDeadlineMs(widget, context.now_unix_ms), 1000);
  CHECK(std::any_of(dial.commands.begin(), dial.commands.end(), [](const scene::Command& cmd) {
    return cmd.op == scene::Op::kLine;
  }));

  widget.type = config::WidgetType::kData;
  widget.span_columns = 2;
  widget.width = 126;
  widget.rows = {"cpu.usage", "memory.usage"};
  data::Snapshot sample;
  sample.values[data::Key::kCpuUsage] = {true, 0, "%", 0, "ok"};
  sample.values[data::Key::kMemoryUsage] = {true, 100, "%", 0, "ok"};
  context.data_snapshot = &sample;
  const auto system = app::BuildWidgetScene(context);
  CHECK(contains(system, "0%"));
  CHECK(contains(system, "100%"));
  context.data_snapshot = nullptr;
  CHECK(contains(app::BuildWidgetScene(context), "--"));
}

TEST_CASE(ClockFacesAndControlCenterUseTheComponentSettings) {
  const auto directory = MakeConfigDir("clock-face-settings");
  config::AppConfig config;
  const char clock_config[] = R"({"id":"clock","type":"clock",
                                  "size":{"width":190,"height":100},
                                  "settings":{"face":"split","show_date":true}})";
  CHECK(LoadBody(directory, clock_config, &config));
  CHECK_EQ(config.widgets.front().clock_face, std::string("split"));
  std::string error;
  CHECK(config::Save(config, &error));
  config::AppConfig restored;
  CHECK(config::Load(directory, test::SourceDir() / "schemas", &restored).ok);
  config::Widget clock = restored.widgets.front();
  CHECK_EQ(clock.clock_face, std::string("split"));
  clock.span_columns = 4;
  clock.span_rows = 2;
  clock.clock_24h = true;
  app::SceneContext clock_context;
  clock_context.widget = &clock;
  clock_context.theme = &restored.theme;
  CHECK(ParseLocalDateTimeMs("2026-12-09 23:59:58", &clock_context.now_unix_ms));
  const scene::Scene split = app::BuildWidgetScene(clock_context);
  const auto has_text = [&](const char* text) {
    return std::any_of(split.commands.begin(), split.commands.end(),
                       [text](const scene::Command& cmd) { return cmd.text == text; });
  };
  CHECK(has_text("23"));
  CHECK(has_text("59"));
  clock.clock_face = "ticks";
  const scene::Scene ticks = app::BuildWidgetScene(clock_context);
  CHECK(std::any_of(ticks.commands.begin(), ticks.commands.end(), [](const scene::Command& cmd) {
    return cmd.op == scene::Op::kLine && cmd.center_y > cmd.y;
  }));

  config::Widget center;
  center.type = config::WidgetType::kControlCenter;
  system::AudioSnapshot audio;
  audio.valid = true;
  audio.volume = 0.64f;
  system::BrightnessSnapshot brightness;
  brightness.valid = true;
  brightness.percent = 32;
  widget::UiContext context;
  context.widget = &center;
  context.theme = &restored.theme;
  context.columns = 2;
  context.rows = 2;
  context.width = 128;
  context.height = 128;
  context.audio_snapshot = &audio;
  context.brightness_snapshot = &brightness;
  const auto has_hit = [](const widget::BuildResult& card, const char* action) {
    return std::any_of(card.hits.begin(), card.hits.end(),
                       [action](const widget::HitRegion& hit) { return hit.action == action; });
  };
  const auto compact = widget::Build(context);
  CHECK(has_hit(compact, "control.wifi"));
  CHECK(has_hit(compact, "control.mute"));
  CHECK(has_hit(compact, "brightness.down"));
  center.settings_json = "{\"hide_network\":true,\"hide_brightness\":true}";
  const auto custom = widget::Build(context);
  CHECK(!has_hit(custom, "control.wifi"));
  CHECK(!has_hit(custom, "brightness.down"));
  CHECK(has_hit(custom, "control.theme"));
  context.columns = 4;
  context.rows = 4;
  context.width = 260;
  context.height = 260;
  context.desktop_icons_visible = true;
  const auto large = widget::Build(context);
  CHECK(has_hit(large, "control.sound"));
  CHECK(has_hit(large, "control.mic"));
  CHECK(has_hit(large, "control.volume:"));
  CHECK(!has_hit(large, "brightness.set:"));
  center.settings_json = "{}";
  CHECK(has_hit(widget::Build(context), "brightness.set:"));
  CHECK(has_hit(large, "control.desktop_icons"));
  for (const auto& hit : large.hits) {
    CHECK(hit.x >= 0 && hit.y >= 0);
    CHECK(hit.x + hit.width <= context.width && hit.y + hit.height <= context.height);
  }
}

TEST_CASE(CompactCardsDrawControlsThatMatchTheirHitTargets) {
  config::Widget widget;
  config::Theme theme;
  content::Store content;
  config::UserSettings settings;
  app::SceneContext context;
  context.widget = &widget;
  context.theme = &theme;
  context.now_unix_ms = 1893456000000LL;
  widget.width = 62;
  widget.height = 62;
  widget.span_columns = 1;
  widget.span_rows = 1;
  const auto check = [&](config::WidgetType type, i18n::S label, const char* name) {
    widget.type = type;
    const auto rendered = app::BuildWidgetScene(context);
    const auto button = std::find_if(rendered.commands.begin(), rendered.commands.end(),
        [&](const auto& command) { return command.text == i18n::T(label); });
    CHECK(button != rendered.commands.end());
    std::string action;
    CHECK(app::HitTestWidget(widget, theme, content, settings, {},
        button->x + button->width / 2, button->y + button->height / 2, &action));
    CHECK_EQ(action, std::string(name));
  };
  check(config::WidgetType::kCountdown, i18n::S::kCountdownReset, "countdown.reset");
  check(config::WidgetType::kPomodoro, i18n::S::kPomodoroStart, "pomodoro.toggle");
  widget.type = config::WidgetType::kWeather;
  std::string action;
  CHECK(app::HitTestWidget(widget, theme, content, settings, {}, 31, 31, &action));
  CHECK_EQ(action, std::string("weather.details"));
  for (const auto& cmd : app::BuildWidgetScene(context).commands)
    CHECK(cmd.text != i18n::T(i18n::S::kWeatherRefresh));
}
TEST_CASE(CompactMediaShowsOnlyTheCurrentTrackAndPlaybackAction) {
  config::Widget widget;
  widget.type = config::WidgetType::kMedia;
  config::Theme theme;
  system::MediaSnapshot media;
  widget::UiContext context;
  context.widget = &widget;
  context.theme = &theme;
  context.width = 62;
  context.height = 62;
  context.columns = 1;
  context.rows = 1;
  context.media_snapshot = &media;
  CHECK(widget::Build(context).hits.empty());
  media.has_session = true;
  media.playing = true;
  media.can_play_pause = true;
  media.title = "Current";
  const auto card = widget::Build(context);
  CHECK_EQ(card.hits.size(), static_cast<size_t>(1));
  CHECK_EQ(card.hits.front().action, std::string("media.playpause"));
  CHECK(card.hits.front().x + card.hits.front().width <= context.width);
  CHECK(card.hits.front().y + card.hits.front().height <= context.height);
  CHECK(std::any_of(card.scene.commands.begin(), card.scene.commands.end(), [](const auto& item) {
    return item.text == "Current";
  }));
}
TEST_CASE(NeutralGlassUsesOneThemeWash) {
  config::Widget card;
  card.type = config::WidgetType::kGlass;
  card.width = card.height = 128;
  card.panel = true;
  config::Theme theme;
  app::SceneContext context;
  context.widget = &card;
  context.theme = &theme;
  context.wallpaper_backdrop = true;
  for (bool light : {false, true}) {
    context.widget_light_mode = light;
    const auto frame = app::BuildWidgetScene(context);
    CHECK(!frame.commands.empty());
    const auto& panel = frame.commands.front();
    CHECK(!panel.gradient);
    CHECK(panel.color.r == panel.color.g && panel.color.g == panel.color.b);
    CHECK_NEAR(panel.color.a, light ? .22 : .30, .001);
  }
}

TEST_CASE(GlassTintLeavesRoomForTheFilteredWallpaper) {
  config::Widget widget;
  widget.type = config::WidgetType::kGlass;
  widget.panel = true;
  widget.width = 128;
  widget.height = 128;
  widget.background_color = "#FFFFFFFF";
  config::Theme theme;
  app::SceneContext context;
  context.widget = &widget;
  context.theme = &theme;
  context.wallpaper_backdrop = true;
  const auto glass = app::BuildWidgetScene(context);
  CHECK(!glass.commands.empty());
  CHECK(glass.commands.front().color.a <= 0.40f);

  context.wallpaper_backdrop = false;
  const auto without_wallpaper = app::BuildWidgetScene(context);
  CHECK(!without_wallpaper.commands.empty());
  CHECK_EQ(without_wallpaper.commands.front().color.a, 1.0f);
}

TEST_CASE(GroupTodoExposesOnlyTheVisibleTasksAndRoutesByChildId) {
  const auto directory = test::WorkDir() / "group-todo-044";
  CHECK(path::EnsureDirectory(directory, nullptr));
  content::Store store;
  CHECK(store.Load(directory, nullptr));
  std::string list_id, task_id, other_id;
  CHECK(store.CreateList("Milestone", &list_id).ok());
  CHECK(store.CreateTask(list_id, "Review the grouped card", "", &task_id).ok());
  CHECK(store.CreateTask(list_id, "Already completed", "", &other_id).ok());
  CHECK(store.SetTaskDone(other_id, true).ok());

  config::Widget group;
  group.id = "group";
  group.type = config::WidgetType::kGroup;
  group.settings_json = R"({"children":[{"id":"todo-child","type":"todo","column":0,"row":0,"columns":2,"rows":2,"settings":{"hide_done":true,"list_id":")"
      + list_id + R"("}},{"id":"clock-child","type":"clock","column":2,"row":0,"columns":2,"rows":2}]})";
  config::Theme theme;
  widget::UiContext context;
  context.widget = &group;
  context.content = &store;
  context.theme = &theme;
  context.width = 264;
  context.height = 128;
  context.columns = 4;
  context.rows = 2;
  const auto built = widget::Build(context);
  const std::string action = "group.child:0:todo-child:todo.toggle:" + task_id;
  const auto hit = std::find_if(built.hits.begin(), built.hits.end(),
      [&](const auto& item) { return item.action == action; });
  CHECK(hit != built.hits.end());
  CHECK(hit->x >= 10 && hit->x + hit->width <= 132);
  CHECK(std::none_of(built.hits.begin(), built.hits.end(), [&](const auto& item) {
    return item.action.ends_with(other_id);
  }));
  config::Widget child;
  std::string child_action;
  CHECK(widget::ResolveContainerChild(group, action, &child, &child_action, nullptr));
  CHECK_EQ(child.list_id, list_id);
  CHECK_EQ(child_action, "todo.toggle:" + task_id);
  CHECK(!widget::ResolveContainerChild(group, "group.child:0:clock-child:todo.toggle:" + task_id,
                                       &child, &child_action, nullptr));
}

// 两个清单同时存在时，子项动作必须保留可见页的身份，编辑只指向本清单的任务。
TEST_CASE(TodoCardRoutesSecondListInEveryContainer) {
  config::Theme theme;
  content::Store store({}, {{"a","Personal"}, {"b","Work"}},
                       {{"t1","a","Call"}, {"t2","b","Read"}});
  config::Widget host;
  host.id = "parent";
  host.width = host.height = 264;
  host.span_columns = host.span_rows = 4;
  host.settings_json = R"({"index":1,"pinned":true,"children":[
    {"id":"one","type":"todo","column":0,"row":0,"columns":2,"rows":4,"settings":{"list_id":"a"}},
    {"id":"two","type":"todo","column":2,"row":0,"columns":2,"rows":4,"settings":{"list_id":"b"}}]})";
  app::SceneContext ctx;
  ctx.theme = &theme;
  ctx.content = &store;
  ctx.widget = &host;
  for (auto type : {config::WidgetType::kGroup, config::WidgetType::kStack, config::WidgetType::kSmartStack}) {
    host.type = type;
    std::vector<widget::HitRegion> hits;
    app::BuildWidgetScene(ctx, &hits);
    const std::string prefix = config::IsStack(type) ? "stack.child:1:two:" : "group.child:1:two:";
    for (auto action : {"todo.open","todo.details","todo.add","todo.edit:t2","todo.toggle:t2"}) {
      auto hit = std::find_if(hits.begin(), hits.end(), [&](const auto& h) { return h.action == prefix + action; });
      CHECK(hit != hits.end());
      CHECK(config::IsStack(type) ? hit->y >= 24 : hit->x >= host.width / 2);
      config::Widget child;
      std::string resolved;
      CHECK(widget::ResolveContainerChild(host, hit->action, &child, &resolved, nullptr));
      CHECK_EQ(child.list_id, "b");
      CHECK_EQ(resolved, action);
    }
  }
}

TEST_CASE(Build032SolidWeatherGradient) {
  config::Widget weather;
  weather.type=config::WidgetType::kWeather;
  weather.panel=true;
  weather.width=260;
  weather.height=128;
  config::Theme theme;
  data::WeatherSnapshot snapshot;
  snapshot.status=data::WeatherStatus::kReady;
  app::SceneContext context;
  context.widget=&weather;
  context.theme=&theme;
  context.weather=&snapshot;
  for(int daylight : {0,1}) {
    snapshot.daylight=daylight;
    const auto scene=app::BuildWidgetScene(context);
    CHECK(!scene.commands.empty());
    const auto& panel=scene.commands.front();
    CHECK(panel.gradient && panel.color.a==1 && panel.gradient_end.a==1);
  }
}

TEST_CASE(WeatherUsesDifferentContentForSquareWideAndTallCards) {
  config::Widget weather;
  weather.type = config::WidgetType::kWeather;
  config::Theme theme;
  data::WeatherSnapshot snapshot;
  snapshot.status = data::WeatherStatus::kReady;
  snapshot.temperature = 19;
  snapshot.hourly = {{"10:00", 20, 0}, {"11:00", 21, 0}};
  snapshot.daily = {{"12-11", 16, 22, 0}, {"12-12", 17, 24, 0}};
  app::SceneContext context;
  context.widget = &weather;
  context.theme = &theme;
  context.weather = &snapshot;
  const auto check = [&](int columns, int rows, bool hourly, bool daily) {
    weather.span_columns = columns;
    weather.span_rows = rows;
    weather.width = 66 * columns - 4;
    weather.height = 66 * rows - 4;
    const auto scene = app::BuildWidgetScene(context);
    const auto has = [&](const std::string& value) {
      return std::any_of(scene.commands.begin(), scene.commands.end(),
          [&](const auto& command) { return command.text == value; });
    };
    CHECK(has("19°C"));
    CHECK_EQ(has("10:00"), hourly);
    CHECK_EQ(has("12-11"), daily);
    for (const auto& command : scene.commands) {
      if (command.op != scene::Op::kText) continue;
      CHECK(command.x >= 0 && command.y >= 0);
      CHECK(command.x + command.width <= weather.width + 0.01);
      CHECK(command.y + command.height <= weather.height + 0.01);
    }
  };
  check(1, 1, false, false);
  check(2, 1, true, false);
  check(1, 2, false, true);
  snapshot.hourly.front().rain_chance = 65;
  snapshot.wind_speed = 12;
  for (const auto& view : {"current", "daily", "hourly", "rain"}) {
    weather.weather_view = view;
    for (auto span : widget::Find(config::WidgetType::kWeather)->spans) {
      weather.span_columns = span.columns;
      weather.span_rows = span.rows;
      weather.width = span.columns * 68 - 8;
      weather.height = span.rows * 68 - 8;
      std::vector<widget::HitRegion> hits;
      auto scene = app::BuildWidgetScene(context,&hits);
      CHECK(!hits.empty() && hits.front().action == "weather.details");
      for (const auto& cmd : scene.commands) {
        if (cmd.op != scene::Op::kText) continue;
        CHECK(cmd.x >= 0 && cmd.y >= 0 && cmd.x + cmd.width <= weather.width + .01 &&
              cmd.y + cmd.height <= weather.height + .01);
      }
      if (span.columns == 2 && span.rows == 2) {
        const std::string expected = weather.weather_view == "rain" ? "65%" :
            weather.weather_view == "current" ? "19°C" :
            weather.weather_view == "daily" ? "12-11" : "10:00";
        CHECK(std::any_of(scene.commands.begin(),scene.commands.end(),
                          [&](const auto& cmd){ return cmd.text == expected; }));
      }
    }
  }
}

TEST_CASE(DateUsesSnapshotAndKeepsTheDayAsThePrimaryValue) {
  config::Widget date;
  date.type = config::WidgetType::kDate;
  config::Theme theme;
  app::SceneContext context;
  context.theme = &theme;
  context.widget = &date;
  std::tm local{};
  local.tm_year = 130;
  local.tm_mon = 0;
  local.tm_mday = 1;
  local.tm_hour = 12;
  local.tm_isdst = -1;
  context.now_unix_ms = static_cast<int64_t>(std::mktime(&local)) * 1000;
  date.width = 134;
  date.height = 62;
  date.span_columns = 2;
  date.span_rows = 1;
  const auto card = app::BuildWidgetScene(context);
  const auto primary = std::max_element(card.commands.begin(), card.commands.end(),
      [](const auto& a, const auto& b) { return a.font_size < b.font_size; });
  CHECK(primary != card.commands.end());
  CHECK_EQ(primary->text, "1");
  CHECK(std::any_of(card.commands.begin(), card.commands.end(), [](const auto& cmd) {
    return cmd.text == i18n::MonthTitle(2030, 1);
  }));
  CHECK(std::none_of(card.commands.begin(), card.commands.end(), [](const auto& cmd) {
    return cmd.op == scene::Op::kSvgIcon;
  }));
  CHECK_EQ(app::NextWidgetDeadlineMs(date, context.now_unix_ms), 0);
}

TEST_CASE(OfflineTranslationHandlesBothDirectionsAndUnknownWords) {
  CHECK_EQ(widget::OfflineTranslation("Harbor",true),"港口");
  CHECK_EQ(widget::OfflineTranslation("I love music!",false),"我爱音乐！");
  CHECK_EQ(widget::OfflineTranslation("我喜欢咖啡",false),"i like coffee");
  CHECK_EQ(widget::OfflineTranslation("qzxv",true),"本地词典未收录");
}

TEST_CASE(TranslateCardsUseLocalExampleUntilUserInputAndKeepActionStates) {
  config::Widget card;
  card.type = config::WidgetType::kTranslate;
  config::Theme theme;
  widget::UiContext ctx;
  ctx.widget = &card;
  ctx.theme = &theme;
  ctx.now_ms = 1796947200000LL;
  ai::ChatView view;
  ctx.ai_snapshot = &view;
  for (const auto span : widget::Find(card.type)->spans) {
    ctx.width = (ctx.columns = span.columns) * 68 - 8;
    ctx.height = (ctx.rows = span.rows) * 68 - 8;
    card.settings_json = "{}";
    view = {};
    const auto sample = widget::Build(ctx);
    CHECK(sample.next_update_ms > 0);
    CHECK_EQ(sample.hits.back().action, "translate.send");
    CHECK_EQ(sample.hits.front().action, "translate.open");
    card.settings_json = R"({"engine":"model","input":"lake","output":"湖","conversation":"t1"})";
    view.configured = true;
    const auto translated = widget::Build(ctx);
    CHECK_EQ(translated.hits.back().action, "translate.send");
    CHECK(std::any_of(translated.scene.commands.begin(), translated.scene.commands.end(),
                      [](const auto& cmd) { return cmd.text == "湖"; }));
    view.conversation_id = "t1";
    view.status = ai::ChatStatus::kStreaming;
    CHECK_EQ(widget::Build(ctx).hits.back().action, "translate.stop");
  }
}

TEST_CASE(GoalUsesSameRoundingOnAllSizes) {
  config::Widget goal;
  goal.type = config::WidgetType::kGoal;
  goal.settings_json = R"({"current":15,"target":24})";
  config::Theme theme;
  widget::UiContext ctx;
  ctx.widget = &goal;
  ctx.theme = &theme;
  for (auto span : widget::Find(goal.type)->spans) {
    ctx.width = (ctx.columns = span.columns) * 68 - 8;
    ctx.height = (ctx.rows = span.rows) * 68 - 8;
    const auto result = widget::Build(ctx);
    CHECK(std::any_of(result.scene.commands.begin(), result.scene.commands.end(),
                      [](const auto& cmd) { return cmd.text == "63%"; }));
  }
}

TEST_CASE(AlbumPlaybackResumesAtTheCurrentImage) {
  config::Widget photo;
  photo.type = config::WidgetType::kSlideshow;
  photo.settings_json = R"({"started":1000,"interval_seconds":5,"index":2})";
  CHECK_EQ(widget::SlideIndex(widget::Settings(photo), 6000, 3), size_t{0});
  std::string error;
  CHECK(widget::ApplyStateAction(&photo, "slideshow.toggle:1", &error));
  CHECK_EQ(widget::SlideIndex(widget::Settings(photo), 71000, 3), size_t{1});
}

TEST_CASE(WideMediaAddsArtworkAndArtistWithoutInventingSeekOrPlaybackControls) {
  config::Widget media_widget;
  media_widget.type = config::WidgetType::kMedia;
  config::Theme theme;
  system::MediaSnapshot media;
  media.has_session = true;
  media.title = "Current track";
  media.artist = "Test artist";
  media.duration_ms = 120000;
  widget::UiContext context;
  context.widget = &media_widget;
  context.theme = &theme;
  context.media_snapshot = &media;
  context.width = 264;
  context.height = 128;
  context.columns = 4;
  context.rows = 2;
  const auto wide = widget::Build(context);
  CHECK(std::any_of(wide.scene.commands.begin(), wide.scene.commands.end(),
      [&](const auto& cmd) { return cmd.text == media.artist; }));
  CHECK(std::any_of(wide.scene.commands.begin(), wide.scene.commands.end(),
      [](const auto& cmd) { return cmd.op == scene::Op::kSvgIcon && cmd.image == "music"; }));
  CHECK(wide.hits.empty());
  CHECK_EQ(wide.next_update_ms, 0);
  media.can_next = true;
  const auto next = widget::Build(context);
  CHECK_EQ(next.hits.size(), static_cast<size_t>(1));
  CHECK_EQ(next.hits.front().action, "media.next");
}

// 功能：覆盖七档占格、深浅主题、年末跨日和恒温区间。
TEST_CASE(Widget081TrendsCalendarAndPaper) {
  config::Theme theme;
  config::Widget card;
  content::Store store;
  app::SceneContext context;
  context.content = &store;
  context.theme = &theme;
  context.widget = &card;
  card.type = config::WidgetType::kData;
  card.panel = true;
  card.width = 264;
  card.height = 128;
  card.span_columns = 4;
  card.span_rows = 2;
  card.rows = {"cpu.usage"};
  data::Snapshot sample;
  sample.values[data::Key::kCpuUsage] = {true, 42, "%", 0, "ok"};
  context.data_snapshot = &sample;
  std::vector<widget::HitRegion> hits;
  const auto cold = app::BuildWidgetScene(context, &hits);
  CHECK(hits.size()==2 && hits.front().action=="monitor.refresh" && hits.back().action=="metric:cpu.usage");
  sample.history[data::Key::kCpuUsage] = {20, 80, 42};
  const auto chart = app::BuildWidgetScene(context);
  CHECK(chart.commands.size() > cold.commands.size());
  CHECK(std::any_of(chart.commands.begin(), chart.commands.end(), [](const auto& cmd) {
    return cmd.op == scene::Op::kText && cmd.text.find("+22") == 0;
  }));
  card.type = config::WidgetType::kCalendar;
  CHECK(ParseLocalDateTimeMs("2026-12-12 12:59:30", &context.now_unix_ms));
  const auto calendar = app::BuildWidgetScene(context, &hits);
  CHECK(std::any_of(hits.begin(), hits.end(), [](const auto& hit) {
    return hit.x > 132 && hit.action == "cal.select:2026-12-12";
  }));
  CHECK(std::any_of(calendar.commands.begin(), calendar.commands.end(), [](const auto& cmd) {
    return cmd.op == scene::Op::kCircle && cmd.color.r > cmd.color.g;
  }));
}

TEST_CASE(MonitorOrderedMetricsTemperatureAndPages) {
  config::Theme theme;
  config::Widget card;
  card.type=config::WidgetType::kData;
  card.span_columns=4;card.span_rows=2;card.width=264;card.height=128;
  card.rows=card.MonitorDefaults();
  CHECK(card.rows.size()==4 && card.rows[1]=="gpu.usage" && card.rows[3]=="net.rx");
  app::SceneContext ctx;ctx.widget=&card;ctx.theme=&theme;
  data::Snapshot sample;
  sample.values[data::Key::kGpu]={true,23,"%",0,"ok"};
  sample.cpu_celsius=47;sample.gpu_celsius=52;ctx.data_snapshot=&sample;
  auto has=[&](const std::string& text){
    const auto scene=app::BuildWidgetScene(ctx);
    return std::any_of(scene.commands.begin(),scene.commands.end(),[&](const auto& cmd){return cmd.text==text;});
  };
  CHECK(has("47 °C") && has("52 °C") && has("23%") && !has("0 秒前") && !has("0s ago"));
  card.rows={"battery.percent","gpu.usage"};
  CHECK(!has("CPU") && has("GPU"));
  card.span_columns=2;card.width=128;
  CHECK(!has("GPU"));card.monitor_page=1;CHECK(has("GPU") && has("52 °C"));
  card.span_columns=4;card.span_rows=4;card.width=card.height=264;
  card.rows=card.MonitorDefaults();
  CHECK(card.rows.size()==5 && card.rows.back()=="disk.read");
  data::ProcessRow proc{11,1,"test.exe"};proc.cpu=4;proc.working=1024;proc.disk_rate=2048;proc.network_rate=4096;
  sample.processes.push_back(proc);sample.gpu_by_pid[11]=18;
  CHECK(has("18.0%"));
  for(size_t i=0;i<5;++i){card.monitor_page=i;CHECK(has("test.exe"));}
}

TEST_CASE(MonitorGlassFollowsAccentAndSharedTextOverrides) {
  config::Theme theme;
  theme.accent={.9f,.3f,.1f,1};
  config::Widget card;
  card.type=config::WidgetType::kData;
  card.span_columns=4;card.span_rows=4;card.width=card.height=264;
  card.font_family="Georgia";card.text_color="#336699";
  CHECK(config::ResolveMaterial(card,"auto")=="glass");
  app::SceneContext context;context.widget=&card;context.theme=&theme;
  data::Snapshot sample;
  sample.values[data::Key::kCpuUsage]={true,35,"%",0,"ok"};
  sample.values[data::Key::kGpu]={true,60,"%",0,"ok"};
  context.data_snapshot=&sample;
  for(bool light:{false,true}){
    context.widget_light_mode=light;
    std::vector<widget::HitRegion> hits;
    auto scene=app::BuildWidgetScene(context,&hits);
    CHECK(!hits.empty() && hits.front().action=="monitor.refresh");
    bool cpu=false,gpu=false;
    for(const auto& cmd:scene.commands){
      if(cmd.op==scene::Op::kText)CHECK(cmd.font_family=="Georgia");
      if(cmd.op!=scene::Op::kCircle || cmd.ring_fraction<=0 || cmd.ring_fraction>=1)continue;
      CHECK_NEAR(cmd.color.r,.9f,.001);
      cpu|=std::abs(cmd.ring_fraction-.35)<.001;
      gpu|=std::abs(cmd.ring_fraction-.60)<.001;
    }
    CHECK(cpu && gpu);
  }
}

TEST_CASE(Widget080AllSizesAndCalendarBoundary) {
  config::Theme theme;
  config::Widget card;
  app::SceneContext context;
  context.theme = &theme;
  context.widget = &card;
  CHECK(ParseLocalDateTimeMs("2026-12-31 12:59:30", &context.now_unix_ms));
  card.settings_json = R"({"events":[{"date":"2026-12-31","start":"14:00","title":"Review"},{"date":"2027-01-01","start":"09:00","title":"Plan"}]})";
  data::WeatherSnapshot wx;
  wx.status = data::WeatherStatus::kReady;
  wx.temperature = -4;
  for (int i = 0; i < 6; ++i) {
    wx.hourly.push_back({std::to_string(13 + i) + ":00", -4, i % 2 ? 61 : 0});
    wx.daily.push_back({"01-0" + std::to_string(i + 1), -4, -4, 71});
  }
  context.weather = &wx;
  data::Snapshot data;
  data.values[data::Key::kCpuUsage] = {true, 42, "%", 0, "ok"};
  context.data_snapshot = &data;
  card.rows = {"cpu.usage", "memory.usage", "net.rx"};
  for (const auto kind : {config::WidgetType::kSchedule, config::WidgetType::kData,
                          config::WidgetType::kWeather}) {
    card.type = kind;
    CHECK(widget::Find(kind)->spans.size()==(kind==config::WidgetType::kData?3u:7u));
    for (const auto& span : widget::Find(kind)->spans) {
      CHECK(widget::Supports(kind, span));
      card.span_columns = span.columns;
      card.span_rows = span.rows;
      for (const int pitch : {48, 68, 84}) {
        card.width = pitch * span.columns - 8;
        card.height = pitch * span.rows - 8;
        for (const bool light : {false, true}) {
          context.widget_light_mode = light;
          const auto scene = app::BuildWidgetScene(context);
          const auto has = [&](const std::string& value) {
            return std::any_of(scene.commands.begin(), scene.commands.end(),
                               [&](const auto& cmd) { return cmd.text == value; });
          };
          CHECK(scene.commands.size() > 1);
          for (const auto& cmd : scene.commands) {
            if (cmd.op != scene::Op::kText) continue;
            CHECK(cmd.x >= 0 && cmd.y >= 0 && cmd.width > 0 && cmd.height > 0);
            CHECK(cmd.x + cmd.width <= card.width + 0.01);
            CHECK(cmd.y + cmd.height <= card.height + 0.01);
          }
          if (span.columns != 4 || span.rows != 4 || pitch < 68) continue;
          if (kind == config::WidgetType::kSchedule) {
            CHECK(has("Review") && has("Plan"));
            CHECK(has("12:59") && has("09:00"));
          }
          if (kind == config::WidgetType::kWeather) CHECK(has("18:00") && has("01-05"));
          if (kind == config::WidgetType::kData) {
            CHECK(has("42%") && has("--"));
            CHECK(!has("cpu.usage") && !has("net.rx"));
          }
        }
      }
    }
  }
}

// 在全部尺寸扫描任务行边界，防止标题吞掉展开按钮、满行遮挡添加或筛选挤占任务。
TEST_CASE(TodoCardHitRegionsDoNotOverlap) {
  config::Theme theme;
  config::Widget card;
  card.type = config::WidgetType::kTodo;
  card.list_id = "second";
  app::SceneContext ctx;
  ctx.theme = &theme;
  ctx.widget = &card;
  const auto& spans = widget::Find(card.type)->spans;
  CHECK_EQ(spans.size(), 7u);
  for (const auto& span : spans) {
    card.span_columns = span.columns;
    card.span_rows = span.rows;
    for (const int pitch : {48, 68, 84}) {
      card.width = pitch * span.columns - 8;
      card.height = pitch * span.rows - 8;
      for (int count = 0; count <= 14; ++count) {
        card.hide_done = count == 13;
        std::vector<content::Task> tasks{{"other", "first", "Other"}};
        for (int i = 0; i < count; ++i)
          tasks.push_back({std::to_string(i), "second", "Task", card.hide_done || (count == 14 && i == 1)});
        content::Store store({}, {{"first","One"}, {"second","Two"}}, tasks);
        ctx.content = &store;
        std::vector<widget::HitRegion> hits;
        const auto scene = app::BuildWidgetScene(ctx, &hits);
        auto has_text = [&](const std::string& text) {
          return std::any_of(scene.commands.begin(), scene.commands.end(),
                             [&](const auto& c) { return c.text == text; });
        };
        auto region = [&](const std::string& action) {
          return std::find_if(hits.begin(), hits.end(), [&](const auto& h) { return h.action == action; });
        };
        const auto open = region("todo.open"), title = region("todo.details"), add = region("todo.add");
        CHECK(open != hits.end() && title != hits.end() && add != hits.end());
        CHECK(!has_text("+") && region("todo.toggle:other") == hits.end());
        CHECK(add->height >= 14);
        if (span.columns == 4 && span.rows == 2) CHECK(open->x + open->width <= add->x + .01);
        else CHECK(open->x > title->x && add->y >= title->y + title->height - .01);
        for (auto a = hits.begin(); a != hits.end(); ++a) {
          CHECK(a->x >= 0 && a->y >= 0 && a->width > 0 && a->height > 0);
          CHECK(a->x + a->width <= card.width + .01 && a->y + a->height <= card.height + .01);
          for (auto b = a + 1; b != hits.end(); ++b) {
            CHECK(a->action != b->action);
            CHECK(a->x + a->width <= b->x + .01 || b->x + b->width <= a->x + .01 ||
                  a->y + a->height <= b->y + .01 || b->y + b->height <= a->y + .01);
          }
        }
        if (count == 0 || card.hide_done) {
          CHECK_EQ(add->label, "还没有待办，点击开始");
          CHECK(has_text(add->label));
          if (span.columns==1 && span.rows==1) {
            for (const auto& c:scene.commands) if (c.text==add->label) {
              // 首行容纳“还没有待办，”六个全角字，第二行保留完整字高。
              CHECK(c.wrap);
              CHECK(c.font_size*6 <= c.width);
              CHECK(c.font_size*3 <= c.height);
            }
          }
          CHECK(region("todo.toggle:0") == hits.end());
        } else {
          CHECK_EQ(add->label, "添加待办");
          const auto visible = std::count_if(hits.begin(), hits.end(),
              [](const auto& h) { return h.action.starts_with("todo.toggle:"); });
          CHECK_EQ(has_text("添加待办"), visible < count);
          if (count == 1 && card.height >= 128) CHECK_EQ(visible, 1);
        }
        if (count >= 13 && span.columns == 4 && span.rows == 4)
          CHECK(region("todo.toggle_hide") != hits.end());
      }
    }
  }
}

TEST_CASE(DesktopCardMaterialAndHitTargets093) {
  CHECK(window::UseFocusGlass(true,true,false,false,false));
  CHECK(!window::UseFocusGlass(true,true,false,true,false));
  CHECK(!window::UseFocusGlass(true,true,false,false,true));
  CHECK(!window::UseFocusGlass(true,true,true,false,false));
  CHECK(!window::UseFocusGlass(true,false,false,false,false));
  CHECK(!window::UseFocusGlass(false,true,false,false,false));
  const auto lunar = widget::LunarLabel({2026,12,12});
  CHECK(lunar.empty() || lunar == "冬月初四");
  config::Theme theme;
  config::Widget card;
  card.width = card.height = 163;
  card.span_columns = card.span_rows = 2;
  content::Store store({},{{"work","Tasks"}},{{"t","work","Task"}});
  card.list_id = "work";
  card.type = config::WidgetType::kTodo;
  app::SceneContext ctx;
  ctx.widget = &card;
  ctx.content = &store;
  ctx.theme = &theme;
  std::vector<widget::HitRegion> hits;
  auto scene = app::BuildWidgetScene(ctx,&hits);
  auto toggle = std::find_if(hits.begin(),hits.end(),[](const auto& h){return h.action=="todo.toggle:t";});
  CHECK(toggle != hits.end());
  CHECK(std::any_of(hits.begin(),hits.end(),[](const auto& h){return h.action=="todo.details";}));
  CHECK(std::any_of(hits.begin(),hits.end(),[&](const auto& h){
    return h.action=="todo.edit:t" && h.y==toggle->y && h.x>=toggle->x+toggle->width;
  }));
  for (bool light : {false,true}) {
    auto glass = scene;
    window::ApplyFocusGlass(glass,163,163,light,true);
    CHECK(glass.commands.size()==scene.commands.size()+1);
    for (size_t i=0;i<scene.commands.size();++i) {
      const auto& a=scene.commands[i];
      const auto& b=glass.commands[i+1];
      CHECK(a.x==b.x && a.y==b.y && a.width==b.width && a.height==b.height && a.text==b.text);
      CHECK(b.color.r==b.color.g && b.color.g==b.color.b);
    }
  }
  card.type = config::WidgetType::kHabit;
  card.settings_json = R"({"items":[{"name":"A"},{"name":"B"},{"name":"C"},{"name":"D"}]})";
  hits.clear();
  app::BuildWidgetScene(ctx,&hits);
  CHECK(hits.size()==4 && hits.back().action=="habit.toggle:3");
}

TEST_CASE(SmartStackManualDeadlineAndFocusPreemptPlayback) {
  config::Widget stack;
  stack.type=config::WidgetType::kSmartStack;
  stack.type_name="smart-stack";
  stack.stack_media_playing=true;
  const int64_t start=1893456000000LL;
  stack.settings_json=R"({"index":0,"last_rotate_ms":1893456000000,"children":[{"type":"clock"},{"type":"media"},{"type":"pomodoro","settings":{"running":true}}]})";
  const auto page=[&](int seconds) {
    const auto cards=widget::VisibleContainerChildren(stack,start+seconds*1000LL);
    return cards.empty()?config::WidgetType::kUnknown:cards[0].type;
  };
  CHECK(page(899)==config::WidgetType::kClock);
  CHECK(page(900)==config::WidgetType::kPomodoro);
  stack.settings_json.replace(stack.settings_json.find("true"),4,"false");
  CHECK(page(901)==config::WidgetType::kMedia);
  stack.settings_json.insert(1,R"("pinned":true,)");
  CHECK(page(902)==config::WidgetType::kClock);
}

TEST_CASE(WidgetSettingsKeepSnapshotsAcrossEditsAndShareSlideFilter) {
  config::Widget card;
  card.settings_json = R"({"offset":1})";
  const widget::Settings before(card);
  card.settings_json = R"({"offset":2})";
  CHECK_EQ(widget::Settings(card).GetInt("offset",0,0,2), 2);
  CHECK_EQ(before.GetInt("offset",0,0,2), 1);
  card.settings_json = "[]";
  CHECK(!widget::Settings(card).valid());
  CHECK(widget::IsSlideImage("Picture.WeBP"));
  CHECK(widget::IsSlideImage("file.JPEG"));
  CHECK(!widget::IsSlideImage("notjpeg"));
  CHECK(!widget::IsSlideImage("file.jpg.tmp"));
}
