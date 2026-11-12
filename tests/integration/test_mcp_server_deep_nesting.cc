// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file test_mcp_server_deep_nesting.cc
 * @brief A deeply nested request is refused and the server keeps serving
 *
 * Serialising a JSON value recurses once per level of nesting. A request
 * nested tens of thousands of levels deep, sent before any session exists,
 * used to exhaust the server's stack and kill the process. It must instead
 * be answered with an error, and the server must go on answering others.
 */

#include <cctype>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <unistd.h>

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "mcp/server/mcp_server.h"

namespace mcp {
namespace {

using namespace std::chrono_literals;

// A port that was free a moment ago. Another process can take it before the
// server binds it, which happens later, in run(); the fixture tries again on
// a new port when that happens.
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

// Whether `response` holds a whole HTTP response: headers and, when they
// give a Content-Length, that many bytes of body.
bool responseComplete(const std::string& response) {
  const auto header_end = response.find("\r\n\r\n");
  if (header_end == std::string::npos) {
    return false;
  }
  std::string headers = response.substr(0, header_end);
  for (auto& c : headers) {
    c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
  }
  const auto field = headers.find("content-length:");
  if (field == std::string::npos) {
    return false;  // read until the server closes
  }
  const size_t length = std::stoul(headers.substr(field + 15));
  return response.size() - (header_end + 4) >= length;
}

// Send one HTTP request on a fresh connection and return what comes back
// before the server closes it or the timeout passes. Empty means no answer.
std::string httpExchange(uint16_t port, const std::string& request) {
  int fd = connectTo(port);
  if (fd < 0) {
    return "";
  }
  size_t sent = 0;
  while (sent < request.size()) {
    ssize_t n = ::send(fd, request.data() + sent, request.size() - sent, 0);
    if (n <= 0) {
      break;
    }
    sent += static_cast<size_t>(n);
  }
  timeval tv{5, 0};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  std::string response;
  char buf[4096];
  for (;;) {
    ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
    if (n <= 0) {
      break;
    }
    response.append(buf, static_cast<size_t>(n));
    if (responseComplete(response)) {
      break;
    }
  }
  ::close(fd);
  return response;
}

std::string postRpc(const std::string& body) {
  return "POST /rpc HTTP/1.1\r\nHost: 127.0.0.1\r\n"
         "Content-Type: application/json\r\n"
         "Accept: application/json, text/event-stream\r\n"
         "Connection: close\r\n"
         "Content-Length: " +
         std::to_string(body.size()) + "\r\n\r\n" + body;
}

class McpServerDeepNestingTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // The port is chosen before the server binds it, so it can be taken in
    // between; start over on a new port rather than fail.
    const int kAttempts = 5;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
      if (startServer()) {
        return;
      }
      stopServer();
    }
    FAIL() << "the server did not come up on any of " << kAttempts
           << " ports";
  }

  // Starts the server on a fresh port; true once it answers there.
  bool startServer() {
    port_ = pickPort();
    server::McpServerConfig config;
    config.server_name = "deep-nesting-test-server";
    config.server_version = "0.0.1";
    config.supported_transports = {TransportType::HttpSse};
    config.num_workers = 1;
    config.http_rpc_path = "/rpc";  // as the example server serves it
    server_ = server::createMcpServer(config);
    if (!server_) {
      return false;
    }
    auto listened =
        server_->listen("http://127.0.0.1:" + std::to_string(port_));
    if (!holds_alternative<std::nullptr_t>(listened)) {
      return false;
    }
    server_thread_ = std::thread([this]() { server_->run(); });
    if (!waitForListener(port_)) {
      return false;
    }
    // Something listening is not necessarily this server: whoever took the
    // port would answer too.
    const std::string health = httpExchange(
        port_,
        "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    return health.find(" 200 ") != std::string::npos;
  }

  void stopServer() {
    if (server_) {
      server_->shutdown();
    }
    if (server_thread_.joinable()) {
      server_thread_.join();
    }
    server_.reset();
  }

  void TearDown() override { stopServer(); }

  uint16_t port_ = 0;
  std::unique_ptr<server::McpServer> server_;
  std::thread server_thread_;
};

// The reported request: tools/call with no session, one argument nested
// 120,000 levels deep (about 240 KB). It is answered with a JSON-RPC error
// and the server then still answers a health check.
TEST_F(McpServerDeepNestingTest, SessionlessDeeplyNestedRequestIsRefused) {
  const int depth = 120000;
  const std::string body =
      R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"echo","arguments":{"x":)" +
      std::string(depth, '[') + std::string(depth, ']') + "}}}";

  const std::string reply = httpExchange(port_, postRpc(body));
  ASSERT_FALSE(reply.empty()) << "the deeply nested request got no answer";
  EXPECT_NE(reply.find("\"error\""), std::string::npos) << reply.substr(0, 400);

  const std::string health = httpExchange(
      port_,
      "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
  EXPECT_NE(health.find(" 200 "), std::string::npos)
      << "the server stopped answering after the nested request: "
      << health.substr(0, 200);
}

}  // namespace
}  // namespace mcp
