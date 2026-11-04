// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file test_dispatcher_teardown.cc
 * @brief A dispatcher frees every libevent event it owns before its base
 *
 * Freeing an event calls event_del, which reads the event's base. If the
 * dispatcher frees its base first and an event it owns afterwards, that read
 * lands in freed memory. A sanitizer only sees it when libevent itself is
 * instrumented, so these tests route libevent's allocations through hooks
 * instead: they note when the dispatcher's base is freed and count every
 * libevent free that follows it while the dispatcher is being destroyed.
 */

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <thread>

#include <event2/event.h>
#include <gtest/gtest.h>

#include "mcp/event/event_loop.h"
#include "mcp/event/libevent_dispatcher.h"

namespace mcp {
namespace event {
namespace {

using namespace std::chrono_literals;

std::atomic<void*> g_watched_base{nullptr};
std::atomic<bool> g_base_freed{false};
std::atomic<int> g_frees_after_base{0};

void* hookMalloc(size_t size) { return std::malloc(size); }

void* hookRealloc(void* ptr, size_t size) { return std::realloc(ptr, size); }

void hookFree(void* ptr) {
  void* base = g_watched_base.load();
  if (base != nullptr) {
    if (ptr == base) {
      g_base_freed = true;
    } else if (g_base_freed) {
      ++g_frees_after_base;
    }
  }
  std::free(ptr);
}

class DispatcherTeardownTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // The hooks wrap the system allocator, so blocks libevent allocated
    // before they were installed are still released correctly through them.
    event_set_mem_functions(hookMalloc, hookRealloc, hookFree);
    g_watched_base = nullptr;
    g_base_freed = false;
    g_frees_after_base = 0;
    dispatcher_ =
        createLibeventDispatcherFactory()->createDispatcher("teardown");
  }

  void TearDown() override {
    if (loop_thread_.joinable()) {
      dispatcher_->exit();
      loop_thread_.join();
    }
    dispatcher_.reset();
    g_watched_base = nullptr;
  }

  void runLoop() {
    loop_thread_ = std::thread([this]() { dispatcher_->run(RunType::Block); });
    std::this_thread::sleep_for(20ms);
  }

  void stopLoop() {
    dispatcher_->exit();
    loop_thread_.join();
  }

  // Destroy the dispatcher, returning how many libevent frees came after its
  // base was freed.
  int destroyAndCountLateFrees() {
    auto* libevent = dynamic_cast<LibeventDispatcher*>(dispatcher_.get());
    EXPECT_NE(libevent, nullptr);
    g_watched_base = libevent ? libevent->base() : nullptr;
    dispatcher_.reset();
    EXPECT_TRUE(g_base_freed) << "the dispatcher never freed its base";
    g_watched_base = nullptr;
    return g_frees_after_base.load();
  }

  std::unique_ptr<Dispatcher> dispatcher_;
  std::thread loop_thread_;
};

struct Deletable : public DeferredDeletable {};

class QuietWatchdog : public WatchDog {
 public:
  void touch() override {}
  std::thread::id threadId() const override { return {}; }
  std::chrono::steady_clock::time_point lastTouchTime() const override {
    return {};
  }
};

TEST_F(DispatcherTeardownTest, NeverRun) {
  EXPECT_EQ(destroyAndCountLateFrees(), 0);
}

TEST_F(DispatcherTeardownTest, RunWithDeferredDelete) {
  runLoop();
  std::atomic<bool> drained{false};
  dispatcher_->post([this, &drained]() {
    dispatcher_->deferredDelete(std::make_unique<Deletable>());
    dispatcher_->post([&drained]() { drained = true; });
  });
  for (int i = 0; i < 200 && !drained; ++i) {
    std::this_thread::sleep_for(5ms);
  }
  ASSERT_TRUE(drained);
  stopLoop();

  EXPECT_EQ(destroyAndCountLateFrees(), 0);
}

// Destroyed from a thread other than the one that ran the loop, so shutdown()
// does not release the watchdog's timer itself.
TEST_F(DispatcherTeardownTest, WatchdogDestroyedOffLoopThread) {
  dispatcher_->registerWatchdog(std::make_shared<QuietWatchdog>(), 10ms);
  runLoop();
  std::this_thread::sleep_for(30ms);
  stopLoop();

  EXPECT_EQ(destroyAndCountLateFrees(), 0);
}

}  // namespace
}  // namespace event
}  // namespace mcp
