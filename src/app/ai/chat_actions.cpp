// 聊天窗口、卡片输入和展开状态。在宿主 UI 线程执行，状态归 App 所有。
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
#include "app/ai/ai_chat_input.h"
#include "workspace/chat_window.h"

namespace dw::app {
void App::RefreshAiViews() {
  ai_view_ = ai::ChatView{};
  if (!ai_service_) return;
  const ai::Config& config = ai_service_->Config().config();
  const ai::Conversation* selected = nullptr;
  if (!ai_service_->state().conversation_id.empty()) {
    selected = ai_service_->FindConversation(ai_service_->state().conversation_id);
  }
  if (!selected && !ai_service_->conversations().empty()) {
    selected = &ai_service_->conversations().back();
  }
  if (selected) {
    ai_view_.conversation_id = selected->id;
    ai_view_.title = selected->title;
    ai_view_.model = selected->model;
    for (const ai::Connection& connection : config.connections) {
      if (connection.id == selected->connection_id) {
        ai_view_.connection_name = connection.name;
        ai_view_.configured = true;
        if (connection.auth && !ai_service_->Config().HasCredential(connection)) {
          ai_view_.configured = false;
        }
        if (selected->model.empty() && connection.model.empty()) ai_view_.configured = false;
        break;
      }
    }
    const int total = static_cast<int>(selected->messages.size());
    // 卡片最多显示十二条消息，完整记录由聊天窗口从服务按需读取。
    const int first = std::max(0, total - 12);
    for (int i = first; i < total; ++i) {
      ai_view_.messages.emplace_back(selected->messages[static_cast<size_t>(i)].role,
                                     selected->messages[static_cast<size_t>(i)].content);
    }
    ai_view_.draft = selected->draft;
    if (ai_service_->state().conversation_id == selected->id) {
      ai_view_.status = ai_service_->state().status;
      ai_view_.error = ai_service_->state().error;
    }
  }
  if (!ai_view_.configured) {
    ai_view_.configured = std::any_of(config.connections.begin(), config.connections.end(),
        [&](const auto& c){return !c.model.empty() && (!c.auth || ai_service_->Config().HasCredential(c));});
  }
  // Model results update only the requesting window, never the layout.
  std::vector<config::Widget> updates;
  for (auto& target : windows_) {
    const auto& widget=target->config();
    if (widget.type != config::WidgetType::kTranslate) continue;
    const widget::Settings settings(widget);
    if(settings.GetString("engine","offline",16)!="model")continue;
    const std::string conversation_id = settings.GetString("conversation", "", 64);
    if (conversation_id.empty() || conversation_id!=ai_service_->state().conversation_id) continue;
    if (ai_service_->state().conversation_id == conversation_id &&
        (ai_service_->state().status == ai::ChatStatus::kConnecting ||
         ai_service_->state().status == ai::ChatStatus::kStreaming)) {
      continue;
    }
    const ai::Conversation* conversation = ai_service_->FindConversation(conversation_id);
    if (!conversation || conversation->messages.empty()) continue;
    const ai::Message& last = conversation->messages.back();
    if (last.role != "assistant" || last.content.empty()) continue;
    if (settings.GetString("output", "", 4096) == last.content) continue;
    config::Widget updated = widget;
    json::Document document;
    if (!json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                               json::Limits{}, &document, nullptr) ||
        !document.root() || !cJSON_IsObject(document.root())) {
      continue;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(document.root(), "output");
    cJSON_AddStringToObject(document.root(), "output", last.content.c_str());
    updated.settings_json = json::PrintUnformatted(document.root());
    updates.push_back(std::move(updated));
  }
  for (const config::Widget& updated : updates) {
    if(auto* target=FindWindowById(updated.id))target->SetRuntimeSettings(updated.settings_json);
  }
  if (chat_window_) chat_window_->Refresh();
  for (auto& window : windows_) {
    const auto type = window->config().type;
    if(type==config::WidgetType::kTranslate){
      const widget::Settings opts(window->config());
      if(opts.GetString("engine","offline",16)=="model" && opts.GetString("conversation","",64)==ai_view_.conversation_id)
        window->RequestRender(0);
      continue;
    }
    if (type == config::WidgetType::kAiChat ||
        type == config::WidgetType::kGroup || config::IsStack(type)) {
      window->RequestRender(0);
    }
  }
}

void App::OpenAiChat(const std::string& conversation_id) {
  if (!ai_service_) return;
  const ai::Config& config = ai_service_->Config().config();
  if (config.connections.empty()) {
    OpenManagerWindow(4);
    return;
  }
  std::string id = conversation_id.empty() ? ai_service_->state().conversation_id : conversation_id;
  if (!ai_service_->FindConversation(id)) id.clear();
  if (id.empty() && !ai_service_->conversations().empty()) {
    id = ai_service_->conversations().back().id;
  }
  if (id.empty()) {
    std::string connection_id = config.default_connection;
    if (connection_id.empty() && config.connections.size() == 1) {
      connection_id = config.connections.front().id;
    }
    if (connection_id.empty()) {
      OpenManagerWindow(4);
      ShowAlert(message_window_, i18n::TW(i18n::S::kAppSelectADefaultModelIn),
                  L"AI", MB_OK | MB_ICONINFORMATION);
      return;
    }
    id = ai_service_->NewConversation(connection_id);
  }
  if(!chat_window_) chat_window_=std::make_unique<ChatWindow>();
  ui::ThemePreference pref=ui::ThemePreference::kSystem;
  ui::ParseThemePreference(settings_.ui_theme,&pref);
  std::string error;
  if(!chat_window_->Show(message_window_,ai_service_.get(),id,pref,settings_.ui_accent,&error))
    ShowAlert(message_window_,Utf8ToUtf16(error).c_str(),L"AI",MB_OK|MB_ICONWARNING);
}

void App::DetachAiChatInput(const std::string& widget_id) {
  auto found = ai_chat_inputs_.find(widget_id);
  if (found == ai_chat_inputs_.end()) return;
  if (ai_service_ && found->second->active()) {
    const config::Widget* widget = config_.FindWidget(widget_id);
    if (widget && widget->type==config::WidgetType::kAiChat) {
      const widget::Settings settings(*widget);
      const std::string conversation_id = settings.GetString("conversation", "", 64);
      if (!conversation_id.empty() && ai_service_->FindConversation(conversation_id)) {
        ai_service_->SetDraft(conversation_id, found->second->Text());
      }
    }
  }
  ai_chat_inputs_.erase(found);
}

void App::SyncAiChatInput(window::WidgetWindow* window, const config::Widget& widget, bool activate) {
  const bool translate=widget.type==config::WidgetType::kTranslate;
  if (!window) return;
  const bool chat_span =
      widget.type == config::WidgetType::kAiChat && widget.span_columns == 4 &&
      ((widget.has_collapse_bookmark && widget.span_rows == 2) || widget.span_rows == 4);
  bool ready = false;
  if (ai_service_) {
    for (const ai::Connection& connection : ai_service_->Config().config().connections) {
      if (!connection.model.empty() &&
          (!connection.auth || ai_service_->Config().HasCredential(connection))) {
        ready = true;
        break;
      }
    }
  }
  auto found = ai_chat_inputs_.find(widget.id);
  const bool usable = widget.enabled && !edit_mode_ && ((chat_span && ready) ||
      (translate && (activate || (found!=ai_chat_inputs_.end() && IsWindowVisible(found->second->host())))));
  if (!usable) {
    if (found != ai_chat_inputs_.end()) found->second->SetVisible(false);
    return;
  }
  if (found == ai_chat_inputs_.end()) {
    const widget::Settings settings(widget);
    const std::string conversation_id = settings.GetString("conversation", "", 64);
    std::string draft;
    if (!conversation_id.empty() && ai_service_) {
      if (const ai::Conversation* conversation =
              ai_service_->FindConversation(conversation_id)) {
        draft = conversation->draft;
      }
    }
    if (translate) draft=settings.GetString("input","",2048);
    auto input = std::make_unique<AiChatInput>();
    const std::string id = widget.id;
    UINT input_dpi = GetDpiForWindow(window->hwnd());
    if (input_dpi == 0) input_dpi = 96;
    if (!input->Attach(
            window->hwnd(), input_dpi, draft,
            [this, id, window, translate](const std::string& text, std::string* error) {
              if (translate) return HandleWidgetHostAction(window,"translate.send",error);
              return SendAiChatFromWidget(id, text, error);
            },
            [this, window](const std::string& error) {
              ShowAlert(window->hwnd(), Utf8ToUtf16(error.c_str()).c_str(),
                          Utf8ToUtf16(i18n::T(i18n::S::kDlgErrorTitle)).c_str(),
                          MB_OK | MB_ICONWARNING);
            })) {
      return;
    }
    found = ai_chat_inputs_.emplace(id, std::move(input)).first;
  }
  found->second->Layout(true, widget.span_rows == 2,translate,widget.span_columns<=2);
  if (activate) found->second->Focus();
}

bool App::SendAiChatFromWidget(const std::string& widget_id, const std::string& text,
                               std::string* error) {
  const config::Widget* current = config_.FindWidget(widget_id);
  if (!current || !ai_service_) {
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  const ai::Config& config = ai_service_->Config().config();
  if (config.connections.empty()) {
    OpenManagerWindow(4);
    if (error) *error = i18n::T(i18n::S::kAiNotConfigured);
    return false;
  }
  const widget::Settings settings(*current);
  std::string conversation_id = settings.GetString("conversation", "", 64);
  if (conversation_id.empty() || !ai_service_->FindConversation(conversation_id)) {
    const std::string instance_connection = settings.GetString("connection", "", 64);
    std::string connection_id = instance_connection.empty() ? config.default_connection
                                                            : instance_connection;
    bool known = false;
    for (const ai::Connection& connection : config.connections) {
      if (connection.id == connection_id) known = true;
    }
    if (connection_id.empty() || !known) {
      if (error) *error = i18n::T(i18n::S::kAppChooseADefaultModelIn);
      OpenManagerWindow(4);
      return false;
    }
    conversation_id = ai_service_->NewConversation(connection_id);
    config::Widget updated = *current;
    json::Document document;
    if (json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                              json::Limits{}, &document, nullptr) &&
        document.root() && cJSON_IsObject(document.root())) {
      cJSON_DeleteItemFromObjectCaseSensitive(document.root(), "conversation");
      cJSON_AddStringToObject(document.root(), "conversation", conversation_id.c_str());
      updated.settings_json = json::PrintUnformatted(document.root());
      std::string apply_error;
      if (!ApplyWidget(updated, &apply_error)) {
        if (error) *error = apply_error;
        return false;
      }
    }
  }
  if (!ai_service_->Send(conversation_id, text, error)) return false;
  RefreshAiViews();
  return true;
}

bool App::HandleAiAction(window::WidgetWindow* window, const std::string& action,
                         std::string* error) {
  if (!window || !ai_service_) return false;
  const config::Widget* current = config_.FindWidget(window->config().id);
  if (!current) return false;
  if (action=="ai.rotate") {
    config::Widget updated=*current;
    json::Document doc;
    if(!json::Document::Parse(updated.settings_json.empty()?"{}":updated.settings_json,json::Limits{},&doc,error))return false;
    const int next=(widget::Settings(updated).GetInt("offset",0,0,2)+1)%3;
    cJSON_DeleteItemFromObjectCaseSensitive(doc.root(),"offset");
    cJSON_AddNumberToObject(doc.root(),"offset",next);
    updated.settings_json=json::PrintUnformatted(doc.root());
    return ApplyWidget(updated,error);
  }
  if (action == "ai.settings") {
    OpenManagerWindow(4);
    return true;
  }
  if (action == "ai.input") {
    SyncAiChatInput(window, *current);
    auto input = ai_chat_inputs_.find(current->id);
    if (input == ai_chat_inputs_.end()) {
      if (error) *error = i18n::T(i18n::S::kAiNotConfigured);
      return false;
    }
    input->second->Focus();
    return true;
  }
  if (action == "ai.send_inline") {
    auto input = ai_chat_inputs_.find(current->id);
    if (input == ai_chat_inputs_.end()) return false;
    const std::string text = input->second->Text();
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) {
      input->second->Focus();
      return true;
    }
    if (!SendAiChatFromWidget(current->id, text, error)) return false;
    input->second->Clear();
    input->second->Focus();
    return true;
  }
  if (action == "ai.stop") {
    const widget::Settings settings(*current);
    const std::string conversation_id = settings.GetString("conversation", "", 64);
    if (!conversation_id.empty() && ai_service_->StopConversation(conversation_id)) {
      return true;
    }
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  if (action == "ai.collapse") {
    return CollapseAiWidget(current->id, error);
  }
  if (action == "ai.expand") {
    return ExpandAiWidget(current->id, error);
  }
  if (action == "ai.click") {
    const widget::Settings settings(*current);
    const std::string click = settings.GetString("click", "window", 16);
    if (click == "expand") {
      if (!ExpandAiWidget(current->id, error)) return false;
      // 展开提交后重新获取实例，立即聚焦原生输入；不落到 OpenAiChat。
      const config::Widget* expanded = config_.FindWidget(current->id);
      if (expanded) {
        SyncAiChatInput(window, *expanded);
        auto input = ai_chat_inputs_.find(expanded->id);
        if (input != ai_chat_inputs_.end()) input->second->Focus();
      }
      return true;
    }
  }
  if (action == "ai.new" && current->span_columns == 4 &&
      (current->span_rows == 2 || current->span_rows == 4)) {
    const ai::Config& config = ai_service_->Config().config();
    if (config.connections.empty()) {
      OpenManagerWindow(4);
      if (error) *error = i18n::T(i18n::S::kAiNotConfigured);
      return false;
    }
    const widget::Settings settings(*current);
    std::string connection_id = settings.GetString("connection", "", 64);
    if (connection_id.empty()) connection_id = config.default_connection;
    bool known = false;
    for (const ai::Connection& connection : config.connections) {
      if (connection.id == connection_id) known = true;
    }
    if (connection_id.empty() || !known) {
      OpenManagerWindow(4);
      if (error) *error = i18n::T(i18n::S::kAppSelectADefaultModelFirst);
      return false;
    }
    const std::string conversation_id = ai_service_->NewConversation(connection_id);
    config::Widget updated = *current;
    json::Document document;
    if (json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                              json::Limits{}, &document, nullptr) &&
        document.root() && cJSON_IsObject(document.root())) {
      cJSON_DeleteItemFromObjectCaseSensitive(document.root(), "conversation");
      cJSON_AddStringToObject(document.root(), "conversation", conversation_id.c_str());
      updated.settings_json = json::PrintUnformatted(document.root());
      std::string apply_error;
      if (!ApplyWidget(updated, &apply_error)) {
        if (error) *error = apply_error;
        return false;
      }
    }
    RefreshAiViews();
    return true;
  }
  if (action=="ai.fresh" || action == "ai.open" || action == "ai.window" || action == "ai.click" ||
      action == "ai.send") {
    const widget::Settings settings(*current);
    std::string conversation_id = settings.GetString("conversation", "", 64);
    const bool force_new = action == "ai.fresh";
    if (force_new || conversation_id.empty() ||
        !ai_service_->FindConversation(conversation_id)) {
      const ai::Config& config = ai_service_->Config().config();
      if (config.connections.empty()) {
        OpenManagerWindow(4);
        if (error) *error = i18n::T(i18n::S::kAiNotConfigured);
        return false;
      }
      std::string connection_id = settings.GetString("connection", "", 64);
      if (connection_id.empty()) connection_id = config.default_connection;
      bool valid = false;
      for (const ai::Connection& connection : config.connections) {
        if (connection.id == connection_id) valid = true;
      }
      if (connection_id.empty() || !valid) {
        OpenManagerWindow(4);
        if (error) *error = i18n::T(i18n::S::kAppSelectADefaultModelFirst);
        return false;
      }
      conversation_id = ai_service_->NewConversation(connection_id);
      config::Widget updated = *current;
      json::Document document;
      if (json::Document::Parse(updated.settings_json.empty() ? "{}" : updated.settings_json,
                                json::Limits{}, &document, nullptr) &&
          document.root() && cJSON_IsObject(document.root())) {
        cJSON* root = document.root();
        cJSON_DeleteItemFromObjectCaseSensitive(root, "conversation");
        cJSON_AddStringToObject(root, "conversation", conversation_id.c_str());
        updated.settings_json = json::PrintUnformatted(root);
        std::string apply_error;
        if (!ApplyWidget(updated, &apply_error)) {
          if (error) *error = apply_error;
          return false;
        }
      }
    }
    OpenAiChat(conversation_id);
    return true;
  }
  return false;
}

bool App::ExpandAiWidget(const std::string& id, std::string* error) {
  const config::Widget* current = config_.FindWidget(id);
  if (!current) {
    if (error) *error = i18n::F(i18n::S::kErrWidgetMissing, id);
    return false;
  }
  if (current->type != config::WidgetType::kAiChat) {
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  if (current->placement == "placed" &&
      (current->span_columns == 4 && current->span_rows == 2)) {
    return true;
  }
  config::AppConfig candidate = config_;
  std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(candidate, current->screen_id, monitors, &metrics)) {
    if (error) *error = i18n::T(i18n::S::kLayoutNoSpace);
    return false;
  }
  const layout::Placement target{current->grid_column, current->grid_row, layout::Span{4, 2}};
  std::optional<layout::Placement> placement;
  if (layout::CanPlace(metrics,
                       layout_service::OccupantsFor(candidate, current->screen_id,
                                                    current->region_id),
                       id, target)) {
    placement = target;
  } else {
    placement = layout::NearestFit(
        metrics, layout_service::OccupantsFor(candidate, current->screen_id, current->region_id),
        layout::Span{4, 2}, current->grid_column, current->grid_row, id);
  }
  if (!placement) {
    if (error) *error = i18n::T(i18n::S::kAiNoSpace);
    return false;
  }
  config::Widget* widget = nullptr;
  for (auto& item : candidate.widgets) {
    if (item.id == id) widget = &item;
  }
  if (!widget) return false;
  widget->has_collapse_bookmark = current->placement == "placed";
  if (widget->has_collapse_bookmark) {
    widget->collapse_screen_id = current->screen_id;
    widget->collapse_region_id = current->region_id;
    widget->collapse_column = current->grid_column;
    widget->collapse_row = current->grid_row;
    widget->collapse_span_columns = current->span_columns;
    widget->collapse_span_rows = current->span_rows;
  }
  if (!ApplyCandidatePlacement(&candidate, id, current->screen_id, current->region_id,
                               *placement, error)) {
    return false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

bool App::CollapseAiWidget(const std::string& id, std::string* error) {
  const config::Widget* current = config_.FindWidget(id);
  if (!current || !current->has_collapse_bookmark) {
    if (error) *error = i18n::T(i18n::S::kCommonUnavailable);
    return false;
  }
  const layout::Span span{std::max(1, current->collapse_span_columns),
                          std::max(1, current->collapse_span_rows)};
  if (!widget::Supports(config::WidgetType::kAiChat, span)) {
    if (error) *error = i18n::T(i18n::S::kSizeNotSupported);
    return false;
  }
  config::AppConfig candidate = config_;
  const std::vector<window::MonitorInfo> monitors = window::EnumerateMonitors();
  layout::Metrics metrics;
  if (!layout_service::MetricsForScreen(candidate, current->collapse_screen_id, monitors,
                                        &metrics)) {
    if (error) *error = i18n::T(i18n::S::kAiNoSpace);
    return false;
  }
  const auto placement = layout::NearestFit(
      metrics,
      layout_service::OccupantsFor(candidate, current->collapse_screen_id,
                                   current->collapse_region_id),
      span, current->collapse_column, current->collapse_row, id);
  if (!placement) {
    if (error) *error = i18n::T(i18n::S::kAiNoSpace);
    return false;
  }
  if (!ApplyCandidatePlacement(&candidate, id, current->collapse_screen_id,
                               current->collapse_region_id, *placement, error)) {
    return false;
  }
  for (auto& item : candidate.widgets) {
    if (item.id == id) item.has_collapse_bookmark = false;
  }
  if (!CommitConfig(candidate, error)) return false;
  ApplyConfigDiff(config_);
  return true;
}

}  // namespace dw::app
