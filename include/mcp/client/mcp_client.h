// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file mcp_client.h
 * @brief Enterprise-grade MCP client with production features
 *
 * This provides a production-ready MCP client with:
 * - Transport negotiation (stdio, HTTP+SSE, WebSocket)
 * - Connection pooling for efficient resource usage
 * - Circuit breaker pattern for failure handling
 * - Comprehensive metrics and monitoring
 * - Retry logic with exponential backoff
 * - Request timeout management
 * - Batch processing support
 * - Future-based async API
 * - Flow control with watermark-based backpressure
 * - Filter chain architecture for extensibility
 */

#ifndef MCP_CLIENT_H
#define MCP_CLIENT_H

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "mcp/buffer.h"
#include "mcp/builders.h"
#include "mcp/client/transport_probe.h"
#include "mcp/core/request_id_key.h"
#include "mcp/event/event_loop.h"
#include "mcp/mcp_application_base.h"  // TODO: Migrate to mcp_application_base_refactored.h
#include "mcp/mcp_connection_manager.h"
#include "mcp/network/filter.h"
#include "mcp/protocol/extensions.h"
#include "mcp/protocol/mcp_protocol_state_machine.h"
#include "mcp/protocol/mrtr.h"
#include "mcp/protocol/subscriptions.h"
#include "mcp/protocol/tasks.h"
#include "mcp/protocol/trace_context.h"
#include "mcp/transport/streamable_http_config.h"
#include "mcp/types.h"

namespace mcp {
namespace client {

// Import JSON-RPC types
using ::mcp::jsonrpc::Notification;
using ::mcp::jsonrpc::Request;
using ::mcp::jsonrpc::Response;

// Forward declarations
class RequestTracker;
class CircuitBreaker;
class RetryManager;
class MetricsCollector;

/**
 * Client configuration
 */
struct McpClientConfig : public application::ApplicationBase::Config {
  // Protocol configuration
  // Offered in the initialize handshake: by default the newest version that
  // handshake can settle.
  std::string protocol_version = protocol::kLatestHandshakeVersion;
  std::string client_name = "mcp-cpp-client";
  std::string client_version = "1.0.0";
  // The trace context to send with each request and notification, asked
  // for on each send. A protocol::trace::TraceScope active around a call
  // wins, even an empty one, which sends no context. Values not in the W3C
  // formats are not sent.
  std::function<protocol::trace::TraceContext()> trace_context_provider;
  // Starts a span around each request this client sends, ended with its
  // outcome. Without one nothing is traced.
  protocol::trace::SpanHook span_hook;
  // How this client describes itself to people, sent beside its name and
  // version wherever it introduces itself: initialize, and _meta in
  // 2026-07-28. Each is left out when empty.
  std::string client_title;
  std::string client_description;
  std::string client_website_url;
  std::vector<Icon> client_icons;
  // Accept tasks (the io.modelcontextprotocol/tasks extension): declared to
  // every server, so one may answer tools/call with a task, which callTool
  // then follows to its end as though it were the answer. Off, a server
  // answering with a task anyway is answering wrongly.
  bool accept_tasks = true;

  // Extensions this client supports, by identifier, each with an object of
  // its settings, sent in initialize and in every 2026-07-28 request's
  // capabilities. An entry in capabilities.extensions of the same
  // identifier wins. An invalid identifier, or settings that aren't an
  // object, is refused when the client is made.
  std::map<std::string, json::JsonValue> extensions;

  // Transport configuration
  TransportType preferred_transport = TransportType::Stdio;
  bool auto_negotiate_transport = true;
  std::map<std::string, std::string> http_headers;

  // TLS for https:// servers. The server's certificate must chain to the
  // CAs in tls_ca_file (PEM), or to the system's trusted CAs when it is
  // empty, and be issued to the host name or IP address in the URL.
  std::string tls_ca_file;

  // Accept any certificate an https:// server presents. Anyone on the
  // network path can then pose as the server, read every request,
  // http_headers included, and answer in its place. For testing against
  // a server whose certificate cannot be checked; never in production.
  bool tls_insecure_skip_verify = false;

  // Streamable HTTP endpoint path and the protocol revisions this client
  // is willing to speak over it.
  transport::StreamableHttpClientConfig streamable_http;

  // Connection pool settings
  size_t connection_pool_size = 10;
  size_t max_idle_connections = 5;
  std::chrono::milliseconds connection_idle_timeout{60000};

  // Circuit breaker settings
  size_t circuit_breaker_threshold = 5;
  std::chrono::milliseconds circuit_breaker_timeout{30000};
  double circuit_breaker_error_rate = 0.5;

  // Retry configuration
  size_t max_retries = 3;
  std::chrono::milliseconds initial_retry_delay{1000};
  double retry_backoff_multiplier = 2.0;
  std::chrono::milliseconds max_retry_delay{30000};

  // Request management
  // How long a request waits for its answer unless it says otherwise. A
  // request that runs out of time fails, and is cancelled where that can
  // be said without disturbing others: with notifications/cancelled on
  // stdio and in the revisions before 2026-07-28. A request on the shared
  // connection in 2026-07-28 Streamable HTTP is only abandoned, since
  // closing that connection would cancel every request on it.
  std::chrono::milliseconds request_timeout{30000};
  // The longest any request waits, however often progress extends it.
  std::chrono::milliseconds request_timeout_max{600000};
  size_t max_concurrent_requests = 100;
  size_t batch_size = 10;

  // Flow control
  bool enable_flow_control = true;
  size_t request_queue_limit = 1000;

  // Capabilities
  ClientCapabilities capabilities;

  // Protocol state machine configuration
  std::chrono::milliseconds protocol_initialization_timeout{30000};
  std::chrono::milliseconds protocol_connection_timeout{10000};
  std::chrono::milliseconds protocol_drain_timeout{10000};
  bool protocol_auto_reconnect = true;
  size_t protocol_max_reconnect_attempts = 3;
  std::chrono::milliseconds protocol_reconnect_delay{1000};
};

/**
 * Client statistics with detailed metrics
 */
struct McpClientStats : public application::ApplicationStats {
  // Request metrics
  std::atomic<uint64_t> requests_retried{0};
  std::atomic<uint64_t> requests_batched{0};
  std::atomic<uint64_t> requests_queued{0};
  std::atomic<uint64_t> requests_timeout{0};

  // Circuit breaker metrics
  std::atomic<uint64_t> circuit_breaker_opens{0};
  std::atomic<uint64_t> circuit_breaker_closes{0};
  std::atomic<uint64_t> circuit_breaker_half_opens{0};

  // Connection pool metrics
  std::atomic<uint64_t> connection_pool_hits{0};
  std::atomic<uint64_t> connection_pool_misses{0};
  std::atomic<uint64_t> connection_pool_evictions{0};

  // Protocol metrics
  std::atomic<uint64_t> protocol_errors{0};
  std::atomic<uint64_t> transport_errors{0};

  // Resource metrics
  std::atomic<uint64_t> resources_read{0};
  std::atomic<uint64_t> tools_called{0};
  std::atomic<uint64_t> prompts_retrieved{0};
};

/**
 * A request the server answered with a JSON-RPC error, as the typed calls
 * (callTool, getPrompt, readResource, ...) report it. A runtime_error whose
 * what() is the server's message, carrying the whole error — code and data
 * included — so a caller can tell one refusal from another.
 */
class RequestError : public std::runtime_error {
 public:
  explicit RequestError(const Error& error)
      : std::runtime_error(error.message), error_(error) {}

  const Error& error() const { return error_; }
  int code() const { return error_.code; }

 private:
  Error error_;
};

/**
 * Request context for tracking
 * Maintains all state for a single request including retry count and timing
 * Following production patterns for proper lifecycle management
 */
/**
 * How one request is sent, beyond its method and params.
 *
 * Any of these makes it a request the caller may cancel. In 2026-07-28
 * over Streamable HTTP such a request goes out on a connection of its own,
 * because cancelling it means closing its stream, and closing the shared
 * connection would cancel every request on it: that is one connection per
 * request sent this way, which ordinary requests do not pay.
 */
struct RequestOptions {
  // How long to wait for the answer. Unset: the client's request_timeout.
  optional<std::chrono::milliseconds> timeout;
  // Each progress notification starts the timeout again, never past the
  // client's request_timeout_max.
  bool progress_resets_timeout{false};
  // Called with each progress notification for this request, until it
  // completes. Setting it asks the server to report progress, by sending a
  // progress token with the request.
  std::function<void(const ProgressNotification&)> on_progress;
};

/** A request sent so that it can be cancelled. */
struct CancellableRequest {
  // What cancelRequest() takes.
  RequestId id;
  // Fails with REQUEST_CANCELLED when cancelled, REQUEST_TIMED_OUT when it
  // runs out of time.
  std::future<jsonrpc::Response> response;
};

struct RequestContext {
  RequestId id;
  std::string method;
  // The id the caller knows this request by: its own, or the first one's
  // when this is that request sent again with what the server asked for.
  RequestId origin_id;
  // How it was asked to be sent; none of it set for an ordinary request.
  RequestOptions options;
  // To be sent on a connection of its own, so it can be cancelled alone,
  // and whether it went out on one.
  bool apart{false};
  bool sent_apart{false};
  // Run once when the request is settled, however that happens.
  std::function<void()> on_settled;
  std::atomic<bool> settled{false};
  optional<Metadata> params;
  // Sent in place of `params` when set: for params the flat map cannot
  // carry unchanged, such as a string that happens to look like JSON.
  optional<json::JsonValue> params_json;
  std::map<std::string, std::string> http_headers;
  std::chrono::steady_clock::time_point start_time;
  std::promise<Response> promise;
  size_t retry_count{0};
  bool is_batch{false};
  optional<ProgressToken> progress_token;

  // Streamable HTTP: this request has already been sent again under a
  // new session once. A second 404 is answered rather than recovered
  // from, so a server that has forgotten how to remember cannot make
  // one request bounce between it and the client forever.
  bool session_retried{false};

  // How many rounds of the server asking for something have already
  // happened for this request. Bounded, so a server that answers every
  // round with another question cannot keep one request going forever.
  size_t input_rounds{0};

  // The task a tools/call became (the Tasks extension), the inputRequests
  // keys already answered for it, and the clock for its next poll.
  optional<std::string> task_id;
  // What the task asked for, answered once by the client's own handlers,
  // and which of those answers are on their way or were taken. An answer
  // whose update failed goes again, without asking a second time.
  std::map<std::string, json::JsonValue> input_answers;
  std::set<std::string> input_sent;
  event::TimerPtr poll_timer;

  // Already sent once more after the server refused its mirrored headers
  // as not matching its body. Once only: a second mismatch is the answer.
  bool header_retried{false};

  // How many times the answer to this request has been asked for again
  // after arriving as a stream that was cut off. Bounded, so a server
  // that cannot finish an answer cannot keep one request alive forever.
  size_t resume_attempts{0};

  // How long the server said to wait before coming back to the stream
  // carrying this answer, if it said.
  optional<std::chrono::milliseconds> stream_retry;

  // Called on the dispatcher thread when the response arrives, for work
  // that has to continue there. The future is how a caller waits; this
  // is how the client itself carries on, without the blocking get()
  // that would deadlock the thread the response arrives on.
  std::function<void(const jsonrpc::Response&)> on_response;

  // The trace context this request carries in _meta, settled when it was
  // made, and the span around it when the application traces requests.
  protocol::trace::TraceContext trace;
  std::shared_ptr<protocol::trace::Span> span;

  // Resolve the request: end its span, then hand the caller the answer.
  // Once only: whatever settles it second, a late answer to a request that
  // was cancelled or ran out of time, is ignored.
  void finish(const jsonrpc::Response& response) {
    if (settled.exchange(true)) {
      return;
    }
    if (span) {
      span->end(response.error);
    }
    if (on_settled) {
      auto settle = std::move(on_settled);
      on_settled = nullptr;
      settle();
    }
    promise.set_value(response);
  }

  // Timer-based timeout management
  event::TimerPtr timeout_timer;
  event::TimerPtr retry_timer;  // Timer for reconnect retries
  bool timeout_enabled{false};
  bool completed{false};  // Ensures single completion

  RequestContext(const RequestId& id, const std::string& method)
      : id(id),
        method(method),
        origin_id(id),
        start_time(std::chrono::steady_clock::now()) {}

  ~RequestContext() {
    // Ensure timers are cleaned up
    if (timeout_timer && timeout_enabled) {
      timeout_timer->disableTimer();
    }
    if (retry_timer) {
      retry_timer->disableTimer();
    }
  }
};

/**
 * Circuit breaker implementation
 * Prevents cascading failures by temporarily blocking requests after failures
 *
 * State transitions:
 * CLOSED -> OPEN: When failure threshold is reached
 * OPEN -> HALF_OPEN: After timeout period
 * HALF_OPEN -> CLOSED: After successful test requests
 * HALF_OPEN -> OPEN: On any failure during test
 */
class CircuitBreaker {
 public:
  enum class State { CLOSED, OPEN, HALF_OPEN };

  CircuitBreaker(size_t threshold,
                 std::chrono::milliseconds timeout,
                 double error_rate)
      : failure_threshold_(threshold),
        timeout_duration_(timeout),
        error_rate_threshold_(error_rate) {}

  // Check if request is allowed based on circuit state
  bool allowRequest() {
    std::lock_guard<std::mutex> lock(mutex_);

    auto now = std::chrono::steady_clock::now();

    switch (state_) {
      case State::CLOSED:
        // Circuit is closed, all requests allowed
        return true;

      case State::OPEN:
        // Circuit is open, check if timeout has elapsed
        if (now - last_failure_time_ >= timeout_duration_) {
          // Transition to half-open to test recovery
          state_ = State::HALF_OPEN;
          half_open_requests_ = 0;
          return true;
        }
        // Still in timeout period, reject request
        return false;

      case State::HALF_OPEN:
        // Allow limited test requests
        return half_open_requests_ < 3;
    }

    return false;
  }

  // Record successful request
  void recordSuccess() {
    std::lock_guard<std::mutex> lock(mutex_);

    consecutive_failures_ = 0;

    if (state_ == State::HALF_OPEN) {
      half_open_requests_++;
      if (half_open_requests_ >= 3) {
        // Enough successful requests, close the circuit
        state_ = State::CLOSED;
        failure_count_ = 0;
        request_count_ = 0;
      }
    }

    request_count_++;
  }

  // Record failed request and update circuit state
  void recordFailure() {
    std::lock_guard<std::mutex> lock(mutex_);

    failure_count_++;
    consecutive_failures_++;
    last_failure_time_ = std::chrono::steady_clock::now();

    if (state_ == State::HALF_OPEN) {
      // Any failure in half-open state immediately opens circuit
      state_ = State::OPEN;
      return;
    }

    // Check if we should open the circuit based on failure threshold or error
    // rate
    if (consecutive_failures_ >= failure_threshold_ ||
        (request_count_ > 10 &&
         static_cast<double>(failure_count_) / request_count_ >
             error_rate_threshold_)) {
      state_ = State::OPEN;
    }
  }

  State getState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
  }

 private:
  mutable std::mutex mutex_;
  State state_{State::CLOSED};
  size_t failure_threshold_;
  std::chrono::milliseconds timeout_duration_;
  double error_rate_threshold_;

  size_t failure_count_{0};
  size_t request_count_{0};
  size_t consecutive_failures_{0};
  size_t half_open_requests_{0};
  std::chrono::steady_clock::time_point last_failure_time_;
};

/**
 * Request tracker with timeout management
 * Tracks all pending requests and identifies timeouts
 */
class RequestTracker {
 public:
  using RequestPtr = std::shared_ptr<RequestContext>;

  RequestTracker(std::chrono::milliseconds timeout) : timeout_(timeout) {}

  // Add request to tracking
  void trackRequest(RequestPtr request) {
    std::lock_guard<std::mutex> lock(mutex_);
    // Extract int64_t ID from RequestId
    int64_t id =
        holds_alternative<int64_t>(request->id) ? get<int64_t>(request->id) : 0;
    pending_requests_[id] = request;
  }

  // Get request by ID without removing
  RequestPtr getRequest(const RequestId& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    int64_t int_id = holds_alternative<int64_t>(id) ? get<int64_t>(id) : 0;
    auto it = pending_requests_.find(int_id);
    if (it != pending_requests_.end()) {
      return it->second;
    }
    return nullptr;
  }

  // Remove and return request
  RequestPtr removeRequest(const RequestId& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    int64_t int_id = holds_alternative<int64_t>(id) ? get<int64_t>(id) : 0;
    auto it = pending_requests_.find(int_id);
    if (it != pending_requests_.end()) {
      auto request = it->second;
      pending_requests_.erase(it);
      return request;
    }
    return nullptr;
  }

  // Find and remove all timed out requests
  std::vector<RequestPtr> getTimedOutRequests() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<RequestPtr> timed_out;

    auto now = std::chrono::steady_clock::now();
    for (const auto& pair : pending_requests_) {
      if (now - pair.second->start_time >= timeout_) {
        timed_out.push_back(pair.second);
      }
    }

    // Remove timed out requests from tracking
    for (const auto& request : timed_out) {
      int64_t id = holds_alternative<int64_t>(request->id)
                       ? get<int64_t>(request->id)
                       : 0;
      pending_requests_.erase(id);
    }

    return timed_out;
  }

  // The request the caller knows by this id, under whatever id it is now.
  RequestPtr findByOrigin(const RequestId& origin) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& pair : pending_requests_) {
      if (requestIdKey(pair.second->origin_id) == requestIdKey(origin)) {
        return pair.second;
      }
    }
    return nullptr;
  }

  size_t getPendingCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_requests_.size();
  }

 private:
  mutable std::mutex mutex_;
  std::chrono::milliseconds timeout_;
  // Store using int ID extracted from RequestId
  std::unordered_map<int64_t, RequestPtr> pending_requests_;
};

/**
 * Retry manager with exponential backoff
 * Implements retry logic with jitter to avoid thundering herd
 */
class RetryManager {
 public:
  RetryManager(size_t max_retries,
               std::chrono::milliseconds initial_delay,
               double backoff_multiplier,
               std::chrono::milliseconds max_delay)
      : max_retries_(max_retries),
        initial_delay_(initial_delay),
        backoff_multiplier_(backoff_multiplier),
        max_delay_(max_delay) {}

  bool shouldRetry(size_t retry_count) const {
    return retry_count < max_retries_;
  }

  // Calculate delay with exponential backoff and jitter
  std::chrono::milliseconds getRetryDelay(size_t retry_count) const {
    // Calculate base delay with exponential backoff
    auto delay = initial_delay_;
    for (size_t i = 0; i < retry_count; ++i) {
      delay = std::chrono::milliseconds(
          static_cast<int64_t>(delay.count() * backoff_multiplier_));
      if (delay > max_delay_) {
        return max_delay_;
      }
    }

    // Add jitter (±20%) to avoid thundering herd
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_real_distribution<> dis(0.8, 1.2);

    return std::chrono::milliseconds(
        static_cast<int64_t>(delay.count() * dis(gen)));
  }

 private:
  size_t max_retries_;
  std::chrono::milliseconds initial_delay_;
  double backoff_multiplier_;
  std::chrono::milliseconds max_delay_;
};

/**
 * Enterprise-grade MCP Client
 *
 * Architecture:
 * - Inherits from ApplicationBase for worker thread model
 * - Implements McpProtocolCallbacks for protocol handling
 * - Uses filter chain for extensible message processing
 * - Manages connection pool for efficient resource usage
 * - Implements circuit breaker for failure isolation
 * - Provides future-based async API for all operations
 */
class McpClient : public application::ApplicationBase {
 public:
  // Enables an overload for a json::JsonValue and nothing else.
  template <typename T>
  using OnlyJson = typename std::enable_if<
      std::is_same<typename std::decay<T>::type, json::JsonValue>::value>::type;

  McpClient(const McpClientConfig& config);
  ~McpClient() override;

  // Connection management
  VoidResult connect(const std::string& uri);
  VoidResult reconnect();  // Reconnect using stored URI
  void disconnect();
  bool isConnected() const { return connected_; }

  /**
   * The server as the most recent result named it, in 2026-07-28's
   * _meta["io.modelcontextprotocol/serverInfo"]. Self-reported, for display
   * and logging only; nothing in this client acts on it. Empty until a
   * result has named one.
   */
  optional<Implementation> serverInfo() const {
    std::lock_guard<std::mutex> lock(server_info_mutex_);
    return last_server_info_;
  }
  bool isConnectionOpen() const;  // Check actual connection state
  static std::chrono::milliseconds reconnectWaitBudgetForRequestTimeout(
      std::chrono::milliseconds request_timeout);

  // Shutdown the client (stops workers and event loop)
  void shutdown() override;

  // Check if shutting down
  bool isShuttingDown() const { return shutting_down_; }

  // Initialize protocol - must be called after connect
  std::future<InitializeResult> initializeProtocol();

  // Request methods with future-based async API
  std::future<Response> sendRequest(const std::string& method,
                                    const optional<Metadata>& params = nullopt);
  std::future<Response> sendRequest(
      const std::string& method,
      const optional<Metadata>& params,
      const std::map<std::string, std::string>& http_headers);

  // Batch processing - sends multiple requests efficiently
  std::vector<std::future<Response>> sendBatch(
      const std::vector<std::pair<std::string, optional<Metadata>>>& requests);

  // Notification (fire-and-forget)
  VoidResult sendNotification(const std::string& method,
                              const optional<Metadata>& params = nullopt);

  // Resource operations
  std::future<ListResourcesResult> listResources(
      const optional<Cursor>& cursor = nullopt);
  // The templates naming families of resources the server can read. Pass
  // back the nextCursor of one page, exactly as given, for the next.
  std::future<ListResourceTemplatesResult> listResourceTemplates(
      const optional<Cursor>& cursor = nullopt);
  std::future<ReadResourceResult> readResource(const std::string& uri);
  std::future<VoidResult> subscribeResource(const std::string& uri);
  std::future<VoidResult> unsubscribeResource(const std::string& uri);

  // Tool operations
  std::future<ListToolsResult> listTools(
      const optional<Cursor>& cursor = nullopt);
  std::future<ListToolsResult> listTools(
      const optional<Cursor>& cursor,
      const std::map<std::string, std::string>& http_headers);
  std::future<CallToolResult> callTool(
      const std::string& name, const optional<Metadata>& arguments = nullopt);
  std::future<CallToolResult> callTool(
      const std::string& name,
      const optional<Metadata>& arguments,
      const std::map<std::string, std::string>& http_headers);
  // Arguments as the JSON object they are, sent exactly as given: nested
  // values stay nested, integers keep their width, and a string that
  // looks like JSON is still a string. The Metadata overloads send their
  // values exactly too, but cannot hold anything nested.
  //
  // Templates taking only a JsonValue itself, so that nothing converts to
  // one on the way in: callTool(name, {}) still means no arguments, as it
  // did before these existed, rather than being ambiguous between the two.
  template <typename Json, typename = OnlyJson<Json>>
  std::future<CallToolResult> callTool(const std::string& name,
                                       const Json& arguments) {
    return callToolWith(name, mcp::make_optional(arguments), {});
  }
  template <typename Json, typename = OnlyJson<Json>>
  std::future<CallToolResult> callTool(
      const std::string& name,
      const Json& arguments,
      const std::map<std::string, std::string>& http_headers) {
    return callToolWith(name, mcp::make_optional(arguments), http_headers);
  }

  // Prompt operations
  std::future<ListPromptsResult> listPrompts(
      const optional<Cursor>& cursor = nullopt);
  std::future<GetPromptResult> getPrompt(
      const std::string& name, const optional<Metadata>& arguments = nullopt);
  template <typename Json, typename = OnlyJson<Json>>
  std::future<GetPromptResult> getPrompt(const std::string& name,
                                         const Json& arguments) {
    return getPromptWith(name, mcp::make_optional(arguments));
  }

  // Completion: suggestions for an argument of a prompt or a resource
  // template while a user fills it in. The result carries the values, and
  // optionally how many there are in all and whether there are more. A
  // server that offers no completions refuses, which fails the future
  // with a RequestError.
  std::future<CompleteResult> complete(const CompleteRequest& request);
  std::future<CompleteResult> completePromptArgument(
      const std::string& prompt,
      const std::string& argument,
      const std::string& value,
      const std::map<std::string, std::string>& chosen = {});
  std::future<CompleteResult> completeResourceTemplateArgument(
      const std::string& uri_template,
      const std::string& argument,
      const std::string& value,
      const std::map<std::string, std::string>& chosen = {});

  // Logging operations
  std::future<VoidResult> setLogLevel(enums::LoggingLevel::Value level);

  // Sampling/completion operations
  std::future<CreateMessageResult> createMessage(
      const std::vector<SamplingMessage>& messages,
      const optional<ModelPreferences>& preferences = nullopt);

  // Notification handling - register a callback for a given notification
  // method (e.g. "notifications/resources/updated"). This lets applications
  // observe server-initiated notifications such as resource updates.
  //
  // The handler is invoked in the dispatcher thread when a matching
  // notification arrives. Registering a handler for a method that already has
  // one replaces the previous handler. Mirrors the server-side
  // registerNotificationHandler design.
  void registerNotificationHandler(
      const std::string& method,
      std::function<void(const jsonrpc::Notification&)> handler);

  /**
   * Answer a request the server makes of this client.
   *
   * A server may ask its client something mid-request — to sample, to
   * choose — and wait for the answer before it can finish. Without a
   * handler every such question is refused, which is an answer but not
   * a useful one. The handler returns the result; throwing turns into
   * an error response rather than into an unanswered question, because
   * a server waiting on this has nothing else to wait for.
   *
   * Safe to call from any thread; the handler runs on the dispatcher.
   */
  void registerRequestHandler(
      const std::string& method,
      std::function<jsonrpc::ResponseResult(const jsonrpc::Request&)> handler);

  /**
   * Hold a subscription open, and be told what it asked to hear.
   *
   * The newest revision has no standalone stream and no
   * `resources/subscribe`: a client says what it wants to hear and the
   * answer to that request never comes until the subscription ends. So
   * this looks like a request whose answer takes as long as the
   * subscription does, because that is what it is.
   *
   * Several may be held at once, each with its own filter and its own
   * id, each on a connection of its own — a subscription sharing the
   * request connection would queue every other request behind it.
   *
   * @param what On_notification is called for everything this
   *        subscription asked for, on the dispatcher thread, and for the
   *        acknowledgement that says which of it will actually arrive.
   * @return The subscription's id, which every message on it carries,
   *         and which ends it. Zero when none could be opened — no
   *         connection, or not this revision.
   */
  int64_t listen(
      const protocol::modern::NotificationFilter& what,
      std::function<void(const jsonrpc::Notification&)> on_notification);

  /**
   * End one.
   *
   * By letting go of its connection, there being no message that ends a
   * subscription in this revision — a client that stops reading has
   * ended it, and that is the whole of the asking.
   */
  void stopListening(int64_t subscription);

  /** How many subscriptions this client is holding. */
  size_t subscriptionsHeld() const;

  /**
   * Send a request the caller may cancel, with its own timeout or a
   * callback for its progress.
   *
   * In 2026-07-28 over Streamable HTTP it goes out on a connection of its
   * own, one per request sent this way; see RequestOptions.
   */
  CancellableRequest sendCancellableRequest(
      const std::string& method,
      const json::JsonValue& params,
      const RequestOptions& options = RequestOptions());

  /**
   * Cancel a request this client sent and is still waiting on.
   *
   * In 2026-07-28 over Streamable HTTP, a request sent cancellably is
   * cancelled by closing its own connection, and nothing is sent; on stdio
   * and in the earlier revisions, notifications/cancelled names it, with
   * the reason when one is given. A request on the shared connection in
   * 2026-07-28 Streamable HTTP is abandoned without a signal. Either way
   * the caller's future fails with REQUEST_CANCELLED, and an answer that
   * arrives afterwards is ignored. initialize is never cancelled.
   *
   * @return False when no such request is waiting.
   */
  bool cancelRequest(const RequestId& id, const std::string& reason = "");

  // Tasks, asked about directly (the io.modelcontextprotocol/tasks
  // extension). callTool follows a task to its end by itself; these are for
  // a caller that keeps a task's id, or listens to it.
  std::future<protocol::tasks::Task> getTask(const std::string& task_id);
  // Answers to what a task in input_required asked for, by key.
  std::future<jsonrpc::Response> updateTask(
      const std::string& task_id,
      const std::map<std::string, json::JsonValue>& input_responses);
  std::future<jsonrpc::Response> cancelTask(const std::string& task_id);

  // Progress tracking - register callback for progress updates
  void trackProgress(const ProgressToken& token,
                     std::function<void(double)> callback);

  // Get client statistics
  const McpClientStats& getClientStats() const { return client_stats_; }

  /**
   * True while the server is holding a stream open to this client.
   *
   * What it answers is whether anything the server says unprompted has
   * somewhere to arrive. False before the stream is established, after
   * it is lost, and for as long as a server that serves no stream is
   * being talked to.
   */
  bool isServerStreamOpen() const { return server_stream_open_; }

  // Set server capabilities (after initialization)
  void setServerCapabilities(const ServerCapabilities& caps) {
    server_capabilities_ = caps;
  }

  /**
   * Whether the server advertised an extension, by identifier, and its
   * settings when it did. Known once the client has initialized, or has
   * discovered the server in 2026-07-28.
   */
  bool serverHasExtension(const std::string& id) const {
    return serverExtension(id).has_value();
  }
  optional<json::JsonValue> serverExtension(const std::string& id) const {
    return protocol::extensions::settingsOf(server_capabilities_.extensions,
                                            id);
  }

 protected:
  // ApplicationBase overrides
  void initializeWorker(application::WorkerContext& worker) override;
  void setupFilterChain(application::FilterChainBuilder& builder) override;

  // Protocol callbacks handler (internal)
  class ProtocolCallbacksImpl : public mcp::McpProtocolCallbacks {
   public:
    ProtocolCallbacksImpl(McpClient& client) : client_(client) {}

    void onRequest(const Request& request) override {
      client_.handleRequest(request);
    }
    void onNotification(const Notification& notification) override {
      client_.handleNotification(notification);
    }
    void onResponse(const Response& response) override {
      client_.handleResponse(response);
    }
    void onConnectionEvent(network::ConnectionEvent event) override {
      client_.handleConnectionEvent(event);
    }
    void onError(const Error& error) override { client_.handleError(error); }
    void onTransportStatus(int status_code,
                           const optional<RequestId>& request_id,
                           const std::string& detail) override {
      client_.handleTransportStatus(status_code, request_id, detail);
    }
    void onClientStreamEvent(ClientStreamEvent event,
                             const optional<RequestId>& request_id,
                             const std::string& last_event_id) override {
      client_.handleClientStreamEvent(event, request_id, last_event_id);
    }
    void onClientStreamRetry(const optional<RequestId>& request_id,
                             std::chrono::milliseconds retry) override {
      client_.handleClientStreamRetry(request_id, retry);
    }
    void onMessageEndpoint(const std::string& endpoint) override {
      client_.handleMessageEndpoint(endpoint);
    }

   private:
    McpClient& client_;
  };

  // Internal message handlers
  void handleRequest(const Request& request);
  void handleNotification(const Notification& notification);
  void handleResponse(const Response& response);
  void handleConnectionEvent(network::ConnectionEvent event);
  void handleError(const Error& error);

  // What an HTTP status means for the request it answered. Dispatcher
  // thread. See McpProtocolCallbacks::onTransportStatus.
  void handleTransportStatus(int status_code,
                             const optional<RequestId>& request_id,
                             const std::string& detail);

  // What became of the client's stream. Dispatcher thread.
  // See McpProtocolCallbacks::onClientStreamEvent.
  void handleClientStreamEvent(ClientStreamEvent event,
                               const optional<RequestId>& request_id,
                               const std::string& last_event_id);

  // A stream said how long to wait before reconnecting to it. Dispatcher
  // thread. See McpProtocolCallbacks::onClientStreamRetry.
  void handleClientStreamRetry(const optional<RequestId>& request_id,
                               std::chrono::milliseconds retry);

  // Ask for the stream back from this cursor after this long.
  void reopenServerStreamAfter(std::chrono::milliseconds delay,
                               const std::string& last_event_id);

  // The older transport has said where to post, which is the only proof
  // that it is what this server speaks. Dispatcher thread.
  void handleMessageEndpoint(const std::string& endpoint);

 private:
  // Internal request handling
  RequestId generateRequestId();
  std::shared_ptr<RequestContext> createRequestContext(
      const std::string& method, const optional<Metadata>& params);
  std::shared_ptr<RequestContext> createRequestContext(
      const std::string& method,
      const optional<Metadata>& params,
      const std::map<std::string, std::string>& http_headers);
  void sendRequestInternal(std::shared_ptr<RequestContext> context);
  // The trace context a request or notification made now goes out with:
  // that of an active scope on this thread, even an empty one, else the
  // provider's.
  protocol::trace::TraceContext traceToSend() const;
  // Settle a new request's trace context, and start its span.
  void traceRequest(RequestContext& context) const;
  // Start a request's clock, on the dispatcher. Dispatcher thread.
  void armRequestTimeout(const RequestId& origin,
                         std::chrono::milliseconds after);
  void onRequestTimedOut(const RequestId& origin);
  // Set a new request's deadline and start its clock, and arrange for
  // both to go, with its progress route, when it settles.
  void startClock(const std::shared_ptr<RequestContext>& context);
  // End a request the caller gave up on, saying so to the server where
  // that can be said, and fail its future with this error. Dispatcher
  // thread.
  void abandonRequest(const std::shared_ptr<RequestContext>& context,
                      const Error& error,
                      const std::string& reason);
  // Whether a request cannot be cancelled without disturbing the others:
  // 2026-07-28 Streamable HTTP, on the shared connection.
  bool speaksModernHttp() const;
  // Progress for a request that asked to follow it.
  bool routeProgress(const jsonrpc::Notification& notification);
  // The same request again under a new id, carrying everything its caller
  // is waiting on, and the first one let go of. Dispatcher thread.
  std::shared_ptr<RequestContext> carryOver(
      const std::shared_ptr<RequestContext>& request,
      const json::JsonValue& params);
  // A tools/call refused because its mirrored headers no longer match
  // what the server designates: learn the designations again by listing
  // every page of tools, then send the call once more. Dispatcher thread.
  bool recoverFromHeaderMismatch(const std::shared_ptr<RequestContext>& request,
                                 const Response& response);
  // A tools/call answered with a task: followed to its end, the caller's
  // future answered with what the task finishes with. Dispatcher thread.
  bool followTask(const std::shared_ptr<RequestContext>& request,
                  const Response& response);
  void onTaskState(const std::shared_ptr<RequestContext>& request,
                   const protocol::tasks::Task& task);
  void pollTaskLater(const std::shared_ptr<RequestContext>& request,
                     std::chrono::milliseconds after);
  // A request of the client's own, its params going out as this JSON.
  void sendInternalJson(const std::string& method,
                        const json::JsonValue& params,
                        std::function<void(const Response&)> on_response);
  // Sent from the dispatcher, answered on the future.
  std::future<jsonrpc::Response> sendFromDispatcher(
      const std::string& method, const json::JsonValue& params);
  void relistToolsThen(const optional<std::string>& cursor,
                       size_t pages,
                       std::function<void()> done);
  // Post to the dispatcher, the trace context current here current there.
  void postCarryingTrace(std::function<void()> task);
  // A request whose params go out exactly as this JSON.
  std::future<Response> sendRequestWithParams(
      const std::string& method,
      const json::JsonValue& params,
      const std::map<std::string, std::string>& http_headers);
  std::future<CallToolResult> callToolWith(
      const std::string& name,
      const optional<json::JsonValue>& arguments,
      const std::map<std::string, std::string>& http_headers);
  std::future<GetPromptResult> getPromptWith(
      const std::string& name, const optional<json::JsonValue>& arguments);
  void handleTimeout(std::shared_ptr<RequestContext> context);
  void retryRequest(std::shared_ptr<RequestContext> context);

  // What the initialize request offers, asked for in two places: the
  // first handshake and the one that follows a session the server has
  // forgotten. They have to say the same thing.
  Metadata buildInitializeParams() const;

  // Send a request the client itself is waiting on, carrying on from
  // the dispatcher thread when the answer comes rather than blocking a
  // caller's future. Dispatcher thread.
  void sendInternalRequest(const std::string& method,
                           const optional<Metadata>& params,
                           std::function<void(const Response&)> on_response);

  // Tell the server the handshake is complete. Sent after every
  // successful initialize, including the ones nobody asked for.
  void sendInitializedNotification();

  // Start a new session because the server has forgotten the old one,
  // and send again, once each, the requests held for it. Dispatcher
  // thread; does nothing when one is already under way, which is what
  // makes several requests failing at once cost a single handshake.
  void startReinitialize();

  // Answer a request with an error and stop tracking it.
  void completeRequestWithError(const std::shared_ptr<RequestContext>& context,
                                const Error& error);

  // Ask for the stream, now or after the window below has passed.
  // Dispatcher thread; does nothing where the server has already said it
  // does not serve one.
  void openServerStream(const std::string& last_event_id);
  void scheduleServerStreamReopen(const std::string& last_event_id);

  // Ask for the rest of an answer that was cut off, on a stream carrying
  // the cursor it stopped at — or answer the request, once it has been
  // asked for as many times as it is going to be.
  void resumeAnswer(const std::shared_ptr<RequestContext>& context,
                    const std::string& last_event_id);

  // Internal reconnection logic (must be called on dispatcher thread)
  VoidResult reconnectInternal();
  void clearConnectionCallbacksForShutdown();

  // Timer-based timeout management following production patterns
  void enableRequestTimeout(std::shared_ptr<RequestContext> context);
  void disableRequestTimeout(std::shared_ptr<RequestContext> context);
  void handleRequestTimeout(std::shared_ptr<RequestContext> context);

  // Connection pool implementation
  class ConnectionPoolImpl : public application::ConnectionPool {
   public:
    ConnectionPoolImpl(McpClient& client,
                       event::Dispatcher& dispatcher,
                       size_t max_connections,
                       uint32_t streams_per_connection)
        : ConnectionPool(dispatcher, max_connections, streams_per_connection),
          client_(client) {}

   protected:
    ConnectionPtr createNewConnection() override;

   private:
    McpClient& client_;
  };

  // Transport negotiation - determines best transport based on URI and
  // capabilities
  TransportType negotiateTransport(const std::string& uri);
  McpConnectionConfig createConnectionConfig(TransportType transport);
  // How this client judges https:// servers' certificates, from its
  // config; the same for the probes and for the connection itself.
  ClientTlsPolicy tlsPolicy() const;

  /**
   * True when what the server speaks is to be found out by asking it
   * rather than assumed. False for an explicitly chosen transport, for
   * a scheme that is not HTTP, and where negotiation has been turned
   * off — each of which is somebody having already decided.
   */
  bool detectsTransport(const std::string& uri) const;

  // The ladder. Each rung reports to the next; whichever one settles
  // brings up a transport or fails the connect, once. Dispatcher thread.
  void runTransportLadder(const std::string& uri);

  /**
   * Streamable HTTP was named, so no other transport is tried; but which
   * revision to speak is still found by asking. A server that serves
   * 2026-07-28 is spoken to in it, and any other through the handshake.
   */
  void discoverRevisionThenStart(const std::string& uri);

  /**
   * Adopt a revision discovery settled: every request from here on
   * declares it, so it is set before the transport that sends them exists.
   */
  void enterModernRevision(const std::string& version);

  void runClassicRung(const std::string& uri);
  void runLegacyRung(const std::string& uri);

  // Bring up a transport that has been decided on.
  void startTransport(TransportType transport);

  // Give up, saying what was asked and what each answer was. One error,
  // because three of them leave a caller to work out which mattered.
  void failDetection(const std::string& reason);

  // Settle the promise connect() is waiting on, if it is still waiting.
  void settleConnect(const VoidResult& result);

  // Progress handling
  void handleProgressNotification(const ProgressNotification& notification);

  // Metrics reporting
  void updateLatencyMetrics(uint64_t duration_ms);
  void reportDetailedMetrics();

 private:
  McpClientConfig config_;
  McpClientStats client_stats_;
  std::atomic<bool> shutting_down_{false};
  std::thread dispatcher_thread_;  // Dispatcher thread handle

  // Connection management
  std::unique_ptr<mcp::McpConnectionManager> connection_manager_;
  std::unique_ptr<ProtocolCallbacksImpl> protocol_callbacks_;
  std::unique_ptr<ConnectionPoolImpl> connection_pool_;
  std::atomic<bool> connected_{false};
  std::string current_uri_;

  // Connection activity tracking for detecting stale connections
  std::chrono::steady_clock::time_point last_activity_time_;
  static constexpr int kConnectionIdleTimeoutSec =
      30;  // Increased for SSE - server responses may take time

  // Request management
  std::unique_ptr<RequestTracker> request_tracker_;
  std::unique_ptr<CircuitBreaker> circuit_breaker_;
  std::unique_ptr<RetryManager> retry_manager_;
  std::atomic<uint64_t> next_request_id_{1};

  // Request queue for flow control
  std::queue<std::shared_ptr<RequestContext>> request_queue_;
  std::mutex queue_mutex_;
  std::condition_variable queue_cv_;

  // Progress tracking - use string representation as map key
  std::map<std::string, std::function<void(double)>> progress_callbacks_;
  std::mutex progress_mutex_;
  // The request each progress token belongs to, by the id its caller
  // knows it by.
  std::map<std::string, RequestId> progress_routes_;
  // Each request's clock, by the id its caller knows it by. Dispatcher
  // thread.
  std::map<RequestIdKey, event::TimerPtr> request_timers_;
  // When each request's clock ends at the latest, whatever progress says.
  std::map<RequestIdKey, std::chrono::steady_clock::time_point>
      request_deadlines_;

  // Application-registered notification handlers, keyed by notification method.
  // Guarded by a mutex because registration may happen on the application
  // thread while dispatch (lookup) happens on the dispatcher thread. Mirrors
  // the server's notification_handlers_/handlers_mutex_ design.
  std::map<std::string, std::function<void(const jsonrpc::Notification&)>>
      notification_handlers_;
  std::mutex notification_handlers_mutex_;

  // Questions this client can answer when a server asks them.
  std::map<std::string,
           std::function<jsonrpc::ResponseResult(const jsonrpc::Request&)>>
      request_handlers_;
  mutable std::mutex request_handlers_mutex_;

  /** What each subscription this client holds wants to be told. */
  std::map<int64_t, std::function<void(const jsonrpc::Notification&)>>
      subscriptions_;
  mutable std::mutex subscriptions_mutex_;

  // Protocol state
  bool initialized_{false};
  ServerCapabilities server_capabilities_;
  // The server as the latest result named it, for display and logging.
  optional<Implementation> last_server_info_;
  mutable std::mutex server_info_mutex_;

  // Streamable HTTP only: what this client holds between requests — the
  // session id the server minted, the revision the handshake settled on,
  // and which request each response is answering. Made on the first
  // connection and kept across reconnects, because a session is the
  // conversation rather than the socket it happens over.
  transport::StreamableHttpClientSessionPtr streamable_session_;

  // A new session is being started because the server forgot the last
  // one. One at a time: every request in flight when a session expires
  // is answered 404, and they queue against the one handshake rather
  // than each asking for their own.
  bool reinitializing_{false};

  // Requests waiting for that handshake, to be sent again once it
  // lands. Held rather than answered, because the server did not run
  // them — a 404 is a refusal to look at the body.
  std::vector<std::shared_ptr<RequestContext>> held_for_new_session_;

  // The server said it does not serve a standalone stream. A standing
  // answer rather than a passing one, so it is remembered and not asked
  // again for as long as this client lives.
  bool server_stream_refused_{false};

  // The server has a stream to reach this client on. Read from other
  // threads, written on the dispatcher.
  std::atomic<bool> server_stream_open_{false};

  // How many times in a row asking for the stream back has been tried,
  // which is what decides how long to wait before the next one. Reset
  // by a stream that opens.
  size_t server_stream_attempts_{0};
  // How long the standalone stream said to wait before coming back to it,
  // if it said. Belongs to the stream that said it, so a new stream starts
  // without one.
  optional<std::chrono::milliseconds> server_stream_retry_;
  event::TimerPtr server_stream_timer_;
  // Where the stream that is being waited for should carry on from.
  std::string pending_stream_cursor_;

  // The request whose answer the stream is currently carrying, if it is
  // carrying one. A stream opened to pick up an interrupted answer is
  // still the stream, so losing it again is another failed attempt at
  // that answer and not merely a stream that closed.
  optional<RequestId> stream_recovering_;

  // Working out what the server speaks.
  //
  // The oldest transport is not asked about, it is attempted: it has
  // proved itself when the server says where to post, and until then a
  // connection that is merely up proves nothing. So while this is set,
  // a connection coming up is not success — which is the one thing
  // about the connect that the ladder changes.
  bool legacy_probing_{false};
  event::TimerPtr legacy_probe_timer_;

  // What the rungs before this one were told, kept so that giving up
  // can say what was asked rather than only that it did not work.
  std::string ladder_notes_;

  TransportProbePtr modern_probe_;
  std::unique_ptr<ClassicProbe> classic_probe_;

  // What was settled on, so a reconnect carries on with the transport
  // this server was found to speak rather than asking a question that
  // has already been answered.
  optional<TransportType> settled_transport_;

  // Backoff for asking for the stream back — exponential, capped, and
  // jittered so that every client of a server that has just come back
  // does not arrive at once.
  std::unique_ptr<RetryManager> server_stream_backoff_;
  std::shared_ptr<bool> alive_{std::make_shared<bool>(true)};

  // Protocol state machine for managing MCP protocol lifecycle
  std::unique_ptr<protocol::McpProtocolStateMachine> protocol_state_machine_;

  // Periodic task management using dispatcher timers
  void schedulePeriodicTasks();
  void processQueuedRequests();

  // Timer handles for periodic tasks
  event::TimerPtr timeout_timer_;
  event::TimerPtr retry_timer_;

  // Connection completion promise - set when handleConnectionEvent fires
  std::shared_ptr<std::promise<VoidResult>> pending_connect_promise_;
  std::mutex connect_promise_mutex_;

  // Protocol state coordination
  /**
   * Whether what came back is a question rather than this request's
   * answer.
   *
   * Only ever true in the newest revision. No older one can ask, so no
   * older one's answer is read this way.
   */
  bool answerIsAQuestion(const jsonrpc::Response& response) const;

  /**
   * What this client can do, as the newest revision has every request
   * declare it.
   *
   * Follows from what it can actually answer rather than from what it
   * was configured to claim: a server refuses to ask for anything not
   * declared, so a client with a handler and no declaration would be
   * refused the one question it could have answered.
   */
  json::JsonValue declaredCapabilities() const;

  /** A response's result as JSON, however it happens to be held. */
  static bool resultAsJson(const jsonrpc::Response& response,
                           json::JsonValue* out);

  /**
   * Answer what the server asked and send the whole request again.
   *
   * Under an id of its own: the two rounds are independent requests, and
   * the caller's wait moves to the new one, so nothing needs to be told
   * that its request now has a different name.
   *
   * @param why_not Filled when this could not be done, in which case the
   *                request is failed with it rather than handed a result
   *                that is not an answer.
   * @return True when the request has gone out again, so there is
   *         nothing left to complete.
   */
  bool askAndSendAgain(const std::shared_ptr<RequestContext>& request,
                       const jsonrpc::Response& response,
                       Error* why_not);

  /**
   * Put one of the server's questions to this client's own handlers.
   *
   * The same ones that answer a server which asks by sending a request:
   * what is being asked has not changed with the era, only how the
   * asking travels. Null when nothing could answer it, which the server
   * reads as the question by that name going unanswered.
   */
  json::JsonValue askOurselves(const protocol::modern::InputRequest& asked);

  /**
   * Let go of one subscription: forget what it wanted, and let go of the
   * connection it was held on.
   *
   * @return False when this client was not holding it, which a second
   *         ending or an unrelated request completing both look like.
   */
  bool releaseSubscription(int64_t subscription);

  /**
   * The same, for a request that has just ended however it ended.
   *
   * Every way out of a subscription's request goes through here, because
   * what is left behind is the same whether it was answered, failed or
   * refused.
   */
  void releaseIfSubscription(const RequestContext& request);

  /**
   * Run something on the dispatcher and wait for it, or run it here when
   * this already is the dispatcher.
   *
   * Taken by value and held by the post, so work reaching the dispatcher
   * after a caller has stopped waiting is not reading that caller's
   * locals. Nothing may be captured by reference.
   *
   * @return False when it did not run — there is no dispatcher, this
   *         client is shutting down, or the wait ran out. Bounded on
   *         purpose: a loop being told to stop may never reach what was
   *         posted to it, and waiting forever for that is a hang. False
   *         does not promise it will never run: a caller has to be able
   *         to undo what it would have done.
   */
  bool runOnDispatcher(std::function<void()> work);

  /**
   * Hand a notification to the subscription it belongs to, if any.
   *
   * Every message on a subscription carries its id, because on a
   * transport where several share one client there is nothing else to
   * tell them apart by.
   *
   * @return True when it belonged to one, and so is not the
   *         application's to route by method.
   */
  bool routeToSubscription(const jsonrpc::Notification& notification);

  /** Deliver an answer to whoever is waiting for it, and account for it. */
  void completeRequest(const std::shared_ptr<RequestContext>& request,
                       const jsonrpc::Response& response);

  /**
   * The server's answer to initialize.
   *
   * @param protocol_version What this client offered.
   * @param accepted The versions this client speaks in the handshake; empty
   *        accepts only the one offered. An answer naming a version outside
   *        them, or naming none, fails rather than being carried on in.
   */
  static InitializeResult parseInitializeResponse(
      const jsonrpc::Response& response,
      const std::string& protocol_version,
      const std::vector<std::string>& accepted = {});

  /**
   * The versions this client speaks in the initialize handshake: the one it
   * offers, and the configured handshake revisions older than that.
   */
  std::vector<std::string> acceptedHandshakeVersions() const;

  /**
   * The same, from the answer an era without a handshake gives instead.
   *
   * @param protocol_version What is being spoken, settled before any of
   *                         this was sent. Not read out of the answer,
   *                         which lists what the server serves.
   */
  static InitializeResult parseDiscoverResponse(
      const jsonrpc::Response& response, const std::string& protocol_version);

  /**
   * A prompts/list answer, in the shape the spec gives it or as the bare
   * array older servers sent.
   *
   * @throws std::runtime_error when the answer is neither, rather than
   *         returning an empty list the caller cannot tell from "none".
   */
  static ListPromptsResult parseListPromptsResponse(
      const jsonrpc::Response& response);
  void coordinateProtocolState();
  void handleProtocolStateChange(
      const protocol::ProtocolStateTransitionContext& context);
};

/**
 * Factory function for creating MCP client
 */
inline std::unique_ptr<McpClient> createMcpClient(
    const McpClientConfig& config = {}) {
  return std::make_unique<McpClient>(config);
}

}  // namespace client
}  // namespace mcp

#endif  // MCP_CLIENT_H
