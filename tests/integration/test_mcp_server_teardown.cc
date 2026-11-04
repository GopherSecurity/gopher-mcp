// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file test_mcp_server_teardown.cc
 * @brief A server shutting down frees no libevent event after its base
 *
 * Freeing an event calls event_del, which reads the event's base, so an event
 * freed after its base reads freed memory. A sanitizer only sees that when
 * libevent itself is instrumented. These tests route libevent's allocations
 * through hooks instead: they remember which event bases have been freed and,
 * whenever an event is freed, check whether its base is one of them.
 *
 * Each test runs a server the way a program does (run() on one thread,
 * shutdown() from another, then destruction) and requires that no event
 * outlived its base.
 */

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unistd.h>
#include <unordered_map>

#include <arpa/inet.h>
#include <event2/event.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "mcp/server/mcp_server.h"

namespace mcp {
namespace {

using namespace std::chrono_literals;

// --- libevent allocation hooks ----------------------------------------------

std::mutex g_mutex;
std::unordered_map<void*, size_t>* g_sizes = nullptr;  // live hooked blocks
std::set<void*>* g_freed_bases = nullptr;
size_t g_base_size = 0;
size_t g_event_size = 0;
std::atomic<int> g_events_freed_after_base{0};

void noteAllocation(void* ptr, size_t size) {
  if (ptr == nullptr) {
    return;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  (*g_sizes)[ptr] = size;
  g_freed_bases->erase(ptr);  // the address now holds something else
}

void* hookMalloc(size_t size) {
  void* ptr = std::malloc(size);
  noteAllocation(ptr, size);
  return ptr;
}

void* hookRealloc(void* old_ptr, size_t size) {
  if (old_ptr != nullptr) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_sizes->erase(old_ptr);
  }
  void* ptr = std::realloc(old_ptr, size);
  noteAllocation(ptr, size);
  return ptr;
}

void hookFree(void* ptr) {
  if (ptr != nullptr) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_sizes->find(ptr);
    if (it != g_sizes->end()) {
      if (g_event_size != 0 && it->second == g_event_size &&
          g_freed_bases->count(
              event_get_base(static_cast<const struct ::event*>(ptr))) != 0) {
        ++g_events_freed_after_base;
      }
      if (g_base_size != 0 && it->second == g_base_size) {
        g_freed_bases->insert(ptr);
      }
      g_sizes->erase(it);
    }
  }
  std::free(ptr);
}

void noopCallback(evutil_socket_t, short, void*) {}

// Install the hooks and learn the sizes of an event base and an event from a
// throwaway pair.
void installHooks() {
  static std::once_flag once;
  std::call_once(once, []() {
    g_sizes = new std::unordered_map<void*, size_t>();
    g_freed_bases = new std::set<void*>();
    // The hooks wrap the system allocator, so blocks libevent allocated
    // before they were installed are still released correctly through them.
    event_set_mem_functions(hookMalloc, hookRealloc, hookFree);

    ::event_base* base = event_base_new();
    ::event* ev = event_new(base, -1, 0, noopCallback, nullptr);
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_base_size = g_sizes->at(base);
      g_event_size = g_sizes->at(ev);
    }
    event_free(ev);
    event_base_free(base);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_freed_bases->clear();
  });
}

// --- loopback helpers
// ---------------------------------------------------------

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

// Send a request and read until the server has answered something.
void exchange(int fd, const std::string& request) {
  ::send(fd, request.data(), request.size(), 0);
  timeval tv{2, 0};
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  char buf[4096];
  ::recv(fd, buf, sizeof(buf), 0);
}

// --- tests
// --------------------------------------------------------------------

class McpServerTeardownTest : public ::testing::Test {
 protected:
  void SetUp() override {
    installHooks();
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_freed_bases->clear();
    }
    g_events_freed_after_base = 0;

    port_ = pickPort();
    server::McpServerConfig config;
    config.server_name = "teardown-test-server";
    config.server_version = "0.0.1";
    config.supported_transports = {TransportType::HttpSse};
    config.num_workers = 1;
    server_ = server::createMcpServer(config);
    ASSERT_NE(server_, nullptr);
    auto listened =
        server_->listen("http://127.0.0.1:" + std::to_string(port_));
    ASSERT_TRUE(holds_alternative<std::nullptr_t>(listened));

    server_thread_ = std::thread([this]() { server_->run(); });
    ASSERT_TRUE(waitForListener(port_));
  }

  void TearDown() override {
    if (server_thread_.joinable()) {
      server_->shutdown();
      server_thread_.join();
    }
    server_.reset();
  }

  // Stop the server from this thread while run() is on another, as a signal
  // handler's monitor thread does, then destroy it.
  int shutDownAndCountLateFrees() {
    server_->shutdown();
    server_thread_.join();
    server_.reset();
    return g_events_freed_after_base.load();
  }

  uint16_t port_ = 0;
  std::unique_ptr<server::McpServer> server_;
  std::thread server_thread_;
};

TEST_F(McpServerTeardownTest, Idle) {
  EXPECT_EQ(shutDownAndCountLateFrees(), 0);
}

TEST_F(McpServerTeardownTest, AfterHealthRequest) {
  int fd = connectTo(port_);
  ASSERT_GE(fd, 0);
  exchange(fd,
           "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close"
           "\r\n\r\n");
  ::close(fd);
  std::this_thread::sleep_for(50ms);

  EXPECT_EQ(shutDownAndCountLateFrees(), 0);
}

TEST_F(McpServerTeardownTest, WithOpenConnection) {
  int fd = connectTo(port_);
  ASSERT_GE(fd, 0);
  exchange(fd, "GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
  std::this_thread::sleep_for(50ms);

  EXPECT_EQ(shutDownAndCountLateFrees(), 0);
  ::close(fd);
}

}  // namespace
}  // namespace mcp
