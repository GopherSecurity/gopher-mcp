// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

#include "mcp/filter/sse_session_registry.h"

#include <algorithm>
#include <cassert>

#include "mcp/buffer.h"
#include "mcp/logging/log_macros.h"

namespace mcp {
namespace filter {

SseSessionRegistry::SseSessionRegistry(event::Dispatcher& dispatcher)
    : dispatcher_(dispatcher) {}

std::string SseSessionRegistry::registerSession(
    network::Connection* connection) {
  assert(dispatcher_.isThreadSafe() &&
         "SseSessionRegistry::registerSession off-dispatcher-thread");
  std::string session_id = "client_" + std::to_string(next_id_++);
  sessions_[session_id] = SessionEntry{connection, nullptr};
  GOPHER_LOG_INFO("SSE session registered: {} (total={})", session_id,
                  sessions_.size());
  return session_id;
}

std::string SseSessionRegistry::registerSession(network::Connection* connection,
                                                StreamWriter writer) {
  assert(dispatcher_.isThreadSafe() &&
         "SseSessionRegistry::registerSession off-dispatcher-thread");
  std::string session_id = "client_" + std::to_string(next_id_++);
  sessions_[session_id] = SessionEntry{connection, std::move(writer)};
  GOPHER_LOG_INFO("SSE session registered: {} (total={})", session_id,
                  sessions_.size());
  return session_id;
}

void SseSessionRegistry::removeSession(const std::string& session_id) {
  assert(dispatcher_.isThreadSafe() &&
         "SseSessionRegistry::removeSession off-dispatcher-thread");
  auto it = sessions_.find(session_id);
  if (it != sessions_.end()) {
    // The caller's id may live in the entry's own key.
    const std::string closed_id = it->first;
    const SessionEntry closed = std::move(it->second);
    sessions_.erase(it);
    GOPHER_LOG_INFO("SSE session removed: {} (total={})", closed_id,
                    sessions_.size());
    notifyClosed(closed_id, closed);
  }
}

void SseSessionRegistry::notifyClosed(const std::string& session_id,
                                      const SessionEntry& entry) {
  // The entry is already gone, so an observer cannot route a message into
  // the half-closed stream by calling back into us.
  for (const auto& watcher : entry.watchers) {
    if (auto observers = watcher.lock()) {
      // Taken first: an observer may drop or add to the list it is in.
      const CloseObservers pending = std::move(*observers);
      observers->clear();
      for (const auto& observer : pending) {
        observer();
      }
    }
  }
  if (session_closed_callback_) {
    session_closed_callback_(session_id);
  }
}

bool SseSessionRegistry::watchSession(
    const std::string& session_id,
    const std::shared_ptr<CloseObservers>& observers) {
  assert(dispatcher_.isThreadSafe() &&
         "SseSessionRegistry::watchSession off-dispatcher-thread");
  auto it = sessions_.find(session_id);
  if (it == sessions_.end()) {
    return false;
  }
  // A stream can carry many requests; forget the ones already over.
  auto& watchers = it->second.watchers;
  watchers.erase(std::remove_if(watchers.begin(), watchers.end(),
                                [](const std::weak_ptr<CloseObservers>& held) {
                                  return held.expired();
                                }),
                 watchers.end());
  watchers.push_back(observers);
  return true;
}

void SseSessionRegistry::removeConnection(network::Connection* connection) {
  assert(dispatcher_.isThreadSafe() &&
         "SseSessionRegistry::removeConnection off-dispatcher-thread");
  if (!connection) {
    return;
  }
  // All taken out before anyone is told, since an observer may call back in.
  std::vector<std::pair<std::string, SessionEntry>> closed;
  for (auto it = sessions_.begin(); it != sessions_.end();) {
    if (it->second.connection == connection) {
      closed.emplace_back(it->first, std::move(it->second));
      it = sessions_.erase(it);
    } else {
      ++it;
    }
  }
  for (const auto& entry : closed) {
    GOPHER_LOG_INFO("SSE session removed on connection close: {} (total={})",
                    entry.first, sessions_.size());
    notifyClosed(entry.first, entry.second);
  }
}

bool SseSessionRegistry::sendResponse(
    const std::string& session_id,
    const std::string& json_data,
    const network::Connection* writing_connection) {
  assert(dispatcher_.isThreadSafe() &&
         "SseSessionRegistry::sendResponse off-dispatcher-thread");
  auto it = sessions_.find(session_id);
  if (it == sessions_.end()) {
    GOPHER_LOG_WARN("SSE session not found for response routing: {}",
                    session_id);
    return false;
  }
  if (writing_connection != nullptr &&
      it->second.connection == writing_connection) {
    // Re-entering write() on the connection we are already writing would
    // clobber the buffer that write is holding.
    GOPHER_LOG_WARN(
        "SSE response not routed: session {} streams over the connection "
        "currently being written",
        session_id);
    return false;
  }
  if (it->second.writer) {
    const bool written = it->second.writer(json_data);
    if (!written) {
      GOPHER_LOG_WARN("SSE session writer rejected response routing: {}",
                      session_id);
    }
    return written;
  }
  if (!it->second.connection) {
    GOPHER_LOG_WARN("SSE session has no response route: {}", session_id);
    return false;
  }
  OwnedBuffer buffer;
  buffer.add(json_data.c_str(), json_data.length());
  it->second.connection->write(buffer, /*end_stream=*/false);
  GOPHER_LOG_DEBUG("SSE response routed to session {} ({} bytes)", session_id,
                   json_data.size());
  return true;
}

size_t SseSessionRegistry::sessionCount() const {
  assert(dispatcher_.isThreadSafe() &&
         "SseSessionRegistry::sessionCount off-dispatcher-thread");
  return sessions_.size();
}

bool SseSessionRegistry::hasSession(const std::string& session_id) const {
  assert(dispatcher_.isThreadSafe() &&
         "SseSessionRegistry::hasSession off-dispatcher-thread");
  return sessions_.find(session_id) != sessions_.end();
}

}  // namespace filter
}  // namespace mcp
