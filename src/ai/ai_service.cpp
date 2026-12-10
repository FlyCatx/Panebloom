// 功能：AI 配置/凭据/会话/流式请求实现。网络读取在独立 worker 线程，UI 只通过
// Poll 排空事件；停止通过原子标志与 generation 拒绝迟到回调。
// 依赖：WinHTTP（TLS 校验默认开启）、Windows Credential Manager、严格 JSON。

#include "ai/ai_service.h"

#include <windows.h>
#include <wincred.h>
#include <winhttp.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <map>
#include <sstream>

#include "common/json.h"
#include "common/path.h"
#include "common/strings.h"
#include "cJSON.h"

namespace dw::ai {
namespace {

constexpr size_t kMaxBodyBytes = 8ull * 1024ull * 1024ull;
constexpr size_t kMaxDeltaBytes = 4ull * 1024ull * 1024ull;
constexpr size_t kMaxHistoryBytes = 4ull * 1024ull * 1024ull;
constexpr int kMaxConversations = 50;
constexpr int kMaxMessages = 200;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::wstring CredentialTarget(const std::string& origin,
                              const std::string& connection_id) {
  return L"DesktopWidget/AI/" + Utf8ToUtf16(origin) + L"/" +
         Utf8ToUtf16(connection_id);
}

// 旧 0.2.0 仅按连接 ID 保存的目标名。只用于删除清理，读取时不再信任。
std::wstring LegacyCredentialTarget(const std::string& connection_id) {
  return L"DesktopWidget/AI/" + Utf8ToUtf16(connection_id);
}

std::string Trim(std::string text) {
  while (!text.empty() && (text.back() == ' ' || text.back() == '\n' || text.back() == '\r' ||
                           text.back() == '\t')) {
    text.pop_back();
  }
  size_t start = 0;
  while (start < text.size() &&
         (text[start] == ' ' || text[start] == '\n' || text[start] == '\r' ||
          text[start] == '\t')) {
    ++start;
  }
  return text.substr(start);
}

bool ParseUrl(const std::string& url, std::wstring* host, INTERNET_PORT* port, std::wstring* path,
              bool* secure) {
  if (url.empty() || url.size() > 2048) return false;
  const std::wstring wide = Utf8ToUtf16(url);
  URL_COMPONENTS components{};
  components.dwStructSize = sizeof(components);
  components.dwHostNameLength = static_cast<DWORD>(-1);
  components.dwUrlPathLength = static_cast<DWORD>(-1);
  components.dwExtraInfoLength = static_cast<DWORD>(-1);
  components.dwSchemeLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &components)) return false;
  if (components.nScheme != INTERNET_SCHEME_HTTPS && components.nScheme != INTERNET_SCHEME_HTTP) {
    return false;
  }
  const std::wstring scheme(components.lpszScheme, components.dwSchemeLength);
  *secure = _wcsicmp(scheme.c_str(), L"https") == 0;
  *host = std::wstring(components.lpszHostName, components.dwHostNameLength);
  std::wstring request_path(components.lpszUrlPath, components.dwUrlPathLength);
  if (components.dwExtraInfoLength > 0) {
    request_path.append(components.lpszExtraInfo, components.dwExtraInfoLength);
  }
  if (request_path.empty()) request_path = L"/";
  *path = request_path;
  *port = components.nPort;
  return !host->empty();
}

bool HasUserInfo(const std::string& url) {
  const size_t scheme = url.find("://");
  if (scheme == std::string::npos) return false;
  const size_t slash = url.find('/', scheme + 3);
  const std::string authority =
      url.substr(scheme + 3, slash == std::string::npos ? std::string::npos : slash - scheme - 3);
  return authority.find('@') != std::string::npos;
}

bool IsLoopback(const std::string& url) {
  const std::string lowered = ToLowerAscii(url);
  const size_t scheme = lowered.find("://");
  if (scheme == std::string::npos) return false;
  const std::string rest = lowered.substr(scheme + 3);
  return rest.rfind("localhost", 0) == 0 || rest.rfind("127.0.0.1", 0) == 0 ||
         rest.rfind("[::1]", 0) == 0;
}

bool DisableRedirects(HINTERNET request) {
  DWORD feature = WINHTTP_DISABLE_REDIRECTS;
  return WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &feature,
                          sizeof(feature)) != FALSE;
}

class SseFramer {
 public:
  using Callback = std::function<void(const std::string&)>;
  explicit SseFramer(Callback callback) : callback_(std::move(callback)) {}

  bool Feed(const char* data, size_t size) {
    if (failed_) return false;
    if (total_ + size > kMaxBodyBytes) return Fail();
    total_ += size;
    for (size_t i = 0; i < size; ++i) {
      const char ch = data[i];
      if (skip_lf_) {
        skip_lf_ = false;
        if (ch == '\n') continue;
      }
      if (ch == '\r' || ch == '\n') {
        if (!EndLine()) return false;
        skip_lf_ = ch == '\r';
      } else {
        if (line_.size() >= 256 * 1024) return Fail();
        line_.push_back(ch);
      }
    }
    return true;
  }

  bool Finish() {
    if (!line_.empty() && !EndLine()) return false;
    if (!data_.empty()) Emit();
    return !failed_;
  }

 private:
  bool Fail() {
    failed_ = true;
    return false;
  }
  bool EndLine() {
    if (line_.empty()) {
      if (!data_.empty()) Emit();
      line_.clear();
      return true;
    }
    if (line_[0] != ':') {
      const size_t colon = line_.find(':');
      const std::string name = line_.substr(0, colon);
      if (name == "data") {
        std::string value =
            colon == std::string::npos ? std::string() : line_.substr(colon + 1);
        if (!value.empty() && value[0] == ' ') value.erase(0, 1);
        if (data_.size() + value.size() + 1 > 1024 * 1024) return Fail();
        data_ += value;
        data_ += '\n';
      }
    }
    line_.clear();
    return true;
  }
  void Emit() {
    if (!data_.empty() && data_.back() == '\n') data_.pop_back();
    const std::string event = data_;
    data_.clear();
    if (!event.empty() && callback_) callback_(event);
  }
  Callback callback_;
  std::string line_;
  std::string data_;
  size_t total_ = 0;
  bool skip_lf_ = false;
  bool failed_ = false;
};

std::string JsonString(const cJSON* object, const char* key) {
  const cJSON* item = object ? cJSON_GetObjectItemCaseSensitive(object, key) : nullptr;
  return cJSON_IsString(item) && item->valuestring ? item->valuestring : std::string();
}

}  // namespace

bool ValidateConnection(const Connection& connection, std::string* error) {
  if (connection.id.empty() || connection.id.size() > 64) {
    if (error) *error = "连接 ID 必须为 1..64 字节";
    return false;
  }
  for (char c : connection.id) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_';
    if (!ok) {
      if (error) *error = "连接 ID 只能包含字母、数字、下划线和连字符";
      return false;
    }
  }
  if (connection.name.empty() || connection.name.size() > 96) {
    if (error) *error = "连接名称必须为 1..96 字节";
    return false;
  }
  if (connection.protocol != "deepseek" && connection.protocol != "openai") {
    if (error) *error = "协议适配器必须是 deepseek 或 openai";
    return false;
  }
  if (connection.base_url.empty() || connection.base_url.size() > 2048) {
    if (error) *error = "Base URL 必须为 1..2048 字节";
    return false;
  }
  std::wstring host;
  std::wstring path;
  INTERNET_PORT port = 0;
  bool secure = false;
  std::string url;
  if (!ResolveChatUrl(connection, &url, error)) return false;
  if (!ParseUrl(url, &host, &port, &path, &secure)) {
    if (error) *error = "无法解析请求地址";
    return false;
  }
  if (!secure && !IsLoopback(url)) {
    if (error) *error = "远程连接必须使用 HTTPS；仅本机回环允许 HTTP";
    return false;
  }
  if (HasUserInfo(url)) {
    if (error) *error = "URL 不能包含用户信息（user:pass@）";
    return false;
  }
  if (!connection.chat_url.empty() && connection.chat_url.size() > 2048) {
    if (error) *error = "Chat URL 过长";
    return false;
  }
  if (connection.model.size() > 200) {
    if (error) *error = "模型 ID 过长";
    return false;
  }
  if (connection.reasoning_effort != "" && connection.reasoning_effort != "low" &&
      connection.reasoning_effort != "medium" && connection.reasoning_effort != "high") {
    if (error) *error = "思考强度必须是 low/medium/high 或留空";
    return false;
  }
  return true;
}

std::string CanonicalOrigin(const std::string& url) {
  if (url.empty() || url.size() > 2048 || HasUserInfo(url)) return {};
  const std::wstring wide = Utf8ToUtf16(url);
  URL_COMPONENTS components{};
  components.dwStructSize = sizeof(components);
  components.dwHostNameLength = static_cast<DWORD>(-1);
  components.dwSchemeLength = static_cast<DWORD>(-1);
  if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &components)) return {};
  const std::wstring scheme(components.lpszScheme, components.dwSchemeLength);
  const std::wstring host(components.lpszHostName, components.dwHostNameLength);
  if (scheme.empty() || host.empty()) return {};
  // 使用系统 IDNA 解析器把 Unicode 主机转成 ASCII；不靠字符串前缀比较。
  wchar_t ascii_host[256] = {};
  if (IdnToAscii(0, host.c_str(), -1, ascii_host,
                 static_cast<int>(sizeof(ascii_host) / sizeof(ascii_host[0]))) == 0) {
    return {};
  }
  std::wstring canonical_host = ascii_host;
  while (!canonical_host.empty() && canonical_host.back() == L'.') canonical_host.pop_back();
  if (canonical_host.empty()) return {};
  std::string scheme_text = ToLowerAscii(Utf16ToUtf8(scheme));
  std::string host_text = ToLowerAscii(Utf16ToUtf8(canonical_host));
  if (scheme_text != "https" && scheme_text != "http") return {};
  const bool default_port =
      (scheme_text == "https" && components.nPort == 443) ||
      (scheme_text == "http" && components.nPort == 80);
  std::string origin = scheme_text + "://" + host_text;
  if (!default_port) origin += ":" + std::to_string(components.nPort);
  return origin;
}

std::string ChatOrigin(const Connection& connection) {
  std::string url;
  std::string error;
  if (!ResolveChatUrl(connection, &url, &error)) return {};
  return CanonicalOrigin(url);
}

bool ResolveChatUrl(const Connection& connection, std::string* url, std::string* error) {
  if (!url) return false;
  std::string base = Trim(connection.base_url);
  if (!connection.chat_url.empty()) {
    *url = Trim(connection.chat_url);
  } else {
    while (!base.empty() && base.back() == '/') base.pop_back();
    if (base.empty()) {
      if (error) *error = "Base URL 为空";
      return false;
    }
    *url = base + "/chat/completions";
  }
  if (url->empty()) {
    if (error) *error = "请求地址为空";
    return false;
  }
  return true;
}

bool ResolveModelsUrl(const Connection& connection, std::string* url, std::string* error) {  if (!url) return false;
  std::string base = Trim(connection.base_url);
  if (!connection.models_url.empty()) {
    *url = Trim(connection.models_url);
  } else {
    std::string chat = Trim(connection.chat_url);
    const std::string suffix = "/chat/completions";
    if (chat.size() > suffix.size() &&
        chat.compare(chat.size() - suffix.size(), suffix.size(), suffix) == 0) {
      *url = chat.substr(0, chat.size() - suffix.size()) + "/models";
    } else {
      while (!base.empty() && base.back() == '/') base.pop_back();
      if (base.empty()) {
        if (error) *error = "Base URL 为空";
        return false;
      }
      *url = base + "/models";
    }
  }
  if (url->empty()) {
    if (error) *error = "模型列表地址为空";
    return false;
  }
  return true;
}

std::string NewConnectionId(const Config& config) {  for (int i = 1; i < 1000; ++i) {
    const std::string id = "conn-" + std::to_string(i);
    bool taken = false;
    for (const Connection& connection : config.connections) {
      if (connection.id == id) taken = true;
    }
    if (!taken) return id;
  }
  return "conn-" + std::to_string(NowMs());
}

// ---------------------------------------------------------------------------
// ConfigStore

bool ConfigStore::Load(const std::filesystem::path& data_dir, std::string* error) {
  data_dir_ = data_dir;
  path_ = data_dir / L"ai.json";
  config_ = Config{};
  if (!std::filesystem::exists(path_)) return true;
  std::string text;
  if (!path::ReadFileToString(path_, 2 * 1024 * 1024, &text, error)) return false;
  json::Document document;
  if (!json::Document::Parse(text, json::Limits{}, &document, error)) return false;
  const cJSON* root = document.root();
  if (!cJSON_IsObject(root)) {
    if (error) *error = "ai.json 必须是对象";
    return false;
  }
  const cJSON* version = cJSON_GetObjectItemCaseSensitive(root, "version");
  if (!cJSON_IsNumber(version) || static_cast<int>(version->valuedouble) != 1) {
    if (error) *error = "不支持的 AI 配置版本";
    return false;
  }
  config_.default_connection = JsonString(root, "default_connection");
  const cJSON* revision = cJSON_GetObjectItemCaseSensitive(root, "revision");
  config_.revision = cJSON_IsNumber(revision) ? static_cast<uint64_t>(revision->valuedouble) : 0;
  const cJSON* connections = cJSON_GetObjectItemCaseSensitive(root, "connections");
  if (connections && cJSON_IsArray(connections)) {
    const int count = std::min(cJSON_GetArraySize(connections), 32);
    for (int i = 0; i < count; ++i) {
      const cJSON* item = cJSON_GetArrayItem(connections, i);
      Connection connection;
      connection.id = JsonString(item, "id");
      connection.name = JsonString(item, "name");
      connection.protocol = JsonString(item, "protocol");
      if (connection.protocol.empty()) connection.protocol = "openai";
      connection.base_url = JsonString(item, "base_url");
      connection.chat_url = JsonString(item, "chat_url");
      connection.models_url = JsonString(item, "models_url");
      connection.model = JsonString(item, "model");
      connection.reasoning_effort = JsonString(item, "reasoning_effort");
      const cJSON* auth = cJSON_GetObjectItemCaseSensitive(item, "auth");
      connection.auth = !auth || cJSON_IsTrue(auth);
      const cJSON* thinking = cJSON_GetObjectItemCaseSensitive(item, "thinking");
      connection.thinking = thinking && cJSON_IsTrue(thinking);
      const cJSON* is_default = cJSON_GetObjectItemCaseSensitive(item, "default");
      connection.is_default = is_default && cJSON_IsTrue(is_default);
      const cJSON* rev = cJSON_GetObjectItemCaseSensitive(item, "revision");
      connection.revision = cJSON_IsNumber(rev) ? static_cast<uint64_t>(rev->valuedouble) : 1;
      std::string validation;
      if (!ValidateConnection(connection, &validation)) {
        if (error) *error = "连接 " + connection.id + ": " + validation;
        return false;
      }
      config_.connections.push_back(std::move(connection));
    }
  }
  if (!config_.default_connection.empty() &&
      std::none_of(config_.connections.begin(), config_.connections.end(),
                   [&](const Connection& c) { return c.id == config_.default_connection; })) {
    config_.default_connection.clear();
  }
  return true;
}

bool ConfigStore::Save(std::string* error) {
  cJSON* root = cJSON_CreateObject();
  if (!root) {
    if (error) *error = "无法分配 AI 配置";
    return false;
  }
  cJSON_AddNumberToObject(root, "version", 1);
  if (!config_.default_connection.empty()) {
    cJSON_AddStringToObject(root, "default_connection", config_.default_connection.c_str());
  }
  cJSON_AddNumberToObject(root, "revision", static_cast<double>(++config_.revision));
  cJSON* connections = cJSON_AddArrayToObject(root, "connections");
  for (const Connection& connection : config_.connections) {
    cJSON* item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "id", connection.id.c_str());
    cJSON_AddStringToObject(item, "name", connection.name.c_str());
    cJSON_AddStringToObject(item, "protocol", connection.protocol.c_str());
    cJSON_AddStringToObject(item, "base_url", connection.base_url.c_str());
    if (!connection.chat_url.empty()) {
      cJSON_AddStringToObject(item, "chat_url", connection.chat_url.c_str());
    }
    if (!connection.models_url.empty()) {
      cJSON_AddStringToObject(item, "models_url", connection.models_url.c_str());
    }
    cJSON_AddBoolToObject(item, "auth", connection.auth);
    if (!connection.model.empty()) {
      cJSON_AddStringToObject(item, "model", connection.model.c_str());
    }
    cJSON_AddBoolToObject(item, "thinking", connection.thinking);
    if (!connection.reasoning_effort.empty()) {
      cJSON_AddStringToObject(item, "reasoning_effort", connection.reasoning_effort.c_str());
    }
    cJSON_AddBoolToObject(item, "default", connection.is_default);
    cJSON_AddNumberToObject(item, "revision", static_cast<double>(connection.revision));
    cJSON_AddItemToArray(connections, item);
  }
  const std::string text = json::PrintUnformatted(root);
  cJSON_Delete(root);
  return path::WriteFileAtomic(path_, text, error);
}

bool ConfigStore::HasCredential(const Connection& connection) const {
  const std::string origin = ChatOrigin(connection);
  if (origin.empty()) return false;
  PCREDENTIALW credential = nullptr;
  const std::wstring target = CredentialTarget(origin, connection.id);
  const BOOL ok = CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &credential);
  if (credential) CredFree(credential);
  return ok != FALSE;
}

bool ConfigStore::SetCredential(const Connection& connection, const std::string& key,
                                std::string* error) {
  const std::string origin = ChatOrigin(connection);
  if (connection.id.empty() || origin.empty()) {
    if (error) *error = "连接地址无效，无法绑定密钥";
    return false;
  }
  if (key.empty()) {
    if (error) *error = "密钥为空";
    return false;
  }
  if (key.size() > 8192) {
    if (error) *error = "密钥过长";
    return false;
  }
  const std::wstring target = CredentialTarget(origin, connection.id);
  CREDENTIALW credential{};
  credential.Type = CRED_TYPE_GENERIC;
  credential.TargetName = const_cast<LPWSTR>(target.c_str());
  credential.CredentialBlobSize = static_cast<DWORD>(key.size());
  credential.CredentialBlob =
      reinterpret_cast<LPBYTE>(const_cast<char*>(key.data()));
  credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
  credential.UserName = const_cast<LPWSTR>(L"DesktopWidget");
  if (!CredWriteW(&credential, 0)) {
    if (error) *error = "无法写入 Windows 凭据管理器";
    return false;
  }
  return true;
}

bool ConfigStore::DeleteCredential(const Connection& connection) {
  const std::string origin = ChatOrigin(connection);
  if (!origin.empty()) {
    const std::wstring target = CredentialTarget(origin, connection.id);
    CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0);
  }
  // 删除连接时一并清理旧版仅按 ID 的凭据，避免残留无法再绑定的密钥。
  const std::wstring legacy = LegacyCredentialTarget(connection.id);
  CredDeleteW(legacy.c_str(), CRED_TYPE_GENERIC, 0);
  return true;
}

std::string ConfigStore::ReadCredential(const Connection& connection) const {
  const std::string origin = ChatOrigin(connection);
  if (origin.empty()) return {};
  PCREDENTIALW credential = nullptr;
  const std::wstring target = CredentialTarget(origin, connection.id);
  if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &credential) || !credential) {
    return {};
  }
  std::string key;
  if (credential->CredentialBlob && credential->CredentialBlobSize > 0) {
    key.assign(reinterpret_cast<const char*>(credential->CredentialBlob),
               credential->CredentialBlobSize);
  }
  CredFree(credential);
  return key;
}

// ---------------------------------------------------------------------------
// Service

struct Service::Events {
  enum class Type { kDelta, kComplete, kFailed };
  struct Event {
    Type type = Type::kDelta;
    std::string request_id;
    std::string text;
    std::string error;
  };
  std::mutex mutex;
  std::deque<Event> queue;
  void Push(Event event) {
    std::lock_guard<std::mutex> lock(mutex);
    if (queue.size() > 4096) queue.pop_front();
    queue.push_back(std::move(event));
  }
  bool Pop(Event* event) {
    std::lock_guard<std::mutex> lock(mutex);
    if (queue.empty()) return false;
    *event = std::move(queue.front());
    queue.pop_front();
    return true;
  }
};

namespace {

struct HttpRequest {
  std::string url;
  std::string body;
  std::string api_key;
  bool auth = true;
};

struct HttpResult {
  bool ok = false;
  bool cancelled = false;
  std::string error;
  int status = 0;
};

struct ProbeHttpResult {
  bool ok = false;
  int status = 0;
  std::string error;
  std::string answer;
  std::vector<std::string> models;
};

// 功能：GET /models 读取模型列表。只读请求，不发送聊天正文；限制响应 1MB。
ProbeHttpResult PerformModelsProbe(const std::string& url, const std::string& api_key,
                                   bool auth, const std::atomic<bool>* stop) {
  ProbeHttpResult result;
  std::wstring host;
  std::wstring path;
  INTERNET_PORT port = 0;
  bool secure = false;
  if (!ParseUrl(url, &host, &port, &path, &secure)) {
    result.error = "无法解析模型地址";
    return result;
  }
  HINTERNET session = WinHttpOpen(L"DesktopWidget/0.2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) {
    result.error = "无法初始化网络会话";
    return result;
  }
  WinHttpSetTimeouts(session, 8000, 8000, 15000, 15000);
  HINTERNET connect = WinHttpConnect(session, host.c_str(), port, 0);
  if (!connect) {
    result.error = "无法连接服务器";
    WinHttpCloseHandle(session);
    return result;
  }
  const DWORD flags = secure ? WINHTTP_FLAG_SECURE : 0;
  HINTERNET handle = WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        flags);
  if (!handle) {
    result.error = "无法创建请求";
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return result;
  }
  DisableRedirects(handle);
  std::wstring headers = L"Accept: application/json\r\n";
  if (auth && !api_key.empty()) {
    headers += L"Authorization: Bearer " + Utf8ToUtf16(api_key) + L"\r\n";
  }
  if (!WinHttpSendRequest(handle, headers.c_str(), static_cast<DWORD>(-1), nullptr, 0, 0, 0) ||
      !WinHttpReceiveResponse(handle, nullptr)) {
    result.error = "网络请求失败 (" + std::to_string(GetLastError()) + ")";
    WinHttpCloseHandle(handle);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return result;
  }
  DWORD status = 0;
  DWORD status_size = sizeof(status);
  WinHttpQueryHeaders(handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                      WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                      WINHTTP_NO_HEADER_INDEX);
  result.status = static_cast<int>(status);
  std::string body;
  while (!stop || !stop->load()) {
    DWORD available = 0;
    if (!WinHttpQueryDataAvailable(handle, &available) || available == 0) break;
    if (body.size() + available > 1024 * 1024) {
      result.error = "模型响应超过大小上限";
      break;
    }
    std::string chunk(available, '\0');
    DWORD read = 0;
    if (!WinHttpReadData(handle, chunk.data(), available, &read) || read == 0) break;
    body.append(chunk.data(), read);
  }
  WinHttpCloseHandle(handle);
  WinHttpCloseHandle(connect);
  WinHttpCloseHandle(session);
  if (!result.error.empty()) return result;
  if (status < 200 || status >= 300) {
    if (status == 401) {
      result.error = "认证失败 (401)";
    } else if (status == 403) {
      result.error = "无权限 (403)";
    } else {
      result.error = "HTTP " + std::to_string(status);
    }
    return result;
  }
  json::Document document;
  std::string parse_error;
  if (!json::Document::Parse(body, json::Limits{}, &document, &parse_error)) {
    result.error = "模型响应不是合法 JSON";
    return result;
  }
  const cJSON* data =
      cJSON_GetObjectItemCaseSensitive(document.root(), "data");
  if (data && cJSON_IsArray(data)) {
    const int count = std::min(cJSON_GetArraySize(data), 64);
    for (int i = 0; i < count; ++i) {
      const cJSON* item = cJSON_GetArrayItem(data, i);
      const cJSON* id = item ? cJSON_GetObjectItemCaseSensitive(item, "id") : nullptr;
      if (cJSON_IsString(id) && id->valuestring && *id->valuestring) {
        result.models.emplace_back(id->valuestring);
      }
    }
  }
  result.ok = true;
  return result;
}

HttpResult PerformStreaming(const HttpRequest& request, const std::shared_ptr<Service::Events>& events,
                            const std::shared_ptr<std::atomic<bool>>& stop,
                            const std::string& request_id, bool* streamed) {
  HttpResult result;
  std::wstring host;
  std::wstring path;
  INTERNET_PORT port = 0;
  bool secure = false;
  if (!ParseUrl(request.url, &host, &port, &path, &secure)) {
    result.error = "无法解析请求地址";
    return result;
  }
  HINTERNET session = WinHttpOpen(L"DesktopWidget/0.2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) {
    result.error = "无法初始化网络会话";
    return result;
  }
  WinHttpSetTimeouts(session, 10000, 10000, 30000, 30000);
  HINTERNET connect = WinHttpConnect(session, host.c_str(), port, 0);
  if (!connect) {
    result.error = "无法连接服务器";
    WinHttpCloseHandle(session);
    return result;
  }
  const DWORD flags = secure ? WINHTTP_FLAG_SECURE : 0;
  HINTERNET handle = WinHttpOpenRequest(connect, L"POST", path.c_str(), nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
  if (!handle) {
    result.error = "无法创建请求";
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return result;
  }
  DisableRedirects(handle);
  std::wstring headers = L"Content-Type: application/json\r\nAccept: text/event-stream\r\n";
  if (request.auth && !request.api_key.empty()) {
    headers += L"Authorization: Bearer " + Utf8ToUtf16(request.api_key) + L"\r\n";
  }
  if (!WinHttpSendRequest(handle, headers.c_str(), static_cast<DWORD>(-1),
                          const_cast<char*>(request.body.data()),
                          static_cast<DWORD>(request.body.size()),
                          static_cast<DWORD>(request.body.size()), 0) ||
      !WinHttpReceiveResponse(handle, nullptr)) {
    const DWORD error = GetLastError();
    result.error = "网络请求失败 (" + std::to_string(error) + ")";
    WinHttpCloseHandle(handle);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return result;
  }
  DWORD status = 0;
  DWORD status_size = sizeof(status);
  WinHttpQueryHeaders(handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                      WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size,
                      WINHTTP_NO_HEADER_INDEX);
  result.status = static_cast<int>(status);
  wchar_t content_type[128] = {};
  DWORD content_type_size = sizeof(content_type);
  WinHttpQueryHeaders(handle, WINHTTP_QUERY_CONTENT_TYPE, WINHTTP_HEADER_NAME_BY_INDEX,
                      content_type, &content_type_size, WINHTTP_NO_HEADER_INDEX);
  const std::wstring type = content_type;
  const bool is_sse = type.find(L"text/event-stream") != std::wstring::npos;
  *streamed = is_sse;
  if (status < 200 || status >= 300) {
    // 非 2xx 不能进入回答解析：否则 429/5xx 的 JSON 错误体会被当成空回答。
    WinHttpCloseHandle(handle);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    if (status == 401) {
      result.error = "认证失败 (401)";
    } else if (status == 403) {
      result.error = "无权限 (403)";
    } else {
      result.error = "HTTP " + std::to_string(status);
    }
    return result;
  }
  if (!is_sse) {
    // 非流响应：读取完整正文，由调用方按普通 JSON 解析；不伪造流式。
    std::string body;
    for (;;) {
      if (stop && stop->load()) {
        result.cancelled = true;
        break;
      }
      DWORD available = 0;
      if (!WinHttpQueryDataAvailable(handle, &available)) break;
      if (available == 0) break;
      if (body.size() + available > kMaxBodyBytes) {
        result.error = "响应超过大小上限";
        break;
      }
      std::string chunk(available, '\0');
      DWORD read = 0;
      if (!WinHttpReadData(handle, chunk.data(), available, &read) || read == 0) break;
      body.append(chunk.data(), read);
    }
    WinHttpCloseHandle(handle);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    if (result.cancelled) return result;
    if (!result.error.empty()) return result;
    json::Document document;
    std::string parse_error;
    if (!json::Document::Parse(body, json::Limits{}, &document, &parse_error)) {
      result.error = "响应不是有效 JSON: " + parse_error;
      return result;
    }
    const cJSON* choices = cJSON_GetObjectItemCaseSensitive(document.root(), "choices");
    const cJSON* first = choices && cJSON_IsArray(choices) ? cJSON_GetArrayItem(choices, 0)
                                                           : nullptr;
    const cJSON* message =
        first ? cJSON_GetObjectItemCaseSensitive(first, "message") : nullptr;
    const cJSON* content =
        message ? cJSON_GetObjectItemCaseSensitive(message, "content") : nullptr;
    if (cJSON_IsString(content) && content->valuestring) {
      Service::Events::Event event;
      event.type = Service::Events::Type::kDelta;
      event.request_id = request_id;
      event.text = content->valuestring;
      events->Push(std::move(event));
    } else {
      const cJSON* error = cJSON_GetObjectItemCaseSensitive(document.root(), "error");
      const cJSON* message_text =
          error ? cJSON_GetObjectItemCaseSensitive(error, "message") : nullptr;
      result.error = cJSON_IsString(message_text) && message_text->valuestring
                         ? message_text->valuestring
                         : "响应缺少回答内容";
      return result;
    }
    result.ok = true;
    return result;
  }
  bool finished = false;
  std::string parse_error;
  SseFramer framer([&](const std::string& data) {
    if (finished) return;
    if (data == "[DONE]") {
      finished = true;
      return;
    }
    json::Document document;
    std::string event_error;
    if (!json::Document::Parse(data, json::Limits{}, &document, &event_error)) {
      parse_error = event_error;
      return;
    }
    const cJSON* error = cJSON_GetObjectItemCaseSensitive(document.root(), "error");
    if (error) {
      const cJSON* message = cJSON_GetObjectItemCaseSensitive(error, "message");
      if (cJSON_IsString(message) && message->valuestring) {
        parse_error = message->valuestring;
      } else {
        parse_error = "服务返回错误";
      }
      return;
    }
    const cJSON* choices = cJSON_GetObjectItemCaseSensitive(document.root(), "choices");
    const cJSON* first = choices && cJSON_IsArray(choices) ? cJSON_GetArrayItem(choices, 0)
                                                           : nullptr;
    if (!first) return;
    const cJSON* delta = cJSON_GetObjectItemCaseSensitive(first, "delta");
    if (!delta) delta = cJSON_GetObjectItemCaseSensitive(first, "message");
    const cJSON* content = delta ? cJSON_GetObjectItemCaseSensitive(delta, "content") : nullptr;
    if (cJSON_IsString(content) && content->valuestring && content->valuestring[0]) {
      Service::Events::Event event;
      event.type = Service::Events::Type::kDelta;
      event.request_id = request_id;
      event.text = content->valuestring;
      if (event.text.size() > 256 * 1024) event.text.resize(256 * 1024);
      events->Push(std::move(event));
    }
    const cJSON* finish = cJSON_GetObjectItemCaseSensitive(first, "finish_reason");
    if (finish && cJSON_IsString(finish) && finish->valuestring) finished = true;
  });
  const auto started = std::chrono::steady_clock::now();
  for (;;) {
    if (stop && stop->load()) {
      result.cancelled = true;
      break;
    }
    if (std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - started)
            .count() > 180) {
      result.error = "响应超时";
      break;
    }
    DWORD available = 0;
    if (!WinHttpQueryDataAvailable(handle, &available)) {
      result.error = "读取响应失败 (" + std::to_string(GetLastError()) + ")";
      break;
    }
    if (available == 0) break;
    std::string chunk(available, '\0');
    DWORD read = 0;
    if (!WinHttpReadData(handle, chunk.data(), available, &read)) {
      result.error = "读取响应失败 (" + std::to_string(GetLastError()) + ")";
      break;
    }
    if (read == 0) break;
    if (!framer.Feed(chunk.data(), read)) {
      result.error = "SSE 帧超过大小上限";
      break;
    }
    if (finished) break;
  }
  framer.Finish();
  WinHttpCloseHandle(handle);
  WinHttpCloseHandle(connect);
  WinHttpCloseHandle(session);
  if (!parse_error.empty()) result.error = parse_error;
  if (result.cancelled) return result;
  if (!result.error.empty()) return result;
  if (!finished) {
    result.error = "流在完成标记前中断";
    return result;
  }
  result.ok = true;
  return result;
}

std::string BuildRequestBody(const Connection& connection, const Conversation& conversation) {  cJSON* root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "model", conversation.model.empty() ? connection.model.c_str()
                                                                   : conversation.model.c_str());
  cJSON_AddBoolToObject(root, "stream", true);
  if (connection.protocol == "openai" && connection.thinking &&
      !connection.reasoning_effort.empty()) {
    cJSON_AddStringToObject(root, "reasoning_effort", connection.reasoning_effort.c_str());
  }
  cJSON* messages = cJSON_AddArrayToObject(root, "messages");
  size_t total = 0;
  std::vector<const Message*> selected;
  for (auto it = conversation.messages.rbegin(); it != conversation.messages.rend(); ++it) {
    if (it->role != "user" && it->role != "assistant") continue;
    if (it->content.empty()) continue;
    total += it->content.size();
    if (total > 200 * 1024 || selected.size() >= 32) break;
    selected.push_back(&*it);
  }
  std::reverse(selected.begin(), selected.end());
  for (const Message* message : selected) {
    cJSON* item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "role", message->role.c_str());
    cJSON_AddStringToObject(item, "content", message->content.c_str());
    cJSON_AddItemToArray(messages, item);
  }
  const std::string body = json::PrintUnformatted(root);
  cJSON_Delete(root);
  return body;
}

// 功能：最小真实回答测试。使用与普通聊天相同的 SSE/非流解析路径，但消费到
// 本地事件队列，不写入用户会话；结果只报告状态、耗时和截断预览。
ProbeHttpResult PerformChatProbe(const HttpRequest& request, int64_t* duration_ms) {
  ProbeHttpResult result;
  const auto started = std::chrono::steady_clock::now();
  auto events = std::make_shared<Service::Events>();
  const auto stop = std::make_shared<std::atomic<bool>>(false);
  bool streamed = false;
  const HttpResult http = PerformStreaming(request, events, stop, "probe-response", &streamed);
  std::string answer;
  Service::Events::Event event;
  while (events->Pop(&event)) {
    if (event.type == Service::Events::Type::kDelta) answer += event.text;
  }
  if (duration_ms) {
    *duration_ms = static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started)
            .count());
  }
  result.status = http.status;
  if (!http.ok) {
    result.error = http.error.empty() ? "真实响应测试失败" : http.error;
    return result;
  }
  if (answer.empty()) {
    result.error = "响应测试成功建立连接，但回答为空";
    return result;
  }
  result.ok = true;
  std::string preview = answer.substr(0, 80);
  for (char& ch : preview) {
    if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
  }
  result.answer = preview;
  return result;
}

}  // namespace

Service::Service() : events_(std::make_shared<Events>()) {}
Service::~Service() {
  if (request_stop_) request_stop_->store(true);
  probe_stop_.store(true);
  // 聊天 worker 只持有请求快照、取消令牌和共享事件队列，不访问 Service；
  // 退出时发出取消后脱离同步 WinHTTP 读取，避免在 UI 线程等待网络超时。
  if (worker_.joinable()) worker_.detach();
  if (probe_worker_.joinable()) probe_worker_.join();
}

bool Service::Load(const std::filesystem::path& data_dir, std::string* error) {
  if (!config_store_.Load(data_dir, error)) return false;
  history_path_ = data_dir / L"ai-history.json";
  return LoadHistory(error);
}

bool Service::LoadHistory(std::string* error) {
  conversations_.clear();
  if (!std::filesystem::exists(history_path_)) return true;
  std::string text;
  if (!path::ReadFileToString(history_path_, kMaxHistoryBytes, &text, error)) return false;
  json::Document document;
  if (!json::Document::Parse(text, json::Limits{}, &document, error)) return false;
  const cJSON* root = document.root();
  if (!cJSON_IsObject(root)) {
    if (error) *error = "ai-history.json 必须是对象";
    return false;
  }
  const cJSON* conversations = cJSON_GetObjectItemCaseSensitive(root, "conversations");
  if (!conversations || !cJSON_IsArray(conversations)) return true;
  const int count = std::min(cJSON_GetArraySize(conversations), kMaxConversations);
  for (int i = 0; i < count; ++i) {
    const cJSON* item = cJSON_GetArrayItem(conversations, i);
    Conversation conversation;
    conversation.id = JsonString(item, "id");
    conversation.title = JsonString(item, "title");
    conversation.connection_id = JsonString(item, "connection_id");
    conversation.model = JsonString(item, "model");
    conversation.draft = JsonString(item, "draft");
    const cJSON* updated = cJSON_GetObjectItemCaseSensitive(item, "updated_ms");
    conversation.updated_ms = cJSON_IsNumber(updated) ? static_cast<int64_t>(updated->valuedouble) : 0;
    if (conversation.id.empty()) continue;
    const cJSON* messages = cJSON_GetObjectItemCaseSensitive(item, "messages");
    if (messages && cJSON_IsArray(messages)) {
      const int message_count = std::min(cJSON_GetArraySize(messages), kMaxMessages);
      for (int m = 0; m < message_count; ++m) {
        const cJSON* message_item = cJSON_GetArrayItem(messages, m);
        Message message;
        message.id = JsonString(message_item, "id");
        message.role = JsonString(message_item, "role");
        message.content = JsonString(message_item, "content");
        const cJSON* created = cJSON_GetObjectItemCaseSensitive(message_item, "created_ms");
        message.created_ms = cJSON_IsNumber(created) ? static_cast<int64_t>(created->valuedouble) : 0;
        const cJSON* is_error = cJSON_GetObjectItemCaseSensitive(message_item, "error");
        message.error = is_error && cJSON_IsTrue(is_error);
        if (message.content.size() > 256 * 1024) message.content.resize(256 * 1024);
        conversation.messages.push_back(std::move(message));
      }
    }
    conversations_.push_back(std::move(conversation));
  }
  return true;
}

void Service::CommitHistory() {
  while (static_cast<int>(conversations_.size()) > kMaxConversations) {
    conversations_.erase(conversations_.begin());
  }
  for (Conversation& conversation : conversations_) {
    while (static_cast<int>(conversation.messages.size()) > kMaxMessages) {
      conversation.messages.erase(conversation.messages.begin());
    }
  }
  cJSON* root = cJSON_CreateObject();
  if (!root) return;
  cJSON_AddNumberToObject(root, "version", 1);
  cJSON* conversations = cJSON_AddArrayToObject(root, "conversations");
  for (const Conversation& conversation : conversations_) {
    cJSON* item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "id", conversation.id.c_str());
    cJSON_AddStringToObject(item, "title", conversation.title.c_str());
    cJSON_AddStringToObject(item, "connection_id", conversation.connection_id.c_str());
    cJSON_AddStringToObject(item, "model", conversation.model.c_str());
    cJSON_AddStringToObject(item, "draft", conversation.draft.c_str());
    cJSON_AddNumberToObject(item, "updated_ms", static_cast<double>(conversation.updated_ms));
    cJSON* messages = cJSON_AddArrayToObject(item, "messages");
    for (const Message& message : conversation.messages) {
      cJSON* message_item = cJSON_CreateObject();
      cJSON_AddStringToObject(message_item, "id", message.id.c_str());
      cJSON_AddStringToObject(message_item, "role", message.role.c_str());
      cJSON_AddStringToObject(message_item, "content", message.content.c_str());
      cJSON_AddNumberToObject(message_item, "created_ms",
                              static_cast<double>(message.created_ms));
      cJSON_AddBoolToObject(message_item, "error", message.error);
      cJSON_AddItemToArray(messages, message_item);
    }
    cJSON_AddItemToArray(conversations, item);
  }
  const std::string text = json::PrintUnformatted(root);
  cJSON_Delete(root);
  path::WriteFileAtomic(history_path_, text, nullptr);
}

Conversation* Service::FindConversation(const std::string& id) {
  for (Conversation& conversation : conversations_) {
    if (conversation.id == id) return &conversation;
  }
  return nullptr;
}

const Conversation* Service::FindConversation(const std::string& id) const {
  for (const Conversation& conversation : conversations_) {
    if (conversation.id == id) return &conversation;
  }
  return nullptr;
}

std::string Service::NewConversation(const std::string& connection_id) {
  Conversation conversation;
  conversation.id = "conv-" + std::to_string(NowMs()) + "-" + std::to_string(next_request_++);
  conversation.connection_id = connection_id;
  const Connection* connection = nullptr;
  for (const Connection& item : config_store_.config().connections) {
    if (item.id == connection_id) connection = &item;
  }
  if (connection) conversation.model = connection->model;
  conversation.updated_ms = NowMs();
  conversations_.push_back(std::move(conversation));
  CommitHistory();
  if (on_change_) on_change_();
  return conversations_.back().id;
}

void Service::DeleteConversation(const std::string& id) {
  conversations_.erase(
      std::remove_if(conversations_.begin(), conversations_.end(),
                     [&](const Conversation& conversation) { return conversation.id == id; }),
      conversations_.end());
  CommitHistory();
  if (on_change_) on_change_();
}

void Service::SetDraft(const std::string& id, const std::string& draft) {
  Conversation* conversation = FindConversation(id);
  if (!conversation) return;
  conversation->draft = draft.substr(0, 32 * 1024);
}

bool Service::busy() const {
  return state_.status == ChatStatus::kConnecting || state_.status == ChatStatus::kStreaming;
}

ProbeState Service::probe() const {
  std::lock_guard<std::mutex> lock(probe_mutex_);
  return probe_;
}

bool Service::StartProbe(const std::string& connection_id, std::string* error,
                         ProbeState::Kind kind) {
  {
    std::lock_guard<std::mutex> lock(probe_mutex_);
    if (probe_.running) {
      if (error) *error = "连接测试正在进行";
      return false;
    }
  }
  if (probe_worker_.joinable()) probe_worker_.join();
  const Connection* connection = nullptr;
  for (const Connection& candidate : config_store_.config().connections) {
    if (candidate.id == connection_id) connection = &candidate;
  }
  if (!connection) {
    if (error) *error = "连接不存在";
    return false;
  }
  const uint64_t profile_revision = connection->revision;
  const std::string model = connection->model;
  std::string url;
  bool auth = connection->auth;
  std::string key = auth ? config_store_.ReadCredential(*connection) : std::string();
  if (auth && key.empty()) {
    if (error) *error = "该连接尚未配置 API 密钥";
    return false;
  }
  std::string body;
  if (kind == ProbeState::Kind::kModels) {
    if (!ResolveModelsUrl(*connection, &url, error)) return false;
    // Models 与 Chat 不同源时不复用聊天密钥：改为无认证的独立发现请求，
    // 用户若需要带认证的模型列表必须使用同源端点。
    const std::string models_origin = CanonicalOrigin(url);
    const std::string chat_origin = ChatOrigin(*connection);
    if (models_origin.empty() || models_origin != chat_origin) {
      auth = false;
      key.clear();
    }
  } else {
    if (connection->model.empty()) {
      if (error) *error = "请先填写模型 ID";
      return false;
    }
    if (!ResolveChatUrl(*connection, &url, error)) return false;
    Conversation probe_conversation;
    probe_conversation.connection_id = connection->id;
    probe_conversation.model = connection->model;
    Message message;
    message.role = "user";
    message.content = "Reply with OK.";
    probe_conversation.messages.push_back(std::move(message));
    body = BuildRequestBody(*connection, probe_conversation);
  }
  {
    std::lock_guard<std::mutex> lock(probe_mutex_);
    const uint64_t generation = probe_.generation + 1;
    probe_ = ProbeState{};
    probe_.running = true;
    probe_.connection_id = connection_id;
    probe_.request_id = "probe-" + std::to_string(generation);
    probe_.generation = generation;
    probe_.profile_revision = profile_revision;
    probe_.model = model;
    probe_.kind = kind;
  }
  probe_stop_.store(false);
  try {
    probe_worker_ = std::thread([this, url, key, auth, connection_id, kind, body,
                                 profile_revision, model] {
      int64_t duration_ms = 0;
      ProbeHttpResult result;
      if (kind == ProbeState::Kind::kModels) {
        result = PerformModelsProbe(url, key, auth, &probe_stop_);
      } else {
        HttpRequest request;
        request.url = url;
        request.api_key = key;
        request.auth = auth;
        request.body = body;
        result = PerformChatProbe(request, &duration_ms);
      }
      {
        std::lock_guard<std::mutex> lock(probe_mutex_);
        probe_.running = false;
        probe_.ok = result.ok;
        probe_.status = result.status;
        probe_.connection_id = connection_id;
        probe_.profile_revision = profile_revision;
        probe_.model = model;
        probe_.kind = kind;
        probe_.duration_ms = duration_ms;
        probe_.models = result.models;
        if (result.ok) {
          if (kind == ProbeState::Kind::kModels) {
            probe_.message = "模型列表成功，" + std::to_string(result.models.size()) + " 个模型";
          } else {
            probe_.message = "真实响应成功，" + std::to_string(duration_ms) + " ms" +
                             (result.answer.empty() ? std::string() : " · " + result.answer);
          }
        } else {
          probe_.message = result.error.empty() ? "连接失败" : result.error;
        }
      }
      if (on_change_) on_change_();
    });
  } catch (...) {
    std::lock_guard<std::mutex> lock(probe_mutex_);
    probe_.running = false;
    probe_.message = "无法启动连接测试线程";
    if (error) *error = probe_.message;
    return false;
  }
  if (on_change_) on_change_();
  return true;
}

bool Service::Send(const std::string& conversation_id, const std::string& text,
                   std::string* error) {
  if (busy()) {
    if (error) *error = "已有回答正在生成";
    return false;
  }
  Conversation* conversation = FindConversation(conversation_id);
  if (!conversation) {
    if (error) *error = "会话不存在";
    return false;
  }
  const std::string trimmed = Trim(text);
  if (trimmed.empty()) {
    if (error) *error = "消息为空";
    return false;
  }
  const Connection* connection = nullptr;
  for (const Connection& item : config_store_.config().connections) {
    if (item.id == conversation->connection_id) connection = &item;
  }
  if (!connection) {
    if (error) *error = "会话没有有效的模型连接";
    return false;
  }
  const std::string key =
      connection->auth ? config_store_.ReadCredential(*connection) : std::string();
  if (connection->auth && key.empty()) {
    if (error) *error = "未配置 API 密钥";
    return false;
  }
  if (conversation->model.empty()) conversation->model = connection->model;
  if (conversation->model.empty()) {
    if (error) *error = "未选择模型";
    return false;
  }
  std::string url;
  if (!ResolveChatUrl(*connection, &url, error)) return false;
  if (worker_.joinable()) {
    // 已取消请求可能仍在 WinHTTP 的同步读取中。worker 只捕获独立请求状态，
    // 因而可安全脱离服务对象，让 UI 不必等待读取超时后才能重发。
    if (state_.status == ChatStatus::kCancelled) worker_.detach();
    else worker_.join();
  }
  if (conversation->title.empty()) {
    conversation->title = trimmed.substr(0, 80);
  }
  Message user;
  user.id = "msg-" + std::to_string(NowMs()) + "-u";
  user.role = "user";
  user.content = trimmed;
  user.created_ms = NowMs();
  conversation->messages.push_back(std::move(user));
  Message assistant;
  assistant.id = "msg-" + std::to_string(NowMs()) + "-a";
  assistant.role = "assistant";
  assistant.created_ms = NowMs();
  conversation->messages.push_back(std::move(assistant));
  conversation->updated_ms = NowMs();
  conversation->draft.clear();
  CommitHistory();

  state_ = ChatState{};
  state_.status = ChatStatus::kConnecting;
  state_.conversation_id = conversation_id;
  ++state_.generation;
  state_.request_id = "req-" + std::to_string(state_.generation) + "-" +
                      std::to_string(next_request_++);
  state_.started_ms = NowMs();
  active_connection_id_ = connection->id;
  active_model_ = conversation->model;
  active_profile_revision_ = connection->revision;
  active_request_id_ = state_.request_id;
  request_stop_ = std::make_shared<std::atomic<bool>>(false);

  HttpRequest request;
  request.url = url;
  request.api_key = key;
  request.auth = connection->auth;
  request.body = BuildRequestBody(*connection, *conversation);
  const std::shared_ptr<Events> events = events_;
  const std::string request_id = state_.request_id;
  const auto stop = request_stop_;
  worker_ = std::thread([request, events, stop, request_id]() {
    bool streamed = true;
    const HttpResult result =
        PerformStreaming(request, events, stop, request_id, &streamed);
    Events::Event event;
    event.request_id = request_id;
    if (result.cancelled || stop->load()) {
      event.type = Events::Type::kFailed;
      event.error = "已停止";
    } else if (!result.ok) {
      event.type = Events::Type::kFailed;
      event.error = result.error.empty() ? "请求失败" : result.error;
    } else {
      event.type = Events::Type::kComplete;
    }
    events->Push(std::move(event));
  });
  if (on_change_) on_change_();
  return true;
}

void Service::Stop() {
  if (!busy()) return;
  if (request_stop_) request_stop_->store(true);
  ++state_.generation;
  state_.status = ChatStatus::kCancelled;
  Conversation* conversation = FindConversation(state_.conversation_id);
  if (conversation && !conversation->messages.empty()) {
    Message& last = conversation->messages.back();
    if (last.role == "assistant" && last.content.empty()) {
      last.content = "（已停止，未收到内容）";
    }
  }
  CommitHistory();
  if (on_change_) on_change_();
}

bool Service::StopConversation(const std::string& conversation_id) {
  if (!busy() || state_.conversation_id != conversation_id) return false;
  Stop();
  return true;
}

void Service::Poll() {
  Events::Event event;
  bool changed = false;
  while (events_->Pop(&event)) {
    if (event.request_id != active_request_id_) continue;
    if (state_.status == ChatStatus::kCancelled) continue;
    Conversation* conversation = FindConversation(state_.conversation_id);
    if (!conversation || conversation->messages.empty()) continue;
    Message& last = conversation->messages.back();
    if (event.type == Events::Type::kDelta) {
      if (last.content.size() + event.text.size() > kMaxDeltaBytes) {
        state_.status = ChatStatus::kFailed;
        state_.error = "回答超过大小上限";
        last.error = true;
        break;
      }
      last.content += event.text;
      state_.status = ChatStatus::kStreaming;
      changed = true;
    } else if (event.type == Events::Type::kComplete) {
      state_.status = ChatStatus::kCompleted;
      if (last.content.empty()) {
        state_.status = ChatStatus::kFailed;
        state_.error = "服务返回空回答";
        last.error = true;
      }
      conversation->updated_ms = NowMs();
      CommitHistory();
      changed = true;
      break;
    } else if (event.type == Events::Type::kFailed) {
      state_.status = ChatStatus::kFailed;
      state_.error = event.error;
      if (event.error == "已停止") state_.status = ChatStatus::kCancelled;
      if (last.content.empty()) last.error = true;
      CommitHistory();
      changed = true;
      break;
    }
  }
  if (worker_.joinable() && !busy()) worker_.join();
  if (changed && on_change_) on_change_();
}

void Service::AppendAssistantForTest(const std::string& conversation_id,
                                     const std::string& text) {
  Conversation* conversation = FindConversation(conversation_id);
  if (!conversation) return;
  Message message;
  message.id = "msg-test-" + std::to_string(NowMs());
  message.role = "assistant";
  message.content = text;
  message.created_ms = NowMs();
  conversation->messages.push_back(std::move(message));
  CommitHistory();
  if (on_change_) on_change_();
}

}  // namespace dw::ai
