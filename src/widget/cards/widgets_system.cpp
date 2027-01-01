// 功能：系统类内置组件（电池、控制中心、单项控制、文件夹、媒体、剪贴板）。
// 数据来自宿主发布到 UiContext 的不可变快照；本文件不采样、不枚举、不等待 IPC。

#include "widget/widget_ui.h"
#include "ui/tokens.h"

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
  const auto& palette = CardTokens(context).surfaces;
  const auto color = value <= 10 ? palette.red : value <= 20 ? palette.sun : palette.down;
  const scene::Color ink{color.r, color.g, color.b, color.a};
  const double w = context.width, h = context.height;
  const bool row = w > h * 1.45 || (w >= 210 && h >= 210);
  // 设备列表只显示实际可用的本机数据，窄长卡保留状态文字。
  if (context.rows >= 4 && !context.widget->alternate_style && has && w >= 110) {
    const bool wide = w >= 180;
    const double pad = CardInset(context);
    const double bar = wide ? 28 : 21;
    const double end = w - pad - bar - 3;
    const double y0 = wide ? pad + 13 : pad + 45;
    const auto label = std::to_string(static_cast<int>(std::lround(value))) + "%";
    AddSvgIcon(&result.scene, pad, pad + 4, 17, 17, "monitor", ThemeText(context));
    AddCardText(&result, context, pad + 22, pad, wide ? end - pad - 73 : w - 2 * pad - 22, 26,
                i18n::T(i18n::S::kUiThisPc), 14, 550,
                ThemeText(context));
    AddText(&result.scene, end - 48, y0 - 12, 43, 24, label, 12, 550, ThemeText(context), "right");
    AddRoundRect(&result.scene, end, y0 - 6, bar, 12, 3, ThemeMuted(context));
    AddRoundRect(&result.scene, end + bar + 1, y0 - 2, 2, 4, 1, ThemeMuted(context));
    if (value > 0)
      AddRoundRect(&result.scene, end + 1, y0 - 5, (bar - 2) * value / 100, 10, 2, ink);
    if (is_charging)
      AddSvgIcon(&result.scene, end + bar / 2 - 7, y0 - 7, 14, 14, "bolt", ThemeText(context));
    auto line = ThemeMuted(context);
    line.a *= 0.25f;
    AddLine(&result.scene, pad, y0 + 22, w - pad, y0 + 22, 1, line);
    result.next_update_ms = 5000;
    return result;
  }
  const double r = row ? std::min(h * 0.32, w * 0.16) : std::min(w, h) * 0.36;
  const double x = row ? w * 0.23 : w / 2;
  const double y = h / 2;
  auto track = ThemeText(context);
  track.a *= 0.17f;
  AddProgressRing(&result.scene, x, y, r, std::max(2.5, r * 0.16), value / 100, track, ink);
  const auto label = has ? std::to_string(static_cast<int>(std::lround(value))) + "%" : "--";
  AddText(&result.scene, x-r, y-r*0.45, r*2, r*0.9, label, r*0.49, 600, ThemeText(context), "center");
  if (is_charging && has)
    AddSvgIcon(&result.scene, x-r*0.2, y+r*0.31, r*0.4, r*0.4, "bolt", ink);
  const auto title = i18n::T(i18n::S::kTypeBattery);
  const auto status = !has ? i18n::T(i18n::S::kBatteryNoBattery) :
      is_charging ? i18n::T(i18n::S::kBatteryCharging) : title;
  if (!has && !row && h <= w*1.4 && w >= 100) {
    AddText(&result.scene, x-r*0.85, y+r*0.2, r*1.7, r*0.45, status, 10, 400, ThemeMuted(context), "center");
  }
  if (row) {
    AddText(&result.scene, w*0.45, y-14, w*0.49, 28, status, w > 200 ? 16 : 11, 600, ThemeText(context));
  } else if (h > w * 1.4) {
    AddText(&result.scene, 4, y+r*1.18, w-8, 20, status, 11, 400, ThemeText(context), "center");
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
  const system::BrightnessSnapshot* brightness = Brightness(context);
  const bool audio_kind = kind == "mute" || kind == "volume";
  const bool brightness_kind = kind == "brightness";
  const bool settings_link = kind == "wifi" || kind == "bluetooth";
  const bool supported = settings_link || (audio_kind && audio && audio->valid) ||
                         (brightness_kind && brightness && brightness->valid);
  using i18n::S;
  const std::string label = i18n::T(kind == "mute" ? S::kControlMute
      : (kind == "volume" ? S::kControlVolume : (brightness_kind ? S::kControlBrightness
      : (kind == "wifi" ? S::kControlWifi : S::kControlBluetooth))));
  const double inset = CardInset(context);
  const double width = context.width - 2 * inset;
  std::string value = i18n::T(S::kToggleUnsupported);
  if (settings_link) {
    value = i18n::T(S::kCommonSettings);
  } else if (supported && brightness_kind) {
    value = std::to_string(brightness->percent) + "%";
  } else if (supported) {
    value = audio->muted ? i18n::T(S::kControlMute)
                         : std::to_string(static_cast<int>(std::lround(audio->volume * 100))) + "%";
  }
  const bool wide = context.width > context.height * 1.45;
  const bool tiny = context.columns == 1 && context.rows == 1;
  const double diameter = std::min(width, context.height - 2 * inset) * (tiny   ? .86
                                                                         : wide ? .76
                                                                                : .44);
  const double cx = wide ? inset + diameter / 2 : context.width / 2;
  const double cy = wide || tiny ? context.height / 2 : inset + diameter / 2;
  const bool active = supported && !settings_link && (brightness_kind || !audio->muted);
  AddCircle(&result.scene, cx, cy, diameter / 2, active ? RGBA(0x2169E8FF) : RGBA(0x85858580));
  AddSvgIcon(&result.scene, cx - diameter * .28, cy - diameter * .28, diameter * .56,
             diameter * .56,
             settings_link     ? kind
             : brightness_kind ? "sun"
             : active          ? "speaker"
                               : "muted",
             RGBA(0xFFFFFFFF));
  if (!tiny) {
    const double x = wide ? inset + diameter + 5 : inset;
    const double y = wide ? inset : inset + diameter + 3;
    const double h = (context.height - inset - y) / 2;
    AddCardText(&result, context, x, y, context.width - inset - x, h, label, 12, 600,
                ThemeText(context), "center");
    AddCardText(&result, context, x, y + h, context.width - inset - x, h, value, 11, 500,
                ThemeMuted(context), "center");
  }
  if (brightness_kind && !supported) {
    AddHit(&result,0,0,context.width,context.height,"control.display",label);
  } else if (brightness_kind && !tiny) {
    const double track=context.width-2*inset;
    AddRoundRect(&result.scene,inset,context.height-9,track,4,2,ThemeMuted(context));
    if(brightness->percent>0)
      AddRoundRect(&result.scene,inset,context.height-9,track*brightness->percent/100.,4,2,ThemeAccent(context));
    AddHit(&result,inset,context.height-17,track,17,"brightness.set:",label);
    AddHit(&result,0,0,context.width,context.height-17,"toggle.flip:brightness",label);
  } else if (supported) {
    AddHit(&result, 0, 0, context.width, context.height, "toggle.flip:" + kind, label);
  }
  return result;
}

// ---- 控制中心 ----
BuildResult BuildControlCenter(const UiContext& context) {
  using i18n::S;
  using i18n::T;
  BuildResult result;
  AddPanel(context, &result);
  const Settings settings(*context.widget);
  const system::AudioSnapshot* audio = Audio(context);
  const system::BrightnessSnapshot* brightness = Brightness(context);
  const system::MediaSnapshot* media = Media(context);
  const bool light = context.theme && context.theme->text.r < 0.5f;
  const bool audio_ready = audio && audio->valid;
  const bool brightness_ready = brightness && brightness->valid;
  const bool has_media = media && media->has_session;
  const bool muted = audio_ready && audio->muted;

  struct Tile {
    std::string_view icon;
    const char* title;
    std::string status;
    const char* action;
    const char* lower = nullptr;
    const char* raise = nullptr;
    int percent = -1;
    int weight = 1;
  };
  const Tile wifi{"wifi", T(S::kControlWifi), T(S::kCommonSettings), "control.wifi"};
  const Tile bluetooth{"bluetooth", T(S::kControlBluetooth), T(S::kCommonSettings), "control.bluetooth"};
  const Tile theme{light ? "sun" : "moon", light ? T(S::kThemeLight) : T(S::kThemeDark),
                   {}, "control.theme"};
  const Tile sound{"speaker", T(S::kControlSound), T(S::kCommonSettings), "control.sound"};
  const Tile mic{"mic", T(S::kControlMic), T(S::kCommonSettings), "control.mic"};
  const auto icons = context.desktop_icons_visible;
  const Tile desktop{"monitor", T(S::kControlDesktopIcons),
                     icons ? (*icons ? T(S::kToggleOn) : T(S::kToggleOff)) : T(S::kCommonUnavailable),
                     icons ? "control.desktop_icons" : nullptr};
  const int level = audio_ready ? static_cast<int>(std::lround(audio->volume * 100.0f)) : -1;
  const Tile volume{muted ? "muted" : "speaker", T(S::kControlVolume),
                    muted ? T(S::kControlMute) :
                    (audio_ready ? std::to_string(level) + "%" : T(S::kCommonSettings)),
                    audio_ready ? "control.mute" : "control.sound",
                    audio_ready ? "control.volume_down" : nullptr,
                    audio_ready ? "control.volume_up" : nullptr, muted ? 0 : level, 2};
  const Tile display{"sun", T(S::kControlBrightness),
                     brightness_ready ? std::to_string(brightness->percent) + "%" :
                                        T(S::kCommonSettings),
                     brightness_ready ? "brightness.up" : "control.display",
                     brightness_ready ? "brightness.down" : nullptr,
                     brightness_ready ? "brightness.up" : nullptr,
                     brightness_ready ? brightness->percent : -1, 2};
  const Tile playback{has_media && media->playing ? "pause" : "play", T(S::kTypeMedia),
                      has_media && !media->title.empty() ? media->title : T(S::kControlIdle),
                      has_media && media->can_play_pause ? "media.playpause" : nullptr};
  const bool wireless = !settings.GetBool("hide_network", false);
  const bool show_display = !settings.GetBool("hide_brightness", false);
  const bool show_media = !settings.GetBool("hide_media", false);
  const Tile* desktop_tile = settings.GetBool("hide_desktop_icons", false) ? nullptr : &desktop;
  const Tile* display_tile = show_display ? &display : nullptr;
  const Tile* wifi_tile = wireless ? &wifi : nullptr;
  const Tile* bluetooth_tile = wireless ? &bluetooth : nullptr;
  std::vector<std::vector<const Tile*>> rows;
  if (context.columns < 4) {
    rows = {{wifi_tile, &theme}, {display_tile, &volume}};
  } else if (context.rows < 4) {
    rows = {{wifi_tile, bluetooth_tile, display_tile}, {&theme, desktop_tile, &volume}};
  } else {
    rows = {{wifi_tile, bluetooth_tile, &theme},
            {&sound, &mic, desktop_tile},
            {display_tile},
            {&volume},
            {show_media ? &playback : nullptr}};
  }
  for (auto& row : rows) std::erase(row, nullptr);
  std::erase_if(rows, [](const auto& row) { return row.empty(); });

  const double pad = std::clamp(std::min(context.width, context.height) * 0.075, 6.0, 13.0);
  const double gap = std::clamp(pad * 0.65, 4.0, 8.0);
  const double row_count = static_cast<double>(rows.size());
  const double height = (context.height - 2 * pad - (row_count - 1) * gap) / row_count;
  if (height < 22 || context.width < 30) return result;
  const auto accent = ThemeAccent(context);
  const auto ink = ThemeText(context);
  const auto muted_ink = ThemeMuted(context);
  auto surface = ink;
  surface.a = light ? .075f : .12f;
  auto key_background = ink;
  key_background.a = light ? .15f : .21f;
  const auto gauge = Mix(accent, RGBA(0xFFFFFF00), 0.43);
  double y = pad;
  for (const auto& row : rows) {
    int parts = 0;
    for (const Tile* tile : row) parts += context.columns >= 4 && context.rows < 4 ? tile->weight : 1;
    const double gaps = static_cast<double>(row.size() - 1) * gap;
    const double unit = (context.width - 2 * pad - gaps) / parts;
    double x = pad;
    for (const Tile* tile : row) {
      const double width = unit * (context.columns >= 4 && context.rows < 4 ? tile->weight : 1);
      if (width < 20) continue;
      AddRoundRect(&result.scene, x, y, width, height, 9, surface);
      // 滑块与命中区域共用同一行，标题区保留静音与系统设置入口。
      if (tile->percent >= 0 && context.widget->panel && width >= 86 && height >= 32) {
        const double bar = std::min(17.0, height * .39);
        const double by = y + height - bar - 4;
        const double left = x + 8, track = width - 16;
        const double pos = std::clamp(tile->percent, 0, 100) / 100.0;
        AddSvgIcon(&result.scene, left, (y + by - 13) * .5, 13, 13, tile->icon, ink);
        AddCardText(&result, context, left + 17, y, track - 17, by - y, tile->title, 11, 600, ink);
        AddHit(&result, x, y, width, by - y, tile->action, tile->title);
        AddRoundRect(&result.scene, left, by, track, bar, bar / 2, key_background);
        const double knob = bar / 2 + pos * (track - bar);
        AddRoundRect(&result.scene, left, by, knob + bar / 2, bar, bar / 2, ink);
        AddCircle(&result.scene, left + knob, by + bar / 2, bar / 2, muted_ink);
        AddCircle(&result.scene, left + knob, by + bar / 2, bar / 2 - 1, RGBA(0xFFFFFFFF));
        const bool right = pos < .5;
        AddText(&result.scene, left + 4, by, track - 8, bar, tile->status, 9, 600,
                right ? ink : (light ? RGBA(0xFFFFFFFF) : RGBA(0x101010FF)),
                right ? "right" : "left");
        AddHit(&result, left, by, track, bar + 3,
               tile == &volume ? "control.volume:" : "brightness.set:", tile->title);
        x += width + gap;
        continue;
      }
      const bool wide = width >= 91;
      const bool level_controls = tile->raise && tile->lower && width >= 49 && height >= 44;
      const double icon_size = std::clamp(height * 0.27, 10.0, 17.0);
      const double text_width = width - (wide ? 36.0 : 8.0);
      const double text_x = x + (wide ? 30.0 : 4.0);
      const double title_y = y + (wide ? 4.0 : height * 0.35);
      const double status_y = title_y + std::max(10.0, height * 0.21);
      const double status_height = std::min(16.0, std::max(8.0, height - (status_y - y) - 5));
      const double glyph_width = wide ? 27 : width;
      if (!wide && !level_controls) {
        const double d = std::min(height * .57, 25.0);
        const bool active = tile == &desktop && icons && *icons;
        AddCircle(&result.scene, x + width / 2, y + 2 + d / 2, d / 2,
                  active ? RGBA(0x2169E8FF) : key_background);
        AddSvgIcon(&result.scene, x + width / 2 - d * .30, y + 2 + d * .20, d * .60, d * .60,
                   tile->icon, active ? RGBA(0xFFFFFFFF) : ink);
        AddCardText(&result, context, x + 2, y + d + 2, width - 4, height - d - 2, tile->title, 10,
                    600, ink, "center");
        if (tile->action) AddHit(&result, x, y, width, height, tile->action, tile->title);
        x += width + gap;
        continue;
      }
      AddSvgIcon(&result.scene, x + (glyph_width - icon_size) / 2,
                 y + (wide ? (height - icon_size) / 2 : 2), icon_size, icon_size,
                 tile->icon, tile->action ? accent : muted_ink);
      AddText(&result.scene, text_x, title_y, text_width, std::min(18.0, height * 0.26),
              tile->title, std::clamp(width * 0.13, 8.5, 12.0), 650, ink,
              wide ? "left" : "center", false);
      if (!tile->status.empty()) {
        const double inset = level_controls && !wide ? 11 : 0;
        const double step_area = level_controls && wide ? 38 : 0;
        AddText(&result.scene, text_x + inset, status_y, text_width - inset * 2 - step_area,
                status_height, tile->status, std::clamp(width * 0.115, 7.5, 10.5), 500,
                muted_ink, wide ? "left" : "center", false);
      }
      if (tile->percent >= 0) {
        const double track = width - 14;
        AddRoundRect(&result.scene, x + 7, y + height - 5, track, 2, 1, key_background);
        AddRoundRect(&result.scene, x + 7, y + height - 5,
                     track * std::clamp(tile->percent, 0, 100) / 100.0, 2, 1, gauge);
      }
      if (tile->action) AddHit(&result, x, y, width, height, tile->action, tile->title);
      if (level_controls) {
        const double step_width = wide ? 18.0 : 12.0;
        const double left = wide ? x + width - 2 * step_width - 5 : x + 3;
        const double right = x + width - step_width - 3;
        const double py = status_y;
        const double ph = status_height;
        AddRoundRect(&result.scene, left, py, step_width, ph, 4, key_background);
        AddRoundRect(&result.scene, right, py, step_width, ph, 4, key_background);
        AddText(&result.scene, left, py, step_width, ph, "−", 9, 600, ink, "center", false);
        AddText(&result.scene, right, py, step_width, ph, "+", 9, 600, ink, "center", false);
        AddHit(&result, left, py, step_width, ph, tile->lower, std::string(tile->title) + " −");
        AddHit(&result, right, py, step_width, ph, tile->raise, std::string(tile->title) + " +");
      }
      x += width + gap;
    }
    y += height + gap;
  }
  result.next_update_ms = 1000;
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
  const bool grid = context.rows == 2;
  const int slots = context.columns;
  const double row_height = 24.0;
  const int capacity =
      grid ? slots
           : std::max(1, static_cast<int>((context.height - header - padding - 28) / row_height));
  const int total = static_cast<int>(folder->entries.size());
  const int pages = std::max(1, (total + capacity - 1) / capacity);
  int page = settings.GetInt("page", 0, 0, 100000);
  page = std::clamp(page, 0, pages - 1);
  const int first = page * capacity;
  const int count = std::min(capacity, total - first);
  for (int i = 0; i < count; ++i) {
    const int index = first + i;
    const system::FolderEntry& entry = folder->entries[static_cast<size_t>(index)];
    if (grid) {
      const double w = (context.width - 2 * padding) / slots;
      const double x = padding + i * w;
      const double h = context.height - header - padding - 28;
      const double d = std::min(w * .55, h * .57);
      AddSvgIcon(&result.scene, x + (w - d) / 2, header, d, d, entry.directory ? "folder" : "file",
                 ThemeAccent(context));
      AddCardText(&result, context, x, header + d, w, h - d, entry.name, 10, 500,
                  ThemeText(context), "center");
      AddHit(&result, x, header, w, h,
             "folder.open:" + std::to_string(folder->generation) + ":" + std::to_string(index),
             entry.name);
      continue;
    }
    const double y = header + i * row_height;
    AddSvgIcon(&result.scene, padding + 2, y + (row_height - 14) / 2, 14, 14,
               entry.directory ? "folder" : "file",
               entry.directory ? ThemeAccent(context) : ThemeMuted(context));
    const double size_width = !entry.directory && context.columns >= 4 ? 65 : 0;
    AddCardText(&result, context, padding + 20, y,
                context.width - padding * 2 - 20 - size_width, row_height,
                entry.name, 11, 400, ThemeText(context));
    if (!entry.directory && context.columns >= 4) {
      AddText(&result.scene, context.width - padding - 62, y, 62, row_height,
              FormatSize(entry.size), 9.5, 400, ThemeMuted(context), "right", false);
    }
    AddHit(&result, padding, y, context.width - 2 * padding, row_height,
           "folder.open:" + std::to_string(folder->generation) + ":" + std::to_string(index), entry.name);
  }
  if (total == 0) {
    AddText(&result.scene, padding, header, context.width - 2 * padding,
            context.height - header - padding, i18n::T(i18n::S::kFolderEmpty), 12, 400,
            ThemeMuted(context), "center");
  }
  const double footer = context.height - padding - 24;
  const double width = (context.width - 2 * padding) / (pages > 1 ? 4 : 2);
  const std::string parent = i18n::T(i18n::S::kFolderParent);
  const std::string refresh = i18n::T(i18n::S::kFolderRefresh);
  const auto control = [&](int slot, const std::string& text, const std::string& label,
                           const char* action) {
    const double x = padding + slot * width;
    AddCardText(&result, context, x, footer, width, 24, text, 10, 500,
                ThemeText(context), "center");
    AddHit(&result, x, footer, width, 24, action, label);
  };
  control(0, parent, parent, "folder.up");
  control(1, refresh, refresh, "folder.refresh");
  if (pages > 1) {
    control(2, "\u2039", std::to_string(page + 1) + " / " + std::to_string(pages),
            "folder.page_prev");
    control(3, "\u203a", std::to_string(page + 1) + " / " + std::to_string(pages),
            "folder.page_next");
  }
  return result;
}

// ---- 媒体 ----
// 功能：把已解码的封面放入固定大小的方框，缺图时用同尺寸的音乐图标占位。
void AddMediaArtwork(BuildResult* result, const UiContext& context,
                     const system::MediaSnapshot& media, double x, double y, double size) {
  const auto* cache = static_cast<const gfx::HostImageCache*>(context.image_cache);
  const auto bitmap = cache && !media.cover_path.empty() ? cache->Get(media.cover_path) : nullptr;
  auto shade = ThemeAccent(context);
  shade.a *= 0.12f;
  AddRoundRect(&result->scene, x, y, size, size, CardTokens(context).cover_radius, shade);
  if (!bitmap) {
    const bool vinyl = context.widget->alternate_style;
    AddSvgIcon(&result->scene, x + size / 4, y + size / 4, size / 2, size / 2, "music",
               vinyl ? RGBA(0xE2EBF7FF) : ThemeAccent(context));
    return;
  }
  scene::Command cover;
  cover.op = scene::Op::kImage;
  cover.x = x + 3;
  cover.y = y + 3;
  cover.width = size - 6;
  cover.height = size - 6;
  cover.image_data = bitmap;
  cover.fit = "cover";
  cover.radius = std::min((size - 6) * .5, context.widget->alternate_style ? size * .5 : 7.0);
  // 只读取解码缓存的稀疏采样点。没有封面时沿用中性主题。
  if (context.widget->panel && !result->scene.commands.empty() && bitmap->width && bitmap->height &&
      bitmap->pitch >= bitmap->width * 4 &&
      bitmap->bgra.size() >= static_cast<size_t>(bitmap->height) * bitmap->pitch) {
    scene::Color tone{0, 0, 0, 1};
    for (unsigned i = 0; i < 8; ++i)
      for (unsigned j = 0; j < 8; ++j) {
        const auto* pixel = bitmap->bgra.data() +
                            static_cast<size_t>(i * bitmap->height / 8) * bitmap->pitch +
                            (j * bitmap->width / 8) * 4;
        tone.r += pixel[2] / 16320.0f;
        tone.g += pixel[1] / 16320.0f;
        tone.b += pixel[0] / 16320.0f;
      }
    auto& panel = result->scene.commands.front();
    const auto base = panel.color;
    panel.color = Mix(base, tone, 0.42);
    panel.gradient = true;
    panel.gradient_end = Mix(base, tone, 0.19);
  }
  result->scene.commands.push_back(std::move(cover));
}

// 功能：实际绘制的图标按钮与命中矩形使用同一尺寸，标签含当前播放状态。
void AddMediaButton(BuildResult* result, const UiContext& context, double x, double y,
                    double side, const char* icon, i18n::S label, const char* action) {
  auto accent = ThemeAccent(context);
  accent.a *= 0.18f;
  if (!context.widget->alternate_style)
    AddCircle(&result->scene, x + side / 2, y + side / 2, side / 2, accent);
  const double d = side * (context.widget->alternate_style ? .74 : .58);
  AddSvgIcon(&result->scene, x + (side - d) / 2, y + (side - d) / 2, d, d, icon,
             ThemeText(context));
  AddHit(result, x, y, side, side, action, i18n::T(label));
}

BuildResult BuildMedia(const UiContext& context) {
  using i18n::S;
  BuildResult result;
  AddPanel(context, &result);
  const auto& style = CardTokens(context);
  const double inset = CardInset(context);
  const double width = context.width - 2 * inset;
  const double height = context.height - 2 * inset;
  if (width < 20 || height < 24) return result;
  const auto* media = Media(context);
  if (!media || !media->has_session) {
    AddCardText(&result, context, inset, inset, width, height, i18n::T(S::kMediaNoSession),
                style.detail_text, 500, ThemeMuted(context), "center");
    return result;
  }

  const std::string title = media->title.empty() ? i18n::T(S::kMediaUnknownTrack) : media->title;
  const auto playback_label = media->playing ? S::kMediaPause : S::kMediaPlay;
  const char* playback_icon = media->playing ? "pause" : "play";
  const double button =
      std::min({static_cast<double>(style.control), width * 0.48, height * 0.48,
                width >= 150 && height >= 95 ? (width * .58 - 3 * style.gap) / 3 : 30.0});
  const double gap = style.gap;
  const bool vinyl = context.widget->alternate_style;
  // 有效横版封面使用等比裁切，播放和切歌按钮保持独立命中。
  if (!vinyl && context.width>=260 && context.height>=120 && context.rows==2 &&
      context.image_cache && !media->cover_path.empty()) {
    const auto* cache=static_cast<const gfx::HostImageCache*>(context.image_cache);
    if (const auto image=cache->Get(media->cover_path)) {
      scene::Command cover;
      cover.op=scene::Op::kImage;
      cover.width=context.width;
      cover.height=context.height;
      cover.image_data=image;
      cover.fit="cover";
      cover.radius=style.radius;
      result.scene.commands.push_back(std::move(cover));
      AddRoundRect(&result.scene,0,context.height*.28,context.width,context.height*.72,
                   .1,RGBA(0x00000000));
      result.scene.commands.back().gradient=true;
      result.scene.commands.back().gradient_end=RGBA(0x000000DB);
      const double bottom=context.height-inset;
      double end=context.width-inset;
      auto control=[&](bool enabled,const char* icon,S label,const char* action,double d) {
        if (!enabled) return;
        end-=d;
        AddCircle(&result.scene,end+d/2,bottom-20,d/2,RGBA(0xFFFFFF55));
        AddSvgIcon(&result.scene,end+d*.25,bottom-20-d*.25,d*.5,d*.5,icon,RGBA(0xFFFFFFFF));
        AddHit(&result,end,bottom-20-d/2,d,d,action,i18n::T(label));
        end-=6;
      };
      control(media->can_play_pause,playback_icon,playback_label,"media.playpause",40);
      control(media->can_next,"next",S::kMediaNext,"media.next",28);
      control(media->can_previous,"previous",S::kMediaPrevious,"media.previous",28);
      AddCardText(&result,context,inset,bottom-43,end-inset,24,title,18,650,RGBA(0xFFFFFFFF));
      AddCardText(&result,context,inset,bottom-19,end-inset,19,media->artist,12,500,RGBA(0xFFFFFFDC));
      return result;
    }
  }
  const auto artwork = [&](double left, double top, double side) {
    if (vinyl) {
      AddCircle(&result.scene, left + side / 2, top + side / 2, side / 2, RGBA(0x101013FF));
      for (int groove = 0; groove < 5; ++groove)
        AddProgressRing(&result.scene, left + side / 2, top + side / 2,
                        side * (.36 + .026 * groove), .65, 1, RGBA(0x29292AFF), RGBA(0x29292AFF));
      AddMediaArtwork(&result, context, *media, left + side * .16, top + side * .16, side * .68);
    } else {
      AddMediaArtwork(&result, context, *media, left, top, side);
    }
  };
  if (height >= 82 && context.columns == 2) {
    const double side = std::min(width * .6, height * .48);
    artwork(vinyl ? (context.width - side) / 2 : inset, inset, side);
    if (!vinyl)
      AddSvgIcon(&result.scene, context.width - inset - 16, inset, 16, 16, "music",
                 ThemeText(context));
    const double bh = std::min(24.0, height * .23);
    const double body = height - side - bh;
    const bool artist = !vinyl && !media->artist.empty() && body >= 27;
    AddCardText(&result, context, inset, inset + side, width, artist ? body * .54 : body, title, 13,
                650, ThemeText(context), vinyl ? "center" : "left");
    if (artist)
      AddCardText(&result, context, inset, inset + side + body * .54, width, body * .46,
                  media->artist, 11, 450, ThemeMuted(context));
    const double y = context.height - inset - bh;
    if (media->can_play_pause)
      AddMediaButton(&result, context, (context.width - bh) / 2, y, bh, playback_icon,
                     playback_label, "media.playpause");
    if (media->can_previous)
      AddMediaButton(&result, context, inset, y, bh, "previous", S::kMediaPrevious,
                     "media.previous");
    if (media->can_next)
      AddMediaButton(&result, context, context.width - inset - bh, y, bh, "next", S::kMediaNext,
                     "media.next");
    return result;
  }
  const bool expanded = width >= 150 && height >= 95;
  if (!expanded) {
    const bool horizontal = width >= height * 1.5;
    const double end = context.width - inset;
    const double bottom = context.height - inset;
    const double button_x = horizontal ? end - button : (context.width - button) / 2;
    const double button_y = horizontal ? inset + (height - button) / 2 : bottom - button;
    const double side = horizontal && width > 94 ? std::min(height, 32.0) : 0;
    if (side > 0) artwork(inset, inset + (height - side) / 2, side);
    const double start = inset + (side > 0 ? side + 4 : 0);
    const double text_right = horizontal && media->can_play_pause ? button_x - gap : end;
    const double text_bottom = !horizontal && media->can_play_pause ? button_y - gap : bottom;
    const double title_height = std::min(text_bottom - inset,
                                         static_cast<double>(style.title_text + 4));
    const bool show_artist = text_bottom - inset >= title_height + style.detail_text + 4 &&
                             !media->artist.empty();
    const double artist_height = show_artist ? style.detail_text + 4 : 0;
    const double top = inset + (text_bottom - inset - title_height - artist_height) / 2;
    const char* align = horizontal ? "left" : "center";
    AddCardText(&result, context, start, top, text_right - start, title_height, title,
                style.title_text, 600, ThemeText(context), align);
    if (show_artist) {
      AddCardText(&result, context, start, top + title_height, text_right - start, artist_height,
                  media->artist, style.detail_text, 500, ThemeMuted(context), align);
    }
    if (media->can_play_pause) {
      AddMediaButton(&result, context, button_x, button_y, button,
                     playback_icon, playback_label, "media.playpause");
    }
    return result;
  }

  const int buttons = static_cast<int>(media->can_previous) +
                      static_cast<int>(media->can_play_pause) + static_cast<int>(media->can_next);
  const bool show_progress = media->duration_ms > 0;
  const double footer = buttons > 0 ? button + gap : 0.0;
  const double progress_band = show_progress ? 12 + gap : 0.0;
  const bool history = context.rows >= 4 && height >= 190;
  const double main_height = history ? height * .48 : height;
  const double body_height = main_height - footer - progress_band;
  const double art = std::min(main_height, width * (vinyl ? 0.42 : 0.36));
  const double text_x = inset + art + gap;
  const double text_width = context.width - inset - text_x;
  const double title_height = style.title_text + 6.0;
  const double artist_height = media->artist.empty() ? 0 : style.detail_text + 4.0;
  const double top = inset + std::max(0.0, (body_height - title_height - artist_height) / 2);
  artwork(inset, inset + (main_height - art) / 2, art);
  if (history) {
    const double y = inset + main_height + gap;
    [[maybe_unused]] const bool en = i18n::CurrentLocale() == i18n::Locale::kEnUS;
    AddLine(&result.scene, inset, y, inset + width, y, .8, RGBA(0x88888860));
    AddText(&result.scene, inset, y + 3, width, 22, i18n::T(i18n::S::kUiRecentlyPlayed), 12, 600,
            ThemeMuted(context));
    const auto now = media->title + (media->artist.empty() ? std::string() : " · " + media->artist);
    int row = 0;
    const double line = (height - main_height - gap - 28) / 3;
    if (context.recent_tracks)
      for (const auto& item : *context.recent_tracks) {
        if (item == now || row >= 3) continue;
        const double top_y = y + 26 + line * row++;
        AddSvgIcon(&result.scene, inset, top_y + (line - 14) / 2, 14, 14, "music",
                   ThemeMuted(context));
        AddCardText(&result, context, inset + 23, top_y, width - 23, line, item, 12, 500,
                    ThemeText(context));
      }
    if (!row)
      AddCardText(&result, context, inset, y + 26, width, line * 2,
                  i18n::T(i18n::S::kUiNoRecentTracks), 12, 450, ThemeMuted(context),
                  "center");
  }
  AddCardText(&result, context, text_x, top, text_width, std::min(title_height, body_height),
              title, style.title_text, 650, ThemeText(context));
  if (body_height >= title_height + artist_height) {
    AddCardText(&result, context, text_x, top + title_height, text_width, artist_height,
                media->artist, style.detail_text, 500, ThemeMuted(context));
  }
  if (show_progress) {
    const double progress_y = inset + body_height + gap;
    const double fraction = std::clamp(static_cast<double>(media->position_ms) /
                                           static_cast<double>(media->duration_ms), 0.0, 1.0);
    auto track = ThemeMuted(context);
    track.a *= 0.28f;
    AddRoundRect(&result.scene, text_x, progress_y + 4, text_width, 4, 2, track);
    AddRoundRect(&result.scene, text_x, progress_y + 4, text_width * fraction, 4, 2,
                 ThemeAccent(context));
    if (media->can_seek) {
      for (int i = 0; i < 5; ++i) {
        const int tenth = i * 2 + 1;
        AddHit(&result, text_x + text_width * i / 5, progress_y, text_width / 5, 12,
               "media.seek:0." + std::to_string(tenth),
               i18n::F(S::kMediaSeek, std::to_string(tenth * 10)));
      }
    }
  }
  const double button_y = inset + main_height - button;
  double button_x =
      text_x + std::max(0.0, (text_width - button * buttons - gap * std::max(0, buttons - 1)) / 2);
  const auto add = [&](bool enabled, const char* icon, S label, const char* action) {
    if (!enabled) return;
    AddMediaButton(&result, context, button_x, button_y, button, icon, label, action);
    button_x += button + gap;
  };
  add(media->can_previous, "previous", S::kMediaPrevious, "media.previous");
  add(media->can_play_pause, playback_icon, playback_label, "media.playpause");
  add(media->can_next, "next", S::kMediaNext, "media.next");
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
      if (i == 0)
        AddRoundRect(&result.scene, padding - 3, y, context.width - 2 * padding + 6, row_height, 8,
                     Mix(ThemeAccent(context), RGBA(0x00000000), .85));
      else
        AddLine(&result.scene, padding, y, context.width - padding, y, .6, RGBA(0x88888850));
      AddText(&result.scene, padding, y, context.width - padding * 2 - 44, row_height,
              clipboard->items[static_cast<size_t>(i)], 10.5, 400, ThemeText(context),
              "left", false);
      AddText(&result.scene, context.width - padding - 40, y, 40, row_height,
              i18n::T(i18n::S::kAiCopy), 9.5, 400, ThemeAccent(context), "right", false);
      AddHit(&result, padding, y, context.width - 2 * padding, row_height,
             "clipboard.copy:" + std::to_string(clipboard->generation) + ":" + std::to_string(i),
             i18n::T(i18n::S::kAiCopy));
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

    case config::WidgetType::kToggle: return BuildToggle(context);
    case config::WidgetType::kFolder: return BuildFolder(context);
    case config::WidgetType::kControlCenter:
    case config::WidgetType::kMedia: {
      auto result=context.widget->type==config::WidgetType::kMedia ? BuildMedia(context) : BuildControlCenter(context);
      const auto* media=Media(context);
      if(media && media->track) for(auto& hit:result.hits)
        if(hit.action.starts_with("media.")) hit.action+="@"+std::to_string(media->track);
      return result;
    }
    case config::WidgetType::kClipboard: return BuildClipboard(context);
    default: return BuildResult{};
  }
}

bool ApplySystemAction(config::Widget* widget, const std::string& action, std::string* error) {
  if (!widget) return false;
  if (widget->type == config::WidgetType::kFolder &&
      (action == "folder.page_next" || action == "folder.page_prev")) {
    json::Document document;
    std::string parse_error;
    const std::string input = widget->settings_json.empty() ? "{}" : widget->settings_json;
    if (!json::Document::Parse(input, json::Limits{}, &document, &parse_error) ||
        !document.root() || !cJSON_IsObject(document.root())) {
      if (error) *error = parse_error;
      return false;
    }
    const cJSON* page_item =
        cJSON_GetObjectItemCaseSensitive(document.root(), "page");
    int page = page_item && cJSON_IsNumber(page_item)
                   ? static_cast<int>(page_item->valuedouble)
                   : 0;
    page = action == "folder.page_next" ? page + 1 : std::max(0, page - 1);
    cJSON_DeleteItemFromObjectCaseSensitive(document.root(), "page");
    cJSON_AddNumberToObject(document.root(), "page", page);
    widget->settings_json = json::PrintUnformatted(document.root());
    return true;
  }
  // 其余系统动作由宿主服务执行（音量/媒体/剪贴板/文件夹打开）；这里不伪造状态。
  (void)action;
  (void)error;
  return false;
}

}  // namespace dw::widget
