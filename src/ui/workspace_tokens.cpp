#include "i18n/localization.h"
#include "ui/workspace_tokens.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

#include "cJSON.h"
#include "common/json.h"

namespace dw::ui {
namespace {

// 功能：把 0xRRGGBB 字面量转成界面颜色；alpha 独立给出，便于沿用原图半透明底。
Color Hex(unsigned rgb, float alpha = 1.0f) {
  return Color{((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f,
               alpha};
}

// 功能：读取一个带上下界校验的浮点字段。字段缺失时保留默认值。
bool ReadFloat(const cJSON* object, const char* key, float min_value, float max_value,
               float* output, const std::string& path, std::string* error) {
  if (!cJSON_IsObject(object) || !cJSON_GetObjectItemCaseSensitive(object, key)) return true;
  double value = 0.0;
  if (!json::GetNumber(object, key, path, &value, error)) return false;
  if (!std::isfinite(value) || value < min_value || value > max_value) {
    if (error) {
      *error = json::ChildPath(path, key) + i18n::T(i18n::S::kTokenRange) + std::to_string(min_value) + ", " +
               std::to_string(max_value) + "]";
    }
    return false;
  }
  *output = static_cast<float>(value);
  return true;
}

// 功能：解析 "#RRGGBB" 或 "#RRGGBBAA"。缺失时保留默认值。
bool ReadColor(const cJSON* object, const char* key, Color* output, const std::string& path,
               std::string* error) {
  if (!cJSON_IsObject(object) || !cJSON_GetObjectItemCaseSensitive(object, key)) return true;
  std::string text;
  if (!json::GetString(object, key, json::ChildPath(path, key), &text, error)) return false;
  Color parsed;
  if (!ParseColor(text, &parsed)) {
    if (error) {
      *error = json::ChildPath(path, key) + i18n::T(i18n::S::kTokenColor) + text;
    }
    return false;
  }
  *output = parsed;
  return true;
}

bool ReadPalette(const cJSON* root, WorkspaceTokens::Palette* palette,
                 const std::string& path, std::string* error) {
  if (!root) return true;
  return ReadColor(root, "rail_top", &palette->rail_top, path, error) &&
         ReadColor(root, "rail_bottom", &palette->rail_bottom, path, error) &&
         ReadColor(root, "rail_selected", &palette->rail_selected, path, error) &&
         ReadColor(root, "row_hover", &palette->row_hover, path, error) &&
         ReadColor(root, "segment_track", &palette->segment_track, path, error) &&
         ReadColor(root, "segment_thumb", &palette->segment_thumb, path, error) &&
         ReadColor(root, "today", &palette->today, path, error) &&
         ReadColor(root, "event_accent", &palette->event_accent, path, error) &&
         ReadColor(root, "note_selected", &palette->note_selected, path, error) &&
         ReadColor(root, "map_ocean", &palette->map_ocean, path, error) &&
         ReadColor(root, "map_land_dark", &palette->map_land_dark, path, error) &&
         ReadColor(root, "map_land_light", &palette->map_land_light, path, error) &&
         ReadColor(root, "city_marker", &palette->city_marker, path, error) &&
         ReadColor(root, "card_surface", &palette->card_surface, path, error) &&
         ReadColor(root, "dial_face", &palette->dial_face, path, error);
}

}  // namespace

WorkspaceTokens WorkspaceTokens::Defaults() {
  WorkspaceTokens tokens;
  // 深色取样自原图合成后的邻近 3×3 中值；浅色为 03-界面设计 §2.2 右列的试排值。
  tokens.dark.rail_top = Hex(0x17262F);
  tokens.dark.rail_bottom = Hex(0x1C2F30);
  tokens.dark.rail_selected = Hex(0x273137);
  tokens.dark.row_hover = Hex(0x2A2E2F);
  tokens.dark.segment_track = Hex(0x1C1F20);
  tokens.dark.segment_thumb = Hex(0x323536);
  tokens.dark.today = Hex(0xFF4245);
  tokens.dark.event_accent = Hex(0x56225C);
  tokens.dark.note_selected = Hex(0x9E8524);
  tokens.dark.map_ocean = Hex(0x000000);
  tokens.dark.map_land_dark = Hex(0x191919);
  tokens.dark.map_land_light = Hex(0x3F3F3F);
  tokens.dark.city_marker = Hex(0xFF9230);
  tokens.dark.card_surface = Hex(0x323232);
  tokens.dark.dial_face = Hex(0x000000);

  tokens.light.rail_top = Hex(0xDEF7FF);
  tokens.light.rail_bottom = Hex(0xE6F8F5);
  tokens.light.rail_selected = Hex(0xD8E5EF);
  tokens.light.row_hover = Hex(0xE3EAEF);
  tokens.light.segment_track = Hex(0xE9E9ED);
  tokens.light.segment_thumb = Hex(0xFFFFFF);
  tokens.light.today = Hex(0xD93036);
  tokens.light.event_accent = Hex(0x7A3C84);
  tokens.light.note_selected = Hex(0xFFE583);
  tokens.light.map_ocean = Hex(0xC9D6E2);
  tokens.light.map_land_dark = Hex(0x9AA7B2);
  tokens.light.map_land_light = Hex(0xF2F5F8);
  tokens.light.city_marker = Hex(0xC25A00);
  tokens.light.card_surface = Hex(0xE5E7EB);
  tokens.light.dial_face = Hex(0xFFFFFF);
  return tokens;
}

const WorkspaceTokens::Palette& WorkspacePalette(const WorkspaceTokens& tokens, bool dark) {
  return dark ? tokens.dark : tokens.light;
}

bool ParseWorkspaceTokens(const std::string& json_text, WorkspaceTokens* tokens,
                          std::string* error) {
  if (!tokens) return false;
  if (error) error->clear();

  json::Limits limits;
  limits.max_bytes = 256ull * 1024ull;
  json::Document document;
  if (!json::Document::Parse(json_text, limits, &document, error)) return false;
  const cJSON* root = document.root();
  if (!cJSON_IsObject(root)) {
    if (error) *error = i18n::T(i18n::S::kWorkspaceTokensInvalidDesignTokenRoot);
    return false;
  }

  // 先在副本上完成全部解析，任何一步失败都不影响调用方现有 token。
  WorkspaceTokens candidate = *tokens;
  const cJSON* workspace = cJSON_GetObjectItemCaseSensitive(root, "workspace");
  if (workspace) {
    if (!cJSON_IsObject(workspace)) {
      if (error) *error = i18n::T(i18n::S::kWorkspaceTokensInvalidWorkspace);
      return false;
    }
    const std::string path = "workspace";
    const bool ok =
        ReadFloat(workspace, "top_band", 40.0f, 72.0f, &candidate.top_band, path, error) &&
        ReadFloat(workspace, "rail_width", 160.0f, 320.0f, &candidate.rail_width, path, error) &&
        ReadFloat(workspace, "rail_inset", 0.0f, 24.0f, &candidate.rail_inset, path, error) &&
        ReadFloat(workspace, "rail_row", 24.0f, 48.0f, &candidate.rail_row, path, error) &&
        ReadFloat(workspace, "note_row", 40.0f, 96.0f, &candidate.note_row, path, error) &&
        ReadFloat(workspace, "list_width", 180.0f, 420.0f, &candidate.list_width, path, error) &&
        ReadFloat(workspace, "list_min", 160.0f, 320.0f, &candidate.list_min, path, error) &&
        ReadFloat(workspace, "list_max", 240.0f, 480.0f, &candidate.list_max, path, error) &&
        ReadFloat(workspace, "content_gap", 0.0f, 32.0f, &candidate.content_gap, path, error) &&
        ReadFloat(workspace, "inset_radius", 8.0f, 28.0f, &candidate.inset_radius, path, error) &&
        ReadFloat(workspace, "segment_height", 28.0f, 48.0f, &candidate.segment_height, path,
                  error) &&
        ReadFloat(workspace, "segment_radius", 12.0f, 24.0f, &candidate.segment_radius, path,
                  error) &&
        ReadFloat(workspace, "segment_inset", 2.0f, 8.0f, &candidate.segment_inset, path, error) &&
        ReadFloat(workspace, "segment_selected", 20.0f, 40.0f, &candidate.segment_selected, path,
                  error) &&
        ReadFloat(workspace, "segment_divider", 12.0f, 28.0f, &candidate.segment_divider, path,
                  error) &&
        ReadFloat(workspace, "segment_text", 10.0f, 16.0f, &candidate.segment_text, path, error) &&
        ReadFloat(workspace, "icon_button", 28.0f, 48.0f, &candidate.icon_button, path, error) &&
        ReadFloat(workspace, "icon_size", 12.0f, 24.0f, &candidate.icon_size, path, error) &&
        ReadFloat(workspace, "tool_gap", 0.0f, 16.0f, &candidate.tool_gap, path, error) &&
        ReadFloat(workspace, "scroll_width", 6.0f, 16.0f, &candidate.scroll_width, path, error) &&
        ReadFloat(workspace, "separator_hit", 4.0f, 16.0f, &candidate.separator_hit, path, error) &&
        ReadFloat(workspace, "weekday_row", 18.0f, 32.0f, &candidate.weekday_row, path, error) &&
        ReadFloat(workspace, "title_band", 44.0f, 88.0f, &candidate.title_band, path, error) &&
        ReadFloat(workspace, "grid_row_min", 40.0f, 96.0f, &candidate.grid_row_min, path, error) &&
        ReadFloat(workspace, "grid_cell_event_top", 20.0f, 48.0f,
                  &candidate.grid_cell_event_top, path, error) &&
        ReadFloat(workspace, "event_bar_height", 14.0f, 24.0f, &candidate.event_bar_height, path,
                  error) &&
        ReadFloat(workspace, "event_bar_gap", 0.0f, 6.0f, &candidate.event_bar_gap, path, error) &&
        ReadFloat(workspace, "today_diameter", 18.0f, 34.0f, &candidate.today_diameter, path,
                  error) &&
        ReadFloat(workspace, "map_min_height", 140.0f, 320.0f, &candidate.map_min_height, path,
                  error) &&
        ReadFloat(workspace, "card_width", 160.0f, 260.0f, &candidate.card_width, path, error) &&
        ReadFloat(workspace, "card_height", 200.0f, 320.0f, &candidate.card_height, path, error) &&
        ReadFloat(workspace, "dial_diameter", 80.0f, 200.0f, &candidate.dial_diameter, path, error);
    if (!ok) return false;

    if (candidate.list_min > candidate.list_width || candidate.list_width > candidate.list_max) {
      if (error) *error = i18n::T(i18n::S::kWorkspaceTokensListWidthsMustIncrease);
      return false;
    }
    if (candidate.segment_selected > candidate.segment_height - candidate.segment_inset * 2.0f) {
      if (error) *error = i18n::T(i18n::S::kWorkspaceTokensSelectedSegmentExceedsTrack);
      return false;
    }

    if (!ReadPalette(cJSON_GetObjectItemCaseSensitive(workspace, "dark"), &candidate.dark,
                     "workspace.dark", error)) {
      return false;
    }
    if (!ReadPalette(cJSON_GetObjectItemCaseSensitive(workspace, "light"), &candidate.light,
                     "workspace.light", error)) {
      return false;
    }
  }

  *tokens = candidate;
  return true;
}

bool LoadWorkspaceTokens(const std::filesystem::path& tokens_path, WorkspaceTokens* tokens,
                         std::string* error) {
  if (!tokens) return false;
  if (error) error->clear();
  if (tokens_path.empty()) return true;

  // 只接受常规文件，并按上限预检大小，避免把任意设备或超大文件读进内存。
  std::error_code ec;
  const auto status = std::filesystem::status(tokens_path, ec);
  if (ec || !std::filesystem::exists(status)) {
    // 缺文件不是错误：随包资源缺失时使用 Defaults，界面保持可用。
    return true;
  }
  if (!std::filesystem::is_regular_file(status)) {
    if (error) *error = i18n::T(i18n::S::kWorkspaceTokensInvalidTokenFile);
    return false;
  }
  const auto size = std::filesystem::file_size(tokens_path, ec);
  if (ec) {
    if (error) *error = i18n::T(i18n::S::kWorkspaceTokensCannotReadTokenFileSize);
    return false;
  }
  constexpr uint64_t kMaxTokensBytes = 256ull * 1024ull;
  if (size > kMaxTokensBytes) {
    if (error) *error = i18n::T(i18n::S::kWorkspaceTokensTokenFileExceeds256Kib);
    return false;
  }

  std::ifstream stream(tokens_path, std::ios::binary);
  if (!stream) {
    if (error) *error = i18n::T(i18n::S::kWorkspaceTokensCannotOpenTokens);
    return false;
  }
  std::ostringstream buffer;
  buffer << stream.rdbuf();
  if (stream.bad()) {
    if (error) *error = i18n::T(i18n::S::kWorkspaceTokensCannotReadTokens);
    return false;
  }

  WorkspaceTokens candidate = *tokens;
  if (!ParseWorkspaceTokens(buffer.str(), &candidate, error)) return false;
  *tokens = candidate;
  return true;
}

}  // namespace dw::ui
