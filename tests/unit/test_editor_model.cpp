// 功能：编辑器文档模型、脏状态、图片路径、工具条/属性面板布局与尺寸档位的行为测试。
// 这些测试直接驱动生产代码中的同一函数，不使用“源码包含某字符串”之类的伪断言。
#include "support/test_harness.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "editor/editor_document.h"
#include "editor/editor_layout.h"
#include "widget/widget_metrics.h"
#include "widget/scene_builder.h"
#include "common/path.h"
#include "gfx/image_decode.h"

using namespace dw;
using namespace test;
using namespace dw::app;

TEST_CASE(CompactWidgetScenesStayInsideActualWindowBounds) {
  config::Theme theme;
  for (config::WidgetType type : {config::WidgetType::kClock,
                                  config::WidgetType::kCalendar,
                                  config::WidgetType::kData,
                                  config::WidgetType::kGlass,
                                  config::WidgetType::kNote,
                                  config::WidgetType::kPomodoro,
                                  config::WidgetType::kBattery,
                                  config::WidgetType::kMedia,
                                  config::WidgetType::kQuickLaunch}) {
    for (const auto& span : {std::pair{1, 1}, std::pair{2, 1},
                             std::pair{1, 2}, std::pair{2, 2}}) {
      config::Widget widget;
      widget.type = type;
      widget.span_columns = span.first;
      widget.span_rows = span.second;
      widget.width = span.first == 1 ? 66 : 132;
      widget.height = span.second == 1 ? 66 : 132;
      widget.panel = true;
      SceneContext context;
      context.widget = &widget;
      context.theme = &theme;
      const scene::Scene scene = BuildWidgetScene(context);
      CHECK(!scene.commands.empty());
      // 单格系统卡有 32 段指标环；其他卡片继续限制命令数量。
      const bool single = span.first == 1 && span.second == 1;
      const bool dial = type == config::WidgetType::kClock && single;
      const bool ring = type == config::WidgetType::kData && single;
      const bool monitor=type==config::WidgetType::kData && span.first==2 && span.second==2;
      const bool timer = type == config::WidgetType::kPomodoro && span.first == 2 && span.second == 2;
      const bool battery = type == config::WidgetType::kBattery;
      const bool ticks = type == config::WidgetType::kClock && span.first == 2 && span.second == 2;
      CHECK(scene.commands.size() <= (monitor ? 10u : timer ? 12u : ticks ? 64u : ring ? 36u : 8u));
      bool has_content = false;
      for (const scene::Command& command : scene.commands) {
        if (command.op == scene::Op::kCircle) {
          CHECK(dial || timer || battery || monitor);
          if(monitor) CHECK(command.ring_fraction>=0 && command.ring_fraction<=1);
          if (timer || battery) {
            CHECK(command.ring_fraction > 0 && command.ring_fraction <= 1);
            CHECK(command.center_x >= command.radius + command.line_width/2);
            CHECK(command.center_y >= command.radius + command.line_width/2);
          }
          CHECK(command.center_x - command.radius >= 0);
          CHECK(command.center_y - command.radius >= 0);
          CHECK(command.center_x + command.radius <= widget.width);
          CHECK(command.center_y + command.radius <= widget.height);
          has_content = true;
          continue;
        }
        if (command.op == scene::Op::kLine) {
          CHECK(dial || ring || ticks);
          CHECK(command.x >= 0 && command.x <= widget.width);
          CHECK(command.y >= 0 && command.y <= widget.height);
          // 场景协议用 center_x/center_y 保存线段终点，渲染器从这里读取。
          CHECK(command.center_x > 0 && command.center_x < widget.width);
          CHECK(command.center_y > 0 && command.center_y < widget.height);
          if (ring) {
            const double cx = widget.width * 0.5;
            CHECK(std::abs(command.center_x - cx) <= widget.width * 0.25);
          }
          continue;
        }
        CHECK(command.op == scene::Op::kText || command.op == scene::Op::kRoundRect ||
              command.op == scene::Op::kSvgIcon);
        if (command.op == scene::Op::kText || command.op == scene::Op::kSvgIcon) {
          has_content = true;
        }
        CHECK(command.x >= 0 && command.y >= 0);
        CHECK(command.width > 0 && command.height > 0);
        CHECK(command.x + command.width <= widget.width + 0.01);
        CHECK(command.y + command.height <= widget.height + 0.01);
      }
      CHECK(has_content);
    }
  }
}

namespace {

editor::Document MakeDocument() {
  editor::Document document;
  document.template_id = "layout-template";
  document.width = 320;
  document.height = 180;
  editor::Node text;
  text.id = "text-1";
  text.type = editor::NodeType::kText;
  text.x = 10;
  text.y = 10;
  text.width = 120;
  text.height = 40;
  text.text = "hello";
  document.nodes.push_back(text);
  return document;
}

bool RegionsOverlap(const ui::RectF& a, const ui::RectF& b) {
  return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}

std::vector<int> AllCommands(const editor::ToolbarLayout& layout) {
  std::vector<int> ids;
  for (const auto& button : layout.buttons) ids.push_back(button.id);
  for (int id : layout.overflow) ids.push_back(id);
  return ids;
}

}  // namespace

TEST_CASE(EditorNodeIdsStayUniqueAcrossDeleteAndAdd) {
  editor::Document document = MakeDocument();
  editor::Node second;
  second.id = "text-2";
  second.type = editor::NodeType::kText;
  second.x = 10;
  second.y = 60;
  second.width = 120;
  second.height = 40;
  document.nodes.push_back(second);
  CHECK_EQ(editor::AllocateNodeId(document, editor::NodeType::kText), std::string("text-3"));

  // 删除中间节点后新增不能复用仍可能出现在历史里的 ID。
  document.nodes.erase(document.nodes.begin());
  const std::string next = editor::AllocateNodeId(document, editor::NodeType::kText);
  CHECK_EQ(next, std::string("text-3"));

  document.nodes.push_back(editor::Node{next, editor::NodeType::kText, 0, 0, 60, 20, "", "", "",
                                        0, 18, 400, "left", "", ""});
  CHECK_EQ(editor::AllocateNodeId(document, editor::NodeType::kText), std::string("text-4"));

  // 自定义 ID 不参与数字后缀推导，但分配器仍必须避开已占用值。
  document.nodes[0].id = "text-custom";
  document.nodes[1].id = "text-7";
  CHECK_EQ(editor::AllocateNodeId(document, editor::NodeType::kText), std::string("text-8"));
  CHECK_EQ(editor::AllocateNodeId(document, editor::NodeType::kImage), std::string("image-1"));
}

TEST_CASE(EditorDirtyTrackerUsesContentNotHistoryIndex) {
  editor::Document document = MakeDocument();
  editor::DirtyTracker tracker;
  CHECK(tracker.Dirty(document));
  tracker.MarkSaved(document);
  CHECK(!tracker.Dirty(document));

  editor::Document edited = document;
  edited.nodes[0].x = 42;
  CHECK(tracker.Dirty(edited));

  // 撤销回已保存内容：脏状态必须恢复为干净，而不是依赖历史索引。
  CHECK(!tracker.Dirty(document));

  // 从撤销点新建分支并再次保存，随后继续编辑应重新变脏。
  editor::Document branch = document;
  branch.nodes[0].text = "branch";
  tracker.MarkSaved(branch);
  CHECK(!tracker.Dirty(branch));
  branch.nodes[0].y = 30;
  CHECK(tracker.Dirty(branch));
  tracker.Reset();
  CHECK(tracker.Dirty(branch));
}

TEST_CASE(EditorSignaturesCoverFieldsAndInvalidDocuments) {
  editor::Document base = MakeDocument();
  const uint64_t signature = editor::DocumentSignature(base);
  CHECK(signature != 0);
  editor::Document changed = base;
  changed.nodes[0].color = "#FF0000";
  CHECK(editor::DocumentSignature(changed) != signature);
  changed = base;
  changed.nodes[0].image = "templates/x.png";
  CHECK(editor::DocumentSignature(changed) != signature);
  changed = base;
  changed.nodes[0].width = 0;
  CHECK_EQ(editor::DocumentSignature(changed), static_cast<uint64_t>(0));
}

TEST_CASE(EditorAssetsResolveInsideConfigRootOnly) {
  const std::filesystem::path root = WorkDir() / "editor-assets";
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  CHECK(path::EnsureDirectory(root / L"templates" / L"one", nullptr));
  CHECK(path::WriteFileAtomic(root / L"templates" / L"one" / L"pixel.png", "png", nullptr));

  std::filesystem::path resolved;
  std::string error;
  CHECK(editor::ResolveTemplateAsset(root, "templates/one/pixel.png", &resolved, &error));
  CHECK(resolved == root / L"templates" / L"one" / L"pixel.png");
  CHECK(!editor::ResolveTemplateAsset(root, "../outside.png", &resolved, &error));
  CHECK(!editor::ResolveTemplateAsset(root, "templates/one/missing.png", &resolved, &error));
  CHECK(!editor::ResolveTemplateAsset(root, "/absolute.png", &resolved, &error));
}

TEST_CASE(EditorSceneAndCanvasShareImagePathAndFitRules) {
  editor::Document document = MakeDocument();
  document.nodes[0].type = editor::NodeType::kImage;
  document.nodes[0].image = "templates/one/pixel.png";
  config::Theme theme;
  scene::Scene scene;
  editor::BuildTemplateScene(document, nullptr, 0, theme, &scene);
  const scene::Command* image = nullptr;
  for (const auto& command : scene.commands) {
    if (command.op == scene::Op::kImage) image = &command;
  }
  CHECK(image != nullptr);
  CHECK_EQ(image->image, std::string("templates/one/pixel.png"));
  CHECK_EQ(image->fit, std::string("contain"));

  const D2D1_RECT_F contain = gfx::FitImageRect(0, 0, 32, 16, "contain", 16, 16);
  CHECK_NEAR(contain.left, 8.0, 0.01);
  CHECK_NEAR(contain.right, 24.0, 0.01);
  const D2D1_RECT_F stretch = gfx::FitImageRect(0, 0, 32, 16, "stretch", 16, 16);
  CHECK_NEAR(stretch.left, 0.0, 0.01);
  CHECK_NEAR(stretch.right, 32.0, 0.01);
  const D2D1_RECT_F none = gfx::FitImageRect(0, 0, 8, 8, "none", 16, 16);
  CHECK_NEAR(none.left, -4.0, 0.01);
  CHECK_NEAR(none.right, 12.0, 0.01);
}

TEST_CASE(EditorLayoutHidesInspectorAndClearsItsHits) {
  const ui::RectF wide{0.0f, 0.0f, 1200.0f, 800.0f};
  const editor::EditorLayout wide_layout = editor::ComputeEditorLayout(wide);
  CHECK(wide_layout.inspector_visible);
  CHECK(wide_layout.center.right < wide_layout.inspector.left);
  CHECK(wide_layout.inspector.Width() > 200.0f);

  const ui::RectF narrow{0.0f, 0.0f, 900.0f, 640.0f};
  const editor::EditorLayout narrow_layout = editor::ComputeEditorLayout(narrow);
  CHECK(!narrow_layout.inspector_visible);
  CHECK_NEAR(narrow_layout.center.right, narrow.right - 28.0f, 0.01);
  // 属性面板隐藏后不得留下旧命中区域。
  const auto hidden_hits = editor::ComputeInspectorHits(narrow_layout.inspector, false, 10);
  CHECK(hidden_hits.empty());
  CHECK_EQ(editor::HitTestInspector(hidden_hits, 850.0f, 300.0f), -1);

  const auto hits = editor::ComputeInspectorHits(wide_layout.inspector, true, 10);
  CHECK(!hits.empty());
  CHECK_EQ(hits.front().id, editor::kInspectorX);
  const auto& first = hits.front().rect;
  CHECK_EQ(editor::HitTestInspector(hits, first.left + 4.0f, first.top + 4.0f), 0);
  CHECK_EQ(editor::HitTestInspector(hits, first.left - 40.0f, first.top), -1);
  // 面板高度不足时只产生放得下的行，多余的命中不会落到面板外。
  const ui::RectF short_panel{0.0f, 0.0f, 280.0f, 120.0f};
  CHECK(editor::ComputeInspectorHits(short_panel, true, 10).size() <= 2);
}

TEST_CASE(EditorToolbarOverflowsWithoutOverlappingZoomOrStatus) {
  const editor::ToolbarState state{true, false, false};

  const ui::RectF wide{0.0f, 0.0f, 1200.0f, 800.0f};
  const editor::ToolbarLayout wide_layout = editor::ComputeToolbarLayout(wide, state);
  CHECK_EQ(wide_layout.buttons.size(), static_cast<size_t>(7));
  CHECK(!wide_layout.has_overflow);
  CHECK(wide_layout.status_visible);
  for (size_t i = 0; i < wide_layout.buttons.size(); ++i) {
    CHECK(wide_layout.buttons[i].rect.Width() >= 64.0f);
    CHECK(wide_layout.buttons[i].rect.right <= wide_layout.zoom_out.left);
    CHECK(wide_layout.buttons[i].rect.Height() > 0.0f);
    const auto& rect = wide_layout.buttons[i].rect;
    CHECK_EQ(editor::HitTestToolbar(wide_layout, rect.left + 4.0f, rect.top + 4.0f),
             wide_layout.buttons[i].id);
    for (size_t j = i + 1; j < wide_layout.buttons.size(); ++j) {
      CHECK(!RegionsOverlap(rect, wide_layout.buttons[j].rect));
    }
  }
  CHECK(wide_layout.status.left >= wide_layout.buttons.back().rect.right);

  const ui::RectF narrow{0.0f, 0.0f, 700.0f, 640.0f};
  const editor::ToolbarLayout narrow_layout = editor::ComputeToolbarLayout(narrow, state);
  CHECK(narrow_layout.has_overflow);
  CHECK(!narrow_layout.overflow.empty());
  CHECK(!narrow_layout.status_visible);
  CHECK(narrow_layout.overflow_button.right <= narrow_layout.zoom_out.left);
  // 所有命令必须仍然可达：直接显示或位于溢出菜单中，且各出现一次。
  std::vector<int> commands = AllCommands(narrow_layout);
  std::sort(commands.begin(), commands.end());
  const std::vector<int> expected = {editor::kCommandNew,   editor::kCommandOpen,
                                     editor::kCommandSave,  editor::kCommandUndo,
                                     editor::kCommandRedo,  editor::kCommandPreview,
                                     editor::kCommandDeploy};
  CHECK(commands == expected);
  CHECK_EQ(editor::HitTestToolbar(narrow_layout, narrow_layout.overflow_button.left + 4.0f,
                                  narrow_layout.overflow_button.top + 4.0f),
           editor::kCommandOverflow);
  // 溢出按钮与可见按钮、缩放控件都不重叠。
  CHECK(narrow_layout.overflow_button.right <= narrow_layout.zoom_out.left);
  for (const auto& button : narrow_layout.buttons) {
    CHECK(!RegionsOverlap(button.rect, narrow_layout.overflow_button));
    CHECK(button.rect.right <= narrow_layout.overflow_button.left);
  }
}

TEST_CASE(WidgetSizeTiersRaiseMinimumFontAndLimitRows) {
  CHECK(widget_layout::TierFor(200.0, 120.0) == widget_layout::SizeTier::kSmall);
  CHECK(widget_layout::TierFor(300.0, 220.0) == widget_layout::SizeTier::kMedium);
  CHECK(widget_layout::TierFor(420.0, 320.0) == widget_layout::SizeTier::kLarge);
  CHECK(widget_layout::TierFor(420.0, 150.0) == widget_layout::SizeTier::kSmall);

  CHECK_NEAR(widget_layout::ClampBodyFont(9.0, widget_layout::SizeTier::kSmall), 11.0, 0.01);
  CHECK_NEAR(widget_layout::ClampBodyFont(18.0, widget_layout::SizeTier::kSmall), 18.0, 0.01);
  CHECK_NEAR(widget_layout::ClampBodyFont(9.0, widget_layout::SizeTier::kLarge), 13.0, 0.01);

  CHECK_EQ(widget_layout::DataRowLimit(widget_layout::SizeTier::kSmall, 5), 2);
  CHECK_EQ(widget_layout::DataRowLimit(widget_layout::SizeTier::kMedium, 5), 4);
  CHECK_EQ(widget_layout::DataRowLimit(widget_layout::SizeTier::kLarge, 5), 5);
  CHECK_EQ(widget_layout::DataRowLimit(widget_layout::SizeTier::kSmall, 0), 0);
  CHECK(widget_layout::ShowSecondaryDetails(widget_layout::SizeTier::kMedium));
  CHECK(!widget_layout::ShowSecondaryDetails(widget_layout::SizeTier::kSmall));
}
