#include "support/test_harness.h"

#include <cmath>

#include "common/json.h"
#include "scene/scene.h"
using namespace dw;
using namespace test;


namespace {

scene::Scene ExampleScene() {
  scene::Scene output;
  output.clear = scene::Color{0, 0, 0, 0};
  scene::Command rect;
  rect.op = scene::Op::kRect;
  rect.x = 1;
  rect.y = 2;
  rect.width = 30;
  rect.height = 40;
  rect.color = scene::Color{0.2f, 0.4f, 0.6f, 0.8f};
  output.commands.push_back(rect);
  scene::Command text;
  text.op = scene::Op::kText;
  text.x = 2;
  text.y = 3;
  text.width = 100;
  text.height = 20;
  text.text = "hello \xE4\xB8\xAD";
  text.font_family = "Segoe UI";
  text.font_size = 14;
  text.font_weight = 600;
  text.align = "center";
  text.color = scene::Color{1, 1, 1, 1};
  output.commands.push_back(text);
  scene::Command image;
  image.op = scene::Op::kImage;
  image.x = 0;
  image.y = 0;
  image.width = 10;
  image.height = 10;
  image.image = "assets/pixel.png";
  image.opacity = 0.5;
  output.commands.push_back(image);
  scene::Command line;
  line.op = scene::Op::kLine;
  line.x = 0;
  line.y = 0;
  line.center_x = 10;
  line.center_y = 10;
  line.line_width = 2;
  line.color = scene::Color{1, 0, 0, 1};
  output.commands.push_back(line);
  scene::Command circle;
  circle.op = scene::Op::kCircle;
  circle.center_x = 5;
  circle.center_y = 5;
  circle.radius = 3;
  circle.color = scene::Color{0, 1, 0, 1};
  output.commands.push_back(circle);
  return output;
}

}  // namespace


TEST_CASE(SceneRoundTrips) {
  scene::Envelope envelope;
  envelope.session = 7;
  envelope.instance_id = "instance-a";
  envelope.generation = 42;
  envelope.scene = ExampleScene();
  scene::Limits limits;
  std::string error;
  const std::string text = scene::SerializeEnvelope(envelope, limits, &error);
  CHECK(!text.empty());
  scene::Envelope parsed;
  CHECK(scene::ParseEnvelope(text, limits, &parsed, &error));
  CHECK_EQ(parsed.session, 7u);
  CHECK_EQ(parsed.instance_id, std::string("instance-a"));
  CHECK_EQ(parsed.generation, 42u);
  CHECK_EQ(parsed.scene.commands.size(), static_cast<size_t>(5));
  CHECK_EQ(parsed.scene.commands[1].text, std::string("hello \xE4\xB8\xAD"));
  CHECK_EQ(parsed.scene.commands[2].image, std::string("assets/pixel.png"));
}

TEST_CASE(SceneRejectsMalformedCommands) {
  scene::Limits limits;
  scene::Envelope envelope;
  std::string error;
  CHECK(!scene::ParseEnvelope(
      "{\"session\":1,\"instance\":\"a\",\"generation\":1,\"scene\":{\"clear\":[0,0,0,0],"
      "\"commands\":[{\"op\":\"bogus\"}]}}",
      limits, &envelope, &error));
  CHECK(!scene::ParseEnvelope(
      "{\"session\":1,\"instance\":\"a\",\"generation\":1,\"scene\":{\"clear\":[0,0,0,0],"
      "\"commands\":[{\"op\":\"rect\",\"x\":0,\"y\":0,\"w\":1,\"h\":1,"
      "\"color\":[1,1,1,1],\"extra\":1}]}}",
      limits, &envelope, &error));
  CHECK(!scene::ParseEnvelope(
      "{\"session\":1,\"instance\":\"a\",\"generation\":1,\"scene\":{\"clear\":[0,0,0,0],"
      "\"commands\":[{\"op\":\"image\",\"x\":0,\"y\":0,\"w\":1,\"h\":1,"
      "\"src\":\"../secret.png\"}]}}",
      limits, &envelope, &error));
  CHECK(!scene::ParseEnvelope(
      "{\"session\":1,\"instance\":\"a\",\"generation\":1,\"scene\":{\"clear\":[0,0,0,0],"
      "\"commands\":[{\"op\":\"rect\",\"x\":0,\"y\":0,\"w\":1,\"h\":1,"
      "\"color\":[2,0,0,1]}]}}",
      limits, &envelope, &error));
}

TEST_CASE(SceneValidatesHostSystemImagePaths) {
  scene::Command image;
  image.op = scene::Op::kImage;
  image.width = 100;
  image.height = 80;
  image.fit = "contain";
  std::string error;
  image.system_path = true;
  image.image = "C:\\Users\\Public\\Pictures\\sample.png";
  CHECK(scene::ValidateCommand(image, scene::Limits{}, &error));
  image.image = "relative\\sample.png";
  CHECK(!scene::ValidateCommand(image, scene::Limits{}, &error));
  image.image = "C:\\Users\\Public\\Pictures\\sample.txt";
  CHECK(!scene::ValidateCommand(image, scene::Limits{}, &error));
  // 插件场景不能设置 system_path；绝对路径仍按安全相对路径规则拒绝。
  image.system_path = false;
  image.image = "C:\\Users\\Public\\Pictures\\sample.png";
  CHECK(!scene::ValidateCommand(image, scene::Limits{}, &error));
  image.image = "wallpaper/sample.png";
  CHECK(scene::ValidateCommand(image, scene::Limits{}, &error));

  auto host = std::make_shared<scene::HostImage>();
  host->id = 7;
  host->width = 2;
  host->height = 2;
  host->pitch = 8;
  host->bgra.assign(16, 0x80);
  image.system_path = false;
  image.image.clear();
  image.image_data = host;
  CHECK(scene::ValidateCommand(image, scene::Limits{}, &error));
  host->bgra.resize(8);
  CHECK(!scene::ValidateCommand(image, scene::Limits{}, &error));
}

TEST_CASE(SceneRejectsNonFiniteAndOversize) {
  scene::Limits limits;
  scene::Envelope envelope;
  std::string error;
  CHECK(!scene::ParseEnvelope(
      "{\"session\":1,\"instance\":\"a\",\"generation\":1,\"scene\":{\"clear\":[0,0,0,0],"
      "\"commands\":[{\"op\":\"rect\",\"x\":1e9999,\"y\":0,\"w\":1,\"h\":1,"
      "\"color\":[1,1,1,1]}]}}",
      limits, &envelope, &error));
  limits.max_commands = 2;
  scene::Envelope too_many;
  too_many.session = 1;
  too_many.instance_id = "a";
  too_many.scene = ExampleScene();
  CHECK(scene::SerializeEnvelope(too_many, limits, &error).empty());
}

TEST_CASE(SceneRejectsOversizeText) {
  scene::Limits limits;
  limits.max_string_bytes = 8;
  scene::Envelope envelope;
  envelope.session = 1;
  envelope.instance_id = "a";
  scene::Scene scene_value;
  scene::Command text;
  text.op = scene::Op::kText;
  text.width = 10;
  text.height = 10;
  text.text = "0123456789";
  text.color = scene::Color{1, 1, 1, 1};
  scene_value.commands.push_back(text);
  envelope.scene = scene_value;
  std::string error;
  CHECK(scene::SerializeEnvelope(envelope, limits, &error).empty());
}
