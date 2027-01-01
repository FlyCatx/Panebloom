/*
 * 功能：原生组件模板文档的解析、校验、保存和场景编译。
 * 结构：Document 只含纯数据节点；BuildTemplateScene 输出现有 scene::Command。
 * 主要函数：ParseDocument、SerializeDocument、SaveDocument、BuildTemplateScene。
 * 线程：文档只在 UI 线程修改；编译不读磁盘、不执行脚本。
 */
#include "editor/editor_document.h"

#include <cJSON.h>
#include <objbase.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cwchar>
#include <fstream>
#include <set>

#include "common/json.h"
#include "common/path.h"
#include "common/strings.h"
#include "common/time_util.h"

namespace dw::app::editor {
namespace {

constexpr size_t kMaxDocumentBytes = 1024 * 1024;
constexpr size_t kMaxTextBytes = 16 * 1024;
constexpr int kMaxNodes = 64;

bool CheckId(const std::string& id) {
  if (id.empty() || id.size() > 64) return false;
  for (char c : id) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

bool ParseNodeType(const std::string& text, NodeType* type) {
  if (text == "text") {
    *type = NodeType::kText;
  } else if (text == "rect") {
    *type = NodeType::kRect;
  } else if (text == "image") {
    *type = NodeType::kImage;
  } else if (text == "dataText" || text == "data") {
    *type = NodeType::kDataText;
  } else {
    return false;
  }
  return true;
}

const char* NodeTypeName(NodeType type) {
  switch (type) {
    case NodeType::kText: return "text";
    case NodeType::kRect: return "rect";
    case NodeType::kImage: return "image";
    case NodeType::kDataText: return "dataText";
  }
  return "text";
}

bool ColorValid(const std::string& text) {
  if (text.empty()) return true;
  if (text.size() != 7 && text.size() != 9) return false;
  if (text[0] != '#') return false;
  for (size_t i = 1; i < text.size(); ++i) {
    const char c = text[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

scene::Color ParseColor(const std::string& text, const scene::Color& fallback) {
  config::Color parsed;
  if (text.empty() || !config::ParseColorHex(text, &parsed)) return fallback;
  return scene::Color{parsed.r, parsed.g, parsed.b, parsed.a};
}

std::string ClockText(int64_t now_unix_ms, bool date_only) {
  const time_t seconds = static_cast<time_t>(now_unix_ms / 1000);
  tm local{};
  if (localtime_s(&local, &seconds) != 0) return "--";
  char buffer[64] = {};
  if (date_only) {
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", local.tm_year + 1900,
                  local.tm_mon + 1, local.tm_mday);
  } else {
    std::snprintf(buffer, sizeof(buffer), "%02d:%02d", local.tm_hour, local.tm_min);
  }
  return buffer;
}

std::string DataText(const data::Snapshot* snapshot, const std::string& binding) {
  if (!snapshot) return "--";
  data::Key key = data::Key::kCpuUsage;
  if (binding == "data.memory") {
    key = data::Key::kMemoryUsage;
  } else if (binding == "data.netRx") {
    key = data::Key::kNetRx;
  } else if (binding != "data.cpu") {
    return "--";
  }
  const data::Value* value = snapshot->Get(key);
  if (!value || !value->valid) return "--";
  char buffer[64] = {};
  if (key == data::Key::kNetRx) {
    std::snprintf(buffer, sizeof(buffer), "%.1f KB/s", value->value / 1024.0);
  } else {
    std::snprintf(buffer, sizeof(buffer), "%.0f%%", value->value);
  }
  return buffer;
}

std::string BindingText(const Node& node, const data::Snapshot* data, int64_t now) {
  if (node.binding == "clock.localTime") return ClockText(now, false);
  if (node.binding == "clock.localDate") return ClockText(now, true);
  if (node.binding.rfind("data.", 0) == 0) return DataText(data, node.binding);
  return node.text;
}

}  // namespace

bool ValidateDocument(const Document& document, std::string* error) {
  auto fail = [&](const std::string& message) {
    if (error) *error = message;
    return false;
  };
  if (document.schema_version != 1) return fail("unsupported template schema version");
  if (!CheckId(document.template_id)) return fail("invalid template id");
  if (!std::isfinite(document.width) || !std::isfinite(document.height) ||
      document.width < 16 || document.width > 4096 || document.height < 16 ||
      document.height > 4096) {
    return fail("template canvas is outside 16..4096 DIP");
  }
  if (document.nodes.size() > static_cast<size_t>(kMaxNodes)) {
    return fail("template has too many nodes");
  }
  std::set<std::string> ids;
  for (const Node& node : document.nodes) {
    if (!CheckId(node.id)) return fail("invalid node id");
    if (!ids.insert(node.id).second) return fail("duplicate node id: " + node.id);
    if (!std::isfinite(node.x) || !std::isfinite(node.y) || !std::isfinite(node.width) ||
        !std::isfinite(node.height) || node.width < 1 || node.height < 1 ||
        node.x < 0 || node.y < 0 || node.x + node.width > document.width + 0.01 ||
        node.y + node.height > document.height + 0.01) {
      return fail("node bounds are outside the canvas: " + node.id);
    }
    if (node.text.size() > kMaxTextBytes) return fail("node text is too long");
    if (!ColorValid(node.color) || !ColorValid(node.fill)) return fail("invalid node color");
    if (!std::isfinite(node.radius) || node.radius < 0 || node.radius > 256) {
      return fail("invalid node radius");
    }
    if (!std::isfinite(node.font_size) || node.font_size < 6 || node.font_size > 256) {
      return fail("invalid node font size");
    }
    if (node.type == NodeType::kImage) {
      std::filesystem::path safe;
      std::string path_error;
      if (!path::SafeRelativePath(node.image, &safe, &path_error)) {
        return fail("unsafe image path: " + path_error);
      }
    }
    if (!node.binding.empty() && node.binding != "clock.localTime" &&
        node.binding != "clock.localDate" && node.binding != "data.cpu" &&
        node.binding != "data.memory" && node.binding != "data.netRx") {
      return fail("unsupported data binding: " + node.binding);
    }
  }
  return true;
}

bool ParseDocument(const std::string& text, Document* document, std::string* error) {
  if (!document) return false;
  if (text.size() > kMaxDocumentBytes) {
    if (error) *error = "template file is too large";
    return false;
  }
  json::Limits limits;
  limits.max_bytes = kMaxDocumentBytes;
  limits.max_string_bytes = kMaxTextBytes;
  limits.max_depth = 16;
  json::Document root;
  std::string parse_error;
  if (!json::Document::Parse(text, limits, &root, &parse_error)) {
    if (error) *error = "template JSON: " + parse_error;
    return false;
  }
  const cJSON* object = root.root();
  if (!cJSON_IsObject(object)) {
    if (error) *error = "template root must be an object";
    return false;
  }
  Document parsed;
  if (!json::GetInt(object, "schemaVersion", "template", &parsed.schema_version,
                    &parse_error) ||
      !json::GetString(object, "templateId", "template", &parsed.template_id,
                       &parse_error)) {
    if (error) *error = parse_error;
    return false;
  }
  const cJSON* canvas = cJSON_GetObjectItemCaseSensitive(object, "canvas");
  if (!cJSON_IsObject(canvas) ||
      !json::GetNumber(canvas, "widthDip", "template.canvas", &parsed.width, &parse_error) ||
      !json::GetNumber(canvas, "heightDip", "template.canvas", &parsed.height,
                       &parse_error)) {
    if (error) *error = parse_error.empty() ? "template.canvas is required" : parse_error;
    return false;
  }
  const cJSON* nodes = cJSON_GetObjectItemCaseSensitive(object, "nodes");
  if (!cJSON_IsArray(nodes)) {
    if (error) *error = "template.nodes must be an array";
    return false;
  }
  if (cJSON_GetArraySize(nodes) > kMaxNodes) {
    if (error) *error = "template has too many nodes";
    return false;
  }
  for (const cJSON* item = nodes->child; item; item = item->next) {
    if (!cJSON_IsObject(item)) {
      if (error) *error = "template node must be an object";
      return false;
    }
    Node node;
    std::string type_name;
    if (!json::GetString(item, "id", "template.nodes", &node.id, &parse_error) ||
        !json::GetString(item, "type", "template.nodes", &type_name, &parse_error) ||
        !ParseNodeType(type_name, &node.type)) {
      if (error) *error = parse_error.empty() ? "invalid template node type" : parse_error;
      return false;
    }
    const cJSON* bounds = cJSON_GetObjectItemCaseSensitive(item, "bounds");
    if (!cJSON_IsArray(bounds) || cJSON_GetArraySize(bounds) != 4) {
      if (error) *error = "template node bounds must contain x, y, width, height";
      return false;
    }
    double values[4] = {};
    int index = 0;
    for (const cJSON* value = bounds->child; value && index < 4; value = value->next) {
      if (!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble)) {
        if (error) *error = "template node bounds must be finite numbers";
        return false;
      }
      values[index++] = value->valuedouble;
    }
    node.x = values[0];
    node.y = values[1];
    node.width = values[2];
    node.height = values[3];
    json::GetString(item, "text", "template.nodes", &node.text, &parse_error);
    json::GetString(item, "color", "template.nodes", &node.color, &parse_error);
    json::GetString(item, "fill", "template.nodes", &node.fill, &parse_error);
    json::GetString(item, "align", "template.nodes", &node.align, &parse_error);
    json::GetString(item, "image", "template.nodes", &node.image, &parse_error);
    json::GetString(item, "binding", "template.nodes", &node.binding, &parse_error);
    json::GetNumber(item, "radius", "template.nodes", &node.radius, &parse_error);
    const cJSON* style = cJSON_GetObjectItemCaseSensitive(item, "style");
    if (cJSON_IsObject(style)) {
      json::GetString(style, "color", "template.nodes.style", &node.color, &parse_error);
      json::GetString(style, "fill", "template.nodes.style", &node.fill, &parse_error);
      json::GetString(style, "align", "template.nodes.style", &node.align, &parse_error);
      json::GetNumber(style, "fontSizeDip", "template.nodes.style", &node.font_size,
                      &parse_error);
      json::GetInt(style, "fontWeight", "template.nodes.style", &node.font_weight,
                   &parse_error);
    }
    parsed.nodes.push_back(std::move(node));
  }
  if (!ValidateDocument(parsed, error)) return false;
  *document = std::move(parsed);
  return true;
}

std::string SerializeDocument(const Document& document, std::string* error) {
  if (!ValidateDocument(document, error)) return {};
  cJSON* root = cJSON_CreateObject();
  if (!root) {
    if (error) *error = "cannot allocate template JSON";
    return {};
  }
  cJSON_AddNumberToObject(root, "schemaVersion", document.schema_version);
  cJSON_AddStringToObject(root, "templateId", document.template_id.c_str());
  cJSON* canvas = cJSON_AddObjectToObject(root, "canvas");
  cJSON_AddNumberToObject(canvas, "widthDip", document.width);
  cJSON_AddNumberToObject(canvas, "heightDip", document.height);
  cJSON* nodes = cJSON_AddArrayToObject(root, "nodes");
  for (const Node& node : document.nodes) {
    cJSON* item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "id", node.id.c_str());
    cJSON_AddStringToObject(item, "type", NodeTypeName(node.type));
    cJSON* bounds = cJSON_AddArrayToObject(item, "bounds");
    cJSON_AddItemToArray(bounds, cJSON_CreateNumber(node.x));
    cJSON_AddItemToArray(bounds, cJSON_CreateNumber(node.y));
    cJSON_AddItemToArray(bounds, cJSON_CreateNumber(node.width));
    cJSON_AddItemToArray(bounds, cJSON_CreateNumber(node.height));
    if (!node.text.empty()) cJSON_AddStringToObject(item, "text", node.text.c_str());
    if (!node.color.empty()) cJSON_AddStringToObject(item, "color", node.color.c_str());
    if (!node.fill.empty()) cJSON_AddStringToObject(item, "fill", node.fill.c_str());
    if (!node.align.empty() && node.align != "left") {
      cJSON_AddStringToObject(item, "align", node.align.c_str());
    }
    if (!node.image.empty()) cJSON_AddStringToObject(item, "image", node.image.c_str());
    if (!node.binding.empty()) {
      cJSON_AddStringToObject(item, "binding", node.binding.c_str());
    }
    if (node.radius > 0) cJSON_AddNumberToObject(item, "radius", node.radius);
    cJSON* style = cJSON_AddObjectToObject(item, "style");
    cJSON_AddNumberToObject(style, "fontSizeDip", node.font_size);
    cJSON_AddNumberToObject(style, "fontWeight", node.font_weight);
    cJSON_AddItemToArray(nodes, item);
  }
  cJSON_AddArrayToObject(root, "resources");
  const std::string output = json::PrintUnformatted(root);
  cJSON_Delete(root);
  return output;
}

std::string AllocateNodeId(const Document& document, NodeType type) {
  const char* prefix = "node";
  switch (type) {
    case NodeType::kText: prefix = "text"; break;
    case NodeType::kRect: prefix = "rect"; break;
    case NodeType::kImage: prefix = "image"; break;
    case NodeType::kDataText: prefix = "data"; break;
  }
  const std::string stem = std::string(prefix) + "-";
  std::set<std::string> used;
  uint64_t next = 1;
  for (const Node& node : document.nodes) {
    used.insert(node.id);
    if (node.id.rfind(stem, 0) != 0) continue;
    const std::string suffix = node.id.substr(stem.size());
    if (suffix.empty()) continue;
    uint64_t value = 0;
    bool digits = true;
    for (char c : suffix) {
      if (c < '0' || c > '9' || value > 1000000000ull) {
        digits = false;
        break;
      }
      value = value * 10 + static_cast<uint64_t>(c - '0');
    }
    if (digits && value >= next) next = value + 1;
  }
  // 已有节点可能使用了自定义 ID；继续递增直到找到空位，保证文档校验不会重复。
  while (used.count(stem + std::to_string(next)) != 0) ++next;
  return stem + std::to_string(next);
}

uint64_t DocumentSignature(const Document& document) {
  std::string error;
  const std::string serialized = SerializeDocument(document, &error);
  if (serialized.empty()) return 0;
  // FNV-1a 64：只用于本地脏状态比较，不作为安全或去重哈希。
  uint64_t hash = 1469598103934665603ull;
  for (unsigned char c : serialized) {
    hash ^= static_cast<uint64_t>(c);
    hash *= 1099511628211ull;
  }
  return hash == 0 ? 1 : hash;
}

void DirtyTracker::MarkSaved(const Document& document) {
  saved_signature_ = DocumentSignature(document);
  has_saved_ = saved_signature_ != 0;
}

bool DirtyTracker::Dirty(const Document& document) const {
  if (!has_saved_) return true;
  return DocumentSignature(document) != saved_signature_;
}

void DirtyTracker::Reset() {
  saved_signature_ = 0;
  has_saved_ = false;
}

bool ResolveTemplateRelative(const std::filesystem::path& asset_root,
                             const std::string& relative,
                             std::filesystem::path* resolved, std::string* error) {
  if (!resolved) {
    if (error) *error = "no output path";
    return false;
  }
  std::filesystem::path safe;
  std::string path_error;
  if (!path::SafeRelativePath(relative, &safe, &path_error)) {
    if (error) *error = "unsafe image path: " + path_error;
    return false;
  }
  const std::filesystem::path full = asset_root / safe;
  if (!path::IsWithin(asset_root, full)) {
    if (error) *error = "image path escapes the config directory";
    return false;
  }
  *resolved = full;
  return true;
}

bool ResolveTemplateAsset(const std::filesystem::path& asset_root,
                          const std::string& relative,
                          std::filesystem::path* resolved, std::string* error) {
  if (!ResolveTemplateRelative(asset_root, relative, resolved, error)) return false;
  if (!path::PathExists(*resolved)) {
    if (error) *error = "image does not exist: " + relative;
    return false;
  }
  return true;
}

std::filesystem::path TemplatesDirectory(const std::filesystem::path& data_dir) {
  return data_dir / L"templates";
}

bool SaveDocument(const std::filesystem::path& directory, const Document& document,
                  std::string* error) {
  if (!ValidateDocument(document, error)) return false;
  const std::string content = SerializeDocument(document, error);
  if (content.empty()) return false;
  std::string mkdir_error;
  if (!path::EnsureDirectory(directory, &mkdir_error)) {
    if (error) *error = mkdir_error;
    return false;
  }
  const std::filesystem::path path = directory / (document.template_id + ".json");
  if (!path::IsWithin(directory, path)) {
    if (error) *error = "template path escapes its directory";
    return false;
  }
  return path::WriteFileAtomic(path, content, error);
}

bool LoadDocument(const std::filesystem::path& path, Document* document, std::string* error) {
  std::string content;
  if (!path::ReadFileToString(path, kMaxDocumentBytes, &content, error)) return false;
  return ParseDocument(content, document, error);
}

std::vector<std::string> ListTemplateIds(const std::filesystem::path& directory) {
  std::vector<std::string> ids;
  std::error_code ec;
  if (!std::filesystem::is_directory(directory, ec)) return ids;
  for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
    if (ec) break;
    if (!entry.is_regular_file()) continue;
    if (entry.path().extension() != L".json") continue;
    ids.push_back(Utf16ToUtf8(entry.path().stem().wstring()));
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

std::string NewTemplateId() {
  wchar_t buffer[40] = {};
  GUID guid{};
  if (SUCCEEDED(CoCreateGuid(&guid))) {
    swprintf_s(buffer, L"template-%08x%04x", guid.Data1,
               static_cast<unsigned>((guid.Data2 << 16) | guid.Data3));
    return Utf16ToUtf8(buffer);
  }
  const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
  return "template-" + std::to_string(now);
}

void BuildTemplateScene(const Document& document, const data::Snapshot* data,
                        int64_t now_unix_ms, const config::Theme& theme,
                        scene::Scene* output) {
  if (!output) return;
  output->clear = scene::Color{0, 0, 0, 0};
  output->commands.clear();
  const scene::Color default_text{theme.text.r, theme.text.g, theme.text.b, theme.text.a};
  const scene::Color default_fill = ParseColor("#1E1E1E", scene::Color{0.12f, 0.12f, 0.12f, 1.0f});
  for (const Node& node : document.nodes) {
    if (node.type == NodeType::kRect) {
      scene::Command command;
      command.op = node.radius > 0 ? scene::Op::kRoundRect : scene::Op::kRect;
      command.x = node.x;
      command.y = node.y;
      command.width = node.width;
      command.height = node.height;
      command.radius = node.radius;
      command.color = ParseColor(node.fill, default_fill);
      output->commands.push_back(std::move(command));
      continue;
    }
    if (node.type == NodeType::kImage) {
      scene::Command command;
      command.op = scene::Op::kImage;
      command.x = node.x;
      command.y = node.y;
      command.width = node.width;
      command.height = node.height;
      command.image = node.image;
      command.fit = "contain";
      command.opacity = 1.0;
      output->commands.push_back(std::move(command));
      continue;
    }
    if (!node.fill.empty()) {
      scene::Command background;
      background.op = node.radius > 0 ? scene::Op::kRoundRect : scene::Op::kRect;
      background.x = node.x;
      background.y = node.y;
      background.width = node.width;
      background.height = node.height;
      background.radius = node.radius;
      background.color = ParseColor(node.fill, default_fill);
      output->commands.push_back(std::move(background));
    }
    scene::Command text;
    text.op = scene::Op::kText;
    text.x = node.x;
    text.y = node.y;
    text.width = node.width;
    text.height = node.height;
    text.text = BindingText(node, data, now_unix_ms);
    text.color = ParseColor(node.color, default_text);
    text.font_family = theme.font_family;
    text.font_size = node.font_size;
    text.font_weight = node.font_weight;
    text.align = node.align.empty() ? "left" : node.align;
    text.wrap = true;
    output->commands.push_back(std::move(text));
  }
}

bool NeedsClockRefresh(const Document& document) {
  for (const Node& node : document.nodes) {
    if (node.binding == "clock.localTime") return true;
  }
  return false;
}

}  // namespace dw::app::editor
