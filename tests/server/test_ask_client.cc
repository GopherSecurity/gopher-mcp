// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * Questions this server asks a client while answering it.
 *
 * A server that needs the client to sample a model, or to be asked
 * anything else on the way to a result, sends a request of its own down
 * the stream the answer will arrive on. The client replies on whatever
 * connection it likes, and nothing but the JSON-RPC id connects the reply
 * to the question — so what these tests are about is that the id is
 * registered before the question goes out, that exactly one thing is told
 * the outcome, and that a client which never answers cannot hold the
 * question open forever.
 *
 * The stream is a stand-in rather than a real one: what is under test is
 * the bookkeeping around the question, not the framing of it.
 */

#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "mcp/event/event_loop.h"
#include "mcp/message_dispatch_context.h"
#include "mcp/server/mcp_server.h"
#include "mcp/types.h"

namespace mcp {
namespace server {
namespace {

using namespace std::chrono_literals;

/** A stream that keeps what was written instead of writing it. */
class RecordingStream : public ResponseStream {
 public:
  VoidResult sendNotification(const jsonrpc::Notification&) override {
    return makeVoidSuccess();
  }

  VoidResult sendRequest(const jsonrpc::Request& request) override {
    if (refuse_) {
      return makeVoidError(
          Error(jsonrpc::INTERNAL_ERROR, "nowhere to ask the question"));
    }
    asked.push_back(request);
    return makeVoidSuccess();
  }

  VoidResult sendResponse(const jsonrpc::Response& response) override {
    answered.push_back(response);
    return makeVoidSuccess();
  }

  bool alive() const override { return true; }

  void refuseQuestions() { refuse_ = true; }

  std::vector<jsonrpc::Request> asked;
  std::vector<jsonrpc::Response> answered;

 private:
  bool refuse_{false};
};

/** Widens what a test needs: the inbound answer path and the waiters. */
class AskingServer : public McpServer {
 public:
  explicit AskingServer(const McpServerConfig& config) : McpServer(config) {}
  using McpServer::clientRequests;
  using McpServer::onResponse;
  using McpServer::onResponseWithContext;

  event::Dispatcher* dispatcher() { return main_dispatcher_; }
};

/** Where an answer came from: a session and a caller, and nothing else. */
class FromContext : public MessageDispatchContext {
 public:
  FromContext(std::string session, std::string principal = "")
      : session_(std::move(session)), principal_(std::move(principal)) {}

  network::Connection* originConnection() const override { return nullptr; }
  const std::string& transportSessionId() const override { return session_; }
  const std::string& principal() const override { return principal_; }
  VoidResult sendResponse(const jsonrpc::Response&) override {
    return makeVoidSuccess();
  }

 private:
  std::string session_;
  std::string principal_;
};

/** A stream answering a request made in `session` by `principal`. */
std::shared_ptr<RecordingStream> streamFor(const std::string& session,
                                           const std::string& principal = "") {
  auto stream = std::make_shared<RecordingStream>();
  stream->setRequestSession(session);
  stream->setRequestPrincipal(principal);
  return stream;
}

jsonrpc::Response said(const RequestId& id, const std::string& text) {
  Metadata result;
  result["text"] = MetadataValue(text);
  return jsonrpc::Response::success(id, jsonrpc::ResponseResult(result));
}

std::string textOf(const jsonrpc::Response& response) {
  if (!response.result.has_value() ||
      !holds_alternative<Metadata>(response.result.value())) {
    return "";
  }
  const auto& result = get<Metadata>(response.result.value());
  auto it = result.find("text");
  if (it == result.end() || !holds_alternative<std::string>(it->second)) {
    return "";
  }
  return get<std::string>(it->second);
}

McpServerConfig testConfig() {
  McpServerConfig config;
  config.server_name = "ask-client-test";
  config.server_version = "0.0.1";
  return config;
}

jsonrpc::Request sampling(int64_t id) {
  jsonrpc::Request request;
  request.jsonrpc = "2.0";
  request.id = make_request_id(id);
  request.method = "sampling/createMessage";
  return request;
}

TEST(AskClient, TheAnswerReachesWhoeverAsked) {
  AskingServer server(testConfig());
  auto stream = std::make_shared<RecordingStream>();

  std::vector<jsonrpc::Response> heard;
  auto sent = server.askClient(
      stream, sampling(7),
      [&heard](const jsonrpc::Response& response) {
        heard.push_back(response);
      },
      0ms);
  ASSERT_TRUE(holds_alternative<std::nullptr_t>(sent));

  ASSERT_EQ(stream->asked.size(), 1u) << "the question was never sent";
  EXPECT_EQ(stream->asked[0].method, "sampling/createMessage");
  EXPECT_EQ(server.clientRequests().pending(), 1u);

  // The client answers, on whatever connection it chose.
  auto answer = jsonrpc::Response::success(make_request_id(7),
                                           jsonrpc::ResponseResult(Metadata()));
  server.onResponse(answer);

  ASSERT_EQ(heard.size(), 1u) << "the answer reached nobody";
  EXPECT_TRUE(heard[0].result.has_value());
  EXPECT_EQ(server.clientRequests().pending(), 0u)
      << "an answered question is still being waited for";
}

// An answer to something nobody asked stays unmatched, which is the
// existing behaviour and the reason registering happens first.
TEST(AskClient, AnAnswerToNothingIsCounted) {
  AskingServer server(testConfig());

  server.onResponse(jsonrpc::Response::success(
      make_request_id(99), jsonrpc::ResponseResult(Metadata())));

  EXPECT_EQ(server.getServerStats().responses_unmatched.load(), 1u);
}

TEST(AskClient, AQuestionThatCouldNotBeSentLeavesNobodyWaiting) {
  AskingServer server(testConfig());
  auto stream = std::make_shared<RecordingStream>();
  stream->refuseQuestions();

  bool told = false;
  auto sent = server.askClient(
      stream, sampling(7), [&told](const jsonrpc::Response&) { told = true; },
      0ms);

  ASSERT_FALSE(holds_alternative<std::nullptr_t>(sent))
      << "a question that was not sent was reported as sent";
  EXPECT_FALSE(told) << "the caller was told an outcome for a question that "
                        "never went out";
  EXPECT_EQ(server.clientRequests().pending(), 0u)
      << "a question that never went out is still being waited for";
}

TEST(AskClient, AQuestionNeedsSomewhereToGoAndSomebodyToHearTheAnswer) {
  AskingServer server(testConfig());
  auto stream = std::make_shared<RecordingStream>();

  EXPECT_FALSE(holds_alternative<std::nullptr_t>(server.askClient(
      nullptr, sampling(1), [](const jsonrpc::Response&) {}, 0ms)));
  EXPECT_FALSE(holds_alternative<std::nullptr_t>(
      server.askClient(stream, sampling(2), nullptr, 0ms)));
  EXPECT_EQ(server.clientRequests().pending(), 0u);
}

// A client that takes a question and never answers must not be able to
// hold the request open. The deadline needs a dispatcher to fire on, so
// this one runs a real event loop.
TEST(AskClient, AClientThatNeverAnswersRunsOutOfTime) {
  AskingServer server(testConfig());
  ASSERT_TRUE(server.initialize());
  ASSERT_NE(server.dispatcher(), nullptr);

  std::thread loop(
      [&server]() { server.dispatcher()->run(event::RunType::RunUntilExit); });

  auto stream = std::make_shared<RecordingStream>();
  std::promise<jsonrpc::Response> outcome;
  auto reached = outcome.get_future();

  server.dispatcher()->post([&server, stream, &outcome]() {
    auto sent = server.askClient(
        stream, sampling(11),
        [&outcome](const jsonrpc::Response& response) {
          outcome.set_value(response);
        },
        60ms);
    EXPECT_TRUE(holds_alternative<std::nullptr_t>(sent));
  });

  ASSERT_EQ(reached.wait_for(5s), std::future_status::ready)
      << "the question was never settled";
  const auto response = reached.get();
  ASSERT_TRUE(response.error.has_value())
      << "a question nobody answered was reported as answered";
  EXPECT_NE(response.error->message.find("in time"), std::string::npos)
      << response.error->message;
  EXPECT_EQ(server.getServerStats().client_requests_timed_out.load(), 1u);

  // And an answer arriving afterwards finds nobody, rather than telling
  // the same asker a second time.
  std::promise<void> checked;
  server.dispatcher()->post([&server, &checked]() {
    server.onResponse(jsonrpc::Response::success(
        make_request_id(11), jsonrpc::ResponseResult(Metadata())));
    checked.set_value();
  });
  checked.get_future().wait_for(5s);
  EXPECT_EQ(server.getServerStats().responses_unmatched.load(), 1u);

  server.dispatcher()->exit();
  loop.join();
}

TEST(AskClient, OffThreadSendRequestDeadlineDoesNotNeedDispatcherToRun) {
  AskingServer server(testConfig());
  ASSERT_TRUE(server.initialize());
  ASSERT_NE(server.dispatcher(), nullptr);

  auto future = server.sendRequest("missing-session", sampling(12), 60ms);
  ASSERT_EQ(future.wait_for(5s), std::future_status::ready)
      << "sendRequest future waited on a dispatcher post that never ran";

  jsonrpc::Response response;
  ASSERT_NO_THROW(response = future.get())
      << "sendRequest exposed a broken promise instead of an error response";
  ASSERT_TRUE(response.error.has_value());
  EXPECT_NE(response.error->message.find("in time"), std::string::npos)
      << response.error->message;
}

TEST(AskClient, OffThreadSendRequestDoesNotUseDestroyedServer) {
  auto server = std::make_unique<AskingServer>(testConfig());
  ASSERT_TRUE(server->initialize());
  ASSERT_NE(server->dispatcher(), nullptr);

  auto future = server->sendRequest("missing-session", sampling(13), 5s);
  server.reset();

  ASSERT_EQ(future.wait_for(5s), std::future_status::ready)
      << "sendRequest future was abandoned when the server was destroyed";

  jsonrpc::Response response;
  ASSERT_NO_THROW(response = future.get())
      << "sendRequest exposed a broken promise after server destruction";
  ASSERT_TRUE(response.error.has_value());
  EXPECT_NE(response.error->message.find("stopped"), std::string::npos)
      << response.error->message;
}

// --- an answer belongs to the client asked ---------------------------------

jsonrpc::Request question(const std::string& id) {
  jsonrpc::Request request;
  request.jsonrpc = "2.0";
  request.id = RequestId(id);
  request.method = "sampling/createMessage";
  return request;
}

// The reported injection: bob posts, on his own session, an answer carrying
// the id of the question alice was asked. It must not settle alice's
// question, and alice's own answer must still reach it.
TEST(AskClient, AnotherSessionCannotAnswerTheQuestion) {
  AskingServer server(testConfig());

  std::vector<std::string> alice_heard;
  ASSERT_TRUE(holds_alternative<std::nullptr_t>(server.askClient(
      streamFor("alice-session"), question("ask-1"),
      [&](const jsonrpc::Response& r) { alice_heard.push_back(textOf(r)); },
      0ms)));

  FromContext bob("bob-session");
  server.onResponseWithContext(said(RequestId(std::string("ask-1")),
                                    "injected-by-bob"),
                               bob);
  EXPECT_TRUE(alice_heard.empty())
      << "bob's answer settled alice's question: " << alice_heard[0];
  EXPECT_EQ(server.getServerStats().responses_unmatched.load(), 1u);
  EXPECT_EQ(server.clientRequests().pending(), 1u);

  FromContext alice("alice-session");
  server.onResponseWithContext(
      said(RequestId(std::string("ask-1")), "alice's answer"), alice);
  ASSERT_EQ(alice_heard.size(), 1u) << "alice's own answer was turned away";
  EXPECT_EQ(alice_heard[0], "alice's answer");
}

// The reported leak: alice and bob both have a question open under the same
// id. Alice's answer must reach alice's question, not bob's.
TEST(AskClient, TheSameIdAskedInTwoSessionsKeepsItsAnswers) {
  AskingServer server(testConfig());

  std::string alice_heard, bob_heard;
  ASSERT_TRUE(holds_alternative<std::nullptr_t>(server.askClient(
      streamFor("alice-session"), question("ask-1"),
      [&](const jsonrpc::Response& r) { alice_heard = textOf(r); }, 0ms)));
  ASSERT_TRUE(holds_alternative<std::nullptr_t>(server.askClient(
      streamFor("bob-session"), question("ask-1"),
      [&](const jsonrpc::Response& r) { bob_heard = textOf(r); }, 0ms)));

  FromContext alice("alice-session");
  server.onResponseWithContext(
      said(RequestId(std::string("ask-1")), "alice's private answer"), alice);
  EXPECT_EQ(bob_heard, "") << "bob was handed alice's answer";
  EXPECT_EQ(alice_heard, "alice's private answer");

  FromContext bob("bob-session");
  server.onResponseWithContext(
      said(RequestId(std::string("ask-1")), "bob's answer"), bob);
  EXPECT_EQ(bob_heard, "bob's answer");
}

// A server keeping no sessions tells clients apart by their caller alone.
TEST(AskClient, AnotherCallerCannotAnswerTheQuestion) {
  AskingServer server(testConfig());

  std::string heard;
  ASSERT_TRUE(holds_alternative<std::nullptr_t>(server.askClient(
      streamFor("", "alice"), question("ask-1"),
      [&](const jsonrpc::Response& r) { heard = textOf(r); }, 0ms)));

  FromContext bob("", "bob");
  server.onResponseWithContext(
      said(RequestId(std::string("ask-1")), "injected-by-bob"), bob);
  EXPECT_EQ(heard, "") << "bob's answer settled alice's question";

  FromContext alice("", "alice");
  server.onResponseWithContext(
      said(RequestId(std::string("ask-1")), "alice's answer"), alice);
  EXPECT_EQ(heard, "alice's answer");
}

// Asking a second question under an id already waiting in the session is
// refused, rather than taking the first one's answer.
TEST(AskClient, ASecondQuestionUnderAnOpenIdIsRefused) {
  AskingServer server(testConfig());

  std::string first;
  bool second_told = false;
  ASSERT_TRUE(holds_alternative<std::nullptr_t>(server.askClient(
      streamFor("alice-session"), question("ask-1"),
      [&](const jsonrpc::Response& r) { first = textOf(r); }, 0ms)));

  auto again = streamFor("alice-session");
  auto refused = server.askClient(
      again, question("ask-1"),
      [&](const jsonrpc::Response&) { second_told = true; }, 0ms);
  EXPECT_TRUE(holds_alternative<Error>(refused))
      << "a second question under an open id was asked";
  EXPECT_TRUE(again->asked.empty()) << "the refused question was still sent";

  FromContext alice("alice-session");
  server.onResponseWithContext(
      said(RequestId(std::string("ask-1")), "the answer"), alice);
  EXPECT_EQ(first, "the answer");
  EXPECT_FALSE(second_told);
}

}  // namespace
}  // namespace server
}  // namespace mcp
