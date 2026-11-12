// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file test_request_record_lifetime.cc
 * @brief Every request the server accounts for as in flight leaves again
 *
 * The server keeps a record of each request it is handling, for
 * cancellation and progress, and forgets it when the request is answered.
 * Two ordinary events used to leave the record behind for good, so a client
 * could grow the table without bound:
 *
 *  - a 2026-07-28 client closing a subscriptions/listen stream, which is
 *    how such a client ends a subscription: the subscription went, but the
 *    request, never answered, stayed;
 *  - a prompt handler throwing: the exception skipped both the answer and
 *    the forgetting, and the client got an error it could not match to its
 *    request.
 */

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "mcp/json/json_bridge.h"
#include "mcp/json/json_serialization.h"
#include "mcp/message_dispatch_context.h"
#include "mcp/protocol/modern_era.h"
#include "mcp/server/mcp_server.h"
#include "mcp/types.h"

namespace mcp {
namespace server {
namespace {

using json::JsonValue;

class RecordTestServer : public McpServer {
 public:
  explicit RecordTestServer(const McpServerConfig& config)
      : McpServer(config) {}
  using McpServer::onRequestWithContext;
  using McpServer::requestsInFlight;
};

/** A stream the client can walk away from. */
class LeavingStream : public ResponseStream {
 public:
  VoidResult sendNotification(const jsonrpc::Notification&) override {
    ++notified;
    return makeVoidSuccess();
  }
  VoidResult sendResponse(const jsonrpc::Response& response) override {
    answered.push_back(response);
    return makeVoidSuccess();
  }
  bool alive() const override { return !gone; }
  bool onCancelled(std::function<void()> observer) override {
    observers.push_back(std::move(observer));
    return true;
  }
  /** The client closes the stream, which in 2026-07-28 cancels. */
  void leave() {
    gone = true;
    auto told = std::move(observers);
    for (auto& observer : told) {
      observer();
    }
  }

  int notified{0};
  std::vector<jsonrpc::Response> answered;
  std::vector<std::function<void()>> observers;
  bool gone{false};
};

class ClientContext : public NullMessageDispatchContext {
 public:
  VoidResult sendResponse(const jsonrpc::Response& response) override {
    captured = mcp::make_optional(response);
    return makeVoidSuccess();
  }
  ResponseStreamPtr beginResponseStream() override { return stream; }
  optional<jsonrpc::Response> captured;
  std::shared_ptr<LeavingStream> stream = std::make_shared<LeavingStream>();
};

McpServerConfig testConfig() {
  McpServerConfig config;
  config.server_name = "record-lifetime-test";
  config.server_version = "1.0.0";
  config.send_server_info = false;
  config.capabilities.tools = mcp::make_optional(true);
  config.capabilities.prompts = mcp::make_optional(true);
  return config;
}

jsonrpc::Request requestFor(const std::string& method,
                            JsonValue params,
                            int64_t id,
                            bool modern) {
  if (modern) {
    JsonValue meta = JsonValue::object();
    meta.set(protocol::modern::kMetaProtocolVersion, JsonValue("2026-07-28"));
    meta.set(protocol::modern::kMetaClientCapabilities, JsonValue::object());
    JsonValue info = JsonValue::object();
    info.set("name", JsonValue("test-client"));
    info.set("version", JsonValue("1.0.0"));
    meta.set(protocol::modern::kMetaClientInfo, info);
    params.set("_meta", meta);
  }
  jsonrpc::Request request;
  request.jsonrpc = "2.0";
  request.id = make_request_id(id);
  request.method = method;
  request.params_json = mcp::make_optional(params);
  request.params = mcp::make_optional(json::jsonToMetadata(params));
  return request;
}

jsonrpc::Request listen(int64_t id) {
  JsonValue notifications = JsonValue::object();
  notifications.set("toolsListChanged", JsonValue(true));
  JsonValue params = JsonValue::object();
  params.set("notifications", notifications);
  return requestFor("subscriptions/listen", params, id, true);
}

// --- a subscription its client closes ---------------------------------------

TEST(RequestRecordLifetime, AClosedListenStreamLeavesNoRecord) {
  RecordTestServer server(testConfig());
  ASSERT_EQ(server.requestsInFlight(), 0u);

  ClientContext client;
  server.onRequestWithContext(listen(1), client);
  ASSERT_GT(client.stream->notified, 0)
      << "the subscription was never acknowledged";
  EXPECT_EQ(server.requestsInFlight(), 1u)
      << "an open subscription is a request in flight";

  client.stream->leave();
  EXPECT_EQ(server.requestsInFlight(), 0u)
      << "the closed subscription's request stayed in flight";
  EXPECT_TRUE(client.stream->answered.empty())
      << "something was written to a stream the client had closed";
}

TEST(RequestRecordLifetime, ManyClosedListenStreamsLeaveNoRecords) {
  RecordTestServer server(testConfig());
  for (int64_t id = 1; id <= 50; ++id) {
    ClientContext client;
    server.onRequestWithContext(listen(id), client);
    client.stream->leave();
  }
  EXPECT_EQ(server.requestsInFlight(), 0u);
}

// Any request answered later whose handler never answers, once cancelled,
// is over.
TEST(RequestRecordLifetime, ACancelledUnansweredRequestLeavesNoRecord) {
  RecordTestServer server(testConfig());
  ResponseStreamPtr kept;
  server.registerAsyncRequestHandler(
      "example/never",
      [&kept](const jsonrpc::Request&, SessionContext&,
              const ResponseStreamPtr& answer) { kept = answer; },
      StreamingMode::Required);

  ClientContext client;
  server.onRequestWithContext(
      requestFor("example/never", JsonValue::object(), 7, true), client);
  ASSERT_NE(kept, nullptr);
  EXPECT_EQ(server.requestsInFlight(), 1u);

  client.stream->leave();
  EXPECT_EQ(server.requestsInFlight(), 0u);

  // A handler answering after all is not answered twice or counted twice.
  kept->sendResponse(jsonrpc::Response::success(
      make_request_id(7), jsonrpc::ResponseResult(JsonValue::object())));
  EXPECT_TRUE(client.stream->answered.empty())
      << "the answer to a cancelled request was sent";
  EXPECT_EQ(server.requestsInFlight(), 0u);
}

// A request still being worked on is still in flight: only its end, by an
// answer or a cancellation, lets it go.
TEST(RequestRecordLifetime, AnOpenRequestStaysInFlightUntilAnswered) {
  RecordTestServer server(testConfig());
  ResponseStreamPtr kept;
  server.registerAsyncRequestHandler(
      "example/later",
      [&kept](const jsonrpc::Request&, SessionContext&,
              const ResponseStreamPtr& answer) { kept = answer; },
      StreamingMode::Required);

  ClientContext client;
  server.onRequestWithContext(
      requestFor("example/later", JsonValue::object(), 8, true), client);
  ASSERT_NE(kept, nullptr);
  EXPECT_EQ(server.requestsInFlight(), 1u);

  kept->sendResponse(jsonrpc::Response::success(
      make_request_id(8), jsonrpc::ResponseResult(JsonValue::object())));
  EXPECT_EQ(server.requestsInFlight(), 0u);
  EXPECT_EQ(client.stream->answered.size(), 1u);
}

// --- a handler that throws --------------------------------------------------

jsonrpc::Request getPrompt(const std::string& name, int64_t id) {
  JsonValue params = JsonValue::object();
  params.set("name", JsonValue(name));
  return requestFor("prompts/get", params, id, false);
}

TEST(RequestRecordLifetime, AThrowingPromptIsAnsweredAndLeavesNoRecord) {
  RecordTestServer server(testConfig());
  server.registerPrompt(
      Prompt("failing_prompt"),
      [](const std::string&, const optional<Metadata>&,
         SessionContext&) -> GetPromptResult {
        throw std::runtime_error("failing_prompt failed on purpose");
      });

  for (int64_t id = 100; id < 150; ++id) {
    ClientContext client;
    ASSERT_NO_THROW(
        server.onRequestWithContext(getPrompt("failing_prompt", id), client))
        << "the handler's exception escaped the server";
    ASSERT_TRUE(client.captured.has_value()) << "the request went unanswered";
    const jsonrpc::Response& answer = client.captured.value();
    ASSERT_TRUE(answer.error.has_value());
    EXPECT_EQ(answer.error->code, jsonrpc::INTERNAL_ERROR);
    EXPECT_EQ(answer.error->message, "Internal error")
        << "the handler's exception text reached the client";
    ASSERT_TRUE(holds_alternative<int64_t>(answer.id))
        << "the error does not say which request it answers";
    EXPECT_EQ(get<int64_t>(answer.id), id);
  }
  EXPECT_EQ(server.requestsInFlight(), 0u)
      << "throwing prompt calls stayed in flight";
}

TEST(RequestRecordLifetime, AHandlerThrowingAnythingLeavesNoRecord) {
  RecordTestServer server(testConfig());
  server.registerRequestHandler(
      "example/throws",
      [](const jsonrpc::Request&, SessionContext&) -> jsonrpc::Response {
        throw 42;
      });
  server.registerAsyncRequestHandler(
      "example/throws-later",
      [](const jsonrpc::Request&, SessionContext&, const ResponseStreamPtr&) {
        throw 42;
      },
      StreamingMode::Required);

  ClientContext plain;
  ASSERT_NO_THROW(server.onRequestWithContext(
      requestFor("example/throws", JsonValue::object(), 1, false), plain));
  ASSERT_TRUE(plain.captured.has_value());
  EXPECT_TRUE(plain.captured->error.has_value());

  ClientContext later;
  ASSERT_NO_THROW(server.onRequestWithContext(
      requestFor("example/throws-later", JsonValue::object(), 2, true), later));
  ASSERT_EQ(later.stream->answered.size(), 1u);
  EXPECT_TRUE(later.stream->answered[0].error.has_value());

  EXPECT_EQ(server.requestsInFlight(), 0u);
}

}  // namespace
}  // namespace server
}  // namespace mcp
