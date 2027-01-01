#pragma once

// 功能：AI 模型连接配置、凭据状态、会话历史与异步流式请求服务。
// 所有权：配置与历史由 Service 唯一写入；密钥只存 Windows Credential Manager。
// 线程：配置/会话/发送/停止在 UI 线程调用；网络读取在单个 worker 线程；
// 事件通过线程安全队列回到 UI 线程，由 Poll 排空。

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dw::ai {

struct Connection {
  std::string id;
  std::string name;
  std::string protocol = "deepseek";  // deepseek | openai
  std::string base_url;
  std::string chat_url;
  std::string models_url;
  bool auth = true;
  std::string model;
  bool thinking = false;
  std::string reasoning_effort;  // low | medium | high | empty
  bool is_default = false;
  uint64_t revision = 1;
};

struct Config {
  int version = 1;
  std::string default_connection;
  std::vector<Connection> connections;
  uint64_t revision = 0;
};

enum class ChatStatus { kIdle, kConnecting, kStreaming, kCompleted, kCancelled, kFailed };

struct Message {
  std::string id;
  std::string role;  // user | assistant
  std::string content;
  int64_t created_ms = 0;
  bool error = false;
};

struct Conversation {
  std::string id;
  std::string title;
  std::string connection_id;
  std::string model;
  std::vector<Message> messages;
  std::string draft;
  int64_t updated_ms = 0;
};

struct ChatState {
  ChatStatus status = ChatStatus::kIdle;
  std::string conversation_id;
  std::string request_id;
  std::string error;
  uint64_t generation = 0;
  int64_t started_ms = 0;
};

// 功能：供桌面组件与聊天窗口读取的不可变视图。App 在会话/状态变化后重建。
struct ChatView {
  std::string conversation_id;
  std::string title;
  std::string connection_name;
  std::string model;
  ChatStatus status = ChatStatus::kIdle;
  std::string error;
  std::vector<std::pair<std::string, std::string>> messages;  // role, content
  std::string draft;
  bool configured = false;
};

// 功能：连接测试状态。模型发现与真实最小回答测试是两种独立动作；结果绑定
// profileId/revision/requestId，旧结果不能覆盖新表单。
struct ProbeState {
  enum class Kind { kModels, kResponse };
  bool running = false;
  bool ok = false;
  int status = 0;
  uint64_t generation = 0;
  std::string connection_id;
  std::string request_id;
  uint64_t profile_revision = 0;
  std::string model;
  int64_t duration_ms = 0;
  Kind kind = Kind::kModels;
  std::string message;
  std::vector<std::string> models;
};

// 功能：读取/保存连接元数据；凭据不进入 JSON。
// 凭据目标绑定规范化 origin（scheme + IDNA host + 有效端口）和连接 ID；
// 端点换源后旧密钥不再可用，必须重新授权，禁止把聊天密钥自动转发到
// Models 的其他 origin。
class ConfigStore {
 public:
  bool Load(const std::filesystem::path& data_dir, std::string* error);
  bool Save(std::string* error);
  const Config& config() const { return config_; }
  Config& mutable_config() { return config_; }
  bool HasCredential(const Connection& connection) const;
  bool SetCredential(const Connection& connection, const std::string& key,
                     std::string* error);
  bool DeleteCredential(const Connection& connection);
  std::string ReadCredential(const Connection& connection) const;
  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path data_dir_;
  std::filesystem::path path_;
  Config config_;
};

class Service {
 public:
  struct Events;

  Service();
  ~Service();
  Service(const Service&) = delete;
  Service& operator=(const Service&) = delete;

  bool Load(const std::filesystem::path& data_dir, std::string* error);
  ConfigStore& Config() { return config_store_; }
  const ConfigStore& Config() const { return config_store_; }

  // 会话历史
  const std::vector<Conversation>& conversations() const { return conversations_; }
  Conversation* FindConversation(const std::string& id);
  const Conversation* FindConversation(const std::string& id) const;
  std::string NewConversation(const std::string& connection_id);
  const std::vector<Conversation>& deleted() const { return deleted_; }
  enum class HistoryAction { Delete, Restore, Purge };
  bool UpdateHistory(const std::string& id, HistoryAction action, std::string* error);
  void SetDraft(const std::string& id, const std::string& draft);

  // 请求
  bool Send(const std::string& conversation_id, const std::string& text,
            std::string* error);
  // 功能：停止当前请求。全局 Stop 用于退出；StopConversation 只取消指定会话，
  // 其他卡片的在途回答不受影响。
  void Stop();
  bool StopConversation(const std::string& conversation_id);
  void Poll();
  const ChatState& state() const { return state_; }
  bool busy() const;
  // 连接测试：kModels 只 GET 模型列表；kResponse 发送一次最小真实回答请求。
  // 两种动作都只针对已保存连接，运行中重复调用返回 false。
  bool StartProbe(const std::string& connection_id, std::string* error,
                  ProbeState::Kind kind = ProbeState::Kind::kModels);
  ProbeState probe() const;
  // 设置变化时由 UI 调用；实现广播给桌面组件与聊天窗口。
  void SetChangeCallback(std::function<void()> callback) { on_change_ = std::move(callback); }

  // 测试/诊断：不发网络请求，注入一个完成的回答。
  void AppendAssistantForTest(const std::string& conversation_id, const std::string& text);

 private:
  void StartRequest(Conversation* conversation, const Connection& connection,
                    const std::string& key, const std::string& text);
  void DrainEvents();
  bool CommitHistory();
  bool LoadHistory(std::string* error);

  ConfigStore config_store_;
  std::vector<Conversation> conversations_, deleted_;
  std::filesystem::path history_path_;
  std::shared_ptr<Events> events_;
  ChatState state_;
  std::shared_ptr<std::atomic<bool>> request_stop_;
  std::function<void()> on_change_;
  uint64_t next_request_ = 1;
  std::string active_connection_id_;
  std::string active_model_;
  uint64_t active_profile_revision_ = 0;
  std::string active_request_id_;
  std::thread worker_;
  std::thread probe_worker_;
  std::atomic<bool> probe_stop_{false};
  mutable std::mutex probe_mutex_;
  ProbeState probe_;
};

// 功能：把连接解析为最终请求地址；拒绝 userinfo、非 https（本机回环除外）。
bool ResolveChatUrl(const Connection& connection, std::string* url, std::string* error);
bool ResolveModelsUrl(const Connection& connection, std::string* url, std::string* error);
// 功能：规范化 origin = scheme://IDNA-host[:非默认端口]，不含 path/query 和
// userinfo。URL 非法或带 userinfo 时返回空串；用于凭据绑定和跨源判断。
std::string CanonicalOrigin(const std::string& url);
std::string ChatOrigin(const Connection& connection);
bool ValidateConnection(const Connection& connection, std::string* error);
std::string NewConnectionId(const Config& config);

}  // namespace dw::ai
