#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "config/config.h"
#include "data/data.h"
#include "scene/scene.h"

namespace dw::app::editor {

enum class NodeType { kText, kRect, kImage, kDataText };

struct Node {
  std::string id;
  NodeType type = NodeType::kText;
  double x = 0;
  double y = 0;
  double width = 120;
  double height = 40;
  std::string text;
  // #RRGGBB 或 #RRGGBBAA；空表示类型默认。
  std::string color;
  std::string fill;
  double radius = 0;
  double font_size = 18;
  int font_weight = 400;
  std::string align = "left";
  std::string image;  // 相对 config 目录的受限路径
  // clock.localTime、clock.localDate、data.cpu、data.memory、data.netRx
  std::string binding;
};

struct Document {
  int schema_version = 1;
  std::string template_id;
  double width = 320;
  double height = 180;
  std::vector<Node> nodes;
};

// 功能：严格解析模板 JSON，限制大小、深度、节点数、重复 ID、坐标和资源路径。
bool ParseDocument(const std::string& text, Document* document, std::string* error);
std::string SerializeDocument(const Document& document, std::string* error);
bool ValidateDocument(const Document& document, std::string* error);

// 功能：用户数据目录下的 templates 仓库。保存使用临时文件后原子替换。
std::filesystem::path TemplatesDirectory(const std::filesystem::path& data_dir);
bool SaveDocument(const std::filesystem::path& directory, const Document& document,
                  std::string* error);
bool LoadDocument(const std::filesystem::path& path, Document* document, std::string* error);
std::vector<std::string> ListTemplateIds(const std::filesystem::path& directory);
std::string NewTemplateId();

// 功能：把模板节点编译为现有渲染器的场景命令；预览与部署共用该函数。
// data 可以为空，缺失绑定显示明确空态而不是伪造数值。
void BuildTemplateScene(const Document& document, const data::Snapshot* data,
                        int64_t now_unix_ms, const config::Theme& theme,
                        scene::Scene* output);

// 功能：模板是否包含需要每秒刷新的时钟绑定。
bool NeedsClockRefresh(const Document& document);

}  // namespace dw::app::editor
