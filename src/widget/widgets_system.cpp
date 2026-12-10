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
      AddSvgIcon(&result.scene, (context.width - 14) / 2, context.height * 0.55,
                 14, 14, "bolt", ThemeAccent(context));
    }
  } else {
    const double header = AddHeader(context, &result, i18n::T(i18n::S::kTypeBattery));
    if (is_charging) {
      AddSvgIcon(&result.scene, context.width - padding - 14, 10, 14, 14, "bolt", accent);
    }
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
    AddSvgIcon(&result.scene, cx - 9, cy - 15, 18, 18, on ? "check" : "circle",
               on ? RGBA(0xFFFFFFFF) : ThemeMuted(context));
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
                      has_media ? "media.playpause" : nullptr};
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
    rows = {{wifi_tile, bluetooth_tile}, {display_tile, &volume}, {&sound, &theme},
            {show_media ? &playback : nullptr, &mic, desktop_tile}};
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
  const auto surface = Mix(ink, RGBA(0xFFFFFF00), 0.92);
  const auto key_background = Mix(ink, RGBA(0xFFFFFF00), 0.88);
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
      const bool wide = width >= 91;
      const bool level_controls = tile->raise && tile->lower && width >= 49 && height >= 44;
      const double icon_size = std::clamp(height * 0.27, 10.0, 17.0);
      const double text_width = width - (wide ? 36.0 : 8.0);
      const double text_x = x + (wide ? 30.0 : 4.0);
      const double title_y = y + (wide ? 4.0 : height * 0.35);
      const double status_y = title_y + std::max(10.0, height * 0.21);
      const double status_height = std::min(16.0, std::max(8.0, height - (status_y - y) - 5));
      const double glyph_width = wide ? 27 : width;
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
  const double row_height = 24.0;
  const int capacity = std::max(1, static_cast<int>((context.height - header - padding - 28) /
                                                   row_height));
  const int total = static_cast<int>(folder->entries.size());
  const int pages = std::max(1, (total + capacity - 1) / capacity);
  int page = settings.GetInt("page", 0, 0, 100000);
  page = std::clamp(page, 0, pages - 1);
  const int first = page * capacity;
  const int count = std::min(capacity, total - first);
  for (int i = 0; i < count; ++i) {
    const int index = first + i;
    const system::FolderEntry& entry = folder->entries[static_cast<size_t>(index)];
    const double y = header + i * row_height;
    AddSvgIcon(&result.scene, padding + 2, y + (row_height - 14) / 2, 14, 14,
               entry.directory ? "folder" : "file",
               entry.directory ? ThemeAccent(context) : ThemeMuted(context));
    AddText(&result.scene, padding + 20, y, context.width - padding * 2 - 80, row_height,
            entry.name, 11, 400, ThemeText(context), "left", false);
    if (!entry.directory && context.columns >= 4) {
      AddText(&result.scene, context.width - padding - 62, y, 62, row_height,
              FormatSize(entry.size), 9.5, 400, ThemeMuted(context), "right", false);
    }
    AddHit(&result, padding, y, context.width - 2 * padding, row_height,
           "folder.open:" + std::to_string(index), entry.name);
  }
  if (total == 0) {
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
  if (pages > 1) {
    const double controls = context.width - padding - 120.0;
    AddText(&result.scene, controls, footer, 26, 24, "‹", 13, 600, ThemeText(context),
            "center");
    AddHit(&result, controls, footer, 26, 24, "folder.page_prev", "prev");
    AddText(&result.scene, controls + 24, footer, 64, 24,
            std::to_string(page + 1) + " / " + std::to_string(pages), 9.5, 400,
            ThemeMuted(context), "center");
    AddText(&result.scene, controls + 88, footer, 26, 24, "›", 13, 600, ThemeText(context),
            "center");
    AddHit(&result, controls + 88, footer, 26, 24, "folder.page_next", "next");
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
    AddSvgIcon(&result->scene, x + size / 4, y + size / 4, size / 2, size / 2,
               "music", ThemeAccent(context));
    return;
  }
  scene::Command cover;
  cover.op = scene::Op::kImage;
  cover.x = x + 3;
  cover.y = y + 3;
  cover.width = size - 6;
  cover.height = size - 6;
  cover.image_data = bitmap;
  cover.fit = "contain";
  result->scene.commands.push_back(std::move(cover));
}

// 功能：实际绘制的图标按钮与命中矩形使用同一尺寸，标签含当前播放状态。
void AddMediaButton(BuildResult* result, const UiContext& context, double x, double y,
                    double side, const char* icon, i18n::S label, const char* action) {
  auto accent = ThemeAccent(context);
  accent.a *= 0.18f;
  AddCircle(&result->scene, x + side / 2, y + side / 2, side / 2, accent);
  AddSvgIcon(&result->scene, x + side / 4, y + side / 4, side / 2, side / 2,
             icon, ThemeText(context));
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
  const double button = std::min({static_cast<double>(style.control), width * 0.48, height * 0.48});
  const double gap = style.gap;
  const bool expanded = width >= 150 && height >= 95;
  if (!expanded) {
    const bool horizontal = width >= height * 1.5;
    const double end = context.width - inset;
    const double bottom = context.height - inset;
    const double button_x = horizontal ? end - button : (context.width - button) / 2;
    const double button_y = horizontal ? inset + (height - button) / 2 : bottom - button;
    const double text_right = horizontal && media->can_play_pause ? button_x - gap : end;
    const double text_bottom = !horizontal && media->can_play_pause ? button_y - gap : bottom;
    const double title_height = std::min(text_bottom - inset,
                                         static_cast<double>(style.title_text + 4));
    const bool show_artist = text_bottom - inset >= title_height + style.detail_text + 4 &&
                             !media->artist.empty();
    const double artist_height = show_artist ? style.detail_text + 4 : 0;
    const double top = inset + (text_bottom - inset - title_height - artist_height) / 2;
    const char* align = horizontal ? "left" : "center";
    AddCardText(&result, context, inset, top, text_right - inset, title_height, title,
                style.title_text, 600, ThemeText(context), align);
    if (show_artist) {
      AddCardText(&result, context, inset, top + title_height, text_right - inset, artist_height,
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
  const double body_height = height - footer - progress_band;
  const double art = std::min(body_height, width * 0.34);
  const double text_x = inset + art + gap;
  const double text_width = context.width - inset - text_x;
  const double title_height = style.title_text + 6.0;
  const double artist_height = media->artist.empty() ? 0 : style.detail_text + 4.0;
  const double top = inset + std::max(0.0, (body_height - title_height - artist_height) / 2);
  AddMediaArtwork(&result, context, *media, inset, inset, art);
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
    AddRoundRect(&result.scene, inset, progress_y + 4, width, 4, 2, track);
    AddRoundRect(&result.scene, inset, progress_y + 4, width * fraction, 4, 2,
                 ThemeAccent(context));
    if (media->can_seek) {
      for (int i = 0; i < 5; ++i) {
        const int tenth = i * 2 + 1;
        AddHit(&result, inset + width * i / 5, progress_y, width / 5, 12,
               "media.seek:0." + std::to_string(tenth), i18n::F(S::kMediaSeek, std::to_string(tenth * 10)));
      }
    }
  }
  const double button_y = context.height - inset - button;
  double button_x = (context.width - button * buttons - gap * std::max(0, buttons - 1)) / 2;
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
