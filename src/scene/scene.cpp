// 场景指令结构与校验。主要接口为 AllowedKeys、ReadColor、ReadNumber。
#include "scene/scene.h"

#include <cmath>
#include <cstring>
#include <set>

#include "common/json.h"
#include "common/path.h"
#include "common/strings.h"
#include "cJSON.h"

namespace dw::scene {
namespace {

bool Fail(std::string* error, const std::string& message) {
  if (error) *error = message;
  return false;
}

bool AllowedKeys(const cJSON* object, const std::vector<const char*>& allowed,
                 const std::string& path, std::string* error) {
  if (!cJSON_IsObject(object)) return Fail(error, path + ": expected object");
  for (const cJSON* item = object->child; item; item = item->next) {
    if (!item->string) return Fail(error, path + ": invalid key");
    bool found = false;
    for (const char* key : allowed) {
      if (std::strcmp(item->string, key) == 0) found = true;
    }
    if (!found) return Fail(error, path + ": unknown field \"" + item->string + "\"");
  }
  return true;
}

bool ReadColor(const cJSON* value, const std::string& path, Color* color, std::string* error) {
  if (!cJSON_IsArray(value) || cJSON_GetArraySize(value) != 4) {
    return Fail(error, path + ": color must be an array of four numbers");
  }
  float components[4];
  for (int i = 0; i < 4; ++i) {
    const cJSON* item = cJSON_GetArrayItem(value, i);
    if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble)) {
      return Fail(error, json::IndexPath(path, static_cast<size_t>(i)) +
                             ": expected a finite number");
    }
    if (item->valuedouble < 0 || item->valuedouble > 1) {
      return Fail(error, json::IndexPath(path, static_cast<size_t>(i)) +
                             ": color component must be in 0..1");
    }
    components[i] = static_cast<float>(item->valuedouble);
  }
  color->r = components[0];
  color->g = components[1];
  color->b = components[2];
  color->a = components[3];
  return true;
}

bool ReadNumber(const cJSON* object, const char* key, const std::string& path, double* value,
                std::string* error) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, key);
  if (!item) return Fail(error, json::ChildPath(path, key) + ": missing number");
  if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble)) {
    return Fail(error, json::ChildPath(path, key) + ": expected finite number");
  }
  *value = item->valuedouble;
  return true;
}

bool ReadString(const cJSON* object, const char* key, const std::string& path,
                std::string* value, std::string* error) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, key);
  if (!item) return Fail(error, json::ChildPath(path, key) + ": missing string");
  if (!cJSON_IsString(item) || !item->valuestring) {
    return Fail(error, json::ChildPath(path, key) + ": expected string");
  }
  if (!IsValidUtf8(item->valuestring, std::strlen(item->valuestring))) {
    return Fail(error, json::ChildPath(path, key) + ": invalid UTF-8");
  }
  *value = item->valuestring;
  return true;
}

bool InBounds(double value, double limit) {
  return std::isfinite(value) && value >= -limit && value <= limit;
}

bool ValidOpacity(double opacity) { return opacity >= 0 && opacity <= 1; }

bool ParseCommand(const cJSON* object, const Limits& limits, Command* command,
                  std::string* error) {
  const std::string path = "$.scene.commands[]";
  if (!cJSON_IsObject(object)) return Fail(error, path + ": expected object");
  std::string op;
  if (!ReadString(object, "op", path, &op, error)) return false;
  std::vector<const char*> allowed;
  if (op == "rect") {
    command->op = Op::kRect;
    allowed = {"op", "x", "y", "w", "h", "color"};
  } else if (op == "round_rect") {
    command->op = Op::kRoundRect;
    allowed = {"op", "x", "y", "w", "h", "radius", "color"};
  } else if (op == "text") {
    command->op = Op::kText;
    allowed = {"op", "x", "y", "w", "h", "text", "font", "size", "weight",
               "align", "wrap", "color"};
  } else if (op == "image") {
    command->op = Op::kImage;
    allowed = {"op", "x", "y", "w", "h", "src", "opacity", "fit"};
  } else if (op == "line") {
    command->op = Op::kLine;
    allowed = {"op", "x1", "y1", "x2", "y2", "width", "color"};
  } else if (op == "circle") {
    command->op = Op::kCircle;
    allowed = {"op", "cx", "cy", "r", "color"};
  } else {
    return Fail(error, path + ".op: unknown draw operation \"" + op + "\"");
  }
  if (!AllowedKeys(object, allowed, path, error)) return false;

  if (command->op == Op::kLine) {
    if (!ReadNumber(object, "x1", path, &command->x, error) ||
        !ReadNumber(object, "y1", path, &command->y, error) ||
        !ReadNumber(object, "x2", path, &command->center_x, error) ||
        !ReadNumber(object, "y2", path, &command->center_y, error) ||
        !ReadNumber(object, "width", path, &command->line_width, error)) {
      return false;
    }
    const cJSON* color = cJSON_GetObjectItemCaseSensitive(object, "color");
    if (!color) return Fail(error, path + ".color: missing color");
    if (!ReadColor(color, path + ".color", &command->color, error)) return false;
  } else if (command->op == Op::kCircle) {
    if (!ReadNumber(object, "cx", path, &command->center_x, error) ||
        !ReadNumber(object, "cy", path, &command->center_y, error) ||
        !ReadNumber(object, "r", path, &command->radius, error)) {
      return false;
    }
    const cJSON* color = cJSON_GetObjectItemCaseSensitive(object, "color");
    if (!color) return Fail(error, path + ".color: missing color");
    if (!ReadColor(color, path + ".color", &command->color, error)) return false;
  } else {
    if (!ReadNumber(object, "x", path, &command->x, error) ||
        !ReadNumber(object, "y", path, &command->y, error) ||
        !ReadNumber(object, "w", path, &command->width, error) ||
        !ReadNumber(object, "h", path, &command->height, error)) {
      return false;
    }
    if (command->op == Op::kImage) {
      if (!ReadString(object, "src", path, &command->image, error)) return false;
      if (command->image.size() > limits.max_string_bytes) {
        return Fail(error, path + ".src: image path is too long");
      }
      std::filesystem::path relative;
      std::string path_error;
      if (!path::SafeRelativePath(command->image, &relative, &path_error)) {
        return Fail(error, path + ".src: " + path_error);
      }
      const cJSON* opacity = cJSON_GetObjectItemCaseSensitive(object, "opacity");
      if (opacity) {
        if (!cJSON_IsNumber(opacity) || !std::isfinite(opacity->valuedouble) ||
            !ValidOpacity(opacity->valuedouble)) {
          return Fail(error, path + ".opacity: expected 0..1");
        }
        command->opacity = opacity->valuedouble;
      }
      const cJSON* fit = cJSON_GetObjectItemCaseSensitive(object, "fit");
      if (fit) {
        if (!cJSON_IsString(fit) || !fit->valuestring ||
            (std::strcmp(fit->valuestring, "contain") != 0 &&
             std::strcmp(fit->valuestring, "stretch") != 0 &&
             std::strcmp(fit->valuestring, "none") != 0)) {
          return Fail(error, path + ".fit: expected contain|stretch|none");
        }
        command->fit = fit->valuestring;
      }
    } else {
      const cJSON* color = cJSON_GetObjectItemCaseSensitive(object, "color");
      if (!color) return Fail(error, path + ".color: missing color");
      if (!ReadColor(color, path + ".color", &command->color, error)) return false;
      if (command->op == Op::kRoundRect) {
        const cJSON* radius = cJSON_GetObjectItemCaseSensitive(object, "radius");
        if (radius) {
          if (!cJSON_IsNumber(radius) || !std::isfinite(radius->valuedouble) ||
              radius->valuedouble < 0) {
            return Fail(error, path + ".radius: expected a non-negative number");
          }
          command->radius = radius->valuedouble;
        }
      }
      if (command->op == Op::kText) {
        if (!ReadString(object, "text", path, &command->text, error)) return false;
        if (command->text.size() > limits.max_string_bytes) {
          return Fail(error, path + ".text: text exceeds the string limit");
        }
        const cJSON* font = cJSON_GetObjectItemCaseSensitive(object, "font");
        if (font) {
          if (!cJSON_IsString(font) || !font->valuestring ||
              !IsValidUtf8(font->valuestring, std::strlen(font->valuestring))) {
            return Fail(error, path + ".font: expected a UTF-8 string");
          }
          command->font_family = font->valuestring;
        }
        const cJSON* size = cJSON_GetObjectItemCaseSensitive(object, "size");
        if (size) {
          if (!cJSON_IsNumber(size) || !std::isfinite(size->valuedouble) ||
              size->valuedouble < 1 || size->valuedouble > 512) {
            return Fail(error, path + ".size: expected 1..512");
          }
          command->font_size = size->valuedouble;
        }
        const cJSON* weight = cJSON_GetObjectItemCaseSensitive(object, "weight");
        if (weight) {
          if (!cJSON_IsNumber(weight) || std::floor(weight->valuedouble) != weight->valuedouble ||
              weight->valuedouble < 100 || weight->valuedouble > 900) {
            return Fail(error, path + ".weight: expected 100..900");
          }
          command->font_weight = static_cast<int>(weight->valuedouble);
        }
        const cJSON* align = cJSON_GetObjectItemCaseSensitive(object, "align");
        if (align) {
          if (!cJSON_IsString(align) || !align->valuestring ||
              (std::strcmp(align->valuestring, "left") != 0 &&
               std::strcmp(align->valuestring, "center") != 0 &&
               std::strcmp(align->valuestring, "right") != 0)) {
            return Fail(error, path + ".align: expected left|center|right");
          }
          command->align = align->valuestring;
        }
        const cJSON* wrap = cJSON_GetObjectItemCaseSensitive(object, "wrap");
        if (wrap) {
          if (!cJSON_IsBool(wrap)) return Fail(error, path + ".wrap: expected boolean");
          command->wrap = cJSON_IsTrue(wrap) != 0;
        }
      }
    }
  }
  return ValidateCommand(*command, limits, error);
}

}  // namespace

const char* OpName(Op op) {
  switch (op) {
    case Op::kRect: return "rect";
    case Op::kRoundRect: return "round_rect";
    case Op::kText: return "text";
    case Op::kImage: return "image";
    case Op::kLine: return "line";
    case Op::kCircle: return "circle";
    case Op::kSvgIcon: return "svg_icon";
  }
  return "unknown";
}

bool ValidateCommand(const Command& command, const Limits& limits, std::string* error) {
  const double max_coord = limits.max_coordinate;
  auto check = [&](double value, const char* name) {
    if (!InBounds(value, max_coord)) {
      return Fail(error, std::string("command ") + name + ": coordinate is not finite or is out of range");
    }
    return true;
  };
  auto check_color = [&](const Color& color) {
    const float values[4] = {color.r, color.g, color.b, color.a};
    for (float value : values) {
      if (!std::isfinite(value) || value < 0 || value > 1) {
        return Fail(error, "command color must be finite and within 0..1");
      }
    }
    return true;
  };
  switch (command.op) {
    case Op::kRect:
      if (!check(command.x, "x") || !check(command.y, "y") ||
          !check(command.width, "w") || !check(command.height, "h")) {
        return false;
      }
      if (command.width < 0 || command.height < 0) return Fail(error, "command size must be non-negative");
      break;
    case Op::kRoundRect:
      if (!check(command.x, "x") || !check(command.y, "y") ||
          !check(command.width, "w") || !check(command.height, "h") ||
          !check(command.radius, "radius")) {
        return false;
      }
      if (command.width < 0 || command.height < 0 || command.radius < 0) {
        return Fail(error, "round_rect size and radius must be non-negative");
      }
      if (command.radius > 4096) return Fail(error, "round_rect radius exceeds 4096");
      break;
    case Op::kText:
      if (!check(command.x, "x") || !check(command.y, "y") ||
          !check(command.width, "w") || !check(command.height, "h") ||
          !check(command.font_size, "size")) {
        return false;
      }
      if (command.width < 0 || command.height < 0 || command.font_size < 1 ||
          command.font_size > 512) {
        return Fail(error, "text geometry or font size out of range");
      }
      if (command.text.size() > limits.max_string_bytes) {
        return Fail(error, "text exceeds the string limit");
      }
      if (command.font_weight < 100 || command.font_weight > 900) {
        return Fail(error, "text font weight out of range");
      }
      if (command.align != "left" && command.align != "center" && command.align != "right") {
        return Fail(error, "text alignment is invalid");
      }
      if (!IsValidUtf8(command.text)) return Fail(error, "text is not valid UTF-8");
      if (!command.font_family.empty() && !IsValidUtf8(command.font_family)) {
        return Fail(error, "font family is not valid UTF-8");
      }
      break;
    case Op::kImage: {
      if (!check(command.x, "x") || !check(command.y, "y") ||
          !check(command.width, "w") || !check(command.height, "h")) {
        return false;
      }
      if (command.width < 0 || command.height < 0) return Fail(error, "image size must be non-negative");
      if (command.image_data) {
        const scene::HostImage& bitmap = *command.image_data;
        if (bitmap.width == 0 || bitmap.height == 0 || bitmap.width > 8192 ||
            bitmap.height > 8192 || bitmap.pitch < bitmap.width * 4) {
          return Fail(error, "host image dimensions are invalid");
        }
        if (bitmap.bgra.size() < static_cast<size_t>(bitmap.pitch) * bitmap.height) {
          return Fail(error, "host image pixels are truncated");
        }
      } else if (command.system_path) {
        if (command.image.empty() || command.image.size() > 32767 ||
            !IsValidUtf8(command.image)) {
          return Fail(error, "system image path is invalid");
        }
        const std::filesystem::path absolute = path::FromUtf8(command.image);
        if (!absolute.is_absolute()) return Fail(error, "system image path must be absolute");
        std::string extension = absolute.extension().string();
        for (char& c : extension) {
          if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        if (extension != ".png" && extension != ".jpg" && extension != ".jpeg" &&
            extension != ".bmp" && extension != ".gif" && extension != ".webp") {
          return Fail(error, "system image extension is not supported");
        }
      } else {
        std::filesystem::path relative;
        std::string path_error;
        if (!path::SafeRelativePath(command.image, &relative, &path_error)) {
          return Fail(error, "image path rejected: " + path_error);
        }
      }
      if (!ValidOpacity(command.opacity)) return Fail(error, "image opacity must be 0..1");
      if (command.fit != "contain" && command.fit != "stretch" && command.fit != "none") {
        return Fail(error, "image fit must be contain|stretch|none");
      }
      break;
    }
    case Op::kSvgIcon:
      if (!check(command.x, "x") || !check(command.y, "y") ||
          !check(command.width, "width") || !check(command.height, "height") ||
          command.width <= 0 || command.height <= 0 || command.image.empty() ||
          command.image.size() > 32) {
        return Fail(error, "invalid host SVG icon command");
      }
      break;
    case Op::kLine:
      if (!check(command.x, "x1") || !check(command.y, "y1") ||
          !check(command.center_x, "x2") || !check(command.center_y, "y2") ||
          !check(command.line_width, "width")) {
        return false;
      }
      if (command.line_width <= 0 || command.line_width > 256) {
        return Fail(error, "line width must be in 1..256");
      }
      break;
    case Op::kCircle:
      if (!check(command.center_x, "cx") || !check(command.center_y, "cy") ||
          !check(command.radius, "r")) {
        return false;
      }
      if (command.radius <= 0 || command.radius > 100000) {
        return Fail(error, "circle radius out of range");
      }
      break;
  }
  return check_color(command.color);
}

bool ValidateScene(const Scene& scene_value, const Limits& limits, std::string* error) {
  if (scene_value.commands.size() > limits.max_commands) {
    return Fail(error, "scene has " + std::to_string(scene_value.commands.size()) +
                           " commands, limit is " + std::to_string(limits.max_commands));
  }
  const float components[4] = {scene_value.clear.r, scene_value.clear.g,
                               scene_value.clear.b, scene_value.clear.a};
  for (float value : components) {
    if (!std::isfinite(value) || value < 0 || value > 1) {
      return Fail(error, "clear color must be finite and within 0..1");
    }
  }
  for (size_t i = 0; i < scene_value.commands.size(); ++i) {
    std::string command_error;
    if (!ValidateCommand(scene_value.commands[i], limits, &command_error)) {
      return Fail(error, "command " + std::to_string(i) + ": " + command_error);
    }
  }
  return true;
}

namespace {

void AppendColor(std::string* output, const Color& color) {
  output->push_back('[');
  output->append(FormatDouble(color.r, 6));
  output->push_back(',');
  output->append(FormatDouble(color.g, 6));
  output->push_back(',');
  output->append(FormatDouble(color.b, 6));
  output->push_back(',');
  output->append(FormatDouble(color.a, 6));
  output->push_back(']');
}

void AppendNumber(std::string* output, double value) {
  output->append(FormatDouble(value, 6));
}

void AppendCommand(std::string* output, const Command& command) {
  output->append("{\"op\":\"");
  output->append(OpName(command.op));
  output->append("\"");
  switch (command.op) {
    case Op::kRect:
      output->append(",\"x\":"); AppendNumber(output, command.x);
      output->append(",\"y\":"); AppendNumber(output, command.y);
      output->append(",\"w\":"); AppendNumber(output, command.width);
      output->append(",\"h\":"); AppendNumber(output, command.height);
      break;
    case Op::kRoundRect:
      output->append(",\"x\":"); AppendNumber(output, command.x);
      output->append(",\"y\":"); AppendNumber(output, command.y);
      output->append(",\"w\":"); AppendNumber(output, command.width);
      output->append(",\"h\":"); AppendNumber(output, command.height);
      output->append(",\"radius\":"); AppendNumber(output, command.radius);
      break;
    case Op::kText:
      output->append(",\"x\":"); AppendNumber(output, command.x);
      output->append(",\"y\":"); AppendNumber(output, command.y);
      output->append(",\"w\":"); AppendNumber(output, command.width);
      output->append(",\"h\":"); AppendNumber(output, command.height);
      output->append(",\"text\":\"");
      output->append(JsonEscape(command.text));
      output->append("\"");
      if (!command.font_family.empty()) {
        output->append(",\"font\":\"");
        output->append(JsonEscape(command.font_family));
        output->append("\"");
      }
      output->append(",\"size\":"); AppendNumber(output, command.font_size);
      output->append(",\"weight\":"); output->append(std::to_string(command.font_weight));
      output->append(",\"align\":\""); output->append(command.align); output->append("\"");
      if (!command.wrap) output->append(",\"wrap\":false");
      output->append(",\"color\":"); AppendColor(output, command.color);
      output->append("}");
      return;
    case Op::kImage:
      output->append(",\"x\":"); AppendNumber(output, command.x);
      output->append(",\"y\":"); AppendNumber(output, command.y);
      output->append(",\"w\":"); AppendNumber(output, command.width);
      output->append(",\"h\":"); AppendNumber(output, command.height);
      output->append(",\"src\":\""); output->append(JsonEscape(command.image)); output->append("\"");
      output->append(",\"opacity\":"); AppendNumber(output, command.opacity);
      if (command.fit != "stretch") {
        output->append(",\"fit\":\"");
        output->append(command.fit);
        output->append("\"");
      }
      output->append("}");
      return;
    case Op::kSvgIcon:
      output->append(",\"x\":"); AppendNumber(output, command.x);
      output->append(",\"y\":"); AppendNumber(output, command.y);
      output->append(",\"w\":"); AppendNumber(output, command.width);
      output->append(",\"h\":"); AppendNumber(output, command.height);
      output->append(",\"icon\":\""); output->append(JsonEscape(command.image)); output->append("\"");
      break;
    case Op::kLine:
      output->append(",\"x1\":"); AppendNumber(output, command.x);
      output->append(",\"y1\":"); AppendNumber(output, command.y);
      output->append(",\"x2\":"); AppendNumber(output, command.center_x);
      output->append(",\"y2\":"); AppendNumber(output, command.center_y);
      output->append(",\"width\":"); AppendNumber(output, command.line_width);
      break;
    case Op::kCircle:
      output->append(",\"cx\":"); AppendNumber(output, command.center_x);
      output->append(",\"cy\":"); AppendNumber(output, command.center_y);
      output->append(",\"r\":"); AppendNumber(output, command.radius);
      break;
  }
  output->append(",\"color\":"); AppendColor(output, command.color);
  output->append("}");
}

}  // namespace

std::string SerializeScene(const Scene& scene_value) {
  std::string output = "{\"clear\":";
  AppendColor(&output, scene_value.clear);
  output += ",\"commands\":[";
  for (size_t i = 0; i < scene_value.commands.size(); ++i) {
    if (i) output.push_back(',');
    AppendCommand(&output, scene_value.commands[i]);
  }
  output += "]}";
  return output;
}

std::string SerializeEnvelope(const Envelope& envelope, const Limits& limits,
                              std::string* error) {
  if (!ValidateScene(envelope.scene, limits, error)) return std::string();
  if (!IsValidUtf8(envelope.instance_id) || envelope.instance_id.size() > 128) {
    Fail(error, "invalid scene instance id");
    return std::string();
  }
  std::string output = "{\"session\":";
  output += std::to_string(envelope.session);
  output += ",\"instance\":\"";
  output += JsonEscape(envelope.instance_id);
  output += "\",\"generation\":";
  output += std::to_string(envelope.generation);
  output += ",\"scene\":";
  output += SerializeScene(envelope.scene);
  output += "}";
  if (output.size() > limits.max_json_bytes) {
    Fail(error, "serialized scene exceeds the IPC payload limit");
    return std::string();
  }
  return output;
}

bool ParseEnvelope(const std::string& json, const Limits& limits, Envelope* envelope,
                   std::string* error) {
  if (!envelope) return Fail(error, "internal: null scene output");
  if (json.size() > limits.max_json_bytes) return Fail(error, "scene message exceeds the size limit");
  json::Limits json_limits;
  json_limits.max_bytes = limits.max_json_bytes;
  json_limits.max_depth = limits.max_depth;
  json_limits.max_string_bytes = limits.max_string_bytes;
  json::Document document;
  std::string parse_error;
  if (!json::Document::Parse(json, json_limits, &document, &parse_error)) {
    return Fail(error, "scene JSON rejected: " + parse_error);
  }
  const cJSON* root = document.root();
  if (!AllowedKeys(root, {"session", "instance", "generation", "scene"}, "$", error)) return false;
  double session = 0;
  const cJSON* session_value = cJSON_GetObjectItemCaseSensitive(root, "session");
  if (session_value) {
    if (!cJSON_IsNumber(session_value) || !std::isfinite(session_value->valuedouble) ||
        session_value->valuedouble < 0 || session_value->valuedouble > 4294967295.0 ||
        std::floor(session_value->valuedouble) != session_value->valuedouble) {
      return Fail(error, "$.session: invalid session");
    }
    session = session_value->valuedouble;
  }
  if (!ReadString(root, "instance", "$", &envelope->instance_id, error)) return false;
  if (envelope->instance_id.size() > 128 || !IsValidUtf8(envelope->instance_id)) {
    return Fail(error, "$.instance: invalid instance id");
  }
  double generation = 0;
  if (!ReadNumber(root, "generation", "$", &generation, error)) return false;
  if (generation < 0 || generation > 9007199254740991.0) {
    return Fail(error, "$.generation: invalid generation");
  }
  const cJSON* scene_value = cJSON_GetObjectItemCaseSensitive(root, "scene");
  if (!scene_value || !cJSON_IsObject(scene_value)) {
    return Fail(error, "$.scene: missing scene object");
  }
  if (!AllowedKeys(scene_value, {"clear", "commands"}, "$.scene", error)) return false;
  Envelope parsed;
  parsed.session = static_cast<uint32_t>(session);
  parsed.instance_id = envelope->instance_id;
  parsed.generation = static_cast<uint64_t>(generation);
  parsed.scene.clear = Color{0, 0, 0, 0};
  const cJSON* clear = cJSON_GetObjectItemCaseSensitive(scene_value, "clear");
  if (clear) {
    if (!ReadColor(clear, "$.scene.clear", &parsed.scene.clear, error)) return false;
  }
  const cJSON* commands = cJSON_GetObjectItemCaseSensitive(scene_value, "commands");
  if (!commands || !cJSON_IsArray(commands)) {
    return Fail(error, "$.scene.commands: missing array");
  }
  const int count = cJSON_GetArraySize(commands);
  if (count > static_cast<int>(limits.max_commands)) {
    return Fail(error, "$.scene.commands: too many commands");
  }
  int index = 0;
  for (const cJSON* item = commands->child; item; item = item->next, ++index) {
    Command command;
    if (!ParseCommand(item, limits, &command, error)) {
      if (error) *error = "$.scene.commands[" + std::to_string(index) + "]: " + *error;
      return false;
    }
    parsed.scene.commands.push_back(std::move(command));
  }
  if (!ValidateScene(parsed.scene, limits, error)) return false;
  *envelope = std::move(parsed);
  return true;
}

}  // namespace dw::scene
