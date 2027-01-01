#include "workspace/notes/markdown_rtf.h"
#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "ai/ai_service.h"
#include "support/test_harness.h"

using namespace dw;
using namespace test;

namespace {

class LoopbackHttpServer {
 public:
  LoopbackHttpServer(int status, const std::string& content_type, const std::string& body,
                     int delay_ms = 0)
      : status_(status), content_type_(content_type), body_(body), delay_ms_(delay_ms) {
    WSADATA data{};
    WSAStartup(MAKEWORD(2, 2), &data);
    listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener_ == INVALID_SOCKET) return;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
      closesocket(listener_);
      listener_ = INVALID_SOCKET;
      return;
    }
    int length = sizeof(address);
    getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &length);
    port_ = ntohs(address.sin_port);
    listen(listener_, 1);
    thread_ = std::thread([this] { Serve(); });
  }

  ~LoopbackHttpServer() {
    if (thread_.joinable()) thread_.join();
    if (listener_ != INVALID_SOCKET) closesocket(listener_);
    WSACleanup();
  }

  int port() const { return port_; }

 private:
  void Serve() {
    SOCKET client = accept(listener_, nullptr, nullptr);
    if (client == INVALID_SOCKET) return;
    char buffer[4096];
    std::string request;
    size_t header_end = std::string::npos;
    size_t content_length = 0;
    while (true) {
      if (header_end == std::string::npos) header_end = request.find("\r\n\r\n");
      if (header_end != std::string::npos) {
        if (content_length == 0) {
          const std::string headers = request.substr(0, header_end);
          const std::string key = "Content-Length:";
          size_t position = headers.find(key);
          if (position != std::string::npos) {
            content_length = static_cast<size_t>(
                std::strtoul(headers.c_str() + position + key.size(), nullptr, 10));
          }
        }
        if (request.size() >= header_end + 4 + content_length) break;
      }
      const int received = recv(client, buffer, sizeof(buffer), 0);
      if (received <= 0) break;
      request.append(buffer, static_cast<size_t>(received));
    }
    const std::string reason = status_ == 200 ? "OK" : (status_ == 429 ? "Too Many Requests" : "Error");
    if (delay_ms_ > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms_));
    }
    const std::string header = "HTTP/1.1 " + std::to_string(status_) + " " + reason +
                               "\r\nContent-Type: " + content_type_ +
                               "\r\nContent-Length: " + std::to_string(body_.size()) +
                               "\r\nConnection: close\r\n\r\n";
    std::string response = header + body_;
    size_t sent = 0;
    while (sent < response.size()) {
      const int result = send(client, response.data() + sent,
                              static_cast<int>(response.size() - sent), 0);
      if (result <= 0) break;
      sent += static_cast<size_t>(result);
    }
    closesocket(client);
  }

  int status_ = 200;
  std::string content_type_;
  std::string body_;
  int delay_ms_ = 0;
  SOCKET listener_ = INVALID_SOCKET;
  int port_ = 0;
  std::thread thread_;
};

bool WaitForTerminal(ai::Service* service, int timeout_ms) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    service->Poll();
    const auto status = service->state().status;
    if (status == ai::ChatStatus::kCompleted || status == ai::ChatStatus::kFailed ||
        status == ai::ChatStatus::kCancelled) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return false;
}

ai::Connection MakeConnection(int port) {
  ai::Connection connection;
  connection.id = "loopback";
  connection.name = "loopback";
  connection.base_url = "http://127.0.0.1:" + std::to_string(port) + "/v1";
  connection.model = "test-model";
  connection.auth = false;
  return connection;
}

std::filesystem::path MakeDataDir(const char* name) {
  const std::filesystem::path directory = WorkDir() / name;
  std::error_code ec;
  std::filesystem::remove_all(directory, ec);
  std::filesystem::create_directories(directory, ec);
  return directory;
}

}  // namespace

TEST_CASE(AiStreamingReportsHttp429AsFailure) {
  LoopbackHttpServer server(429, "application/json", "{\"error\":\"rate limited\"}");
  CHECK(server.port() != 0);
  ai::Service service;
  std::string error;
  CHECK(service.Load(MakeDataDir("ai-http-429"), &error));
  service.Config().mutable_config().connections.push_back(MakeConnection(server.port()));
  const std::string conversation = service.NewConversation("loopback");
  CHECK(service.Send(conversation, "hello", &error));
  CHECK(WaitForTerminal(&service, 8000));
  CHECK(service.state().status == ai::ChatStatus::kFailed);
  CHECK(service.state().error.find("429") != std::string::npos);
}

TEST_CASE(AiStreamingReportsHttp500AsFailure) {
  LoopbackHttpServer server(500, "application/json", "{\"error\":{\"message\":\"server\"}}");
  CHECK(server.port() != 0);
  ai::Service service;
  std::string error;
  CHECK(service.Load(MakeDataDir("ai-http-500"), &error));
  service.Config().mutable_config().connections.push_back(MakeConnection(server.port()));
  const std::string conversation = service.NewConversation("loopback");
  CHECK(service.Send(conversation, "hello", &error));
  CHECK(WaitForTerminal(&service, 8000));
  CHECK(service.state().status == ai::ChatStatus::kFailed);
  CHECK(service.state().error.find("500") != std::string::npos);
}

TEST_CASE(AiStreamingIgnoresLateEventsAfterStop) {
  const std::string sse =
      "data: {\"choices\":[{\"delta\":{\"content\":\"LATE\"}}]}\n\n";
  LoopbackHttpServer server(200, "text/event-stream", sse, 350);
  CHECK(server.port() != 0);
  ai::Service service;
  std::string error;
  CHECK(service.Load(MakeDataDir("ai-http-late"), &error));
  service.Config().mutable_config().connections.push_back(MakeConnection(server.port()));
  const std::string conversation = service.NewConversation("loopback");
  CHECK(service.Send(conversation, "hello", &error));
  service.Stop();
  CHECK(service.state().status == ai::ChatStatus::kCancelled);
  std::this_thread::sleep_for(std::chrono::milliseconds(900));
  service.Poll();
  CHECK(service.state().status == ai::ChatStatus::kCancelled);
  const ai::Conversation* result = service.FindConversation(conversation);
  CHECK(result != nullptr);
  if (result) {
    for (const ai::Message& message : result->messages) {
      CHECK(message.content.find("LATE") == std::string::npos);
    }
  }
}

TEST_CASE(AiCanonicalOriginBindsSchemeHostAndPort) {
  CHECK_EQ(ai::CanonicalOrigin("HTTPS://API.Example.COM:443/v1?q=1#x"),
           std::string("https://api.example.com"));
  CHECK_EQ(ai::CanonicalOrigin("https://api.example.com:8443/chat"),
           std::string("https://api.example.com:8443"));
  CHECK_EQ(ai::CanonicalOrigin("http://127.0.0.1:11434/v1"),
           std::string("http://127.0.0.1:11434"));
  CHECK(ai::CanonicalOrigin("https://user:pass@example.com/v1").empty());
  CHECK(ai::CanonicalOrigin("ftp://example.com/v1").empty());
  CHECK(ai::CanonicalOrigin("not a url").empty());
  ai::Connection connection;
  connection.id = "c";
  connection.base_url = "https://api.example.com/v1";
  connection.chat_url = "https://proxy.example.com/chat";
  CHECK_EQ(ai::ChatOrigin(connection), std::string("https://proxy.example.com"));
  connection.chat_url.clear();
  CHECK_EQ(ai::ChatOrigin(connection), std::string("https://api.example.com"));
}

TEST_CASE(AiStopConversationIsIsolated) {
  const std::string sse =
      "data: {\"choices\":[{\"delta\":{\"content\":\"LATE\"}}]}\n\n";
  LoopbackHttpServer server(200, "text/event-stream", sse, 400);
  CHECK(server.port() != 0);
  ai::Service service;
  std::string error;
  CHECK(service.Load(MakeDataDir("ai-http-stop-isolated"), &error));
  service.Config().mutable_config().connections.push_back(MakeConnection(server.port()));
  const std::string first = service.NewConversation("loopback");
  CHECK(service.Send(first, "hello", &error));
  CHECK(!service.StopConversation("another-conversation"));
  CHECK(service.state().status == ai::ChatStatus::kConnecting ||
        service.state().status == ai::ChatStatus::kStreaming);
  CHECK(service.StopConversation(first));
  CHECK(service.state().status == ai::ChatStatus::kCancelled);
}

TEST_CASE(AiResendAfterStopDoesNotWaitForCancelledHttpRead) {
  const std::string sse =
      "data: {\"choices\":[{\"delta\":{\"content\":\"OK\"},\"finish_reason\":\"stop\"}]}\n\n"
      "data: [DONE]\n\n";
  LoopbackHttpServer delayed(200, "text/event-stream", sse, 1500);
  LoopbackHttpServer immediate(200, "text/event-stream", sse);
  CHECK(delayed.port() != 0);
  CHECK(immediate.port() != 0);
  ai::Service service;
  std::string error;
  CHECK(service.Load(MakeDataDir("ai-http-resend-after-stop"), &error));
  service.Config().mutable_config().connections.push_back(MakeConnection(delayed.port()));
  ai::Connection next_connection = MakeConnection(immediate.port());
  next_connection.id = "loopback-next";
  next_connection.name = "loopback-next";
  service.Config().mutable_config().connections.push_back(next_connection);
  const std::string first = service.NewConversation("loopback");
  CHECK(service.Send(first, "first", &error));
  CHECK(service.StopConversation(first));

  const std::string next = service.NewConversation("loopback-next");
  const auto started = std::chrono::steady_clock::now();
  CHECK(service.Send(next, "second", &error));
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - started).count();
  CHECK(elapsed < 500);
  CHECK(WaitForTerminal(&service, 8000));
  CHECK(service.state().status == ai::ChatStatus::kCompleted);
  const ai::Conversation* conversation = service.FindConversation(next);
  CHECK(conversation != nullptr);
  if (conversation && !conversation->messages.empty()) {
    CHECK(conversation->messages.back().content.find("OK") != std::string::npos);
  }
}

TEST_CASE(AiServiceShutdownDoesNotWaitForCancelledHttpRead) {
  LoopbackHttpServer delayed(200, "text/event-stream",
                            "data: [DONE]\n\n", 1500);
  CHECK(delayed.port() != 0);
  const auto started = std::chrono::steady_clock::now();
  {
    ai::Service service;
    std::string error;
    CHECK(service.Load(MakeDataDir("ai-http-shutdown-cancel"), &error));
    service.Config().mutable_config().connections.push_back(MakeConnection(delayed.port()));
    const std::string conversation = service.NewConversation("loopback");
    CHECK(service.Send(conversation, "hello", &error));
  }
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - started).count();
  CHECK(elapsed < 500);
}

TEST_CASE(AiResponseProbeIsSeparateFromModelDiscovery) {
  const std::string sse =
      "data: {\"choices\":[{\"delta\":{\"content\":\"OK\"},\"finish_reason\":\"stop\"}]}\n\n"
      "data: [DONE]\n\n";
  LoopbackHttpServer server(200, "text/event-stream", sse);
  CHECK(server.port() != 0);
  ai::Service service;
  std::string error;
  CHECK(service.Load(MakeDataDir("ai-http-response-probe"), &error));
  service.Config().mutable_config().connections.push_back(MakeConnection(server.port()));
  CHECK(service.StartProbe("loopback", &error, ai::ProbeState::Kind::kResponse));
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(8000);
  while (service.probe().running && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  const ai::ProbeState probe = service.probe();
  CHECK(!probe.running);
  CHECK(probe.ok);
  CHECK(probe.kind == ai::ProbeState::Kind::kResponse);
  CHECK(probe.message.find("真实响应") != std::string::npos);
  CHECK(probe.duration_ms >= 0);
}

TEST_CASE(AiStreamingAcceptsTruncatedSseWithoutCrash) {
  const std::string sse =
      "data: {\"choices\":[{\"delta\":{\"content\":\"A\"}}]}\n\n";
  LoopbackHttpServer server(200, "text/event-stream", sse);
  CHECK(server.port() != 0);
  ai::Service service;
  std::string error;
  CHECK(service.Load(MakeDataDir("ai-http-sse"), &error));
  service.Config().mutable_config().connections.push_back(MakeConnection(server.port()));
  const std::string conversation = service.NewConversation("loopback");
  CHECK(service.Send(conversation, "hello", &error));
  CHECK(WaitForTerminal(&service, 8000));
  const ai::Conversation* result = service.FindConversation(conversation);
  CHECK(result != nullptr);
  bool has_a = false;
  if (result) {
    for (const ai::Message& message : result->messages) {
      if (message.role == "assistant" && message.content.find('A') != std::string::npos) {
        has_a = true;
      }
    }
  }
  CHECK(has_a);
  CHECK(service.state().status != ai::ChatStatus::kConnecting);
}

TEST_CASE(AiHistoryMovesSurviveRestartAndRejectStaleActions) {
  const auto dir = MakeDataDir("ai-recently-deleted");
  std::string error;
  using Action = ai::Service::HistoryAction;
  ai::Service original;
  CHECK(original.Load(dir, &error));
  const auto id = original.NewConversation("offline");
  original.AppendAssistantForTest(id, "saved");
  CHECK(original.UpdateHistory(id, Action::Delete, &error));
  CHECK(!original.FindConversation(id));
  CHECK(!original.UpdateHistory(id, Action::Delete, &error));
  ai::Service reopened;
  CHECK(reopened.Load(dir, &error));
  CHECK_EQ(reopened.deleted().size(), size_t{1});
  CHECK(reopened.UpdateHistory(id, Action::Restore, &error));
  CHECK_EQ(reopened.FindConversation(id)->messages.front().content, std::string("saved"));
  CHECK(reopened.UpdateHistory(id, Action::Delete, &error));
  CHECK(reopened.UpdateHistory(id, Action::Purge, &error));
  CHECK(reopened.deleted().empty());
}

TEST_CASE(ChatMarkdownEscapesRtfAndPreservesUnicode) {
  const auto rtf = dw::app::MarkdownRtf("# Hello\n**bold** 你\n{\\object fake}", RGB(1,2,3));
  CHECK(rtf.find("**") == std::string::npos);
  CHECK(rtf.find("\\u20320?") != std::string::npos);
  CHECK(rtf.find("\\{\\\\object fake\\}") != std::string::npos);
}

TEST_CASE(AiHistoryRollsBackFailedMove) {
  const auto dir = MakeDataDir("history-write-failure");
  ai::Service service;
  std::string error;
  CHECK(service.Load(dir, &error));
  const auto id = service.NewConversation("offline");
  const auto file = dir / "ai-history.json";
  std::filesystem::rename(file, dir / "saved.json");
  std::filesystem::create_directory(file);
  CHECK(!service.UpdateHistory(id, ai::Service::HistoryAction::Delete, &error));
  CHECK(!error.empty());
  CHECK(service.FindConversation(id) != nullptr);
  CHECK(service.deleted().empty());
}
