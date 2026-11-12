// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file test_client_answer_ownership.cc
 * @brief Over HTTP, only the client asked can answer a server's question
 *
 * A server that asks a client to sample a model, in the middle of one of
 * that client's tool calls, gets the answer back as a separate POST. The
 * answer used to be matched to the question by its JSON-RPC id alone, in a
 * table shared by every session, so another client could post an answer
 * carrying that id on its own session and choose the tool's result, and two
 * sessions asked under the same id had their answers swapped.
 *
 * These tests drive a real Streamable HTTP server with sessions, whose tool
 * asks every caller under the same id, as the SDK's interop server does.
 */

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "mcp/json/json_bridge.h"
#include "mcp/json/json_serialization.h"
#include "mcp/server/mcp_server.h"

namespace mcp {
namespace {

using namespace std::chrono_literals;

uint16_t pickPort() {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
  socklen_t len = sizeof(addr);
  ::getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
  ::close(fd);
  return ntohs(addr.sin_port);
}

int connectTo(uint16_t port) {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(port);
  if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    ::close(fd);
    return -1;
  }
  timeval tv{10, 0};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  return fd;
}

bool waitForListener(uint16_t port) {
  for (int i = 0; i < 500; ++i) {
    int fd = connectTo(port);
    if (fd >= 0) {
      ::close(fd);
      return true;
    }
    std::this_thread::sleep_for(10ms);
  }
  return false;
}

void sendAll(int fd, const std::string& data) {
  size_t sent = 0;
  while (sent < data.size()) {
    ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, 0);
    if (n <= 0) {
      return;
    }
    sent += static_cast<size_t>(n);
  }
}

std::string post(const std::string& body, const std::string& session) {
  std::string request =
      "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\n"
      "Content-Type: application/json\r\n"
      "Accept: application/json, text/event-stream\r\n"
      "MCP-Protocol-Version: 2025-11-25\r\n";
  if (!session.empty()) {
    request += "Mcp-Session-Id: " + session + "\r\n";
  }
  request += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
  return request + body;
}

std::string lower(std::string text) {
  for (auto& c : text) {
    c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
  }
  return text;
}

// Whether `response` holds a whole HTTP response with a Content-Length.
bool complete(const std::string& response) {
  const auto end = response.find("\r\n\r\n");
  if (end == std::string::npos) {
    return false;
  }
  const std::string headers = lower(response.substr(0, end));
  const auto field = headers.find("content-length:");
  if (field == std::string::npos) {
    return false;
  }
  return response.size() - (end + 4) >= std::stoul(headers.substr(field + 15));
}

// One POST whose response is short: read until it is whole or closed.
std::string exchange(uint16_t port,
                     const std::string& body,
                     const std::string& session) {
  int fd = connectTo(port);
  if (fd < 0) {
    return "";
  }
  sendAll(fd, post(body, session));
  std::string response;
  char buf[4096];
  for (;;) {
    ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
    if (n <= 0) {
      break;
    }
    response.append(buf, static_cast<size_t>(n));
    if (complete(response)) {
      break;
    }
  }
  ::close(fd);
  return response;
}

std::string headerOf(const std::string& response, const std::string& name) {
  const auto end = response.find("\r\n\r\n");
  const std::string headers = response.substr(0, end);
  const auto at = lower(headers).find("\r\n" + lower(name) + ":");
  if (at == std::string::npos) {
    return "";
  }
  const auto start = at + 2 + name.size() + 1;
  const auto stop = headers.find("\r\n", start);
  std::string value = headers.substr(start, stop - start);
  value.erase(0, value.find_first_not_of(' '));
  return value;
}

/** A client with a session of its own. */
std::string openSession(uint16_t port, const std::string& name) {
  const std::string reply = exchange(
      port,
      R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{)"
      R"("protocolVersion":"2025-11-25","capabilities":{"sampling":{}},)"
      R"("clientInfo":{"name":")" +
          name + R"(","version":"1"}}})",
      "");
  const std::string session = headerOf(reply, "Mcp-Session-Id");
  if (!session.empty()) {
    exchange(port, R"({"jsonrpc":"2.0","method":"notifications/initialized"})",
             session);
  }
  return session;
}

/** A client's answer to the server's question `id`, saying `text`. */
std::string answer(const std::string& id, const std::string& text) {
  return R"({"jsonrpc":"2.0","id":")" + id +
         R"(","result":{"role":"assistant","content":{"type":"text","text":")" +
         text + R"("},"model":"test"}})";
}

/**
 * A tools/call held open on its own connection: the server's question
 * arrives on its stream, then the result.
 */
class ToolCall {
 public:
  ToolCall(uint16_t port, const std::string& session) {
    fd_ = connectTo(port);
    if (fd_ < 0) {
      return;
    }
    sendAll(fd_, post(R"({"jsonrpc":"2.0","id":2,"method":"tools/call",)"
                      R"("params":{"name":"sample","arguments":{}}})",
                      session));
    reader_ = std::thread([this]() { read(); });
  }

  ~ToolCall() {
    if (fd_ >= 0) {
      ::shutdown(fd_, SHUT_RDWR);
    }
    if (reader_.joinable()) {
      reader_.join();
    }
    if (fd_ >= 0) {
      ::close(fd_);
    }
  }

  /** Whether the server asked this client its question. */
  bool asked(std::chrono::milliseconds within = 5s) {
    std::unique_lock<std::mutex> lock(mutex_);
    return changed_.wait_for(lock, within, [this]() {
      return received_.find("sampling/createMessage") != std::string::npos;
    });
  }

  /** The tool's result, or empty when none came within the time. */
  std::string result(std::chrono::milliseconds within = 5s) {
    std::unique_lock<std::mutex> lock(mutex_);
    changed_.wait_for(lock, within, [this]() {
      return received_.find("\"id\":2") != std::string::npos || done_;
    });
    const auto at = received_.find("\"id\":2");
    return at == std::string::npos ? "" : received_.substr(at);
  }

 private:
  void read() {
    char buf[4096];
    for (;;) {
      ssize_t n = ::recv(fd_, buf, sizeof(buf), 0);
      std::lock_guard<std::mutex> lock(mutex_);
      if (n <= 0) {
        done_ = true;
        changed_.notify_all();
        return;
      }
      received_.append(buf, static_cast<size_t>(n));
      changed_.notify_all();
    }
  }

  int fd_{-1};
  std::thread reader_;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::string received_;
  bool done_{false};
};

class ClientAnswerOwnershipTest : public ::testing::Test {
 protected:
  void SetUp() override {
    port_ = pickPort();
    server::McpServerConfig config;
    config.server_name = "answer-ownership-test-server";
    config.server_version = "0.0.1";
    config.supported_transports = {TransportType::HttpSse};
    config.num_workers = 1;
    config.streamable_http.mcp_path = "/mcp";
    config.streamable_http.enable_sessions = true;
    config.capabilities.tools = mcp::make_optional(true);
    server_ = server::createMcpServer(config);
    ASSERT_NE(server_, nullptr);

    // Every caller is asked under the same id, as the interop server does:
    // its question counter starts again for each session.
    server::McpServer* server = server_.get();
    server_->registerAsyncRequestHandler(
        "tools/call",
        [server](const jsonrpc::Request& request, server::SessionContext&,
                 const ResponseStreamPtr& reply) {
          jsonrpc::Request question;
          question.jsonrpc = "2.0";
          question.id = RequestId(std::string("ask-1"));
          question.method = "sampling/createMessage";
          const RequestId call_id = request.id;
          auto asked = server->askClient(
              reply, question,
              [reply, call_id](const jsonrpc::Response& said) {
                CallToolResult result;
                result.content.push_back(ExtendedContentBlock(
                    TextContent(json::to_json(said).toString())));
                reply->sendResponse(jsonrpc::Response::success(
                    call_id, jsonrpc::ResponseResult(json::to_json(result))));
              },
              10s);
          if (holds_alternative<Error>(asked)) {
            reply->sendResponse(
                jsonrpc::Response::make_error(call_id, get<Error>(asked)));
          }
        },
        StreamingMode::Required);

    auto listened =
        server_->listen("http://127.0.0.1:" + std::to_string(port_));
    ASSERT_TRUE(holds_alternative<std::nullptr_t>(listened));
    server_thread_ = std::thread([this]() { server_->run(); });
    ASSERT_TRUE(waitForListener(port_));

    alice_ = openSession(port_, "alice");
    bob_ = openSession(port_, "bob");
    ASSERT_FALSE(alice_.empty()) << "alice was given no session";
    ASSERT_FALSE(bob_.empty()) << "bob was given no session";
    ASSERT_NE(alice_, bob_);
  }

  void TearDown() override {
    if (server_) {
      server_->shutdown();
    }
    if (server_thread_.joinable()) {
      server_thread_.join();
    }
    server_.reset();
  }

  uint16_t port_ = 0;
  std::unique_ptr<server::McpServer> server_;
  std::thread server_thread_;
  std::string alice_;
  std::string bob_;
};

// Bob posts, on his own session, an answer with the id of the question alice
// was asked. Alice's tool must not finish with his text, and her own answer
// must still be the one it finishes with.
TEST_F(ClientAnswerOwnershipTest, AnotherSessionCannotAnswerTheQuestion) {
  ToolCall alice_call(port_, alice_);
  ASSERT_TRUE(alice_call.asked()) << "the server never asked alice";

  exchange(port_, answer("ask-1", "injected-by-bob"), bob_);
  const std::string early = alice_call.result(500ms);
  EXPECT_EQ(early.find("injected-by-bob"), std::string::npos)
      << "bob's answer completed alice's tool call: " << early;

  exchange(port_, answer("ask-1", "alice-answer"), alice_);
  const std::string result = alice_call.result();
  EXPECT_NE(result.find("alice-answer"), std::string::npos)
      << "alice's own answer did not complete her call: " << result;
  EXPECT_EQ(result.find("injected-by-bob"), std::string::npos) << result;
}

// Alice and bob both have a question open under the same id. Alice's answer
// must complete alice's call, not bob's.
TEST_F(ClientAnswerOwnershipTest, TheSameIdInTwoSessionsKeepsItsAnswers) {
  ToolCall alice_call(port_, alice_);
  ASSERT_TRUE(alice_call.asked()) << "the server never asked alice";
  ToolCall bob_call(port_, bob_);
  ASSERT_TRUE(bob_call.asked()) << "the server never asked bob";

  exchange(port_, answer("ask-1", "alice-private-answer"), alice_);
  const std::string alice_result = alice_call.result();
  EXPECT_NE(alice_result.find("alice-private-answer"), std::string::npos)
      << "alice's answer did not complete her own call: " << alice_result;
  EXPECT_EQ(bob_call.result(500ms).find("alice-private-answer"),
            std::string::npos)
      << "bob was handed alice's answer";

  exchange(port_, answer("ask-1", "bob-answer"), bob_);
  EXPECT_NE(bob_call.result().find("bob-answer"), std::string::npos)
      << "bob's own answer did not complete his call";
}

}  // namespace
}  // namespace mcp
