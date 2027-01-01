#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dw::scene {

// 功能：宿主后台解码后的 BGRA 图片。id 用于绘制线程按内容复用 GPU 位图；
// 生命周期由 shared_ptr 管理，命令只读。
struct HostImage {
  uint64_t id = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t pitch = 0;
  std::vector<uint8_t> bgra;
  std::shared_ptr<const HostImage> muted_tile;
};

enum class Op {
  kRect,
  kRoundRect,
  kText,
  kImage,
  kLine,
  kCircle,
  kSvgIcon,  // 仅用于宿主内置图标，插件解析不接受此命令。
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
  // 仅宿主圆形命令使用，负数表示填充圆，0 到 1 表示顺时针环形进度。
  double ring_fraction = -1;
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
  bool fit_clock_line = false;  // 数字钟单行文字在最终字号下自适应。
  bool top_aligned = false;
  std::string image;  // 图片路径，或内置 SVG 图标名。
  // 仅宿主构造的场景可置 true：图片来自用户显式选择的系统文件（轮播）。插件
  // 场景反序列化不会设置该字段，仍只允许资源根内相对路径。
  bool system_path = false;
  // 后台解码完成的系统图片；绘制路径只上传，不 stat、不 WIC 解码。
  std::shared_ptr<const HostImage> image_data;
  // 仅宿主生成，沿贝塞尔填充区纵向渐变；不从插件协议读取。
  bool monochrome = false;
  bool color_sample = false;  // 失焦时仍保留取色器采样色。
  // 选中日期与勾选标记在玻璃态保留反向字形。
  float numeral_scale_y = 1;  // 主机数字钟字面调整，插件命令保持原比例。
  bool reverse_ink = false;
  bool emphasis = false;
  std::vector<float> chart_points;
  bool gradient = false;
  Color gradient_end;
  // Host-only group tile clip in final scene coordinates.
  struct Tile { double x=0,y=0,w=0,h=0,r=0; };
  Tile tile;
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
