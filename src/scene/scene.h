#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dw::scene {

enum class Op {
  kRect,
  kRoundRect,
  kText,
  kImage,
  kLine,
  kCircle,
};

struct Color {
  float r = 1;
  float g = 1;
  float b = 1;
  float a = 1;
};

struct Command {
  Op op = Op::kRect;
  double x = 0;
  double y = 0;
  double width = 0;
  double height = 0;
  double radius = 0;
  double line_width = 1;
  double center_x = 0;
  double center_y = 0;
  Color color;
  double opacity = 1.0;
  std::string text;
  std::string font_family;
  double font_size = 14;
  int font_weight = 400;
  std::string align = "left";
  bool wrap = true;
  std::string image;  // safe relative path
  std::string fit = "stretch";  // contain | stretch | none
};

struct Scene {
  Color clear{0, 0, 0, 0};
  std::vector<Command> commands;
};

struct Limits {
  size_t max_commands = 4096;
  size_t max_string_bytes = 64 * 1024;
  size_t max_json_bytes = 1024 * 1024;
  double max_coordinate = 1000000.0;
  int max_depth = 16;
};

struct Envelope {
  uint32_t session = 0;
  std::string instance_id;
  uint64_t generation = 0;
  Scene scene;
};

bool ValidateCommand(const Command& command, const Limits& limits, std::string* error);
bool ValidateScene(const Scene& scene, const Limits& limits, std::string* error);

std::string SerializeScene(const Scene& scene);
std::string SerializeEnvelope(const Envelope& envelope, const Limits& limits,
                              std::string* error);

// Strictly parses and validates a worker scene message. Unknown fields,
// unknown operations, non-finite numbers, out-of-range colors, unsafe image
// paths and excessive instruction/string counts are rejected.
bool ParseEnvelope(const std::string& json, const Limits& limits, Envelope* envelope,
                   std::string* error);

const char* OpName(Op op);

}  // namespace dw::scene
