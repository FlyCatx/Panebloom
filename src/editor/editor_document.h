// 模板文档的节点校验、序列化和保存。主要接口为 ParseDocument、SerializeDocument、ValidateDocument。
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

// 功能：为文档分配稳定唯一节点 ID。
// 规则：按类型前缀扫描现有数字后缀，从最大值加一开始并跳过已占用值；删除节点后
// 再新增不会与仍存在的节点或历史 ID 冲突。仅在 UI 线程修改文档时调用。
std::string AllocateNodeId(const Document& document, NodeType type);

// 功能：文档内容签名，用于判断“是否与已保存版本相同”。签名基于规范化 JSON，
// 不依赖撤销历史索引，因此撤销回已保存内容或从撤销点新建分支都能正确判断。
// 返回：有效文档返回非零 64 位 FNV-1a 值；无效文档返回 0。
uint64_t DocumentSignature(const Document& document);

// 功能：跟踪草稿与最近一次持久化内容是否一致。
// 生命周期：与编辑器窗口同寿命；保存成功、打开或新建时调用 MarkSaved。
class DirtyTracker {
 public:
  void MarkSaved(const Document& document);
  bool Dirty(const Document& document) const;
  void Reset();

 private:
  uint64_t saved_signature_ = 0;
  bool has_saved_ = false;
};

// 功能：把模板中的相对资源路径解析到配置根目录内。
// 参数：asset_root 是只读配置根；relative 必须是安全相对路径。
// 返回：路径存在且位于根内时写入 resolved 并返回 true；否则返回 false 和错误。
// 编辑器绘制和场景编译使用同一规则，避免“预览能显示、部署不显示”。
bool ResolveTemplateAsset(const std::filesystem::path& asset_root,
                          const std::string& relative,
                          std::filesystem::path* resolved, std::string* error);

// 功能：只做安全相对路径解析，不检查文件存在性/时间；绘制路径不得做文件 IO。
// 存在性、尺寸和解码失败由异步 ImageAssetService 报告。
bool ResolveTemplateRelative(const std::filesystem::path& asset_root,
                             const std::string& relative,
                             std::filesystem::path* resolved, std::string* error);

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
