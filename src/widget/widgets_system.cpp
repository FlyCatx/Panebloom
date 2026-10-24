// 功能：系统类内置组件（电池、控制中心、单项控制、文件夹、媒体、剪贴板）。
// 数据来自宿主发布到 UiContext 的不可变快照；本文件不采样、不枚举、不等待 IPC。

#include "widget/widget_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "common/json.h"
#include "cJSON.h"
#include "common/strings.h"
#include "i18n/localization.h"
#include "gfx/host_image_cache.h"
#include "system/system_snapshots.h"

namespace dw::widget {
namespace {

const system::FolderSnapshot* Folder(const UiContext& context) {
  return static_cast<const system::FolderSnapshot*>(context.folder_snapshot);
}
const system::MediaSnapshot* Media(const UiContext& context) {
  return static_cast<const system::MediaSnapshot*>(context.media_snapshot);
}
const system::ClipboardSnapshot* Clipboard(const UiContext& context) {
  return static_cast<const system::ClipboardSnapshot*>(context.clipboard_snapshot);
}
const system::AudioSnapshot* Audio(const UiContext& context) {
  return static_cast<const system::AudioSnapshot*>(context.audio_snapshot);
}
const system::BrightnessSnapshot* Brightness(const UiContext& context) {
  return static_cast<const system::BrightnessSnapshot*>(context.brightness_snapshot);
}

std::string BaseName(const std::string& path) {
  const size_t slash = path.find_last_of("\\/");
  if (slash == std::string::npos) return path;
  return path.substr(slash + 1);
}

std::string FormatSize(uint64_t bytes) {
  char buffer[48] = {};
  if (bytes >= 1024ull * 1024ull * 1024ull) {
    std::snprintf(buffer, sizeof(buffer), "%.1f GB",
                  static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
  } else if (bytes >= 1024ull * 1024ull) {
    std::snprintf(buffer, sizeof(buffer), "%.1f MB",
                  static_cast<double>(bytes) / (1024.0 * 1024.0));
  } else if (bytes >= 1024ull) {
    std::snprintf(buffer, sizeof(buffer), "%.0f KB", static_cast<double>(bytes) / 1024.0);
  } else {
    std::snprintf(buffer, sizeof(buffer), "%llu B", static_cast<unsigned long long>(bytes));
  }
  return buffer;
}

// ---- 电池 ----
BuildResult BuildBattery(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const data::Value* percent =
      context.data ? context.data->Get(data::Key::kBatteryPercent) : nullptr;
  const data::Value* charging =
      context.data ? context.data->Get(data::Key::kBatteryCharging) : nullptr;
  const bool has = percent && percent->valid;
  const double value = has ? std::clamp(percent->value, 0.0, 100.0) : 0.0;
  const bool is_charging = charging && charging->valid && charging->value > 0.5;
  const double padding = 12.0;
  const scene::Color accent = value <= 20 ? RGBA(0xE05A5AFF) : ThemeAccent(context);
  if (!has) {
    AddText(&result.scene, padding, padding, context.width - 2 * padding,
            context.height - 2 * padding, i18n::T(i18n::S::kBatteryNoBattery), 12, 400,
            ThemeMuted(context), "center");
    return result;
  }
  if (context.columns == 1 && context.rows == 1) {
    AddText(&result.scene, 0, context.height * 0.2, context.width, context.height * 0.45,
            std::to_string(static_cast<int>(std::lround(value))) + "%", context.height * 0.24,
            600, ThemeText(context), "center");
    AddRoundRect(&result.scene, padding, context.height * 0.72, context.width - 2 * padding,
                 6, 3, RGBA(0xFFFFFF1C));
    AddRoundRect(&result.scene, padding, context.height * 0.72,
                 (context.width - 2 * padding) * value / 100.0, 6, 3, accent);
    if (is_charging) {
      AddText(&result.scene, 0, context.height * 0.55, context.width, 14, "⚡", 12, 400,
              ThemeAccent(context), "center");
    }
  } else {
    const double header = AddHeader(context, &result, i18n::T(i18n::S::kTypeBattery),
                                    is_charging ? "⚡" : "");
    AddText(&result.scene, padding, header, context.width - 2 * padding, 40,
            std::to_string(static_cast<int>(std::lround(value))) + "%", 26, 600,
            ThemeText(context));
    const double bar_y = header + 44;
    AddRoundRect(&result.scene, padding, bar_y, context.width - 2 * padding, 8, 4,
                 RGBA(0xFFFFFF1C));
    AddRoundRect(&result.scene, padding, bar_y, (context.width - 2 * padding) * value / 100.0,
                 8, 4, accent);
    AddText(&result.scene, padding, bar_y + 14, context.width - 2 * padding, 18,
            is_charging ? i18n::T(i18n::S::kBatteryCharging)
                        : (percent->status.empty() ? "" : percent->status),
            10.5, 400, ThemeMuted(context));
  }
  result.next_update_ms = 5000;
  return result;
}

// ---- 单项控制 ----
BuildResult BuildToggle(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string kind = settings.GetString("kind", "mute", 24);
  const system::AudioSnapshot* audio = Audio(context);
  bool on = false;
  std::string label;
  if (kind == "mute") {
    on = audio && audio->valid && audio->muted;
    label = i18n::T(i18n::S::kControlMute);
  } else if (kind == "volume") {
    on = audio && audio->valid && !audio->muted && audio->volume > 0.01f;
    label = i18n::T(i18n::S::kControlVolume);
  } else if (kind == "brightness") {
    const system::BrightnessSnapshot* brightness = Brightness(context);
    on = brightness && brightness->valid && brightness->percent > 50;
    label = i18n::T(i18n::S::kControlBrightness);
    if (brightness && brightness->valid) {
      label += " " + std::to_string(brightness->percent) + "%";
    }
  } else {
    label = settings.GetString("label", kind, 32);
    on = settings.GetBool("state", false);
  }
  const double padding = 10.0;
  const double cx = context.width / 2.0;
  const double cy = context.height / 2.0;
  if (context.columns == 1) {
    AddCircle(&result.scene, cx, cy - 6, context.width * 0.24,
              on ? ThemeAccent(context) : RGBA(0xFFFFFF18));
    AddText(&result.scene, 0, cy - 18, context.width, 24, on ? "●" : "○", 16, 600,
            on ? RGBA(0xFFFFFFFF) : ThemeMuted(context), "center");
    AddHit(&result, 0, 0, context.width, context.height, "toggle.flip:" + kind, label);
    return result;
  }
  AddText(&result.scene, padding, padding, context.width - 2 * padding, 22, label, 12, 600,
          ThemeText(context));
  AddRoundRect(&result.scene, padding, cy, context.width - 2 * padding, 34, 10,
               on ? RGBA(0x3B82F63A) : RGBA(0xFFFFFF14));
  AddCircle(&result.scene, on ? context.width - padding - 17 : padding + 17, cy + 17, 12,
            on ? ThemeAccent(context) : RGBA(0xFFFFFF30));
  AddText(&result.scene, padding + 34, cy + 6, context.width - 2 * padding - 68, 22,
          on ? i18n::T(i18n::S::kToggleOn) : i18n::T(i18n::S::kToggleOff), 11, 400,
          ThemeMuted(context), "center");
  AddHit(&result, 0, 0, context.width, context.height, "toggle.flip:" + kind, label);
  result.next_update_ms = 2000;
  return result;
}

// ---- 控制中心 ----
BuildResult BuildControlCenter(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const system::AudioSnapshot* audio = Audio(context);
  const system::MediaSnapshot* media = Media(context);
  const system::BrightnessSnapshot* brightness = Brightness(context);
  const bool muted = audio && audio->valid && audio->muted;
  const double volume = audio && audio->valid ? audio->volume : settings.GetNumber("volume", 0.5, 0.0, 1.0);
  const double padding = 12.0;
  const double header = AddHeader(context, &result, i18n::T(i18n::S::kTypeControlCenter),
                                  media && media->has_session ? (media->playing ? "▶" : "❚❚") : "");
  const double gap = 8.0;
  const bool wide = context.columns >= 4;
  const double tile_width = (context.width - 2 * padding - gap) / (wide ? 3.0 : 2.0);
  const double tile_height = std::max(44.0, (context.height - header - padding - gap) /
                                                (context.rows >= 4 ? 2.0 : 1.0));
  auto tile = [&](int index, const std::string& title, const std::string& value,
                  const std::string& action) {
    const int column = wide ? index : index % 2;
    const int row = wide ? 0 : index / 2;
    if (!wide && index >= 2) return;
    const double x = padding + column * (tile_width + gap);
    const double y = header + row * (tile_height + gap);
    if (y + tile_height > context.height - 4) return;
    AddRoundRect(&result.scene, x, y, tile_width, tile_height, 10, RGBA(0xFFFFFF12));
    AddText(&result.scene, x + 10, y + 8, tile_width - 20, 16, title, 10, 600,
            ThemeMuted(context));
    AddText(&result.scene, x + 10, y + 2 * 10 + 8, tile_width - 20, 22, value, 14, 600,
            ThemeText(context));
    AddHit(&result, x, y, tile_width, tile_height, action, title);
  };
  tile(0, i18n::T(i18n::S::kControlVolume),
       std::to_string(static_cast<int>(std::lround(volume * 100))) + "%  " +
           (muted ? i18n::T(i18n::S::kControlMute) : ""),
       "control.mute");
  tile(1, i18n::T(i18n::S::kTypeMedia),
       media && media->has_session ? (media->title.empty() ? i18n::T(i18n::S::kMediaUnknownTrack)
                                                           : media->title)
                                   : i18n::T(i18n::S::kMediaNoSession),
       "media.playpause");
  if (wide) tile(2, i18n::T(i18n::S::kControlSettings), "Windows", "control.settings");
  if (context.rows >= 4) {
    const double y = header + tile_height + gap;
    const double strip_height = std::min(48.0, context.height - y - padding);
    AddRoundRect(&result.scene, padding, y, context.width - 2 * padding, strip_height, 10,
                 RGBA(0xFFFFFF10));
    if (brightness && brightness->valid) {
      AddText(&result.scene, padding + 10, y + 8, context.width - 2 * padding - 96, 18,
              std::string(i18n::T(i18n::S::kControlBrightness)) + "  " +
                  std::to_string(brightness->percent) + "%",
              11, 400, ThemeMuted(context));
      AddText(&result.scene, context.width - padding - 74, y + 4, 26, 24, "−", 16, 600,
              ThemeText(context), "center");
      AddText(&result.scene, context.width - padding - 34, y + 4, 26, 24, "+", 16, 600,
              ThemeText(context), "center");
      AddHit(&result, context.width - padding - 78, y, 32, strip_height, "brightness.down",
             i18n::T(i18n::S::kControlBrightness));
      AddHit(&result, context.width - padding - 40, y, 32, strip_height, "brightness.up",
             i18n::T(i18n::S::kControlBrightness));
    } else {
      AddText(&result.scene, padding + 10, y + 8, context.width - 2 * padding - 20, 18,
              media && media->has_session ? media->title
                                          : i18n::T(i18n::S::kMediaNoSession),
              11, 400, ThemeMuted(context));
      AddHit(&result, padding, y, context.width - 2 * padding, 44, "media.playpause",
             i18n::T(i18n::S::kTypeMedia));
    }
  }
  result.next_update_ms = 2000;
  return result;
}

// ---- 文件夹 ----
BuildResult BuildFolder(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const std::string path = settings.GetString("path", "", 1024);
  const system::FolderSnapshot* folder = Folder(context);
  const double padding = 12.0;
  const std::string title = path.empty() ? i18n::T(i18n::S::kTypeFolder) : BaseName(path);
  const double header = AddHeader(context, &result, title,
                                  folder ? std::to_string(folder->entries.size()) : "");
  if (path.empty()) {
    AddText(&result.scene, padding, header, context.width - 2 * padding,
            context.height - header - padding, i18n::T(i18n::S::kFolderChoose), 12, 400,
            ThemeMuted(context), "center");
    AddHit(&result, padding, header, context.width - 2 * padding, 32, "folder.choose",
           i18n::T(i18n::S::kFolderChoose));
    return result;
  }
  if (!folder || folder->loading) {
    AddText(&result.scene, padding, header, context.width - 2 * padding,
            context.height - header - padding, i18n::T(i18n::S::kCommonWorking), 12, 400,
            ThemeMuted(context), "center");
    return result;
  }
  if (!folder->error.empty()) {
    AddText(&result.scene, padding, header, context.width - 2 * padding,
            context.height - header - padding, i18n::T(i18n::S::kFolderNoAccess), 12, 400,
            RGBA(0xE05A5AFF), "center");
    AddHit(&result, padding, header, context.width - 2 * padding, 32, "folder.refresh",
           i18n::T(i18n::S::kFolderRefresh));
    return result;
  }
  const double row_height = 24.0;
  const int capacity = std::max(1, static_cast<int>((context.height - header - padding - 28) /
                                                   row_height));
  const int count = std::min<int>(static_cast<int>(folder->entries.size()), capacity);
  for (int i = 0; i < count; ++i) {
    const system::FolderEntry& entry = folder->entries[static_cast<size_t>(i)];
    const double y = header + i * row_height;
    AddText(&result.scene, padding, y, 22, row_height, entry.directory ? "▸" : "·", 12, 600,
            entry.directory ? ThemeAccent(context) : ThemeMuted(context));
    AddText(&result.scene, padding + 20, y, context.width - padding * 2 - 80, row_height,
            entry.name, 11, 400, ThemeText(context), "left", false);
    if (!entry.directory && context.columns >= 4) {
      AddText(&result.scene, context.width - padding - 62, y, 62, row_height,
              FormatSize(entry.size), 9.5, 400, ThemeMuted(context), "right", false);
    }
    AddHit(&result, padding, y, context.width - 2 * padding, row_height,
           "folder.open:" + std::to_string(i), entry.name);
  }
  if (folder->entries.empty()) {
    AddText(&result.scene, padding, header, context.width - 2 * padding,
            context.height - header - padding, i18n::T(i18n::S::kFolderEmpty), 12, 400,
            ThemeMuted(context), "center");
  }
  const double footer = context.height - padding - 24;
  AddText(&result.scene, padding, footer, 80, 24, i18n::T(i18n::S::kFolderParent), 10, 400,
          ThemeMuted(context));
  AddHit(&result, padding, footer, 80, 24, "folder.up", i18n::T(i18n::S::kFolderParent));
  AddText(&result.scene, padding + 84, footer, 80, 24, i18n::T(i18n::S::kFolderRefresh), 10,
          400, ThemeMuted(context));
  AddHit(&result, padding + 84, footer, 80, 24, "folder.refresh",
         i18n::T(i18n::S::kFolderRefresh));
  return result;
}

// ---- 媒体 ----
BuildResult BuildMedia(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const system::MediaSnapshot* media = Media(context);
  const double padding = 12.0;
  if (!media || !media->has_session) {
    AddText(&result.scene, padding, padding, context.width - 2 * padding,
            context.height - 2 * padding, i18n::T(i18n::S::kMediaNoSession), 12, 400,
            ThemeMuted(context), "center");
    AddHit(&result, 0, 0, context.width, context.height, "media.playpause",
           i18n::T(i18n::S::kMediaPlay));
    return result;
  }
  const double header = AddHeader(context, &result, i18n::T(i18n::S::kTypeMedia),
                                  media->source_app);
  const double art = std::min(context.height - header - 70, context.width * 0.32);
  const double x = padding;
  const double y = header;
  AddRoundRect(&result.scene, x, y, std::max(0.0, art), std::max(0.0, art), 10,
               RGBA(0xFFFFFF12));
  if (!media->cover_path.empty() && art > 8) {
    const auto* cache = context.image_cache
                            ? static_cast<const gfx::HostImageCache*>(context.image_cache)
                            : nullptr;
    const auto bitmap = cache ? cache->Get(media->cover_path) : nullptr;
    if (bitmap) {
      scene::Command cover;
      cover.op = scene::Op::kImage;
      cover.x = x;
      cover.y = y;
      cover.width = art;
      cover.height = art;
      cover.image_data = bitmap;
      cover.fit = "contain";
      result.scene.commands.push_back(std::move(cover));
    } else {
      AddText(&result.scene, x, y + art * 0.3, std::max(0.0, art), art * 0.4, "♪",
              art * 0.4, 400, ThemeAccent(context), "center");
    }
  } else {
    AddText(&result.scene, x, y + art * 0.3, std::max(0.0, art), art * 0.4, "♪", art * 0.4,
            400, ThemeAccent(context), "center");
  }
  const double text_x = x + art + 12;
  AddText(&result.scene, text_x, y, context.width - text_x - padding, 24,
          media->title.empty() ? i18n::T(i18n::S::kMediaUnknownTrack) : media->title, 14, 600,
          ThemeText(context), "left", false);
  AddText(&result.scene, text_x, y + 26, context.width - text_x - padding, 20, media->artist,
          11, 400, ThemeMuted(context), "left", false);
  if (media->duration_ms > 0) {
    const double bar_y = y + art + 8;
    const double fraction = std::clamp(
        static_cast<double>(media->position_ms) / static_cast<double>(media->duration_ms), 0.0,
        1.0);
    AddRoundRect(&result.scene, x, bar_y, context.width - 2 * padding, 5, 3,
                 RGBA(0xFFFFFF1C));
    AddRoundRect(&result.scene, x, bar_y, (context.width - 2 * padding) * fraction, 5, 3,
                 ThemeAccent(context));
    const double track = context.width - 2 * padding;
    for (int i = 0; i < 5; ++i) {
      const std::string action =
          "media.seek:0." + std::to_string(static_cast<int>(i) * 2 + 1);
      AddHit(&result, x + track * i / 5.0, bar_y - 4, track / 5.0, 13, action,
             i18n::T(i18n::S::kMediaPlay));
    }
  }
  const double button_y = context.height - padding - 34;
  const double button_width = (context.width - 2 * padding - 16) / 3.0;
  auto button = [&](int index, const std::string& label, const std::string& action,
                    bool enabled) {
    const double bx = padding + index * (button_width + 8);
    AddRoundRect(&result.scene, bx, button_y, button_width, 30, 9,
                 enabled ? RGBA(0xFFFFFF16) : RGBA(0xFFFFFF08));
    AddText(&result.scene, bx, button_y + 5, button_width, 20, label, 12, 600,
            enabled ? ThemeText(context) : ThemeMuted(context), "center");
    if (enabled) AddHit(&result, bx, button_y, button_width, 30, action, label);
  };
  button(0, "⏮", "media.previous", media->can_previous);
  button(1, media->playing ? "❚❚" : "▶", "media.playpause", true);
  button(2, "⏭", "media.next", media->can_next);
  result.next_update_ms = 1000;
  return result;
}

// ---- 剪贴板 ----
BuildResult BuildClipboard(const UiContext& context) {
  BuildResult result;
  AddPanel(context, &result);
  const system::ClipboardSnapshot* clipboard = Clipboard(context);
  const Settings settings(*context.widget);
  const bool enabled = clipboard ? clipboard->enabled : settings.GetBool("enabled", false);
  const double padding = 12.0;
  const double header = AddHeader(context, &result, i18n::T(i18n::S::kTypeClipboard),
                                  enabled ? std::to_string(clipboard ? clipboard->items.size() : 0)
                                         : i18n::T(i18n::S::kCommonDisabled));
  if (!enabled) {
    AddText(&result.scene, padding, header, context.width - 2 * padding,
            context.height - header - padding, i18n::T(i18n::S::kClipboardEnable), 12, 400,
            ThemeMuted(context), "center");
    AddHit(&result, padding, header, context.width - 2 * padding, 32, "clipboard.enable",
           i18n::T(i18n::S::kClipboardEnable));
    return result;
  }
  if (!clipboard || clipboard->items.empty()) {
    AddText(&result.scene, padding, header, context.width - 2 * padding,
            context.height - header - padding, i18n::T(i18n::S::kClipboardEmpty), 12, 400,
            ThemeMuted(context), "center");
  } else {
    const double row_height = 30.0;
    const int capacity = std::max(1, static_cast<int>((context.height - header - padding - 26) /
                                                     row_height));
    const int count = std::min<int>(static_cast<int>(clipboard->items.size()), capacity);
    for (int i = 0; i < count; ++i) {
      const double y = header + i * row_height;
      AddText(&result.scene, padding, y, context.width - padding * 2 - 44, row_height,
              clipboard->items[static_cast<size_t>(i)], 10.5, 400, ThemeText(context),
              "left", false);
      AddText(&result.scene, context.width - padding - 40, y, 40, row_height,
              i18n::T(i18n::S::kAiCopy), 9.5, 400, ThemeAccent(context), "right", false);
      AddHit(&result, padding, y, context.width - 2 * padding, row_height,
             "clipboard.copy:" + std::to_string(i), i18n::T(i18n::S::kAiCopy));
    }
  }
  const double footer = context.height - padding - 22;
  AddText(&result.scene, padding, footer, 100, 22, i18n::T(i18n::S::kClipboardClear), 10, 400,
          ThemeMuted(context));
  AddHit(&result, padding, footer, 100, 22, "clipboard.clear",
         i18n::T(i18n::S::kClipboardClear));
  return result;
}

}  // namespace

BuildResult BuildSystemWidgets(const UiContext& context) {
  if (!context.widget) return BuildResult{};
  switch (context.widget->type) {
    case config::WidgetType::kBattery: return BuildBattery(context);
    case config::WidgetType::kControlCenter: return BuildControlCenter(context);
    case config::WidgetType::kToggle: return BuildToggle(context);
    case config::WidgetType::kFolder: return BuildFolder(context);
    case config::WidgetType::kMedia: return BuildMedia(context);
    case config::WidgetType::kClipboard: return BuildClipboard(context);
    default: return BuildResult{};
  }
}

bool ApplySystemAction(config::Widget* widget, const std::string& action, std::string* error) {
  // 系统类动作由宿主服务执行（音量/媒体/剪贴板/文件夹）；这里不伪造状态，
  // 也不在纯状态层修改期望值。
  (void)widget;
  (void)action;
  (void)error;
  return false;
}

}  // namespace dw::widget
