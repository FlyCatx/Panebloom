// 系统命令、文件夹选择和后台翻译请求。在宿主 UI 线程执行，状态归 App 所有。
#include "app/ai/ai_chat_input.h"
#include "app/app.h"
#include "common/strings.h"
#include "common/json.h"
#include "common/path.h"
#include "common/time_util.h"
#include "widget/widget_settings.h"
#include "widget/registry.h"
#include "widget/widget_ui.h"
#include "workspace/shared/input_dialog.h"
#include "cJSON.h"
#include "app/ai/offline_worker.h"
#include "widget/offline_translation.h"
#include "workspace/tools/color_picker.h"
#include <shlobj.h>
#include <shellapi.h>

namespace dw::app {
bool App::PickFolder(HWND owner, std::string* selected) {
  if (!selected) return false;
  wchar_t directory[32768]{};
  OPENFILENAMEW request{};
  request.hwndOwner=owner;
  request.lpstrFile=directory;
  request.nMaxFile=32768;
  if(!PickFile(&request,false,true)) return false;
  *selected=Utf16ToUtf8(directory);
  return true;
}

bool App::HandleSystemAction(window::WidgetWindow* window, const std::string& action,
                             std::string* error, const config::Widget* child) {
  if (!window) return false;
  const config::Widget* parent = config_.FindWidget(window->config().id);
  const config::Widget* current = child ? child : parent;
  if (!current) return false;
  if(!child&&current->type==config::WidgetType::kTranslate)current=&window->config();
  const auto persist = [&](const std::function<void(cJSON*)>& mutate) {
    config::Widget updated = *current;
    json::Document document;
    std::string parse_error;
    if (!json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                               json::Limits{}, &document, &parse_error) ||
        !document.root() || !cJSON_IsObject(document.root())) {
      if (error) *error = parse_error;
      return false;
    }
    mutate(document.root());
    updated.settings_json = json::PrintUnformatted(document.root());
    std::string apply_error;
    if(updated.type==config::WidgetType::kTranslate && action!="translate.swap"){
      if(child){
        auto container=window->config();
        if(!widget::PersistContainerChild(&container,updated,error))return false;
        window->SetRuntimeSettings(container.settings_json);
      }else window->SetRuntimeSettings(updated.settings_json);
      return true;
    }
    if (child && parent) {
      config::Widget updated_parent = *parent;
      if (!widget::PersistContainerChild(&updated_parent, updated, error)) return false;
      return ApplyWidget(updated_parent, error);
    }
    if (!ApplyWidget(updated, &apply_error)) {
      if (error) *error = apply_error;
      return false;
    }
    return true;
  };
  if ((current->type == config::WidgetType::kControlCenter ||
       (current->type==config::WidgetType::kToggle && action.starts_with("brightness.set:"))) &&
      (action.starts_with("control.volume:") || action.starts_with("brightness.set:"))) {
    const auto digits = action.substr(action.find(':') + 1);
    if (digits.empty() || digits.size() > 3 ||
        digits.find_first_not_of("0123456789") != std::string::npos)
      return false;
    const int level = std::stoi(digits);
    if (level > 100) return false;
    const bool ok =
        action.starts_with("control.")
            ? audio_service_ && audio_service_->SetVolume(static_cast<float>(level) / 100.0f, error)
            : brightness_service_ && brightness_service_->supported() &&
                  brightness_service_->SetPercent(level, error);
    if (ok) RefreshScenes(true);
    return ok;
  }
  if (action == "control.mute") {
    if (!audio_service_) {
      if (error) *error = i18n::T(i18n::S::kToggleUnsupported);
      return false;
    }
    if (!audio_service_->ToggleMute(error)) return false;
    RefreshScenes(true);
    return true;
  }
  if (action == "control.volume_up" || action == "control.volume_down") {
    if (!audio_service_) return false;
    const auto snapshot = audio_service_->Snapshot();
    const float delta = action == "control.volume_up" ? 0.05f : -0.05f;
    if (!audio_service_->SetVolume(std::clamp(snapshot->volume + delta, 0.0f, 1.0f), error)) {
      return false;
    }
    RefreshScenes(true);
    return true;
  }
  if (action == "control.settings") return OpenTarget("ms-settings:", error);
  if (action == "control.wifi") return OpenTarget("ms-settings:network-wifi", error);
  if (action == "control.bluetooth") return OpenTarget("ms-settings:bluetooth", error);
  if (action == "control.display") return OpenTarget("ms-settings:display", error);
  if (action == "control.sound") return OpenTarget("ms-settings:sound", error);
  if (action == "control.mic") return OpenTarget("ms-settings:sound-defaultinputproperties", error);
  if (action == "control.desktop_icons") {
    if (!desktop_layer_.ToggleIcons()) {
      if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
      return false;
    }
    desktop_icons_visible_ = desktop_layer_.IconsVisible();
    RefreshScenes(true);
    return true;
  }
  if (action == "control.theme") {
    const bool light = WidgetUsesLightTheme();
    const std::string old_theme = settings_.ui_theme;
    settings_.ui_theme = light ? "dark" : "light";
    if (!SaveSettings(error)) {
      settings_.ui_theme = old_theme;
      return false;
    }
    NotifySettingsChanged();
    return true;
  }
  if (action == "brightness.up" || action == "brightness.down") {
    if (!brightness_service_ || !brightness_service_->supported()) return false;
    const int delta = action == "brightness.up" ? 10 : -10;
    if (!brightness_service_->Adjust(delta, error)) return false;
    RefreshScenes(true);
    return true;
  }
  if (action.rfind("toggle.flip:", 0) == 0) {
    const std::string kind = action.substr(12);
    if (kind == "wifi") return OpenTarget("ms-settings:network-wifi", error);
    if (kind == "bluetooth") return OpenTarget("ms-settings:bluetooth", error);
    bool ok = false;
    if ((kind == "mute" || kind == "volume") && audio_service_) {
      ok = audio_service_->ToggleMute(error);
    } else if (kind == "brightness" && brightness_service_ && brightness_service_->supported()) {
      const auto snapshot = brightness_service_->Snapshot();
      if (snapshot && snapshot->valid) {
        ok = brightness_service_->SetPercent(snapshot->percent > 50 ? 50 : 100, error);
      }
    }
    if (!ok && error && error->empty()) *error = i18n::T(i18n::S::kToggleUnsupported);
    if (ok) RefreshScenes(true);
    return ok;
  }
  if (action.rfind("media.", 0) == 0) {
    if (!media_service_) return false;
    const auto split=action.find('@');
    const auto target=media_service_->Snapshot()->track;
    if(!target || (split!=std::string::npos && action.substr(split+1)!=std::to_string(target))) return true;
    const auto name=action.substr(0,split);
    if(name=="media.playpause") media_service_->Queue(1,0,target);
    else if(name=="media.next") media_service_->Queue(2,0,target);
    else if(name=="media.previous") media_service_->Queue(3,0,target);
    else if(name.starts_with("media.seek:")) media_service_->Queue(4,std::clamp(std::atof(name.c_str()+11),0.,1.),target);
    else return false;
    return true;
  }
  if (action == "clipboard.enable") {
    if (!clipboard_service_) return false;
    const widget::Settings settings(*current);
    const bool enabled = !settings.GetBool("enabled", false);
    if (!clipboard_service_->SetEnabled(enabled, error)) return false;
    const bool persisted = persist([&](cJSON* root) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, "enabled");
      cJSON_AddBoolToObject(root, "enabled", enabled);
    });
    RefreshScenes(true);
    return persisted;
  }
  if (action == "clipboard.clear") {
    if (!clipboard_service_) return false;
    clipboard_service_->Clear();
    RefreshScenes(true);
    return true;
  }
  if (action.rfind("clipboard.copy:", 0) == 0) {
    if (!clipboard_service_) return false;
    const auto snapshot = clipboard_service_->Snapshot();
    if (!snapshot) return false;
    const std::string prefix = "clipboard.copy:" + std::to_string(snapshot->generation) + ":";
    if (!StartsWith(action, prefix)) {
      window->RequestRender(0);
      return false;
    }
    const int index = std::atoi(action.c_str() + prefix.size());
    if (index < 0 || index >= static_cast<int>(snapshot->items.size())) return false;
    return SetClipboardText(snapshot->items[static_cast<size_t>(index)]);
  }
  if (action == "folder.refresh") {
    if (!folder_service_) return false;
    const widget::Settings settings(*current);
    const std::string path = settings.GetString("path", "", 1024);
    if (path.empty()) return false;
    folder_service_->Request(path, true);
    return true;
  }
  if (action == "folder.up") {
    if (!folder_service_) return false;
    const widget::Settings settings(*current);
    const std::string path = settings.GetString("path", "", 1024);
    const std::string upper_path = system::FolderService::Parent(path);
    if (upper_path.empty() || upper_path == path) return false;
    const bool persisted = persist([&](cJSON* root) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, "path");
      cJSON_AddStringToObject(root, "path", upper_path.c_str());
      cJSON_DeleteItemFromObjectCaseSensitive(root, "page");
      cJSON_AddNumberToObject(root, "page", 0);
    });
    RefreshSystemServices();
    return persisted;
  }
  if (action.rfind("folder.open:", 0) == 0) {
    if (!folder_service_) return false;
    const widget::Settings settings(*current);
    const std::string path = settings.GetString("path", "", 1024);
    const auto snapshot = folder_service_->Snapshot(path);
    if (!snapshot || snapshot->loading || !snapshot->error.empty()) return false;
    const std::string prefix = "folder.open:" + std::to_string(snapshot->generation) + ":";
    if (!StartsWith(action, prefix)) {
      window->RequestRender(0);
      return false;
    }
    const int index = std::atoi(action.c_str() + prefix.size());
    if (index < 0 || index >= static_cast<int>(snapshot->entries.size())) {
      return false;
    }
    return OpenTarget(snapshot->entries[static_cast<size_t>(index)].path, error);
  }
  if (action == "folder.choose" || action == "slideshow.choose") {
    std::string selected;
    if (!PickFolder(window->hwnd(), &selected) || selected.empty()) return true;
    const char* key = action == "folder.choose" ? "path" : "directory";
    const bool persisted = persist([&](cJSON* root) {
      cJSON_DeleteItemFromObjectCaseSensitive(root, key);
      cJSON_AddStringToObject(root, key, selected.c_str());
    });
    if (persisted && folder_service_) folder_service_->Request(selected, false);
    return persisted;
  }
  if (action=="translate.swap" && current->type==config::WidgetType::kTranslate) {
    const widget::Settings state(*current);
    const auto target=state.GetString("target","中文",24);
    const bool english=target=="English" || target=="英文" || target=="en";
    auto input=state.GetString("input","",2048);
    auto output=state.GetString("output","",8192);
    if(auto it=ai_chat_inputs_.find(current->id); it!=ai_chat_inputs_.end()){
      if(state.GetBool("editing",false) && input!=it->second->Text()){
        input=it->second->Text(); output.clear();
      }
      it->second->SetVisible(false);
    }
    if(local_jobs_.erase(current->id)) output.clear();
    if(output.empty() && !input.empty() && state.GetString("engine","offline",16)!="model")
      output=widget::OfflineTranslation(input,true);
    if(output.find("Bergamot")!=std::string::npos||output=="本地词典未收录" || output=="本地短语库未覆盖该句" || output=="离线翻译中…")output.clear();
    if(!output.empty() && output.size()<=2048) input.swap(output);
    else output.clear();
    if(auto it=ai_chat_inputs_.find(current->id);it!=ai_chat_inputs_.end())
      SetWindowTextW(it->second->edit(),Utf8ToUtf16(input).c_str());
    return persist([&](cJSON* root){
      for(auto key:{"target","input","output","conversation","editing"}) cJSON_DeleteItemFromObjectCaseSensitive(root,key);
      const auto reverse=target=="Français"?"Français → English":target=="Deutsch"?"Deutsch → English":
          target=="Français → English"?"Français":target=="Deutsch → English"?"Deutsch":english?"中文":"English";
      cJSON_AddStringToObject(root,"target",reverse);
      cJSON_AddStringToObject(root,"input",input.c_str());
      cJSON_AddStringToObject(root,"output",output.c_str());
    });
  }
  if (action == "translate.settings") {
    OpenManagerWindow(4);
    return true;
  }
  if (action == "translate.open") {
    persist([](cJSON* root){cJSON_DeleteItemFromObjectCaseSensitive(root,"editing");cJSON_AddBoolToObject(root,"editing",1);});
    SyncAiChatInput(window,*current,true);
    return true;
  }
  if (action == "translate.stop") {
    local_jobs_.erase(current->id);
    if (ai_service_) {
      const widget::Settings settings(*current);
      const std::string conversation_id = settings.GetString("conversation", "", 64);
      if (!conversation_id.empty()) ai_service_->StopConversation(conversation_id);
    }
    return true;
  }
  if (action == "translate.send") {
    const widget::Settings settings(*current);
    auto editor=ai_chat_inputs_.find(current->id);
    const std::string input = editor==ai_chat_inputs_.end() ? settings.GetString("input","",2048)
        : TrimAscii(editor->second->Text());
    if (input.empty()) { SyncAiChatInput(window,*current,true); return true; }
    if (input.size()>2048) { if(error)*error=i18n::T(i18n::S::kTranslateInput)+std::string(" ≤ 2048 B");return false; }
    const auto engine=settings.GetString("engine","offline",16);
    local_jobs_.erase(current->id);
    if(engine!="model"){
      auto output=widget::OfflineTranslation(input,engine=="dictionary");
      const auto targetLanguage=settings.GetString("target","中文",24);
      if(SetTimer(message_window_,kTimerTranslation,65,nullptr)){
        auto dir=path::ExecutablePath().parent_path()/L"offline";
        auto& job=local_jobs_[current->id];
        job.input=input;job.owner=window->config().id;job.engine=engine;job.target=targetLanguage;
        std::promise<std::string> answer;
        job.answer=answer.get_future();
        job.worker=std::jthread([dir,input,targetLanguage,engine,p=std::move(answer)](std::stop_token stop)mutable{
          try{p.set_value(RunLocalModel(dir,input,stop,targetLanguage,engine=="dictionary"));}catch(...){p.set_value(widget::OfflineTranslation(input,false));}
        });
        output="离线翻译中…";
      }
      if(editor!=ai_chat_inputs_.end()){editor->second->Clear();editor->second->SetVisible(false);}
      return persist([&](cJSON* root){
        for(auto k:{"input","output","conversation","editing"})cJSON_DeleteItemFromObjectCaseSensitive(root,k);
        cJSON_AddStringToObject(root,"input",input.c_str());
        cJSON_AddStringToObject(root,"output",output.c_str());
      });
    }
    if(!ai_service_)return false;
    const ai::Config& config = ai_service_->Config().config();
    if (config.connections.empty()) {
      OpenManagerWindow(4);
      if (error) *error = i18n::T(i18n::S::kAiNotConfigured);
      return false;
    }
    std::string connection_id = settings.GetString("connection", "", 64);
    bool valid = false;
    for (const ai::Connection& connection : config.connections) {
      if (connection.id == connection_id) valid = true;
    }
    if (!valid) connection_id = config.default_connection;
    if (connection_id.empty()) connection_id = config.connections.front().id;
    std::string conversation_id = settings.GetString("conversation", "", 64);
    if (conversation_id.empty() || !ai_service_->FindConversation(conversation_id)) {
      conversation_id = ai_service_->NewConversation(connection_id);
    }
    const std::string language = settings.GetString("target", i18n::T(i18n::S::kAppChinese), 24);
    if(editor!=ai_chat_inputs_.end())editor->second->SetVisible(false);
    const bool persisted = persist([&](cJSON* root) {
      cJSON_DeleteItemFromObjectCaseSensitive(root,"editing");
      cJSON_DeleteItemFromObjectCaseSensitive(root,"output");
      cJSON_DeleteItemFromObjectCaseSensitive(root,"input");
      cJSON_AddStringToObject(root,"input",input.c_str());
      cJSON_DeleteItemFromObjectCaseSensitive(root, "conversation");
      cJSON_AddStringToObject(root, "conversation", conversation_id.c_str());
      cJSON_DeleteItemFromObjectCaseSensitive(root, "connection");
      cJSON_AddStringToObject(root, "connection", connection_id.c_str());
    });
    if (!persisted) return false;
    const std::string prompt =
        "Translate the following text into " + language +
        ". Return only the translation, without commentary.\n\n" + input;
    if (!ai_service_->Send(conversation_id, prompt, error)) return false;
    if(editor!=ai_chat_inputs_.end())editor->second->Clear();
    RefreshAiViews();
    return true;
  }
  if (action == "color.pick") {    if (color_picker_ && color_picker_->valid()) return true;
    color_picker_widget_ = current->id;
    color_picker_ = std::make_unique<ColorPickerWindow>();
    const std::string widget_id = current->id;
    const bool shown = color_picker_->Show(instance_, message_window_, [this, widget_id](uint32_t rgb) {
      color_picker_widget_.clear();
      const config::Widget* widget = config_.FindWidget(widget_id);
      if (!widget) return;
      config::Widget updated = *widget;
      json::Document document;
      if (!json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                                 json::Limits{}, &document, nullptr) ||
          !document.root() || !cJSON_IsObject(document.root())) {
        return;
      }
      char hex[16] = {};
      std::snprintf(hex, sizeof(hex), "#%02X%02X%02X", (rgb >> 16) & 0xFF,
                    (rgb >> 8) & 0xFF, rgb & 0xFF);
      cJSON_DeleteItemFromObjectCaseSensitive(document.root(), "last_hex");
      cJSON_AddStringToObject(document.root(), "last_hex", hex);
      cJSON_DeleteItemFromObjectCaseSensitive(document.root(), "last_rgb");
      cJSON_AddNumberToObject(document.root(), "last_rgb", static_cast<double>(rgb));
      updated.settings_json = json::PrintUnformatted(document.root());
      std::string apply_error;
      if (!ApplyWidget(updated, &apply_error)) {
        LogWarn("color.apply_failed", {{"error", apply_error}});
      }
      RefreshScenes(true);
    });
    if (!shown) color_picker_.reset();
    return shown;
  }
  return false;
}

}  // namespace dw::app
