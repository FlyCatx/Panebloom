// UI 线程按当前可见组件更新系统服务订阅。临时子组件只在遍历期间有效。
#include "app/app.h"
#include "common/json.h"
#include "common/strings.h"
#include "widget/widget_ui.h"
#include "cJSON.h"
#include <algorithm>

namespace dw::app {
void App::RefreshSystemServices() {
  if (!audio_service_ && !media_service_ && !folder_service_ && !clipboard_service_) return;
  const auto now = NowUnixMs();
  bool desktop_controls_needed = false;
  bool audio_needed = false;
  bool brightness_needed = false;
  bool media_needed = false;
  bool history_needed = false;
  bool clipboard_enabled = false;
  std::vector<std::string> folder_paths;
  auto inspect = [&](const config::Widget& widget) {
    switch (widget.type) {
      case config::WidgetType::kControlCenter:
        brightness_needed = true;
        desktop_controls_needed = desktop_controls_needed ||
                                  (widget.span_columns >= 4 &&
                                   !widget::Settings(widget).GetBool("hide_desktop_icons", false));
        audio_needed = true;
        media_needed = true;
        break;
      case config::WidgetType::kToggle:
        brightness_needed |= widget::Settings(widget).GetString("kind", "", 24) == "brightness";
        audio_needed = true;
        break;
      case config::WidgetType::kMedia:
        history_needed |= widget.span_rows >= 4;
        media_needed = true;
        if (image_cache_ && media_service_) {
          const auto media = media_service_->Snapshot();
          if (media && !media->cover_path.empty()) image_cache_->Request(media->cover_path);
        }
        break;
      case config::WidgetType::kClipboard:
        clipboard_enabled = clipboard_enabled || widget::Settings(widget).GetBool("enabled", false);
        break;
      case config::WidgetType::kFolder: {
        const std::string path = widget::Settings(widget).GetString("path", "", 1024);
        if (!path.empty()) folder_paths.push_back(path);
        break;
      }
      case config::WidgetType::kSlideshow: {
        const widget::Settings settings(widget);
        const std::string path = settings.GetString("directory", "", 1024);
        if (!path.empty()) folder_paths.push_back(path);
        if (!image_cache_ || !folder_service_ || path.empty()) break;
        const auto snapshot = folder_service_->Snapshot(path);
        if (!snapshot) break;
        std::vector<std::string> images;
        for (const auto& entry : snapshot->entries) {
          if (!entry.directory && widget::IsSlideImage(entry.name)) images.push_back(entry.path);
        }
        if (!images.empty()) {
          const auto index = widget::SlideIndex(settings, widget.alternate_style ? now : 0, images.size());
          image_cache_->Request(images[index]);
        }
        break;
      }
      default:
        break;
    }
  };

  for (auto& widget : config_.widgets) {
    if (widget.placement != "placed" || !widget.enabled) continue;
    if (widget.type == config::WidgetType::kSmartStack && media_service_) {
      json::Document doc;
      bool subscribed = false;
      if (json::Document::Parse(widget.settings_json, json::Limits{}, &doc, nullptr)) {
        const cJSON* items = cJSON_GetObjectItemCaseSensitive(doc.root(), "children");
        const cJSON* item = nullptr;
        cJSON_ArrayForEach(item, items) {
          const auto* type = cJSON_GetObjectItemCaseSensitive(item, "type");
          if (cJSON_IsString(type) && std::string_view(type->valuestring) == "media")
            subscribed = true;
        }
      }
      media_needed |= subscribed;
      const auto playback = media_service_->Snapshot();
      const bool playing = subscribed && playback && playback->has_session && playback->playing;
      if (widget.stack_media_playing != playing) {
        widget.stack_media_playing = playing;
        if (auto* card = FindWindowById(widget.id)) card->RequestRender(0);
      }
    }
    inspect(widget);
    if (!config::IsStack(widget.type) && widget.type != config::WidgetType::kGroup) continue;
    auto children = widget::VisibleContainerChildren(widget, now);
    for (auto& child : children) {
      if (child.type == config::WidgetType::kWeather) RequestWeatherFor(child, false);
      inspect(child);
    }
  }
  desktop_icons_visible_ = desktop_controls_needed ? desktop_layer_.IconsVisible() : std::nullopt;
  if (audio_service_ && audio_needed) audio_service_->Refresh();
  if (brightness_service_ && brightness_needed) brightness_service_->Refresh(nullptr);
  if (!history_needed) recent_tracks_.clear();
  if (media_service_) {
    media_service_->SetActive(media_needed);
    const auto media = media_service_->Snapshot();
    if (history_needed && media && media->has_session && media->playing && !media->title.empty()) {
      const auto name =
          media->title + (media->artist.empty() ? std::string() : " · " + media->artist);
      if (recent_tracks_.empty() || recent_tracks_.front() != name) {
        std::erase(recent_tracks_, name);
        recent_tracks_.insert(recent_tracks_.begin(), name);
        if (recent_tracks_.size() > 4) recent_tracks_.resize(4);
      }
    }
  }
  if (clipboard_service_) clipboard_service_->SetEnabled(clipboard_enabled, nullptr);
  if (folder_service_) {
    std::string key;
    for (const std::string& path : folder_paths) {
      key += path;
      key += '\n';
    }
    if (key != folder_request_key_) {
      folder_request_key_ = key;
      for (const std::string& path : folder_paths) folder_service_->Request(path, false);
    }
  }
}

}  // namespace dw::app
