// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file mcp_server.cc
 * @brief Implementation of enterprise-grade MCP server using MCP abstraction
 * layer
 */

#include "mcp/server/mcp_server.h"

#include <algorithm>
#include <cassert>
#include <condition_variable>
#include <future>
#include <mutex>
#include <sstream>
#include <utility>

#include "mcp/filter/filter_chain_assembler.h"
#include "mcp/filter/http_sse_filter_chain_factory.h"
#include "mcp/filter/json_rpc_filter_factory.h"
#include "mcp/filter/json_rpc_protocol_filter.h"
#include "mcp/filter/sse_session_registry.h"
#include "mcp/json/json_serialization.h"
#include "mcp/logging/log_macros.h"
#include "mcp/protocol/extensions.h"
#include "mcp/protocol/modern_era.h"
#include "mcp/protocol/protocol_versions.h"
#include "mcp/protocol/tasks.h"
#include "mcp/protocol/trace_context.h"
#include "mcp/transport/http_sse_transport_socket.h"
// NOTE: We'll implement connection handler directly in server for now
// to avoid conflicts with existing connection management in
// connection_manager.h
#include "mcp/config/listener_config.h"
#include "mcp/config/types.h"
#include "mcp/network/server_listener_impl.h"

namespace mcp {
namespace server {
namespace {

constexpr const char* kMcpProtocolVersion2025_06_18 = "2025-06-18";
constexpr const char* kMcpProtocolVersion2025_11_25 = "2025-11-25";

std::string stringMetadataValue(const Metadata& metadata,
                                const std::string& key) {
  auto it = metadata.find(key);
  if (it == metadata.end() || !holds_alternative<std::string>(it->second)) {
    return "";
  }
  return get<std::string>(it->second);
}

// A request's params as JSON: as they came off the wire when they did,
// rebuilt from the flat map when the request was built from one.
json::JsonValue paramsOf(const jsonrpc::Request& request) {
  if (request.params_json.has_value()) {
    return request.params_json.value();
  }
  if (request.params.has_value()) {
    return json::metadataToJson(request.params.value());
  }
  return json::JsonValue::object();
}

// The cursor a list request carries, exactly as sent. False when it
// carries one that is not a string, null included, which no server could
// have issued.
bool cursorOf(const jsonrpc::Request& request, optional<Cursor>* cursor) {
  const json::JsonValue params = paramsOf(request);
  if (!params.isObject() || !params.contains("cursor")) {
    return true;
  }
  // Null included: a cursor that is sent is a string or it is invalid.
  if (!params["cursor"].isString()) {
    return false;
  }
  *cursor = params["cursor"].getString();
  return true;
}

jsonrpc::Response invalidCursor(const jsonrpc::Request& request) {
  return jsonrpc::Response::make_error(
      request.id, Error(jsonrpc::INVALID_PARAMS, "Invalid cursor"));
}

// A tool's or a prompt's arguments, for handlers that take the flat map.
// Present-but-not-an-object reads as no arguments, as it always has.
optional<Metadata> argumentsOf(const json::JsonValue& params) {
  if (!params.isObject() || !params.contains("arguments")) {
    return nullopt;
  }
  const auto& arguments = params["arguments"];
  return mcp::make_optional(
      arguments.isObject() ? json::jsonToMetadata(arguments) : Metadata());
}

// A refusal to a caller that didn't declare the Tasks extension.
jsonrpc::Response tasksExtensionRequired(const RequestId& id) {
  Error error(protocol::modern::kMissingRequiredClientCapability,
              "Missing required client capability");
  error.data =
      mcp::make_optional(ErrorData(protocol::tasks::requiredExtensionData()));
  return jsonrpc::Response::make_error(id, error);
}

// Who this server says it is, as configured.
json::JsonValue serverInfoOf(const McpServerConfig& config) {
  Implementation self(config.server_name, config.server_version);
  if (!config.server_title.empty()) {
    self.title = config.server_title;
  }
  if (!config.server_description.empty()) {
    self.description = config.server_description;
  }
  if (!config.server_website_url.empty()) {
    self.websiteUrl = config.server_website_url;
  }
  if (!config.server_icons.empty()) {
    self.icons = config.server_icons;
  }
  return json::to_json(self);
}

// What this server says it can do, the same in answer to initialize and to
// server/discover. The tools capability's listChanged comes from the server
// setting of that name unless the capability says so itself.
ServerCapabilities advertisedCapabilities(ServerCapabilities capabilities,
                                          bool tools_list_changed,
                                          bool prompts_list_changed = false,
                                          bool resources_list_changed = false,
                                          bool resources_subscribe = false,
                                          bool completions = false) {
  if (completions && !capabilities.completions.has_value()) {
    capabilities.completions = mcp::make_optional(EmptyCapability());
  }
  if (capabilities.tools.has_value() &&
      static_cast<bool>(capabilities.tools.value()) &&
      !capabilities.tools->listChanged.has_value()) {
    capabilities.tools->listChanged = mcp::make_optional(tools_list_changed);
  }
  if (capabilities.prompts.has_value() &&
      static_cast<bool>(capabilities.prompts.value()) &&
      !capabilities.prompts->listChanged.has_value() && prompts_list_changed) {
    capabilities.prompts->listChanged = mcp::make_optional(true);
  }
  // Resources declared as a bare true carry no flags; a flag asked for
  // turns that into the object that can hold it.
  if (capabilities.resources.has_value() &&
      (resources_list_changed || resources_subscribe)) {
    auto& declared = capabilities.resources.value();
    ResourcesCapability resources;
    bool present = false;
    if (holds_alternative<ResourcesCapability>(declared)) {
      resources = get<ResourcesCapability>(declared);
      present = true;
    } else {
      present = get<bool>(declared);
    }
    if (present) {
      if (resources_list_changed && !resources.listChanged.has_value()) {
        resources.listChanged = mcp::make_optional(true);
      }
      if (resources_subscribe && !resources.subscribe.has_value()) {
        resources.subscribe = mcp::make_optional(true);
      }
      capabilities.resources =
          mcp::make_optional(variant<bool, ResourcesCapability>(resources));
    }
  }
  return capabilities;
}

// The results the 2026-07-28 revision lets a client cache, and so the ones
// that carry caching hints.
bool isCacheableMethod(const std::string& method) {
  return method == protocol::modern::kMethodServerDiscover ||
         method == "tools/list" || method == "prompts/list" ||
         method == "resources/list" || method == "resources/templates/list" ||
         method == "resources/read";
}

// Put the caching hints on a complete result. Never on an error, and never
// on a result that is really a question back, which is not an answer a
// cache could keep. A value the handler already put there is its to keep.
void stampCacheHints(const McpServerConfig::CacheHint& hint,
                     jsonrpc::Response& response) {
  if (response.error.has_value() || !response.result.has_value()) {
    return;
  }
  json::JsonValue result = json::to_json(response.result.value());
  if (!result.isObject()) {
    return;
  }
  if (result.contains(protocol::modern::kResultTypeField) &&
      result[protocol::modern::kResultTypeField].isString() &&
      result[protocol::modern::kResultTypeField].getString() ==
          protocol::modern::kResultTypeInputRequired) {
    return;
  }
  if (!result.contains("ttlMs")) {
    const int64_t ttl = hint.ttl.count() < 0 ? 0 : hint.ttl.count();
    result.set("ttlMs", json::JsonValue(ttl));
  }
  if (!result.contains("cacheScope")) {
    result.set("cacheScope",
               json::JsonValue(hint.scope == McpServerConfig::CacheScope::Public
                                   ? "public"
                                   : "private"));
  }
  response.result = mcp::make_optional(jsonrpc::ResponseResult(result));
}

// An older caller's revision has no caching hints, so none reach it, even
// ones a handler put on its result itself.
void stripCacheHints(jsonrpc::Response& response) {
  if (response.error.has_value() || !response.result.has_value()) {
    return;
  }
  json::JsonValue result = json::to_json(response.result.value());
  if (!result.isObject() ||
      (!result.contains("ttlMs") && !result.contains("cacheScope"))) {
    return;
  }
  result.erase("ttlMs");
  result.erase("cacheScope");
  response.result = mcp::make_optional(jsonrpc::ResponseResult(result));
}

// What a cacheable method's answer says about caching, settled once for the
// request it answers: hints for a caller of the newest revision, none for
// anyone else.
// Put the server's name on a complete result, in _meta where this revision
// keeps it. Never on an error. What a handler put in _meta is kept, a
// serverInfo of its own included.
void stampServerInfo(const json::JsonValue& server_info,
                     jsonrpc::Response& response) {
  if (response.error.has_value() || !response.result.has_value()) {
    return;
  }
  json::JsonValue result = json::to_json(response.result.value());
  if (!result.isObject()) {
    return;
  }
  json::JsonValue meta = result.contains("_meta") && result["_meta"].isObject()
                             ? result["_meta"]
                             : json::JsonValue::object();
  if (meta.contains(protocol::modern::kMetaServerInfo)) {
    return;
  }
  meta.set(protocol::modern::kMetaServerInfo, server_info);
  result.set("_meta", meta);
  response.result = mcp::make_optional(jsonrpc::ResponseResult(result));
}

// What every result to one request is stamped with on its way out: the
// caching hints of the newest revision for the results it lets a client
// cache, and the server's name for a caller of that revision.
struct CacheHintPolicy {
  bool cacheable = false;
  bool modern = false;
  McpServerConfig::CacheHint hint;
  // Set only for a 2026-07-28 caller of a server that names itself.
  optional<json::JsonValue> server_info;

  void apply(jsonrpc::Response& response) const {
    if (cacheable) {
      if (modern) {
        stampCacheHints(hint, response);
      } else {
        stripCacheHints(response);
      }
    }
    if (server_info.has_value()) {
      stampServerInfo(server_info.value(), response);
    }
  }
};

// Whether an outputSchema is one the revisions before 2026-07-28 allow:
// they describe only objects.
bool describesAnObject(const json::JsonValue& schema) {
  return schema.isObject() && schema.contains("type") &&
         schema["type"].isString() && schema["type"].getString() == "object";
}

// What a caller's revision allows of structured tool output.
enum class StructuredOutput {
  None,         // before 2025-06-18: neither outputSchema nor structuredContent
  ObjectsOnly,  // 2025-06-18 and 2025-11-25: object schemas and results only
  Any           // 2026-07-28: any schema, any JSON value
};

// A classic caller's revision is the one its handshake settled. One with no
// handshake recorded is taken as the newest of those revisions.
StructuredOutput structuredOutputFor(bool modern,
                                     const std::string& negotiated) {
  if (modern) {
    return StructuredOutput::Any;
  }
  if (!negotiated.empty() && negotiated < "2025-06-18") {
    return StructuredOutput::None;
  }
  return StructuredOutput::ObjectsOnly;
}

std::string negotiateProtocolVersion(const std::string& requested,
                                     const std::string& newest_supported) {
  if (requested.empty()) {
    return newest_supported;
  }
  if (requested > newest_supported) {
    return newest_supported;
  }
  return requested;
}

ClientCapabilities clientCapabilitiesFromInitializeParams(
    const Metadata& params) {
  ClientCapabilities capabilities;
  const std::string raw_capabilities =
      stringMetadataValue(params, "capabilities");
  if (raw_capabilities.empty()) {
    return capabilities;
  }
  try {
    const json::JsonValue json = json::JsonValue::parse(raw_capabilities);
    if (json.isObject()) {
      capabilities = json::from_json<ClientCapabilities>(json);
    }
  } catch (const std::exception&) {
  }
  return capabilities;
}

bool protocolSupportsElicitationMode(const std::string& protocol_version,
                                     const std::string& mode) {
  // Elicitation first appears in 2025-06-18, and URL mode in 2025-11-25.
  if (mode == "url") {
    return protocol_version >= kMcpProtocolVersion2025_11_25;
  }
  return protocol_version >= kMcpProtocolVersion2025_06_18;
}

std::future<jsonrpc::Response> makeReadyResponseFuture(
    const RequestId& id, int code, const std::string& message) {
  std::promise<jsonrpc::Response> promise;
  auto future = promise.get_future();
  promise.set_value(jsonrpc::Response::make_error(id, Error(code, message)));
  return future;
}

class ServerRequestCompletion {
 public:
  explicit ServerRequestCompletion(RequestId id) : id_(std::move(id)) {}

  ~ServerRequestCompletion() {
    resolve(jsonrpc::Response::make_error(
        id_,
        Error(jsonrpc::INTERNAL_ERROR,
              "server dispatcher stopped before the request could be sent")));
  }

  std::future<jsonrpc::Response> getFuture() { return promise_.get_future(); }

  void resolve(jsonrpc::Response response) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (resolved_) {
      return;
    }
    resolved_ = true;
    promise_.set_value(std::move(response));
    cv_.notify_all();
  }

  bool waitUntilResolvedFor(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(mutex_);
    return cv_.wait_for(lock, timeout, [this]() { return resolved_; });
  }

  bool resolved() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return resolved_;
  }

 private:
  RequestId id_;
  std::promise<jsonrpc::Response> promise_;
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  bool resolved_{false};
};

class DispatcherHandoffGuard {
 public:
  explicit DispatcherHandoffGuard(
      std::shared_ptr<ServerRequestCompletion> completion, RequestId request_id)
      : completion_(std::move(completion)),
        request_id_(std::move(request_id)) {}

  ~DispatcherHandoffGuard() {
    if (!started_) {
      completion_->resolve(jsonrpc::Response::make_error(
          request_id_,
          Error(jsonrpc::INTERNAL_ERROR,
                "server dispatcher stopped before the request could be sent")));
    }
  }

  void markStarted() { started_ = true; }

 private:
  std::shared_ptr<ServerRequestCompletion> completion_;
  RequestId request_id_;
  bool started_{false};
};

}  // namespace

namespace {

/**
 * The stream a deferred handler answers on, with the request's own
 * bookkeeping attached to it.
 *
 * A handler that answers by returning has an obvious end: the dispatch
 * that called it. One that answers later has none, so the thing that has
 * to happen when the request is finally over is hung on the only event
 * that means it is — the response going out.
 *
 * A handler that never answers leaves the request outstanding, exactly as
 * a handler that never returns would.
 */
class DeferredAnswer : public ResponseStream {
 public:
  // on_answered is told the error the answer carried, if any.
  DeferredAnswer(ResponseStreamPtr stream,
                 std::function<void(const optional<Error>&)> on_answered,
                 CacheHintPolicy cache_hints = CacheHintPolicy(),
                 CancellationPtr cancellation = CancellationPtr())
      : stream_(std::move(stream)),
        on_answered_(std::move(on_answered)),
        cache_hints_(std::move(cache_hints)),
        cancellation_(std::move(cancellation)) {}

  VoidResult sendNotification(
      const jsonrpc::Notification& notification) override {
    return stream_ ? stream_->sendNotification(notification) : noStream();
  }

  VoidResult sendRequest(const jsonrpc::Request& request) override {
    return stream_ ? stream_->sendRequest(request) : noStream();
  }

  VoidResult sendResponse(const jsonrpc::Response& response) override {
    // Settled here as well as on the ordinary path, since an answer that
    // comes later still answers a method whose result is cacheable.
    // The answer to a cancelled request is not sent: the client has said
    // it no longer wants one.
    if (cancelled()) {
      answered(cancelledError());
      return makeVoidSuccess();
    }
    jsonrpc::Response settled = response;
    cache_hints_.apply(settled);
    auto sent = stream_ ? stream_->sendResponse(settled) : noStream();
    // Told once, whether or not the write reached anyone: the request is
    // over either way, and a client that has gone — or a stream that was
    // never there — is not a reason to keep accounting for it.
    answered(settled.error);
    return sent;
  }

  VoidResult sendRefusal(int http_status,
                         const Error& error,
                         const json::JsonValue& data) override {
    // Forwarded rather than inherited: the base turns a refusal into an
    // ordinary error response, which is the right thing where a
    // transport has no status to set and the wrong thing here, where the
    // one underneath does — a client reading a 200 for a refusal reads a
    // success containing a failure.
    if (cancelled()) {
      answered(cancelledError());
      return makeVoidSuccess();
    }
    auto sent =
        stream_ ? stream_->sendRefusal(http_status, error, data) : noStream();
    answered(mcp::make_optional(error));
    return sent;
  }

  bool alive() const override { return stream_ && stream_->alive(); }

  bool onCancelled(std::function<void()> observer) override {
    // Likewise: the base says this transport cannot report a
    // cancellation, which of a wrapper is never the answer — what it
    // wraps decides that. Left unforwarded, a handler holding this asked
    // to be told and was silently never going to be.
    return stream_ ? stream_->onCancelled(std::move(observer)) : false;
  }

  /**
   * Settle a cancelled request that its handler may never answer, writing
   * nothing. A subscription is answered only when it ends, and one whose
   * client closed the stream ends with nobody left to tell; without this
   * the request would be accounted for as in flight for good.
   */
  void abandon() { answered(cancelledError()); }

 private:
  static VoidResult noStream() {
    return makeVoidError(
        Error(jsonrpc::INTERNAL_ERROR,
              "this request was dispatched with nowhere to answer it"));
  }

  bool cancelled() const {
    return cancellation_ && cancellation_->isCancelled();
  }

  static optional<Error> cancelledError() {
    return mcp::make_optional(
        Error(jsonrpc::REQUEST_CANCELLED, "the request was cancelled"));
  }

  // Told once, from whichever comes first: the handler's answer on its own
  // thread, or the cancellation on the dispatcher.
  void answered(const optional<Error>& error) {
    if (settled_.exchange(true)) {
      return;
    }
    auto finished = std::move(on_answered_);
    on_answered_ = nullptr;
    if (finished) {
      finished(error);
    }
  }

  ResponseStreamPtr stream_;
  std::atomic<bool> settled_{false};
  std::function<void(const optional<Error>&)> on_answered_;
  CacheHintPolicy cache_hints_;
  CancellationPtr cancellation_;
};

/**
 * A request's stream, carrying its trace context on what the server sends
 * while answering: progress and other notifications, and questions to the
 * client. Whichever thread a handler sends from, what it sends belongs to
 * this request's trace.
 */
class TracingStream : public ResponseStream {
 public:
  TracingStream(ResponseStreamPtr stream, protocol::trace::TraceContext trace)
      : stream_(std::move(stream)), trace_(std::move(trace)) {}

  VoidResult sendNotification(
      const jsonrpc::Notification& notification) override {
    return stream_->sendNotification(
        protocol::trace::withContext(notification, trace_));
  }

  VoidResult sendRequest(const jsonrpc::Request& request) override {
    return stream_->sendRequest(protocol::trace::withContext(request, trace_));
  }

  VoidResult sendRefusal(int http_status,
                         const Error& error,
                         const json::JsonValue& data) override {
    return stream_->sendRefusal(http_status, error, data);
  }

  VoidResult sendResponse(const jsonrpc::Response& response) override {
    return stream_->sendResponse(response);
  }

  bool alive() const override { return stream_->alive(); }

  bool onCancelled(std::function<void()> observer) override {
    return stream_->onCancelled(std::move(observer));
  }

 private:
  ResponseStreamPtr stream_;
  protocol::trace::TraceContext trace_;
};

/**
 * Split "scheme://host:port" into the host and port a listener binds.
 *
 * An address with no host binds the loopback interface, which is what a
 * locally installed server should reach and nothing else. Absent both, a
 * bare "http://" means the same as saying nothing at all.
 */
void parseHttpListenUrl(const std::string& url,
                        std::string* host,
                        uint16_t* port) {
  *host = "127.0.0.1";
  *port = 8080;

  const size_t authority = url.find("://");
  if (authority == std::string::npos) {
    return;
  }
  std::string rest = url.substr(authority + 3);
  const size_t path = rest.find('/');
  if (path != std::string::npos) {
    rest = rest.substr(0, path);
  }
  if (rest.empty()) {
    return;
  }

  // Only a colon after the closing bracket separates a port; the ones
  // inside an IPv6 literal belong to the address.
  const size_t search_from = rest[0] == '[' ? rest.find(']') : 0;
  const size_t colon = search_from == std::string::npos
                           ? std::string::npos
                           : rest.find(':', search_from);
  if (colon != std::string::npos) {
    try {
      *port = static_cast<uint16_t>(std::stoi(rest.substr(colon + 1)));
    } catch (...) {
      // Leave the default; an unreadable port is not worth failing over
      // when the address it belongs to is about to be checked anyway.
    }
    rest = rest.substr(0, colon);
  }
  if (!rest.empty()) {
    *host = rest;
  }
}

/** Strip the brackets an IPv6 literal wears in a URL. */
std::string unbracketed(const std::string& host) {
  if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
    return host.substr(1, host.size() - 2);
  }
  return host;
}

}  // namespace

VoidResult McpServer::resolveBindAddress(const std::string& url) {
  std::string host;
  uint16_t port = 0;
  parseHttpListenUrl(url, &host, &port);

  // Not an address, a name for one. The only name a server binds without
  // being told to reach the network is its own machine.
  if (host == "localhost") {
    host = "127.0.0.1";
  }

  auto address =
      network::Address::parseInternetAddressNoPort(unbracketed(host), port);
  if (!address || !address->ip()) {
    return makeVoidError(Error(
        jsonrpc::INVALID_PARAMS,
        "Cannot listen on '" + url + "': '" + host +
            "' is not an address this server can bind. Give an IP literal, "
            "or 'localhost'."));
  }

  const bool is_local = address->ip()->isLoopbackAddress();
  if (!is_local && !config_.streamable_http.allow_public_bind) {
    // Binding beyond the loopback interface puts the endpoint on the
    // network, where any host that can route to it can reach it. That is
    // a deployment decision, not a default.
    return makeVoidError(
        Error(jsonrpc::INVALID_PARAMS,
              "Refusing to listen on '" + address->asString() +
                  "': it is reachable from outside this machine. Set "
                  "streamable_http.allow_public_bind to allow it, or listen on "
                  "127.0.0.1."));
  }

  bind_address_ = address;
  return makeVoidSuccess();
}

// Constructor
McpServer::McpServer(const McpServerConfig& config)
    : ApplicationBase(config), config_(config), server_stats_() {
  // An extension identifier that breaks the rules would be advertised to
  // every client and recognised by none: refused here, at startup.
  protocol::extensions::checkConfigured(config_.extensions);
  if (config_.capabilities.extensions.has_value()) {
    if (!config_.capabilities.extensions->isObject()) {
      throw std::invalid_argument("capabilities.extensions must be an object");
    }
    std::map<std::string, json::JsonValue> declared;
    for (const auto& id : config_.capabilities.extensions->keys()) {
      declared[id] = (*config_.capabilities.extensions)[id];
    }
    protocol::extensions::checkConfigured(declared);
  }

  // Tasks change from whatever thread their work runs on; each change is
  // told to whoever listens for it, on the dispatcher, which is where the
  // streams they go down live.
  {
    TaskStore::Config tasks;
    tasks.ttl = config_.task_ttl;
    tasks.poll_interval = config_.task_poll_interval;
    tasks.max_per_caller = config_.max_tasks_per_caller;
    std::weak_ptr<bool> alive = alive_;
    task_store_ = TaskStore::make(
        tasks, [this, alive](const protocol::tasks::Task& task) {
          if (alive.expired()) {
            return;
          }
          const json::JsonValue params = protocol::tasks::toJson(task);
          const std::string id = task.taskId;
          const bool posted = postToDispatcher([this, alive, params, id]() {
            if (!alive.expired()) {
              subscriptions_.publish(protocol::tasks::kNotificationTasks,
                                     params, id);
            }
          });
          // No dispatcher, no loop: nothing else touches the streams, so
          // they are written here.
          if (!posted) {
            subscriptions_.publish(protocol::tasks::kNotificationTasks, params,
                                   id);
          }
        });
  }

  // Built once, from keys checked here: a bad key is a configuration
  // mistake, and better found at startup than on the first retry.
  if (!config_.request_state_keys.empty()) {
    request_state_sealer_ =
        std::make_unique<protocol::modern::RequestStateSealer>(
            config_.request_state_keys, config_.request_state_lifetime);
  }

  // Initialize session manager for client connection tracking
  session_manager_ = std::make_unique<SessionManager>(config_, server_stats_);

  // Initialize resource manager for resource handling
  resource_manager_ = std::make_unique<ResourceManager>(server_stats_);

  // Release a session's resource subscriptions when the expiry sweep
  // removes it. Without this, a timed-out session's ids would linger in the
  // resource fan-out map forever (a slow leak, and a dead-id target for
  // every future update). Runs on the dispatcher thread (the only caller of
  // the sweep) with the SessionManager lock already released, so taking the
  // ResourceManager lock here is safe. Connection-close and SSE-stream-close
  // removals are handled separately by onConnectionLifecycleEvent and the
  // registry's session-closed callback.
  session_manager_->setSessionRemovedCallback(
      [this](const SessionManager::SessionPtr& session) {
        resource_manager_->releaseSession(*session);
      });

  // Initialize tool registry for tool management
  tool_registry_ = std::make_unique<ToolRegistry>(server_stats_);

  // Initialize prompt registry for prompt templates
  prompt_registry_ = std::make_unique<PromptRegistry>(server_stats_);

  // Create internal message callbacks instance
  // Following production pattern: separate callback interface from main class
  protocol_callbacks_ = std::make_unique<ServerProtocolCallbacks>(*this);

  // Register built-in request handlers
  registerBuiltinHandlers();
}

// Destructor
McpServer::~McpServer() {
  alive_.reset();
  // Shutdown server gracefully
  shutdown();
}

// Start listening for connections
VoidResult McpServer::listen(const std::string& address) {
  // Store address for deferred listening in run()
  // Actual listening happens in dispatcher thread
  listen_address_ = address;

  // Checked here rather than where the bind happens: that runs on the
  // dispatcher thread, where a refusal can only be logged, and a server
  // that logs a refusal and carries on is a server nobody notices is
  // unreachable.
  bind_address_.reset();
  if (address.find("http://") == 0 || address.find("https://") == 0) {
    auto resolved = resolveBindAddress(address);
    if (!holds_alternative<std::nullptr_t>(resolved)) {
      GOPHER_LOG_ERROR("{}", get<Error>(resolved).message);
      return resolved;
    }
  }

  // Initialize the application if not already done
  if (!initialized_) {
    initialize();  // Create dispatchers and workers (including main dispatcher)

    // Verify main dispatcher was created
    if (!main_dispatcher_) {
      GOPHER_LOG_ERROR("Failed to create main dispatcher");
      return makeVoidError(
          Error(jsonrpc::INTERNAL_ERROR, "Dispatcher initialization failed"));
    }
  }

  // Just return success - actual listening will happen in run()
  return makeVoidSuccess();
}

// Internal method to perform actual listening
void McpServer::performListen() {
  // This is called from within the dispatcher thread
  // REFACTORED: Using improved listener and connection handler infrastructure
  // This provides better state management, connection lifecycle handling, and
  // robustness

  const std::string& address = listen_address_;

  try {
    // Transport selection flow (unchanged):
    // 1. Parse the address URL to determine transport type
    // 2. Create appropriate listener configuration
    // 3. Use listener management infrastructure for server connections

    // Determine transport type from address format:
    // - "stdio://" or no prefix -> stdio transport (uses stdin/stdout)
    // - "http://host:port" -> HTTP+SSE transport (TCP server)
    // - "https://host:port" -> HTTP+SSE with TLS (future)
    TransportType transport_type;
    if (address.find("stdio://") == 0 || address == "stdio") {
      transport_type = TransportType::Stdio;
    } else if (address.find("http://") == 0 || address.find("https://") == 0) {
      transport_type = TransportType::HttpSse;
    } else {
      // Default to stdio if no recognized prefix
      transport_type = TransportType::Stdio;
    }

    // IMPROVEMENT: Using TcpActiveListener for robust connection management
    // Following production patterns for better lifecycle handling
    // The listener manages connection acceptance, filter chains, and transport
    // sockets

    if (transport_type == TransportType::Stdio) {
      // Stdio transport: Use existing McpConnectionManager for now
      // TODO: Refactor stdio to use listener pattern
      McpConnectionConfig conn_config;
      conn_config.transport_type = TransportType::Stdio;
      conn_config.buffer_limit = config_.buffer_high_watermark;
      conn_config.connection_timeout = config_.request_processing_timeout;
      conn_config.stdio_config = config_.stdio_transport_config.has_value()
                                     ? config_.stdio_transport_config.value()
                                     : transport::StdioTransportSocketConfig();

      auto conn_manager = std::make_unique<McpConnectionManager>(
          *main_dispatcher_, *socket_interface_, conn_config);

      conn_manager->setProtocolCallbacks(*protocol_callbacks_);

      auto result = conn_manager->connect();
      if (holds_alternative<std::nullptr_t>(result)) {
        connection_managers_.push_back(std::move(conn_manager));
        GOPHER_LOG_DEBUG("Successfully started stdio transport");
      } else {
        auto error = get<Error>(result);
        GOPHER_LOG_ERROR("Failed to setup stdio transport: {}", error.message);
        main_dispatcher_->exit();
        return;
      }
    } else if (transport_type == TransportType::HttpSse) {
      // IMPROVEMENT: Use TcpListenerImpl and listener management for HTTP+SSE
      // This provides better connection lifecycle management and error handling

      // Resolved and checked by listen(), which is the only place that can
      // refuse an address and have anyone hear about it.
      if (!bind_address_) {
        GOPHER_LOG_ERROR("No bind address resolved for '{}'", address);
        main_dispatcher_->exit();
        return;
      }
      auto tcp_address = bind_address_;
      const uint32_t port = tcp_address->ip()->port();

      // Create TCP listener configuration following production patterns
      network::TcpListenerConfig tcp_config;
      tcp_config.name = "mcp_http_sse_listener";
      tcp_config.address = tcp_address;
      tcp_config.bind_to_port = true;
      tcp_config.enable_reuse_port = false;  // Single process listener

      // Following production architecture: Transport sockets handle ONLY I/O
      // Protocol processing happens in filters, not transport sockets
      // Flow: TCP Socket → RawBufferSocket (I/O) → HTTP Filter → SSE Filter →
      // App

      // Use RawBufferTransportSocketFactory for pure I/O
      // This follows production pattern where transport sockets don't know
      // protocols
      tcp_config.transport_socket_factory =
          std::make_shared<network::RawBufferTransportSocketFactory>();

      // Create filter chain factory that implements the protocol stack
      // Following production pattern: Filters handle ALL protocol logic
      // HTTP codec, SSE codec, and JSON-RPC are ALL filters

      // Use new config-driven constructor if filter chain config is provided
      std::unique_ptr<network::TcpActiveListener> tcp_listener;

      if (config_.filter_chain_config.has_value()) {
        GOPHER_LOG_INFO(
            "Using config-driven TCP listener with configurable filter chain");

        // Create a ListenerConfig from the filter chain configuration
        mcp::config::ListenerConfig listener_config;
        listener_config.name = "http_sse_listener";
        // The same checked address the built-in listener binds, so a
        // config-driven chain cannot quietly reach further than one.
        listener_config.address.socket_address.address =
            tcp_address->ip()->addressAsString();
        listener_config.address.socket_address.port_value = port;

        // Convert JsonValue filter chain config to FilterChainConfig
        const json::JsonValue& chain_config =
            config_.filter_chain_config.value();
        auto filter_chain_config =
            config::FilterChainConfig::fromJson(chain_config);
        listener_config.filter_chains.push_back(filter_chain_config);

        // Use new constructor that accepts mcp::config::ListenerConfig
        tcp_listener = std::make_unique<network::TcpActiveListener>(
            *main_dispatcher_, listener_config, *this);

        if (protocol_callbacks_) {
          tcp_listener->setProtocolCallbacks(*protocol_callbacks_);
        }

        // The config-driven chain assembles named filters and does not build
        // the SSE transport that owns the server->client push channel, so
        // http_sse_factory_ stays null on this path. Warn once at setup so an
        // operator relying on notifications/resources/updated (or any
        // server-initiated notification) is not left debugging silent
        // non-delivery — sendNotificationToSession reports the same reason
        // per call, but the listener is where the capability is decided.
        GOPHER_LOG_WARN(
            "Config-driven listener '{}' does not provide a server-initiated "
            "notification channel; resource-update and other server->client "
            "notifications will not be delivered on this listener. Use the "
            "built-in HTTP+SSE listener for server push.",
            listener_config.name);
      } else {
        // Fallback to old constructor with default HTTP/SSE factory for
        // backward compatibility
        GOPHER_LOG_INFO("Using default HTTP/SSE filter chain factory");

        // Pass the configured endpoint paths (and optional external_url
        // for reverse-proxy deployments) through to the filter chain so
        // the SSE server transport advertises callbacks under whatever
        // paths the operator picked in McpServerConfig. The trailing
        // defaults of the ctor cover use_sse and the client-mode
        // http_path/http_host — those are unused in server mode but
        // still positional in the signature.
        auto http_sse_factory =
            std::make_shared<filter::HttpSseFilterChainFactory>(
                *main_dispatcher_, *protocol_callbacks_,
                /*is_server=*/true,
                /*http_path=*/config_.http_rpc_path,
                /*http_host=*/"localhost",
                /*use_sse=*/true,
                /*sse_path=*/config_.http_sse_path,
                /*rpc_path=*/config_.http_rpc_path,
                /*external_url=*/config_.external_url);

        // Who this server serves. Without this the chain applies its own
        // defaults, which are the local machine only — safe, but not what
        // an operator who configured an origin list asked for.
        http_sse_factory->setSecurityConfig(config_.streamable_http);

        // A response on this chain can stream, so a request arriving behind
        // one has to wait rather than be answered out of order.
        http_sse_factory->setStreamConfig(config_.streamable_http);

        // Whether a client is given something to come back with, and how
        // long it stays worth coming back with.
        http_sse_factory->setSessionConfig(config_.streamable_http);
        // Where the endpoint asks which arguments a tool mirrors into
        // headers, so a call can be held to both halves of that rule.
        http_sse_factory->setDesignatedParams(&tool_designations_);

        // Tools can designate parameters to travel as request headers, and
        // a browser cannot send a header CORS preflight did not advertise.
        // Read per preflight rather than captured here: tools may be
        // registered long after the listener starts.
        http_sse_factory->setExtraAllowedHeaders([this]() {
          std::vector<std::string> names;
          // listTools() copies under the registry's own lock, which is
          // what makes this safe to call from a dispatcher thread while
          // another registers a tool.
          for (const auto& tool : tool_registry_->listTools().tools) {
            for (const auto& name :
                 filter::HttpSecurityPolicy::paramHeadersFor(tool)) {
              names.push_back(name);
            }
          }
          return names;
        });

        // Add filter factories from config (e.g., auth filters)
        // This follows the existing FilterFactoryCb pattern
        for (const auto& factory : config_.filter_factories) {
          if (factory) {
            http_sse_factory->addFilterFactory(factory);
            GOPHER_LOG_DEBUG("Added filter factory to HTTP/SSE filter chain");
          }
        }

        // Set route registration callback for custom HTTP endpoints
        if (config_.route_registration_callback) {
          http_sse_factory->setRouteRegistrationCallback(
              config_.route_registration_callback);
          GOPHER_LOG_DEBUG(
              "Set route registration callback for custom endpoints");
        }

        // Keep a handle on the factory: its SSE session registry is the
        // server's only route to a client's SSE stream outside a request
        // cycle (server-initiated notifications), and the teardown observer
        // below is what bounds the lifetime of transport-keyed sessions.
        http_sse_factory_ = http_sse_factory;

        // When a client's SSE stream closes, drop the MCP session keyed on
        // it and release its resource subscriptions — after this the
        // transport identity can never carry another message, so keeping
        // the session would only leak subscription state and let a later
        // stream accidentally inherit it if the registry reused the id.
        // Runs on the dispatcher thread (registry contract).
        http_sse_factory->sseRegistry().setSessionClosedCallback(
            [this](const std::string& transport_session_id) {
              auto session = session_manager_->removeSessionByTransportId(
                  transport_session_id);
              if (session) {
                resource_manager_->releaseSession(*session);
                GOPHER_LOG_DEBUG(
                    "Session {} released on SSE stream close (transport={})",
                    session->getId(), transport_session_id);
              }
            });

        // The same for a session that simply went quiet. Nothing else
        // bounds these: the application-layer sweep skips every session
        // keyed on a transport identity, on the understanding that the
        // transport is what ends them, and for this endpoint this is the
        // transport doing exactly that.
        if (auto* sessions = http_sse_factory->sessionManager()) {
          sessions->setSessionRemovedCallback(
              [this](const std::string& transport_session_id) {
                auto session = session_manager_->removeSessionByTransportId(
                    transport_session_id);
                if (session) {
                  resource_manager_->releaseSession(*session);
                  GOPHER_LOG_DEBUG(
                      "Session {} released with its transport session {}",
                      session->getId(), transport_session_id);
                }
              });
        }

        tcp_config.filter_chain_factory = http_sse_factory;

        tcp_config.backlog = 128;
        tcp_config.per_connection_buffer_limit = config_.buffer_high_watermark;
        tcp_config.max_connections_per_event =
            10;  // Process up to 10 accepts per event

        // Use old constructor that takes TcpListenerConfig
        tcp_listener = std::make_unique<network::TcpActiveListener>(
            *main_dispatcher_, std::move(tcp_config), *this);

        if (protocol_callbacks_) {
          tcp_listener->setProtocolCallbacks(*protocol_callbacks_);
        }
      }

      // Enable the listener to start accepting connections
      tcp_listener->enable();

      // Store the listener
      tcp_listeners_.push_back(std::move(tcp_listener));

      GOPHER_LOG_DEBUG("Successfully started HTTP+SSE listener on port {}",
                       port);
    } else {
      // Future: support for other transports
      auto net_address = network::Address::pipeAddress(address);

      network::TcpListenerConfig tcp_config;
      tcp_config.name = "mcp_pipe_listener";
      tcp_config.address = net_address;
      tcp_config.bind_to_port = true;
      tcp_config.per_connection_buffer_limit = config_.buffer_high_watermark;

      // Create listener
      auto tcp_listener = std::make_unique<network::TcpActiveListener>(
          *main_dispatcher_,
          std::move(tcp_config),  // Move config to avoid copying unique_ptrs
          *this);
      tcp_listener->enable();
      tcp_listeners_.push_back(std::move(tcp_listener));
    }

    server_running_ = true;

    // Start background tasks for session cleanup and resource updates
    startBackgroundTasks();

    // Successfully started listening
    GOPHER_LOG_INFO("Server started successfully!");
    GOPHER_LOG_INFO("Listening on {}", address);

  } catch (const std::exception& e) {
    GOPHER_LOG_ERROR("Failed to start transport: {}", e.what());
    // Exit the dispatcher on fatal error
    main_dispatcher_->exit();
  }
}

// Run the main event loop
// This should be called from the main thread after listen()
void McpServer::run() {
  // Check if we have either a listen address or pending listener configs
  if (listen_address_.empty() && pending_listener_configs_.empty()) {
    GOPHER_LOG_ERROR(
        "No listen address or listener configurations specified. "
        "Call listen() or createListenersFromConfig() first.");
    return;
  }

  if (!initialized_) {
    GOPHER_LOG_ERROR(
        "Server not initialized. Call listen() or "
        "createListenersFromConfig() first.");
    return;
  }

  // Set flag to perform listen on first run iteration
  need_perform_listen_ = !listen_address_.empty();
  bool need_start_listeners = !pending_listener_configs_.empty();

  // Override the base class run to handle listening in dispatcher thread
  GOPHER_LOG_INFO("Running main event loop");

  // Main dispatcher should already be created in initialize()
  if (!main_dispatcher_) {
    GOPHER_LOG_ERROR("Main dispatcher not initialized.");
    return;
  }

  // Run one iteration to establish thread ID
  main_dispatcher_->run(event::RunType::NonBlock);

  // Now we can safely perform listen in the dispatcher thread
  if (need_perform_listen_) {
    // Directly call performListen since we're now in the dispatcher thread
    performListen();
    need_perform_listen_ = false;
  }

  // Start listeners from configuration if provided
  if (need_start_listeners) {
    GOPHER_LOG_INFO("Starting listeners from configuration");
    for (const auto& listener_config : pending_listener_configs_) {
      startListener(listener_config);
    }
    pending_listener_configs_.clear();  // Clear after starting
    server_running_ = true;

    // Start background tasks for session cleanup and resource updates
    startBackgroundTasks();

    GOPHER_LOG_INFO("All listeners started successfully!");
  }

  // Following production pattern: use blocking dispatch loop
  // This properly waits for and processes file events
  GOPHER_LOG_INFO("Starting blocking dispatch loop");
  main_dispatcher_->run(event::RunType::Block);
  GOPHER_LOG_INFO("Main dispatch loop exited");
}

// Shutdown server
void McpServer::shutdown() {
  if (!server_running_) {
    return;
  }

  server_running_ = false;

  // Stop background tasks
  stopBackgroundTasks();

  // Close all connections in dispatcher context
  if (main_dispatcher_) {
    main_dispatcher_->post([this]() {
      // Every subscription is told it is ending rather than left to find
      // out from a connection that stopped answering. Before the
      // listeners go, while there is still something to say it on.
      subscriptions_.closeAll();

      // Stop listeners first so no new connections slip in while we drain.
      for (auto& listener : tcp_listeners_) {
        listener->disable();
      }
      tcp_listeners_.clear();

      // Drain active_connections_ on the dispatcher thread so each
      // ConnectionImpl destructor fires its closeSocket(LocalClose) here
      // rather than on whatever thread ends up running ~McpServer. That
      // routes LocalClose through the per-connection adapter back into
      // onConnectionLifecycleEvent, which asserts dispatcher-thread.
      //
      // server_running_ has already flipped to false above, so the
      // container-unwind branch inside onConnectionLifecycleEvent is
      // skipped — otherwise each destruction would try to erase its own
      // element from the vector we are currently clearing, which would
      // invalidate iterators and drop adapters referenced by
      // still-running callback chains.
      //
      // Order matters: connections must die before their lifecycle
      // adapters. The connection's callback list still references the
      // adapter during ~ConnectionImpl's closeSocket; destroying the
      // adapter first would be a use-after-free on that last callback.
      active_connections_.clear();
      lifecycle_callbacks_.clear();

      // Close legacy connection managers (for stdio).
      for (auto& conn_manager : connection_managers_) {
        conn_manager->close();
      }
      connection_managers_.clear();

      // Release the HTTP+SSE factory here, on the dispatcher thread, after
      // every connection is gone. The factory owns the SSE session registry
      // and keeps every created filter alive; if it instead died in
      // ~McpServer (caller thread), those filter destructors would call
      // registry.removeSession off the dispatcher thread and trip its
      // thread assert.
      http_sse_factory_.reset();

      // Exit the blocking dispatch loop.
      main_dispatcher_->exit();
    });
  }

  // Stop application base (stops workers and dispatchers)
  stop();
}

// Register request handler
void McpServer::registerRequestHandler(
    const std::string& method,
    std::function<jsonrpc::Response(const jsonrpc::Request&, SessionContext&)>
        handler) {
  std::lock_guard<std::mutex> lock(handlers_mutex_);
  request_handlers_[method] = handler;
  async_request_handlers_.erase(method);
  noteHandled(method);
  streaming_methods_.erase(method);
}

void McpServer::registerRequestHandler(
    const std::string& method,
    std::function<jsonrpc::Response(const jsonrpc::Request&, SessionContext&)>
        handler,
    StreamingMode streaming) {
  std::lock_guard<std::mutex> lock(handlers_mutex_);
  request_handlers_[method] = handler;
  async_request_handlers_.erase(method);
  noteHandled(method);
  if (streaming == StreamingMode::None) {
    streaming_methods_.erase(method);
  } else {
    streaming_methods_[method] = streaming;
  }
}

void McpServer::registerAsyncRequestHandler(const std::string& method,
                                            AsyncRequestHandler handler,
                                            StreamingMode streaming) {
  std::lock_guard<std::mutex> lock(handlers_mutex_);
  async_request_handlers_[method] = std::move(handler);
  request_handlers_.erase(method);
  noteHandled(method);
  // A handler that answers later needs somewhere to answer, and None is
  // the one mode that leaves it without one. Taken as Optional rather
  // than refused: what was meant is not in doubt.
  streaming_methods_[method] =
      streaming == StreamingMode::None ? StreamingMode::Optional : streaming;
}

std::string McpServer::principalOf(const jsonrpc::Request& request,
                                   const SessionContext& session,
                                   const ResponseStreamPtr& stream) const {
  // The record made when the request arrived names its caller whatever a
  // handler does with streams afterwards: wraps them, replaces them, or
  // answers long after the session has served others. Matched on the
  // session as well, since ids are only unique within one.
  const std::string key = pendingKeyOf(session.getId(), request.id);
  {
    std::lock_guard<std::mutex> lock(pending_requests_mutex_);
    auto it = pending_requests_.find(key);
    if (it != pending_requests_.end() &&
        it->second->session_id == session.getId()) {
      return it->second->principal;
    }
  }
  if (stream && !stream->requestPrincipal().empty()) {
    return stream->requestPrincipal();
  }
  return session.getPrincipal();
}

void McpServer::forgetPendingRequest(const std::string& key) {
  std::lock_guard<std::mutex> lock(pending_requests_mutex_);
  pending_requests_.erase(key);
}

bool McpServer::ToolDesignations::paramsForTool(
    const std::string& tool_name,
    std::vector<protocol::modern::DesignatedParam>* out) const {
  if (!server_.tool_registry_ || out == nullptr) {
    return false;
  }
  return server_.tool_registry_->paramsForTool(tool_name, out);
}

bool McpServer::knowsMethod(const std::string& method) const {
  {
    std::lock_guard<std::mutex> lock(handlers_mutex_);
    if (request_handlers_.count(method) != 0 ||
        async_request_handlers_.count(method) != 0) {
      return true;
    }
  }

  // The built-ins, which onRequestWithContext answers directly. Listed
  // here rather than derived, because they are a list there too — and a
  // method that is served but not named here would be refused before it
  // ever reached the branch that serves it.
  static const char* const kBuiltIn[] = {
      "initialize",
      "ping",
      "resources/list",
      "resources/templates/list",
      "resources/read",
      "resources/subscribe",
      "resources/unsubscribe",
      "tools/list",
      "tools/call",
      "prompts/list",
      "prompts/get",
      "completion/complete",
      protocol::tasks::kMethodGet,
      protocol::tasks::kMethodUpdate,
      protocol::tasks::kMethodCancel,
      protocol::modern::kMethodServerDiscover};
  for (const char* known : kBuiltIn) {
    if (method == known) {
      return true;
    }
  }
  return false;
}

bool McpServer::isModernRequest(const jsonrpc::Request& request) const {
  // A request of the newest era declares its revision in its own body,
  // every time, because that era has no handshake to have settled one
  // at. Anything that declares none belongs to an era that did.
  if (!request.params.has_value()) {
    return false;
  }
  const auto& params = request.params.value();
  auto meta = params.find("_meta");
  if (meta == params.end() || !holds_alternative<std::string>(meta->second)) {
    return false;
  }
  return protocol::modern::isModernVersion(
      protocol::modern::declaredVersionIn(get<std::string>(meta->second)));
}

StreamingMode McpServer::streamingFor(const jsonrpc::Request& request) const {
  if (protocol::modern::isEraOnlyMethod(request.method) &&
      !isModernRequest(request)) {
    // Not a method this caller's era has, so nothing about how it would
    // be answered applies — least of all a refusal for not accepting a
    // stream, which would tell a classic caller something about a method
    // it cannot call.
    return StreamingMode::None;
  }

  // Asked from the dispatcher thread while handlers may be registered from
  // another, so it reads under the same lock registration takes.
  std::lock_guard<std::mutex> lock(handlers_mutex_);
  auto it = streaming_methods_.find(request.method);
  return it == streaming_methods_.end() ? StreamingMode::None : it->second;
}

// Register notification handler
void McpServer::registerNotificationHandler(
    const std::string& method,
    std::function<void(const jsonrpc::Notification&, SessionContext&)>
        handler) {
  std::lock_guard<std::mutex> lock(handlers_mutex_);
  notification_handlers_[method] = handler;
}

void McpServer::setInstructions(const std::string& instructions) {
  std::lock_guard<std::mutex> lock(config_mutex_);
  config_.instructions = instructions;
}

// Deliver a notification to one session's client. Dispatcher thread only —
// every route below writes to a connection owned by that thread.
VoidResult McpServer::sendNotificationToSession(
    const SessionManager::SessionPtr& session,
    const jsonrpc::Notification& notification) {
  assert(main_dispatcher_ && main_dispatcher_->isThreadSafe() &&
         "sendNotificationToSession off dispatcher");

  // HTTP+SSE: the session is keyed on the client's SSE stream — route the
  // JSON through the registry, which writes it down the stream connection's
  // filter chain (the SSE codec frames it as a `data:` event). This is the
  // only channel that reaches an HTTP+SSE client outside a request cycle.
  if (!session->getTransportSessionId().empty()) {
    // No SSE registry means this listener has no server-initiated push
    // channel at all — the config-driven filter-chain path does not build
    // the SSE transport (see performListen). Distinguish that from a stream
    // that merely closed, so the failure is diagnosable rather than looking
    // like a transient disconnect.
    if (!http_sse_factory_) {
      return makeVoidError(
          Error(jsonrpc::INTERNAL_ERROR,
                "No server-initiated notification channel on this listener "
                "(server push requires the built-in HTTP+SSE listener)"));
    }
    auto json_val = json::to_json(notification);

    // Streamable HTTP first: its sessions are keyed on an id this server
    // minted, which the SSE registry has never heard of — asking it would
    // report a stream that never existed rather than the truth. A session
    // the manager does not know is an HTTP+SSE one, and falls through.
    if (auto* sessions = http_sse_factory_->sessionManager()) {
      const std::string& transport_id = session->getTransportSessionId();
      if (auto* streamable = sessions->find(transport_id)) {
        // Queued rather than sent when nothing is connected, which is a
        // delivery that has not happened yet rather than one that failed.
        sessions->routeUnsolicited(*streamable, json_val.toString());
        return makeVoidSuccess();
      }
    }

    if (http_sse_factory_->sseRegistry().sendResponse(
            session->getTransportSessionId(), json_val.toString())) {
      return makeVoidSuccess();
    }
    // Registry exists but the stream is gone (client disconnected between
    // lookup and send) — report failure so the caller doesn't assume
    // delivery.
    return makeVoidError(Error(jsonrpc::INTERNAL_ERROR,
                               "SSE stream gone for session " +
                                   session->getId() + " (transport " +
                                   session->getTransportSessionId() + ")"));
  }

  // Connection-keyed session. Since the dispatch context supplies the
  // origin connection for every transport, stdio sessions are keyed on
  // the pipe connection too — and stdio DOES have a push channel: the
  // long-lived pipe, written through the connection manager that frames
  // for it. Route through the manager that owns the session's connection.
  // (ownsConnection only compares pointers, never dereferences, which is
  // safe even if the pointer dangles on the posted off-thread path.)
  if (session->getConnection()) {
    for (auto& conn_manager : connection_managers_) {
      if (conn_manager->isConnected() &&
          conn_manager->ownsConnection(session->getConnection())) {
        return conn_manager->sendNotification(notification);
      }
    }

    // No manager owns it: a plain-HTTP connection. HTTP/1.1 has no message
    // outside a request/response cycle, so writing raw JSON to the
    // connection would corrupt its framing. Such a session is also only
    // ever an alias of an HTTP+SSE client whose real push channel is the
    // SSE stream (the transport-keyed session above) — writing here too
    // would duplicate the delivery. Fail cleanly instead.
    return makeVoidError(
        Error(jsonrpc::INTERNAL_ERROR,
              "Session " + session->getId() +
                  " has no server-initiated notification channel"));
  }

  // No key at all: only reachable for sessions created by the context-free
  // legacy dispatch path. There is a single stdio client, reached through
  // its connection manager.
  for (auto& conn_manager : connection_managers_) {
    if (conn_manager->isConnected()) {
      return conn_manager->sendNotification(notification);
    }
  }
  return makeVoidError(
      Error(jsonrpc::INTERNAL_ERROR, "No active connection for session"));
}

VoidResult McpServer::sendRequestToSession(
    const SessionManager::SessionPtr& session,
    const jsonrpc::Request& request) {
  assert(main_dispatcher_ && main_dispatcher_->isThreadSafe() &&
         "sendRequestToSession off dispatcher");

  if (!session) {
    return makeVoidError(Error(jsonrpc::INTERNAL_ERROR,
                               "Cannot send request to missing session"));
  }

  auto json_val = json::to_json(request);
  const std::string json_str = json_val.toString();

  if (!session->getTransportSessionId().empty()) {
    if (!http_sse_factory_) {
      return makeVoidError(
          Error(jsonrpc::INTERNAL_ERROR,
                "No server-initiated request channel on this listener "
                "(server push requires the built-in HTTP+SSE listener)"));
    }
    // Streamable HTTP first: its sessions are owned by the session manager, not
    // the SSE registry used for legacy HTTP+SSE streams.
    if (auto* sessions = http_sse_factory_->sessionManager()) {
      const std::string& transport_id = session->getTransportSessionId();
      if (auto* streamable = sessions->find(transport_id)) {
        sessions->routeUnsolicited(*streamable, json_str);
        return makeVoidSuccess();
      }
    }

    if (http_sse_factory_->sseRegistry().sendResponse(
            session->getTransportSessionId(), json_str)) {
      return makeVoidSuccess();
    }
    return makeVoidError(Error(jsonrpc::INTERNAL_ERROR,
                               "SSE stream gone for session " +
                                   session->getId() + " (transport " +
                                   session->getTransportSessionId() + ")"));
  }

  if (session->getConnection()) {
    for (auto& conn_manager : connection_managers_) {
      if (conn_manager->isConnected() &&
          conn_manager->ownsConnection(session->getConnection())) {
        return conn_manager->sendRequest(request);
      }
    }
    return makeVoidError(Error(jsonrpc::INTERNAL_ERROR,
                               "Session " + session->getId() +
                                   " has no server-initiated request channel"));
  }

  return makeVoidError(
      Error(jsonrpc::INTERNAL_ERROR, "No active connection for session"));
}

namespace {

// Two questions open under one id in one session could not be told apart
// by their answers, so the second is not asked.
Error duplicateQuestionError(const RequestId& id) {
  return Error(jsonrpc::INTERNAL_ERROR,
               "a question with id " + requestIdKeyToString(requestIdKey(id)) +
                   " is already waiting for this client's answer");
}

}  // namespace

std::future<jsonrpc::Response> McpServer::sendRequest(
    const std::string& session_id,
    const jsonrpc::Request& given,
    std::chrono::milliseconds timeout) {
  // Sent while handling a request, it belongs to that request's trace.
  const jsonrpc::Request request =
      protocol::trace::withContext(given, protocol::trace::current());
  if (!main_dispatcher_) {
    return makeReadyResponseFuture(request.id, jsonrpc::INTERNAL_ERROR,
                                   "Server not running");
  }

  if (!main_dispatcher_->isThreadSafe()) {
    auto completion = std::make_shared<ServerRequestCompletion>(request.id);
    auto future = completion->getFuture();
    auto handoff =
        std::make_shared<DispatcherHandoffGuard>(completion, request.id);
    std::weak_ptr<bool> alive = alive_;
    McpServer* server = this;

    if (timeout.count() > 0) {
      std::thread([completion, request, timeout]() {
        if (completion->waitUntilResolvedFor(timeout)) {
          return;
        }
        completion->resolve(jsonrpc::Response::make_error(
            request.id, Error(jsonrpc::INTERNAL_ERROR,
                              "the client did not answer in time")));
      }).detach();
    }

    main_dispatcher_->post([server, alive, session_id, request, timeout,
                            completion, handoff]() mutable {
      handoff->markStarted();
      if (alive.expired()) {
        completion->resolve(jsonrpc::Response::make_error(
            request.id,
            Error(jsonrpc::INTERNAL_ERROR,
                  "server stopped before the request could be sent")));
        return;
      }
      if (completion->resolved()) {
        return;
      }
      auto response_future = server->sendRequest(session_id, request, timeout);
      std::thread([response_future = std::move(response_future), completion,
                   request]() mutable {
        try {
          completion->resolve(response_future.get());
        } catch (const std::exception& e) {
          completion->resolve(jsonrpc::Response::make_error(
              request.id, Error(jsonrpc::INTERNAL_ERROR, e.what())));
        } catch (...) {
          completion->resolve(jsonrpc::Response::make_error(
              request.id, Error(jsonrpc::INTERNAL_ERROR,
                                "Unknown server-initiated request failure")));
        }
      }).detach();
    });
    return future;
  }

  auto session = session_manager_->getSession(session_id);
  if (!session) {
    return makeReadyResponseFuture(request.id, jsonrpc::INVALID_PARAMS,
                                   "Session not found");
  }

  auto promise = std::make_shared<std::promise<jsonrpc::Response>>();
  auto future = promise->get_future();
  // Answerable only from the session it is put to, by that session's caller.
  ClientRequestCorrelator::Peer asked;
  asked.session = session->getTransportSessionId();
  asked.principal = session->getPrincipal();
  const auto key = ClientRequestCorrelator::keyOf(asked, request.id);
  if (!client_requests_.expect(
          asked, request.id, [this, key, promise](const jsonrpc::Response& r) {
            client_request_deadlines_.erase(key);
            promise->set_value(r);
          })) {
    promise->set_value(jsonrpc::Response::make_error(
        request.id, duplicateQuestionError(request.id)));
    return future;
  }

  auto sent = sendRequestToSession(session, request);
  if (holds_alternative<Error>(sent)) {
    client_requests_.forget(asked, request.id);
    promise->set_value(
        jsonrpc::Response::make_error(request.id, get<Error>(sent)));
    return future;
  }
  ++server_stats_.requests_to_clients;

  if (timeout.count() > 0) {
    auto timer = main_dispatcher_->createTimer([this, key, asked, request,
                                                promise]() {
      if (!client_requests_.forget(asked, request.id)) {
        return;
      }

      ++server_stats_.client_requests_timed_out;
      GOPHER_LOG_WARN("No answer from the client to {} in time",
                      requestIdKeyToString(key.second));
      promise->set_value(jsonrpc::Response::make_error(
          request.id,
          Error(jsonrpc::INTERNAL_ERROR, "the client did not answer in time")));

      main_dispatcher_->post(
          [this, key]() { client_request_deadlines_.erase(key); });
    });
    timer->enableTimer(timeout);
    client_request_deadlines_[key] = std::move(timer);
  }

  return future;
}

bool McpServer::sessionSupportsElicitation(const std::string& session_id,
                                           const std::string& mode) const {
  auto session = session_manager_->getSession(session_id);
  if (!session) {
    return false;
  }
  const auto& elicitation = session->getClientCapabilities().elicitation;
  if (!elicitation.has_value() ||
      !protocolSupportsElicitationMode(session->getNegotiatedProtocolVersion(),
                                       mode)) {
    return false;
  }
  if (mode == "url") {
    return elicitation->url.has_value();
  }
  return elicitation->form.has_value();
}

// Push notifications/resources/updated to every subscriber of the URI
void McpServer::endAllSubscriptions() {
  if (!main_dispatcher_) {
    return;
  }
  // The registry and the streams it writes to belong to the dispatcher
  // thread, so hop if an application called this from one of its own.
  if (!main_dispatcher_->isThreadSafe()) {
    main_dispatcher_->post([this]() { endAllSubscriptions(); });
    return;
  }
  subscriptions_.closeAll();
}

void McpServer::notifyResourceUpdate(const std::string& uri) {
  if (!main_dispatcher_) {
    return;
  }
  // Delivery writes to connections, which is dispatcher-thread work; hop
  // if the application called this from one of its own threads.
  if (!main_dispatcher_->isThreadSafe()) {
    main_dispatcher_->post([this, uri]() { notifyResourceUpdate(uri); });
    return;
  }

  Metadata params;
  params["uri"] = uri;
  jsonrpc::Notification notification("notifications/resources/updated", params);

  // Every subscription that named this resource. In the newest revision
  // this is the only channel such a notice has — there is no standalone
  // stream for it to arrive on.
  json::JsonValue update = json::JsonValue::object();
  update.set("uri", json::JsonValue(uri));
  subscriptions_.publish(protocol::modern::kNotificationResourcesUpdated,
                         update, uri);

  for (const auto& session_id : resource_manager_->getSubscribers(uri)) {
    auto session = session_manager_->getSession(session_id);
    if (!session) {
      // Subscriber's session expired between bookkeeping and fan-out;
      // nothing to deliver to.
      continue;
    }
    auto result = sendNotificationToSession(session, notification);
    if (holds_alternative<std::nullptr_t>(result)) {
      server_stats_.resource_updates_sent++;
    } else {
      GOPHER_LOG_DEBUG("Resource update for {} not delivered to session {}: {}",
                       uri, session_id, get<Error>(result).message);
    }
  }
}

ServerCapabilities McpServer::advertisedNow() const {
  ServerCapabilities capabilities;
  bool tools_list_changed = false;
  bool prompts_list_changed = false;
  bool resources_list_changed = false;
  bool resources_subscribe = false;
  std::map<std::string, json::JsonValue> extensions;
  {
    std::lock_guard<std::mutex> lock(config_mutex_);
    capabilities = config_.capabilities;
    tools_list_changed = config_.tools_list_changed;
    prompts_list_changed = config_.prompts_list_changed;
    resources_list_changed = config_.resources_list_changed;
    resources_subscribe = config_.resources_subscribe;
    extensions = config_.extensions;
  }

  // A server offers what it has registered, whether or not it was also
  // configured to say so: otherwise it would refuse its own features. A
  // capability configured either way is left as configured.
  if (!capabilities.tools.has_value() &&
      ((tool_registry_ && !tool_registry_->empty()) ||
       (handled_capabilities_.load() & kHandlesTools) != 0)) {
    capabilities.tools = mcp::make_optional(ToolsCapability());
  }
  if (!capabilities.prompts.has_value() &&
      ((prompt_registry_ && !prompt_registry_->empty()) ||
       (handled_capabilities_.load() & kHandlesPrompts) != 0)) {
    capabilities.prompts = mcp::make_optional(PromptsCapability());
  }
  if (!capabilities.resources.has_value() &&
      ((resource_manager_ && !resource_manager_->empty()) ||
       (handled_capabilities_.load() & kHandlesResources) != 0)) {
    capabilities.resources =
        mcp::make_optional(variant<bool, ResourcesCapability>(true));
  }

  capabilities = advertisedCapabilities(
      capabilities, tools_list_changed, prompts_list_changed,
      resources_list_changed, resources_subscribe, offersCompletions());

  // A server with task tools supports the Tasks extension, whether or not
  // it was also configured to say so.
  if (has_task_tools_.load() &&
      extensions.count(protocol::tasks::kExtensionId) == 0) {
    extensions[protocol::tasks::kExtensionId] = json::JsonValue::object();
  }
  const json::JsonValue all =
      protocol::extensions::merged(capabilities.extensions, extensions);
  capabilities.extensions = all.keys().empty() ? optional<json::JsonValue>()
                                               : mcp::make_optional(all);
  return capabilities;
}

void McpServer::noteHandled(const std::string& method) {
  // By the same prefixes offers() gates on, so a handler for any method a
  // capability covers counts as offering it, and the two cannot disagree.
  auto under = [&method](const char* prefix) {
    return method.compare(0, std::string(prefix).size(), prefix) == 0;
  };
  if (under("tools/")) {
    handled_capabilities_ |= kHandlesTools;
  } else if (under("prompts/")) {
    handled_capabilities_ |= kHandlesPrompts;
  } else if (under("resources/")) {
    handled_capabilities_ |= kHandlesResources;
  }
}

bool McpServer::offers(const std::string& method) const {
  auto under = [&method](const char* prefix) {
    return method.compare(0, std::string(prefix).size(), prefix) == 0;
  };
  const bool tools = under("tools/");
  const bool prompts = under("prompts/");
  const bool resources = under("resources/");
  const bool logging = method == "logging/setLevel";
  if (protocol::tasks::isTaskMethod(method)) {
    return protocol::extensions::settingsOf(advertisedNow().extensions,
                                            protocol::tasks::kExtensionId)
        .has_value();
  }
  if (!tools && !prompts && !resources && !logging) {
    return true;
  }
  const ServerCapabilities advertised = advertisedNow();
  if (tools) {
    return advertised.tools.has_value() &&
           static_cast<bool>(advertised.tools.value());
  }
  if (prompts) {
    return advertised.prompts.has_value() &&
           static_cast<bool>(advertised.prompts.value());
  }
  if (resources) {
    if (!advertised.resources.has_value()) {
      return false;
    }
    const auto& declared = advertised.resources.value();
    return holds_alternative<ResourcesCapability>(declared) ||
           get<bool>(declared);
  }
  return advertised.logging.has_value() &&
         static_cast<bool>(advertised.logging.value());
}

bool McpServer::advertisesListChanged(ListKind kind) const {
  const ServerCapabilities advertised = advertisedNow();
  switch (kind) {
    case ListKind::Tools:
      return advertised.tools.has_value() &&
             static_cast<bool>(advertised.tools.value()) &&
             advertised.tools->listChanged.value_or(false);
    case ListKind::Prompts:
      return advertised.prompts.has_value() &&
             static_cast<bool>(advertised.prompts.value()) &&
             advertised.prompts->listChanged.value_or(false);
    case ListKind::Resources:
      return advertised.resources.has_value() &&
             holds_alternative<ResourcesCapability>(
                 advertised.resources.value()) &&
             get<ResourcesCapability>(advertised.resources.value())
                 .listChanged.value_or(false);
  }
  return false;
}

void McpServer::notifyListChanged(ListKind kind) {
  // A server that never said it announces changes is not believed to by
  // any client, so saying one would be noise.
  if (!advertisesListChanged(kind) || !main_dispatcher_) {
    return;
  }
  if (!main_dispatcher_->isThreadSafe()) {
    main_dispatcher_->post([this, kind]() { notifyListChanged(kind); });
    return;
  }
  const char* method =
      kind == ListKind::Tools ? protocol::modern::kNotificationToolsListChanged
      : kind == ListKind::Prompts
          ? protocol::modern::kNotificationPromptsListChanged
          : protocol::modern::kNotificationResourcesListChanged;

  // Every subscription that asked for this kind of change; nobody else in
  // the newest revision, where there is no other channel to hear it on.
  subscriptions_.publish(method, json::JsonValue::object());
  // And every client of an earlier revision, through its own channel.
  broadcastNotification(jsonrpc::Notification(method, Metadata()));
}

void McpServer::notifyToolsListChanged() { notifyListChanged(ListKind::Tools); }
void McpServer::notifyPromptsListChanged() {
  notifyListChanged(ListKind::Prompts);
}
void McpServer::notifyResourcesListChanged() {
  notifyListChanged(ListKind::Resources);
}

// Send notification to specific session
VoidResult McpServer::sendNotification(const std::string& session_id,
                                       const jsonrpc::Notification& given) {
  // Sent while handling a request, it belongs to that request's trace.
  const jsonrpc::Notification notification =
      protocol::trace::withContext(given, protocol::trace::current());
  // Already on the dispatcher thread (e.g. called from a tool or request
  // handler): resolve and deliver inline, returning the real result. The
  // old post-and-wait here deadlocked the event loop — the future could
  // only be fulfilled by the very thread that was blocked on it.
  if (main_dispatcher_ && main_dispatcher_->isThreadSafe()) {
    auto session = session_manager_->getSession(session_id);
    if (!session) {
      return makeVoidError(Error(jsonrpc::INVALID_PARAMS, "Session not found"));
    }
    return sendNotificationToSession(session, notification);
  }

  if (!main_dispatcher_) {
    return makeVoidError(Error(jsonrpc::INTERNAL_ERROR, "Server not running"));
  }

  // Off-thread caller (application thread). Resolve the session now (the
  // lookup is mutex-guarded, so it is safe from any thread) purely to
  // report an unknown id synchronously — the common misuse. Then hand the
  // actual delivery to the dispatcher and return WITHOUT blocking on a
  // result future. The previous post-and-wait hung forever if the
  // dispatcher exited (shutdown) before running the task, since the promise
  // would then never be fulfilled. A notification is one-way, so a
  // fire-and-forget hand-off matching notifyResourceUpdate /
  // broadcastNotification is the right contract: success means "accepted
  // for delivery", not "delivered".
  //
  // The delivery task re-resolves the session by id rather than capturing
  // the SessionPtr, so it never pins (or acts on) a session whose
  // connection was freed between this call and the task running.
  if (!session_manager_->getSession(session_id)) {
    return makeVoidError(Error(jsonrpc::INVALID_PARAMS, "Session not found"));
  }
  main_dispatcher_->post([this, session_id, notification]() {
    auto session = session_manager_->getSession(session_id);
    if (session) {
      sendNotificationToSession(session, notification);
    }
  });
  return makeVoidSuccess();
}

// Broadcast notification to all sessions
void McpServer::broadcastNotification(
    const jsonrpc::Notification& notification) {
  // Same threading rule as sendNotification: inline when already on the
  // dispatcher thread, hop otherwise (fire-and-forget — broadcast has no
  // per-recipient result to report).
  if (!main_dispatcher_->isThreadSafe()) {
    main_dispatcher_->post(
        [this, notification]() { broadcastNotification(notification); });
    return;
  }

  // Deliver to each client exactly once through its real push channel.
  // Only two channels can carry a server-initiated message: an HTTP+SSE
  // client's SSE stream (its transport-keyed session) and the stdio
  // connection manager. Connection-keyed sessions are transient aliases of
  // HTTP connections (the SSE GET stream, each one-shot POST) with no push
  // channel of their own — enumerating them here is exactly what used to
  // double-deliver to SSE clients and inject raw JSON into POST exchanges,
  // so they are skipped.
  for (auto& session : session_manager_->getAllSessions()) {
    if (!session->getTransportSessionId().empty()) {
      sendNotificationToSession(session, notification);
    }
  }

  // stdio: a single client reached through its connection manager,
  // independent of whether it has created a session yet.
  for (auto& conn_manager : connection_managers_) {
    if (conn_manager->isConnected()) {
      conn_manager->sendNotification(notification);
    }
  }
}

void McpServer::dropSessionStream(const std::string& session_id,
                                  std::function<void(bool)> done) {
  auto report = [done](bool dropped) {
    if (done) {
      done(dropped);
    }
  };

  if (!http_sse_factory_) {
    // No endpoint of this kind on this listener, so no stream to drop.
    report(false);
    return;
  }
  auto sessions = http_sse_factory_->sessionManagerShared();
  if (!sessions) {
    report(false);
    return;
  }

  // The caller names the session this server knows; the manager knows it
  // under the id the client echoes, which is the one the stream hangs on.
  auto session = session_manager_->getSession(session_id);
  const std::string transport_id =
      session ? session->getTransportSessionId() : session_id;
  if (transport_id.empty()) {
    report(false);
    return;
  }

  if (!main_dispatcher_) {
    report(false);
    return;
  }

  auto dropped = std::make_shared<bool>(false);
  sessions->withSession(
      *main_dispatcher_, transport_id,
      [sessions, dropped](transport::SessionCtx& ctx) {
        auto* stream = transport::StreamableSessionManager::currentStream(ctx);
        if (stream == nullptr) {
          return;
        }
        // Finished on the wire and marked as having no client, together:
        // a stream ended without the second is one the retention window
        // never starts on, and it would hold its id and its replay buffer
        // for as long as the keep-alive connection under it lived.
        *dropped = sessions->endStream(ctx, *stream);
      },
      // Only once that has happened, so nothing said next is routed to a
      // stream that is on its way out rather than queued for the one the
      // client is about to open.
      [report, dropped](bool found) { report(found && *dropped); });
}

VoidResult McpServer::answerWithInput(
    const ResponseStreamPtr& stream,
    const jsonrpc::Request& request,
    SessionContext& session,
    const protocol::modern::NeedsInput& needed) {
  if (!stream) {
    return makeVoidError(
        Error(jsonrpc::INTERNAL_ERROR,
              "nothing to answer on: a handler that needs more input still "
              "has to have somewhere to say so"));
  }
  if (needed.empty()) {
    return makeVoidError(
        Error(jsonrpc::INTERNAL_ERROR,
              "asked for nothing and carried nothing, which tells the caller "
              "to come back with no reason and nothing to come back with"));
  }
  if (!protocol::modern::mayAskForInput(request.method)) {
    // Answering anything else this way would ask a client to retry a
    // request it has no reason to think is retriable.
    return makeVoidError(Error(
        jsonrpc::INTERNAL_ERROR,
        "'" + request.method + "' cannot be answered by asking for input"));
  }

  const std::string declared = protocol::modern::declaredCapabilitiesIn(
      session.getRequestMeta().has_value() ? session.getRequestMeta().value()
                                           : std::string());
  const auto missing =
      protocol::modern::capabilitiesMissingFor(needed.requests, declared);
  if (!missing.empty()) {
    std::string named;
    for (const auto& capability : missing) {
      if (!named.empty()) {
        named += ", ";
      }
      named += capability;
    }
    GOPHER_LOG_DEBUG(
        "refusing to ask a caller for something it did not declare it can "
        "do: {}",
        named);
    return stream->sendRefusal(
        static_cast<int>(http::HttpStatusCode::BadRequest),
        Error(protocol::modern::kMissingRequiredClientCapability,
              "This request needs a client that can " + named),
        protocol::modern::requiredCapabilitiesData(missing));
  }

  // Sealed on the way out when the server holds keys, bound to who is
  // asking and what they asked, so it can be trusted when it comes back.
  protocol::modern::NeedsInput outgoing = needed;
  if (request_state_sealer_ && outgoing.request_state.has_value()) {
    protocol::modern::RequestStateContext bound;
    // The caller of this request, not whoever the session or the stream
    // last saw: a later request from another caller may since have taken
    // over the session, and a handler's own stream knows no one.
    bound.principal = principalOf(request, session, stream);
    bound.method = request.method;
    bound.params = paramsOf(request);
    outgoing.request_state =
        request_state_sealer_->seal(outgoing.request_state.value(), bound);
  }

  // Each request the client is asked to fulfil belongs to this request's
  // trace, as one sent to it directly would.
  json::JsonValue rendered = protocol::modern::renderInputRequired(outgoing);
  const protocol::trace::TraceContext trace =
      protocol::trace::current().empty() ? protocol::trace::fromRequest(request)
                                         : protocol::trace::current();
  if (!trace.empty() &&
      rendered.contains(protocol::modern::kInputRequestsField) &&
      rendered[protocol::modern::kInputRequestsField].isObject()) {
    json::JsonValue asked = rendered[protocol::modern::kInputRequestsField];
    for (const auto& key : asked.keys()) {
      json::JsonValue one = asked[key];
      if (one.isObject()) {
        one.set("params",
                protocol::trace::withContext(
                    one.contains("params") ? one["params"] : json::JsonValue(),
                    trace));
        asked.set(key, one);
      }
    }
    rendered.set(protocol::modern::kInputRequestsField, asked);
  }

  jsonrpc::Response response =
      jsonrpc::Response::success(request.id, jsonrpc::ResponseResult(rendered));
  return stream->sendResponse(response);
}

VoidResult McpServer::askClient(
    const ResponseStreamPtr& stream,
    const jsonrpc::Request& request,
    std::function<void(const jsonrpc::Response&)> on_answer,
    std::chrono::milliseconds timeout) {
  assert((!main_dispatcher_ || main_dispatcher_->isThreadSafe()) &&
         "askClient off dispatcher");

  if (!stream) {
    return makeVoidError(Error(jsonrpc::INTERNAL_ERROR,
                               "cannot ask the client anything without a "
                               "stream to ask on"));
  }
  if (!on_answer) {
    return makeVoidError(
        Error(jsonrpc::INTERNAL_ERROR,
              "a question nobody is waiting for is not a question"));
  }

  // Put to whoever made the request this stream answers, so only they, in
  // the session they made it in, can answer.
  ClientRequestCorrelator::Peer asked;
  asked.session = stream->requestSession();
  asked.principal = stream->requestPrincipal();
  const auto key = ClientRequestCorrelator::keyOf(asked, request.id);

  // Registered before the question goes out, not after: the answer may be
  // on its way back before this function returns, and an answer arriving
  // to nobody is dropped.
  if (!client_requests_.expect(
          asked, request.id,
          [this, key, on_answer](const jsonrpc::Response& response) {
            // Settled, so its deadline is no longer anybody's business. Safe
            // to drop here because this runs from the inbound dispatch, never
            // from inside the timer's own callback.
            client_request_deadlines_.erase(key);
            on_answer(response);
          })) {
    return makeVoidError(duplicateQuestionError(request.id));
  }

  auto sent = stream->sendRequest(request);
  if (holds_alternative<Error>(sent)) {
    client_requests_.forget(asked, request.id);
    return sent;
  }
  ++server_stats_.requests_to_clients;

  if (timeout.count() <= 0 || main_dispatcher_ == nullptr) {
    // No deadline asked for, or nowhere to hang one. Either way the
    // client now holds this request open for as long as it likes.
    return makeVoidSuccess();
  }

  auto timer = main_dispatcher_->createTimer([this, key, asked, request,
                                              on_answer]() {
    // Whoever was waiting has to be told something, and told once. A
    // waiter that is no longer registered was already told by the answer
    // itself, and this has nothing left to do.
    if (!client_requests_.forget(asked, request.id)) {
      return;
    }

    ++server_stats_.client_requests_timed_out;
    GOPHER_LOG_WARN("No answer from the client to {} in time",
                    requestIdKeyToString(key.second));
    on_answer(jsonrpc::Response::make_error(
        request.id,
        Error(jsonrpc::INTERNAL_ERROR, "the client did not answer in time")));

    // Not erased inline: this is running from inside that timer, and a
    // timer must outlive its own callback.
    main_dispatcher_->post(
        [this, key]() { client_request_deadlines_.erase(key); });
  });
  timer->enableTimer(timeout);
  client_request_deadlines_[key] = std::move(timer);
  return makeVoidSuccess();
}

bool McpServer::postToDispatcher(std::function<void()> callback) {
  if (!callback || !main_dispatcher_) {
    return false;
  }
  if (main_dispatcher_->isThreadSafe()) {
    callback();
    return true;
  }
  main_dispatcher_->post(std::move(callback));
  return true;
}

// ApplicationBase overrides
void McpServer::initializeWorker(application::WorkerContext& worker) {
  // Initialize worker-specific resources
  // Each worker can handle requests independently

  worker.getDispatcher().post([this, &worker]() {
    // Worker is ready to handle requests
    // Can process requests from any session
  });
}

void McpServer::setupFilterChain(application::FilterChainBuilder& builder) {
  // Call base class to add standard filters (rate limiting, metrics)
  ApplicationBase::setupFilterChain(builder);

  // Add MCP-specific filters

  // Create JSON-RPC filter using the simplified helper
  // Servers typically use framing for all transports
  // TODO: Make framing configurable based on actual transport endpoints
  bool use_framing = true;
  // Use the dispatcher from the builder
  auto filter_bundle = createJsonRpcFilter(
      *protocol_callbacks_, builder.getDispatcher(), true, use_framing);

  // Add the filter instance
  builder.addFilterInstance(filter_bundle->filter);

  // Keep the bundle alive through a lambda capture
  builder.addFilter([filter_bundle]() -> network::FilterSharedPtr {
    // This lambda keeps filter_bundle alive for the connection lifetime
    return nullptr;
  });

  // Add metrics tracking filter for server statistics
  builder.addFilter([this]() -> network::FilterSharedPtr {
    // Use the base MetricsTrackingFilter for byte counting
    return std::make_shared<application::MetricsTrackingFilter>(
        server_stats_.bytes_received, server_stats_.bytes_sent);
  });

  // Add request validation filter
  if (config_.enable_request_validation) {
    builder.addFilter([this]() -> network::FilterSharedPtr {
      class RequestValidationFilter : public network::NetworkFilterBase {
       public:
        RequestValidationFilter(McpServer& server) : server_(server) {}

        network::FilterStatus onData(Buffer& data, bool end_stream) override {
          // Validate incoming requests
          // Check JSON-RPC format, required fields, etc.
          return network::FilterStatus::Continue;
        }

        network::FilterStatus onWrite(Buffer& data, bool end_stream) override {
          return network::FilterStatus::Continue;
        }

        network::FilterStatus onNewConnection() override {
          return network::FilterStatus::Continue;
        }

       private:
        McpServer& server_;
      };

      return std::make_shared<RequestValidationFilter>(*this);
    });
  }
}

SessionManager::SessionPtr McpServer::getOrCreateSessionFor(
    const MessageDispatchContext& context) {
  // The context is constructed per message by the transport that parsed
  // it and dies when the dispatch returns, so a stale binding is
  // unrepresentable by construction — no consume-and-clear discipline
  // needed, unlike the ambient announce-then-dispatch scheme this
  // replaces.
  //
  // Transport session id wins: for HTTP+SSE each request arrives on a
  // one-shot POST connection, so keying the session on the connection
  // would hand every request a fresh session and silently drop state
  // such as resource subscriptions. The SSE stream id is the identity that
  // actually spans the client's requests — and it is also what the push
  // path needs to find the client's SSE stream.
  const std::string& transport_session_id = context.transportSessionId();
  if (!transport_session_id.empty()) {
    return session_manager_->getOrCreateSessionByTransportId(
        transport_session_id);
  }

  // No origin at all: a context-free legacy dispatch. A null-keyed
  // session can never be found again by getSessionByConnection, so
  // creating one per message would leak an unretrievable session per
  // message until max_sessions starves every transport. Keep exactly one
  // shared session for this path instead — which also preserves a legacy
  // client's initialize/subscription state across messages. Re-create it
  // only if the expiry sweep removed it.
  if (context.originConnection() == nullptr) {
    if (!legacy_session_ ||
        !session_manager_->getSession(legacy_session_->getId())) {
      legacy_session_ = session_manager_->createSession(nullptr);
    }
    return legacy_session_;
  }

  // Connection-keyed fallback for transports where the connection is
  // long-lived (stdio) or there is no transport session concept. The
  // origin comes from the message itself, so interleaved reads from
  // concurrent connections each land in their own session.
  auto session =
      session_manager_->getSessionByConnection(context.originConnection());
  if (!session) {
    session = session_manager_->createSession(context.originConnection());
  }
  return session;
}

// Reply path for messages that arrived through the context-free legacy
// hooks. The "no origin" half of the contract (null connection, empty
// transport session id) is inherited from NullMessageDispatchContext so
// it is defined in exactly one place; only the reply path differs: fall
// back to the first connected stdio manager — the historical degraded
// behavior — and fail loudly when there is none, instead of writing to
// an unrelated connection.
// ===== ClientRequestCorrelator =====

bool ClientRequestCorrelator::expect(const Peer& peer,
                                     const RequestId& id,
                                     Waiter waiter) {
  if (!waiter) {
    return false;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  Question question;
  question.principal = peer.principal;
  question.waiter = std::move(waiter);
  return waiters_.emplace(keyOf(peer, id), std::move(question)).second;
}

bool ClientRequestCorrelator::deliver(const Peer& peer,
                                      const jsonrpc::Response& response) {
  Waiter waiter;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = waiters_.find(keyOf(peer, response.id));
    if (it == waiters_.end()) {
      return false;
    }
    // In the right session but from someone else: not an answer, and not a
    // reason for the rightful one to be turned away when it comes.
    if (it->second.principal != peer.principal) {
      return false;
    }
    // Take the waiter out before running it: it is entitled to register
    // another request, and it must not be invoked twice for one answer.
    waiter = std::move(it->second.waiter);
    waiters_.erase(it);
  }
  waiter(response);
  return true;
}

bool ClientRequestCorrelator::forget(const Peer& peer, const RequestId& id) {
  std::lock_guard<std::mutex> lock(mutex_);
  return waiters_.erase(keyOf(peer, id)) > 0;
}

size_t ClientRequestCorrelator::pending() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return waiters_.size();
}

class McpServer::LegacyDispatchContext : public NullMessageDispatchContext {
 public:
  explicit LegacyDispatchContext(McpServer& server) : server_(server) {}

  VoidResult sendResponse(const jsonrpc::Response& response) override {
    for (auto& conn_manager : server_.connection_managers_) {
      if (conn_manager->isConnected()) {
        return conn_manager->sendResponse(response);
      }
    }
    Error err;
    err.code = jsonrpc::INTERNAL_ERROR;
    err.message = "no dispatch context and no connected transport";
    return makeVoidError(err);
  }

 private:
  McpServer& server_;
};

// McpProtocolCallbacks overrides
void McpServer::onRequest(const jsonrpc::Request& request) {
  // Context-free legacy entry: the producer did not say where the message
  // came from. Every in-tree transport dispatches through
  // onRequestWithContext; reaching this path means an external producer
  // has not been migrated, so route replies through the degraded legacy
  // fallback rather than guessing at a connection. Warn once per server —
  // a legacy producer hits this on every message, and repeating the same
  // warning per message is flooding, not signal.
  if (!legacy_dispatch_warned_) {
    legacy_dispatch_warned_ = true;
    GOPHER_LOG_WARN(
        "Request '{}' dispatched without origin context; session and reply "
        "routing degraded to the legacy transport fallback (warned once; "
        "further context-free dispatches log at debug)",
        request.method);
  } else {
    GOPHER_LOG_DEBUG("Context-free dispatch of request '{}'", request.method);
  }
  LegacyDispatchContext context(*this);
  onRequestWithContext(request, context);
}

void McpServer::onRequestWithContext(const jsonrpc::Request& request,
                                     MessageDispatchContext& context) {
  // A retry bringing back a sealed requestState. It is opened here, before
  // anything else sees the request, and a handler is only ever shown the
  // state it sealed: one that does not open was edited, expired, issued to
  // someone else or for another request, and none of those is told apart
  // to the caller.
  if (request_state_sealer_) {
    const json::JsonValue params = paramsOf(request);
    if (params.isObject() && params.contains("requestState")) {
      optional<std::string> opened;
      if (params["requestState"].isString()) {
        protocol::modern::RequestStateContext bound;
        bound.principal = context.principal();
        bound.method = request.method;
        bound.params = params;
        opened = request_state_sealer_->open(params["requestState"].getString(),
                                             bound);
      }
      if (!opened.has_value()) {
        server_stats_.requests_failed++;
        GOPHER_LOG_DEBUG("refusing a {} retry whose requestState did not open",
                         request.method);
        auto sent = context.sendResponse(jsonrpc::Response::make_error(
            request.id,
            Error(jsonrpc::INVALID_PARAMS, "Invalid requestState")));
        if (holds_alternative<Error>(sent)) {
          GOPHER_LOG_ERROR("Failed to refuse '{}': {}", request.method,
                           get<Error>(sent).message);
        }
        return;
      }
      jsonrpc::Request verified = request;
      json::JsonValue verified_params = params;
      verified_params.set("requestState", json::JsonValue(opened.value()));
      verified.params_json = mcp::make_optional(verified_params);
      if (verified.params.has_value()) {
        (*verified.params)["requestState"] = opened.value();
      }
      dispatchRequest(verified, context);
      return;
    }
  }
  dispatchRequest(request, context);
}

void McpServer::dispatchRequest(const jsonrpc::Request& request,
                                MessageDispatchContext& context) {
  GOPHER_LOG_DEBUG("McpServer::onRequest called with method: {}",
                   request.method);
  GOPHER_LOG_FLOW_DEBUG(
      "MCP server dispatch request method={} transport_session={}",
      request.method,
      context.transportSessionId().empty() ? "<none>"
                                           : context.transportSessionId());

  // Handle request in dispatcher context - already in dispatcher
  server_stats_.requests_total++;

  // Resolve the session for this request: transport session id first
  // (durable across HTTP+SSE POST connections), origin connection as
  // fallback.
  auto session = getOrCreateSessionFor(context);

  if (!session) {
    // Max sessions reached. Reply on the requester's own return path —
    // the context pins it to the connection the request arrived on.
    server_stats_.requests_failed++;
    auto response = jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INTERNAL_ERROR, "Max sessions reached"));

    auto send_result = context.sendResponse(response);
    if (holds_alternative<Error>(send_result)) {
      GOPHER_LOG_ERROR("Failed to send max-sessions error response: {}",
                       get<Error>(send_result).message);
    }
    return;
  }

  session->updateActivity();

  // The trace this request belongs to, as its _meta says: current while
  // it is handled, so what the handler sends carries it on, and handed to
  // the application's tracer with the outcome. A malformed context is
  // ignored, never a reason to refuse the request.
  const protocol::trace::TraceContext trace =
      protocol::trace::fromRequest(request);
  protocol::trace::TraceScope trace_scope(trace);
  std::shared_ptr<protocol::trace::Span> span;
  {
    protocol::trace::SpanHook hook;
    {
      std::lock_guard<std::mutex> lock(config_mutex_);
      hook = config_.span_hook;
    }
    if (hook) {
      protocol::trace::SpanStart start;
      start.kind = protocol::trace::SpanKind::Server;
      start.method = request.method;
      start.context = trace;
      span = std::make_shared<protocol::trace::Span>(hook, start);
    }
  }

  // Track this request for potential cancellation, under its session: an
  // id is unique only within one.
  auto pending_req = std::make_shared<PendingRequest>();
  pending_req->id = request.id;
  pending_req->session_id = session->getId();
  pending_req->principal = context.principal();
  pending_req->start_time = std::chrono::steady_clock::now();
  {
    std::lock_guard<std::mutex> lock(pending_requests_mutex_);
    pending_requests_[pendingKeyOf(session->getId(), request.id)] = pending_req;
  }
  const CancellationPtr cancellation = pending_req->cancellation;
  session->setCancellation(cancellation);

  // What the request said about itself, for every method rather than for
  // tool calls alone: in the era with no introduction this is where a
  // caller declares what it can do, and a handler deciding whether it may
  // ask for anything has nowhere else to read it. Cleared when absent, so
  // one request's metadata never stands in for another's.
  if (request.params.has_value()) {
    const auto& params = request.params.value();
    auto meta = params.find("_meta");
    if (meta != params.end() && holds_alternative<std::string>(meta->second)) {
      session->setRequestMeta(
          mcp::make_optional(get<std::string>(meta->second)));
    } else {
      session->setRequestMeta(nullopt);
    }
  } else {
    session->setRequestMeta(nullopt);
  }
  session->setPrincipal(context.principal());

  // A handler registered as streaming gets somewhere to report progress on
  // its way to an answer. Attached to the session only for the length of
  // this dispatch: a stream belongs to the request that opened it, and one
  // left behind would collect the next request's output.
  ResponseStreamPtr stream;
  if (streamingFor(request) != StreamingMode::None) {
    stream = context.beginResponseStream();
    if (stream) {
      // A disconnect cancels the request where the transport says it
      // does, which in 2026-07-28 is any disconnect from its stream.
      stream->onCancelled([cancellation]() { cancellation->cancel(); });
      stream->setRequestPrincipal(context.principal());
      stream->setRequestSession(context.transportSessionId());
      if (!trace.empty()) {
        stream = std::make_shared<TracingStream>(stream, trace);
        stream->setRequestPrincipal(context.principal());
        stream->setRequestSession(context.transportSessionId());
      }
    }
    session->setResponseStream(stream);
  }

  // A handler that answers later takes the request off this thread's
  // hands entirely: nothing is sent on its behalf here, and the dispatch
  // ends with the client still waiting on a stream somebody else holds.
  // A method of another era is not found rather than found and refused.
  // Skipping the lookup is what makes that true: anything else here
  // answers for a handler this caller has no business reaching, and the
  // nearest such answer — that this transport cannot hold an answer open
  // — describes the wrong thing entirely.
  // A built-in method whose capability this server doesn't advertise is
  // not found, whatever is registered for it: a client is only to use
  // what it was told is there.
  const bool offered = offers(request.method);

  AsyncRequestHandler async_handler;
  if (offered && (!protocol::modern::isEraOnlyMethod(request.method) ||
                  isModernRequest(request))) {
    std::lock_guard<std::mutex> lock(handlers_mutex_);
    auto it = async_request_handlers_.find(request.method);
    if (it != async_request_handlers_.end()) {
      async_handler = it->second;
    }
  }

  if (async_handler && !stream) {
    // Nothing here can hold an answer open. A transport that answers a
    // request with exactly one message has no handle that outlives this
    // dispatch, so a handler answering later would answer into nothing
    // and the client would wait for a reply that was never going to
    // come. Refused now, on the return path that is still good, rather
    // than accepted and abandoned.
    server_stats_.requests_failed++;
    GOPHER_LOG_ERROR(
        "'{}' is registered to answer later, and this transport cannot hold "
        "an answer open; refusing rather than leaving the caller waiting",
        request.method);
    auto refusal = jsonrpc::Response::make_error(
        request.id,
        Error(jsonrpc::INTERNAL_ERROR,
              "This method answers asynchronously, which this transport "
              "cannot carry"));
    auto sent = context.sendResponse(refusal);
    if (holds_alternative<Error>(sent)) {
      GOPHER_LOG_ERROR("Failed to refuse '{}': {}", request.method,
                       get<Error>(sent).message);
    }
    if (span) {
      span->end(refusal.error);
    }
    forgetPendingRequest(pendingKeyOf(session->getId(), request.id));
    return;
  }

  // Caching hints, for the results the newest revision lets a client cache.
  // Settled for this request whichever way it is answered.
  CacheHintPolicy cache_hints;
  cache_hints.cacheable = isCacheableMethod(request.method);
  cache_hints.modern = isModernRequest(request);
  {
    std::lock_guard<std::mutex> lock(config_mutex_);
    if (cache_hints.cacheable) {
      auto it = config_.cache_hints.find(request.method);
      if (it != config_.cache_hints.end()) {
        cache_hints.hint = it->second;
      }
    }
    // With no handshake to say it in, a server of this revision names
    // itself on every result.
    if (cache_hints.modern && config_.send_server_info) {
      cache_hints.server_info = mcp::make_optional(serverInfoOf(config_));
    }
  }

  if (async_handler) {
    // The stream leaves the session for the same reason it was ever
    // attached: it belongs to this request, and this request is not over.
    session->setResponseStream(nullptr);

    const std::string pending_key = pendingKeyOf(session->getId(), request.id);
    auto answer = std::make_shared<DeferredAnswer>(
        stream,
        [this, pending_key, span](const optional<Error>& error) {
          if (span) {
            span->end(error);
          }
          forgetPendingRequest(pending_key);
        },
        cache_hints, cancellation);
    // The caller of this request, kept with its answer: the session will
    // have served others by the time a deferred answer comes.
    answer->setRequestPrincipal(context.principal());
    answer->setRequestSession(context.transportSessionId());

    // A cancelled request is over whether or not its handler ever answers,
    // and one that never does — a subscription whose client closed the
    // stream — must not stay in flight. Held weakly: the answer already
    // holds the cancellation, and the handler decides how long it lives.
    std::weak_ptr<DeferredAnswer> settling = answer;
    cancellation->onCancelled([settling]() {
      if (auto pending = settling.lock()) {
        pending->abandon();
      }
    });

    try {
      async_handler(request, *session, answer);
      server_stats_.requests_success++;
    } catch (const std::exception& e) {
      server_stats_.requests_failed++;
      GOPHER_LOG_ERROR("Deferred handler for {} threw: {}", request.method,
                       e.what());
      answer->sendResponse(jsonrpc::Response::make_error(
          request.id, Error(jsonrpc::INTERNAL_ERROR, e.what())));
    } catch (...) {
      server_stats_.requests_failed++;
      GOPHER_LOG_ERROR("Deferred handler for {} threw", request.method);
      answer->sendResponse(jsonrpc::Response::make_error(
          request.id, Error(jsonrpc::INTERNAL_ERROR, "Internal error")));
    }
    // Kept by the handler if it wants it: the session goes on to serve
    // other requests.
    session->setCancellation(nullptr);
    return;
  }

  // Route request to appropriate handler
  jsonrpc::Response response;

  if (!offered) {
    response = jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::METHOD_NOT_FOUND,
                          "Method not found: " + request.method));
    server_stats_.requests_invalid++;
  } else {
    std::lock_guard<std::mutex> lock(handlers_mutex_);
    auto it = request_handlers_.find(request.method);
    if (it != request_handlers_.end()) {
      // Custom handler registered
      try {
        response = it->second(request, *session);
        server_stats_.requests_success++;
      } catch (const std::exception& e) {
        response = jsonrpc::Response::make_error(
            request.id, Error(jsonrpc::INTERNAL_ERROR, e.what()));
        server_stats_.requests_failed++;
      } catch (...) {
        response = jsonrpc::Response::make_error(
            request.id, Error(jsonrpc::INTERNAL_ERROR, "Internal error"));
        server_stats_.requests_failed++;
      }
    } else {
      // A handler that throws still owes this request an answer, with its
      // id, and the request still has to be forgotten below. Let through,
      // the exception would skip both.
      try {
        // Check built-in handlers
        if (request.method == "initialize") {
          response = handleInitialize(request, *session);
        } else if (request.method == "ping") {
          response = handlePing(request, *session);
        } else if (request.method == "resources/list") {
          response = handleListResources(request, *session);
        } else if (request.method == "resources/templates/list") {
          response = handleListResourceTemplates(request, *session);
        } else if (request.method == "resources/read") {
          response = handleReadResource(request, *session);
        } else if (protocol::modern::isReplacedInModernEra(request.method) &&
                   isModernRequest(request)) {
          // Replaced in this era by a subscription, which is a request
          // whose answer never comes. Served here as well, a caller would
          // have two ways to ask for one thing, and this server would be
          // keeping two sets of subscribers that know nothing of each
          // other.
          response = jsonrpc::Response::make_error(
              request.id, Error(jsonrpc::METHOD_NOT_FOUND,
                                "Method not found: " + request.method));
        } else if (request.method == "resources/subscribe") {
          response = handleSubscribe(request, *session);
        } else if (request.method == "resources/unsubscribe") {
          response = handleUnsubscribe(request, *session);
        } else if (request.method == "tools/list") {
          response = handleListTools(request, *session);
        } else if (request.method == "tools/call") {
          GOPHER_LOG_DEBUG("Calling handleCallTool for request");
          response = handleCallTool(request, *session);
          GOPHER_LOG_DEBUG("handleCallTool returned");
        } else if (request.method == "prompts/list") {
          response = handleListPrompts(request, *session);
        } else if (request.method == "prompts/get") {
          response = handleGetPrompt(request, *session);
        } else if (request.method == "completion/complete") {
          response = handleComplete(request, *session);
        } else if (protocol::tasks::isTaskMethod(request.method)) {
          response = handleTaskMethod(request, *session);
        } else if (request.method == protocol::modern::kMethodServerDiscover) {
          response = handleDiscover(request, *session);
        } else {
          // Method not found
          response = jsonrpc::Response::make_error(
              request.id, Error(jsonrpc::METHOD_NOT_FOUND,
                                "Method not found: " + request.method));
          server_stats_.requests_invalid++;
        }
      } catch (const std::exception& e) {
        // The exception's text is for the log: it can describe the server's
        // internals, so the client is told only that the request failed.
        GOPHER_LOG_ERROR("Handler for {} threw: {}", request.method, e.what());
        response = jsonrpc::Response::make_error(
            request.id, Error(jsonrpc::INTERNAL_ERROR, "Internal error"));
        server_stats_.requests_failed++;
      } catch (...) {
        GOPHER_LOG_ERROR("Handler for {} threw", request.method);
        response = jsonrpc::Response::make_error(
            request.id, Error(jsonrpc::INTERNAL_ERROR, "Internal error"));
        server_stats_.requests_failed++;
      }
    }
  }

  // Send the response along the request's own return path. The context
  // pins the origin connection and its transport's framing, so concurrent
  // connections cannot cross-wire replies and a single dispatch can never
  // fan out to an unrelated transport. A failed send is surfaced instead
  // of silently dropped.
  GOPHER_LOG_DEBUG("Sending response for request id: {}",
                   holds_alternative<std::string>(request.id)
                       ? get<std::string>(request.id)
                       : std::to_string(get<int64_t>(request.id)));

  session->setResponseStream(nullptr);
  session->setCancellation(nullptr);

  // The answer to a cancelled request is not sent: the client has said it
  // no longer wants one.
  if (cancellation->isCancelled()) {
    GOPHER_LOG_DEBUG("not answering cancelled request {}", request.method);
    if (span) {
      span->end(mcp::make_optional(
          Error(jsonrpc::REQUEST_CANCELLED, "the request was cancelled")));
    }
    forgetPendingRequest(pendingKeyOf(session->getId(), request.id));
    return;
  }

  cache_hints.apply(response);

  // Down the same stream the progress went, when there was one: the
  // response is the last thing on it, and a second path out would leave
  // the stream open with the client still waiting.
  auto send_result =
      stream ? stream->sendResponse(response) : context.sendResponse(response);
  if (span) {
    span->end(response.error);
  }
  if (holds_alternative<Error>(send_result)) {
    server_stats_.errors_total++;
    GOPHER_LOG_ERROR("Failed to send response for request id {}: {}",
                     holds_alternative<std::string>(request.id)
                         ? get<std::string>(request.id)
                         : std::to_string(get<int64_t>(request.id)),
                     get<Error>(send_result).message);
  }

  // Remove request from pending list
  {
    std::lock_guard<std::mutex> lock(pending_requests_mutex_);
    pending_requests_.erase(pendingKeyOf(session->getId(), request.id));
  }
}

void McpServer::onNotification(const jsonrpc::Notification& notification) {
  // Context-free legacy entry; see onRequest for why this is degraded and
  // why the warning fires only once per server.
  if (!legacy_dispatch_warned_) {
    legacy_dispatch_warned_ = true;
    GOPHER_LOG_WARN(
        "Notification '{}' dispatched without origin context; session "
        "resolution degraded to the legacy transport fallback (warned once; "
        "further context-free dispatches log at debug)",
        notification.method);
  } else {
    GOPHER_LOG_DEBUG("Context-free dispatch of notification '{}'",
                     notification.method);
  }
  LegacyDispatchContext context(*this);
  onNotificationWithContext(notification, context);
}

void McpServer::onNotificationWithContext(
    const jsonrpc::Notification& notification,
    MessageDispatchContext& context) {
  GOPHER_LOG_FLOW_DEBUG(
      "MCP server dispatch notification method={} transport_session={}",
      notification.method,
      context.transportSessionId().empty() ? "<none>"
                                           : context.transportSessionId());

  // Handle notification in dispatcher context
  server_stats_.notifications_total++;

  // Resolve the session the same way requests do, so a notification sent
  // on a fresh POST connection still lands in the subscriber's session.
  auto session = getOrCreateSessionFor(context);
  if (!session) {
    return;  // Can't process notification without session
  }

  session->updateActivity();

  // Marked before any handler runs, so a handler for this notification
  // sees the handshake as over, which is what the notification says.
  if (notification.method == "notifications/initialized") {
    session->setInitialized(true);
  }

  // Route notification to appropriate handler
  {
    std::lock_guard<std::mutex> lock(handlers_mutex_);
    auto it = notification_handlers_.find(notification.method);
    if (it != notification_handlers_.end()) {
      try {
        it->second(notification, *session);
      } catch (const std::exception& e) {
        // Log error but don't send response for notifications
        server_stats_.errors_total++;
      }
    }
  }

  // Handle built-in notifications
  if (notification.method == "notifications/cancelled") {
    // The client no longer wants the answer to a request it sent. Read
    // off the wire rather than the flat map, which would turn a string id
    // that looks like a number into one, and name another request.
    json::JsonValue params = json::JsonValue::object();
    if (notification.params_json.has_value()) {
      params = notification.params_json.value();
    } else if (notification.params.has_value()) {
      params = json::metadataToExactJson(notification.params.value());
    }
    if (!params.isObject() || !params.contains("requestId")) {
      return;
    }
    const auto& id = params["requestId"];
    RequestId cancelled;
    if (id.isString()) {
      cancelled = RequestId(id.getString());
    } else if (id.isInteger()) {
      cancelled = RequestId(id.getInt64());
    } else {
      return;
    }
    // Only a request this session sent: an id is unique within one.
    auto cancellation = cancellationOf(session->getId(), cancelled);
    if (cancellation && cancellation->cancel()) {
      GOPHER_LOG_DEBUG("request {} cancelled by the client",
                       requestIdKeyToString(requestIdKey(cancelled)));
    }
  }
}

void McpServer::onResponse(const jsonrpc::Response& response) {
  // No origin: only a question put to a client with neither session nor
  // principal can be answered this way.
  deliverClientResponse(ClientRequestCorrelator::Peer(), response);
}

void McpServer::onResponseWithContext(const jsonrpc::Response& response,
                                      MessageDispatchContext& context) {
  ClientRequestCorrelator::Peer from;
  from.session = context.transportSessionId();
  from.principal = context.principal();
  deliverClientResponse(from, response);
}

void McpServer::deliverClientResponse(const ClientRequestCorrelator::Peer& from,
                                      const jsonrpc::Response& response) {
  // A response arriving here is the answer to something this server asked a
  // client. Hand it to whoever asked; if nobody did, say so rather than
  // letting it disappear — an unmatched answer means either a confused peer,
  // a waiter released too early, or a client answering a question that was
  // not put to it, and all are worth seeing.
  if (client_requests_.deliver(from, response)) {
    return;
  }

  server_stats_.responses_unmatched++;
  GOPHER_LOG_WARN("Dropping a client response nothing was waiting for: id={}",
                  requestIdKeyToString(requestIdKey(response.id)));
}

void McpServer::onConnectionEvent(network::ConnectionEvent event) {
  // Stats-only path. Per-connection cleanup lives in
  // onConnectionLifecycleEvent, invoked by the ConnectionLifecycleCallbacks
  // adapter which carries the closing connection's identity. This function
  // still runs for stdio transports (reached via ServerProtocolCallbacks)
  // where there is no active_connections_ entry to unwind.
  switch (event) {
    case network::ConnectionEvent::Connected:
    case network::ConnectionEvent::ConnectedZeroRtt:
      server_stats_.connections_total++;
      server_stats_.connections_active++;
      break;
    case network::ConnectionEvent::RemoteClose:
    case network::ConnectionEvent::LocalClose:
      server_stats_.connections_active--;
      break;
  }
}

void McpServer::onConnectionLifecycleEvent(network::Connection* connection,
                                           network::ConnectionEvent event) {
  // Connection events fire from the connection's own callback loop, which is
  // the dispatcher thread. Enforcing this here catches any accidental
  // off-thread callers introduced later.
  assert(main_dispatcher_ && main_dispatcher_->isThreadSafe() &&
         "onConnectionLifecycleEvent off dispatcher");
  // Runs in dispatcher thread via the per-connection adapter.
  //
  // Only close events reach us here in practice. ConnectionImpl does not
  // raise Connected for server-accepted sockets (it is raised only from
  // the client-side connect-completion path), so a Connected case would
  // be dead code. The matching connections_total/connections_active
  // increment lives in onNewConnection, which is the server-side
  // equivalent checkpoint.
  switch (event) {
    case network::ConnectionEvent::Connected:
    case network::ConnectionEvent::ConnectedZeroRtt:
      return;
    case network::ConnectionEvent::RemoteClose:
    case network::ConnectionEvent::LocalClose:
      break;
  }

  server_stats_.connections_active--;

  // If the closing connection carried an SSE stream, drop its registry
  // entry NOW — the entry holds a raw Connection* and this is the last
  // moment it is guaranteed valid (the filter destructor, the other
  // removal path, can run long after because the factory keeps filters
  // alive). A stale entry would make the next push a write into freed
  // memory. Removal fires the registry's session-closed callback, which
  // releases the MCP session keyed on the stream and its subscriptions.
  if (http_sse_factory_) {
    http_sse_factory_->sseRegistry().removeConnection(connection);
  }

  // Tear down session state keyed by the actual closing connection.
  // Transport-keyed sessions (HTTP+SSE) are untouched here by design: they
  // are created with a null connection, live across many short POST
  // connections, and are released by the SSE registry's session-closed
  // callback when their stream ends.
  if (session_manager_) {
    auto session = session_manager_->removeSessionByConnection(connection);
    if (session && resource_manager_) {
      resource_manager_->releaseSession(*session);
    }
  }
  {
    std::lock_guard<std::mutex> lock(connection_sessions_mutex_);
    connection_sessions_.erase(connection);
  }

  // Hand both the ConnectionPtr and the lifecycle adapter to the dispatcher's
  // deferred-delete queue. We are currently inside the adapter's onEvent(),
  // and the connection is iterating its own callback list — destroying either
  // synchronously would be a use-after-free. deferredDelete drains after the
  // current callback stack unwinds.
  //
  // Skip container unwinding if we're past shutdown: during ~McpServer the
  // containers themselves are being destroyed, and mutating them from a
  // close-triggered callback would be UB. Shutdown already sets this flag
  // before the destructor starts tearing members down.
  if (server_running_) {
    for (auto it = active_connections_.begin(); it != active_connections_.end();
         ++it) {
      if (it->get() == connection) {
        main_dispatcher_->deferredDelete(std::move(*it));
        active_connections_.erase(it);
        break;
      }
    }
    auto cb_it = lifecycle_callbacks_.find(connection);
    if (cb_it != lifecycle_callbacks_.end()) {
      main_dispatcher_->deferredDelete(std::move(cb_it->second));
      lifecycle_callbacks_.erase(cb_it);
    }
  }
}

void McpServer::onError(const Error& error) {
  server_stats_.errors_total++;

  // Log error with context
  trackFailure(application::FailureReason(
      application::FailureReason::Type::ProtocolError, error.message));
}

// Built-in request handlers
void McpServer::registerBuiltinHandlers() {
  // Most built-ins are answered directly in onRequestWithContext. This
  // one cannot be: its answer is a stream that stays open, and the
  // response its request is waiting for arrives only when the
  // subscription ends. So it is registered as a handler that answers
  // later and, ordinarily, never.
  registerAsyncRequestHandler(
      protocol::modern::kMethodSubscriptionsListen,
      [this](const jsonrpc::Request& request, SessionContext& session,
             const ResponseStreamPtr& stream) {
        if (!stream) {
          return;
        }

        auto filter = NotificationFilter::parse(paramsOf(request));
        // Task changes only for a caller that declared the Tasks
        // extension, and only about its own tasks: the acknowledgement
        // names those this server agreed to.
        if (!filter.task_ids.empty()) {
          if (!session.clientHasExtension(protocol::tasks::kExtensionId)) {
            stream->sendResponse(tasksExtensionRequired(request.id));
            return;
          }
          std::vector<std::string> owned;
          for (const auto& id : filter.task_ids) {
            const auto owner = taskOwnerOf(session);
            if (owner.has_value() && task_store_->owns(owner.value(), id)) {
              owned.push_back(id);
            }
          }
          filter.task_ids = owned;
        }
        // Held under who asked as well as what they called it: the id a
        // subscription answers to is one its own client chose, and two
        // clients each numbering their requests from one is ordinary.
        if (!subscriptions_.open(session.getId(), request.id, stream, filter)) {
          stream->sendResponse(jsonrpc::Response::make_error(
              request.id, Error(jsonrpc::INVALID_REQUEST,
                                "this subscription could not be opened")));
        }
      },
      // A subscription is a stream. A client that cannot read one cannot
      // have a subscription, and is better told so than given a request
      // that never answers.
      StreamingMode::Required);
}

jsonrpc::Response McpServer::handleInitialize(const jsonrpc::Request& request,
                                              SessionContext& session) {
  std::string instructions;
  std::string protocol_version;
  json::JsonValue server_info;
  std::function<std::string(const jsonrpc::Request&, SessionContext&)>
      instructions_provider;
  {
    std::lock_guard<std::mutex> lock(config_mutex_);
    instructions = config_.instructions;
    protocol_version = config_.protocol_version;
    server_info = serverInfoOf(config_);
    instructions_provider = config_.instructions_provider;
  }

  // A new handshake: not over again until the client says it is.
  session.setInitialized(false);

  // Read the revision the client asked for. Anything missing or of the
  // wrong type leaves this empty, which negotiates to our newest.
  std::string requested_version;
  if (request.params.has_value()) {
    auto params = request.params.value();
    requested_version = stringMetadataValue(params, "protocolVersion");
    session.setClientCapabilities(
        clientCapabilitiesFromInitializeParams(params));
    const std::string raw_client_info =
        stringMetadataValue(params, "clientInfo");
    if (!raw_client_info.empty()) {
      try {
        const json::JsonValue json = json::JsonValue::parse(raw_client_info);
        if (json.isObject()) {
          session.setClientInfo(
              mcp::make_optional(json::from_json<Implementation>(json)));
        }
      } catch (const std::exception&) {
      }
    }
  }

  // Negotiate against the revisions we can serve. An empty list means the
  // single configured version is all we speak.
  //
  // Never a modern one, whatever this server also serves: that era has no
  // handshake, so a client that introduced itself cannot speak it, and
  // answering an introduction that named no version with the newest thing
  // on the list would hand such a client a revision with no way to use
  // it.
  std::vector<std::string> supported = transport::handshakeProtocolVersions(
      transport::servedProtocolVersions(config_.streamable_http));
  if (supported.empty()) {
    supported.push_back(protocol_version.empty()
                            ? protocol::kDefaultProtocolVersion
                            : protocol_version);
  }

  const std::string negotiated =
      protocol::negotiateProtocolVersion(requested_version, supported);

  // Remember what was agreed. Later decisions on this session turn on the
  // revision actually negotiated, not on the configured default or on
  // re-deriving it from a header.
  session.setProtocolVersion(negotiated);

  if (instructions_provider) {
    std::string provided_instructions = instructions_provider(request, session);
    if (!provided_instructions.empty()) {
      instructions = std::move(provided_instructions);
    }
  }

  // Build initialize result as proper nested JSON structure
  // MCP protocol requires nested objects, not flattened dot notation
  json::JsonValue result_json;
  result_json["protocolVersion"] = negotiated;

  result_json["serverInfo"] = std::move(server_info);

  result_json["capabilities"] = json::to_json(advertisedNow());

  // Add instructions if present
  if (!instructions.empty()) {
    result_json["instructions"] = instructions;
  }

  // Return response with JSON result directly
  return jsonrpc::Response::success(request.id,
                                    jsonrpc::ResponseResult(result_json));
}

jsonrpc::Response McpServer::handleDiscover(const jsonrpc::Request& request,
                                            SessionContext& session) {
  (void)session;
  std::string instructions;
  const ServerCapabilities capabilities = advertisedNow();
  {
    std::lock_guard<std::mutex> lock(config_mutex_);
    instructions = config_.instructions;
  }

  // What a client would otherwise have learned from an introduction. In
  // the era that has none this is the only way to ask, which is why it is
  // served whichever era asked: a method being new does not make it
  // modern-only, and a classic client is entitled to the same answer.
  json::JsonValue result = json::JsonValue::object();

  json::JsonValue versions = json::JsonValue::array();
  for (const auto& version :
       transport::servedProtocolVersions(config_.streamable_http)) {
    versions.push_back(json::JsonValue(version));
  }
  if (versions.size() == 0) {
    versions.push_back(json::JsonValue(config_.protocol_version));
  }
  result.set("supportedVersions", versions);

  result.set("capabilities", json::to_json(capabilities));

  if (!instructions.empty()) {
    result.set("instructions", json::JsonValue(instructions));
  }

  // Named under the metadata key rather than as a field of its own: with
  // no handshake, this is where a server says what it is.
  json::JsonValue meta = json::JsonValue::object();
  meta.set(protocol::modern::kMetaServerInfo, serverInfoOf(config_));
  result.set("_meta", meta);

  return jsonrpc::Response::success(request.id,
                                    jsonrpc::ResponseResult(result));
}

jsonrpc::Response McpServer::handlePing(const jsonrpc::Request& request,
                                        SessionContext& session) {
  // An empty result and nothing else, as the spec requires of a ping.
  (void)session;
  return jsonrpc::Response::success(
      request.id, jsonrpc::ResponseResult(json::JsonValue::object()));
}

jsonrpc::Response McpServer::handleListResources(
    const jsonrpc::Request& request, SessionContext& session) {
  optional<Cursor> cursor;
  if (!cursorOf(request, &cursor)) {
    return invalidCursor(request);
  }
  ListResourcesResult result;
  try {
    result = resource_manager_->listResources(
        cursor, config_.list_page_sizes.resources);
  } catch (const InvalidCursor&) {
    return invalidCursor(request);
  }
  return jsonrpc::Response::success(request.id,
                                    jsonrpc::ResponseResult(result));
}

jsonrpc::Response McpServer::handleListResourceTemplates(
    const jsonrpc::Request& request, SessionContext& session) {
  (void)session;
  optional<Cursor> cursor;
  if (!cursorOf(request, &cursor)) {
    return invalidCursor(request);
  }
  ListResourceTemplatesResult result;
  try {
    result = resource_manager_->listResourceTemplates(
        cursor, config_.list_page_sizes.resource_templates);
  } catch (const InvalidCursor&) {
    return invalidCursor(request);
  }
  return jsonrpc::Response::success(
      request.id, jsonrpc::ResponseResult(json::to_json(result)));
}

jsonrpc::Response McpServer::handleReadResource(const jsonrpc::Request& request,
                                                SessionContext& session) {
  // Extract URI
  if (!request.params.has_value()) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS, "Missing uri parameter"));
  }

  auto params = request.params.value();
  auto uri_it = params.find("uri");
  if (uri_it == params.end() ||
      !holds_alternative<std::string>(uri_it->second)) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS, "Invalid uri parameter"));
  }

  std::string uri = get<std::string>(uri_it->second);

  // Delegate to the registered read handler via ResourceManager.
  // The handler produces a ReadResourceResult with properly populated contents.
  try {
    auto result = resource_manager_->readResource(uri, session);
    auto result_json = json::to_json(result);
    return jsonrpc::Response::success(request.id,
                                      jsonrpc::ResponseResult(result_json));
  } catch (const ResourceNotFound& missing) {
    // An error, never an empty result: the spec forbids empty contents,
    // and a client could not tell "no such resource" from one that is
    // empty. The code is the one the caller's revision defines.
    Error error(isModernRequest(request) ? jsonrpc::INVALID_PARAMS
                                         : jsonrpc::RESOURCE_NOT_FOUND,
                "Resource not found");
    std::map<std::string, std::string> data;
    data["uri"] = missing.uri();
    error.data = mcp::make_optional(ErrorData(data));
    return jsonrpc::Response::make_error(request.id, error);
  } catch (const std::exception& e) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS,
                          std::string("Resource read failed: ") + e.what()));
  }
}

jsonrpc::Response McpServer::handleSubscribe(const jsonrpc::Request& request,
                                             SessionContext& session) {
  // Extract URI
  if (!request.params.has_value()) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS, "Missing uri parameter"));
  }

  auto params = request.params.value();
  auto uri_it = params.find("uri");
  if (uri_it == params.end() ||
      !holds_alternative<std::string>(uri_it->second)) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS, "Invalid uri parameter"));
  }

  std::string uri = get<std::string>(uri_it->second);

  // Subscribe to resource
  resource_manager_->subscribe(uri, session);

  // Nothing to say, which on the wire is an empty object. A null result
  // is not an empty one: a peer validating against the schema cannot read
  // it as a response at all.
  return jsonrpc::Response::success(request.id,
                                    jsonrpc::ResponseResult(Metadata()));
}

jsonrpc::Response McpServer::handleUnsubscribe(const jsonrpc::Request& request,
                                               SessionContext& session) {
  // Extract URI
  if (!request.params.has_value()) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS, "Missing uri parameter"));
  }

  auto params = request.params.value();
  auto uri_it = params.find("uri");
  if (uri_it == params.end() ||
      !holds_alternative<std::string>(uri_it->second)) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS, "Invalid uri parameter"));
  }

  std::string uri = get<std::string>(uri_it->second);

  // Unsubscribe from resource
  resource_manager_->unsubscribe(uri, session);

  // Empty, and an object rather than a null — see handleSubscribe.
  return jsonrpc::Response::success(request.id,
                                    jsonrpc::ResponseResult(Metadata()));
}

jsonrpc::Response McpServer::handleListTools(const jsonrpc::Request& request,
                                             SessionContext& session) {
  optional<Cursor> cursor;
  if (!cursorOf(request, &cursor)) {
    return invalidCursor(request);
  }
  ListToolsResult result;
  try {
    result = tool_registry_->listTools(cursor, config_.list_page_sizes.tools);
  } catch (const InvalidCursor&) {
    return invalidCursor(request);
  }

  // Build response as JsonValue with "tools" key per MCP spec. An output
  // schema goes only to a caller whose revision has one it can read; a tool
  // whose schema it cannot is still listed, without it, and answers that
  // caller in text.
  const StructuredOutput allowed = structuredOutputFor(
      isModernRequest(request), session.getNegotiatedProtocolVersion());
  json::JsonValue tools_array = json::JsonValue::array();
  for (auto tool : result.tools) {
    if (tool.outputSchema.has_value() &&
        (allowed == StructuredOutput::None ||
         (allowed == StructuredOutput::ObjectsOnly &&
          !describesAnObject(tool.outputSchema.value())))) {
      tool.outputSchema = nullopt;
    }
    tools_array.push_back(json::to_json(tool));
  }

  json::JsonValue response_obj = json::JsonValue::object();
  response_obj["tools"] = std::move(tools_array);
  if (result.nextCursor.has_value()) {
    response_obj["nextCursor"] = json::JsonValue(result.nextCursor.value());
  }

  return jsonrpc::Response::success(request.id,
                                    jsonrpc::ResponseResult(response_obj));
}

jsonrpc::Response McpServer::handleCallTool(const jsonrpc::Request& request,
                                            SessionContext& session) {
  GOPHER_LOG_DEBUG("handleCallTool entered");
  // Extract tool name and arguments
  if (!request.params.has_value()) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS, "Missing parameters"));
  }

  auto params = request.params.value();
  auto name_it = params.find("name");
  if (name_it == params.end() ||
      !holds_alternative<std::string>(name_it->second)) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS, "Invalid name parameter"));
  }

  std::string name = get<std::string>(name_it->second);

  const json::JsonValue params_json = paramsOf(request);

  // A tool whose calls run as tasks is answered with one.
  TaskToolHandler task_tool;
  {
    std::lock_guard<std::mutex> lock(task_tools_mutex_);
    auto it = task_tools_.find(name);
    if (it != task_tools_.end()) {
      task_tool = it->second;
    }
  }
  if (task_tool) {
    return handleTaskToolCall(request, session, task_tool,
                              params_json.isObject() &&
                                      params_json.contains("arguments") &&
                                      params_json["arguments"].isObject()
                                  ? params_json["arguments"]
                                  : json::JsonValue::object());
  }

  optional<Metadata> arguments = argumentsOf(params_json);

  // Surface the request's params._meta (out-of-band metadata, e.g. correlation
  // ids) to the tool handler via the session it already receives, as its JSON
  // text. Cleared when absent so a prior request's _meta never aliases this
  // one.
  if (params_json.contains("_meta") && params_json["_meta"].isObject()) {
    session.setRequestMeta(mcp::make_optional(params_json["_meta"].toString()));
  } else {
    session.setRequestMeta(nullopt);
  }

  // Call tool
  GOPHER_LOG_DEBUG("Calling tool_registry_->callTool for: {}", name);
  CallToolResult result;
  try {
    result = tool_registry_->callTool(name, arguments, session);
  } catch (const ToolNotFound& unknown) {
    // A protocol error in every revision, not a tool that ran and failed:
    // isError is for what the model can act on, and there is nothing here
    // for it to read.
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS, unknown.what()));
  }
  GOPHER_LOG_DEBUG("tool_registry_->callTool returned for: {}", name);

  // A tool that declared the shape of its result owes one. A success
  // without it would leave a program reading structuredContent with
  // nothing, so it is answered as an error instead.
  if (!result.isError && !result.structuredContent.has_value() &&
      tool_registry_->declaresOutputSchema(name)) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INTERNAL_ERROR,
                          "Tool " + name +
                              " declares an outputSchema but returned no "
                              "structuredContent"));
  }

  // For clients that do not read structuredContent, the same data as text,
  // when the tool said nothing else.
  if (result.structuredContent.has_value() && result.content.empty()) {
    result.content.push_back(ExtendedContentBlock(
        TextContent(result.structuredContent->toString())));
  }

  // What the caller's revision cannot carry is left out: before 2025-06-18
  // there is no structuredContent at all, and until 2026-07-28 only an
  // object. The data is not lost with it: the caller gets it as text, unless
  // the tool already said exactly that.
  if (result.structuredContent.has_value()) {
    const StructuredOutput allowed = structuredOutputFor(
        isModernRequest(request), session.getNegotiatedProtocolVersion());
    const bool fits = allowed == StructuredOutput::Any ||
                      (allowed == StructuredOutput::ObjectsOnly &&
                       result.structuredContent->isObject());
    if (!fits) {
      const std::string text = result.structuredContent->toString();
      bool said = false;
      for (const auto& block : result.content) {
        if (holds_alternative<TextContent>(block) &&
            get<TextContent>(block).text == text) {
          said = true;
          break;
        }
      }
      if (!said) {
        result.content.push_back(ExtendedContentBlock(TextContent(text)));
      }
      result.structuredContent = nullopt;
    }
  }

  // Serialize CallToolResult to proper MCP format
  // The result must have content as an array of content blocks per MCP spec.
  // A result the tool built in a shape that cannot go on the wire, such as
  // an embedded resource with no uri, is answered as an error rather than
  // sent malformed.
  try {
    auto result_json = json::to_json(result);
    return jsonrpc::Response::success(request.id,
                                      jsonrpc::ResponseResult(result_json));
  } catch (const json::JsonException& e) {
    return jsonrpc::Response::make_error(
        request.id,
        Error(jsonrpc::INTERNAL_ERROR,
              std::string("Tool result could not be encoded: ") + e.what()));
  }
}

jsonrpc::Response McpServer::handleListPrompts(const jsonrpc::Request& request,
                                               SessionContext& session) {
  optional<Cursor> cursor;
  if (!cursorOf(request, &cursor)) {
    return invalidCursor(request);
  }
  ListPromptsResult result;
  try {
    result =
        prompt_registry_->listPrompts(cursor, config_.list_page_sizes.prompts);
  } catch (const InvalidCursor&) {
    return invalidCursor(request);
  }

  // Build response as JsonValue with "prompts" key per MCP spec
  json::JsonValue prompts_array = json::JsonValue::array();
  for (const auto& prompt : result.prompts) {
    prompts_array.push_back(json::to_json(prompt));
  }

  json::JsonValue response_obj = json::JsonValue::object();
  response_obj["prompts"] = std::move(prompts_array);
  if (result.nextCursor.has_value()) {
    response_obj["nextCursor"] = json::JsonValue(result.nextCursor.value());
  }

  return jsonrpc::Response::success(request.id,
                                    jsonrpc::ResponseResult(response_obj));
}

jsonrpc::Response McpServer::handleComplete(const jsonrpc::Request& request,
                                            SessionContext& session) {
  (void)session;
  if (!offersCompletions()) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::METHOD_NOT_FOUND,
                          "Method not found: completion/complete"));
  }

  // A request that names nothing to complete, or no argument of it, asks
  // nothing that can be answered.
  CompleteRequest asked;
  try {
    asked = json::from_json<CompleteRequest>(paramsOf(request));
  } catch (const std::exception& e) {
    return jsonrpc::Response::make_error(
        request.id,
        Error(jsonrpc::INVALID_PARAMS,
              std::string("Invalid completion request: ") + e.what()));
  }

  CompletionHandler handler;
  {
    std::lock_guard<std::mutex> lock(completions_mutex_);
    const auto& handlers = holds_alternative<PromptReference>(asked.ref)
                               ? prompt_completions_
                               : template_completions_;
    const std::string& key =
        holds_alternative<PromptReference>(asked.ref)
            ? get<PromptReference>(asked.ref).name
            : get<ResourceTemplateReference>(asked.ref).uri;
    auto it = handlers.find(key);
    if (it != handlers.end()) {
      handler = it->second;
    }
  }

  // Something with no completions has no suggestions, which is an answer
  // rather than an error.
  CompleteResult result;
  if (handler) {
    CompletionQuery query;
    query.argument = asked.argument.name;
    query.value = asked.argument.value;
    if (asked.context.has_value() && asked.context->arguments.has_value()) {
      query.arguments = asked.context->arguments.value();
    }
    try {
      result.completion = handler(query);
    } catch (const std::exception& e) {
      return jsonrpc::Response::make_error(
          request.id, Error(jsonrpc::INTERNAL_ERROR,
                            std::string("Completion failed: ") + e.what()));
    }
  }
  if (result.completion.values.size() > CompleteResult::kMaxValues) {
    result.completion.values.resize(CompleteResult::kMaxValues);
    result.completion.hasMore = true;
  }

  try {
    return jsonrpc::Response::success(
        request.id, jsonrpc::ResponseResult(json::to_json(result)));
  } catch (const json::JsonException& e) {
    return jsonrpc::Response::make_error(
        request.id,
        Error(jsonrpc::INTERNAL_ERROR,
              std::string("Completion could not be encoded: ") + e.what()));
  }
}

optional<std::string> McpServer::taskOwnerOf(
    const SessionContext& session) const {
  const std::string& principal = session.getPrincipal();
  if (!principal.empty()) {
    // Prefixed, so no authenticated caller can share the owner that stands
    // for none.
    return mcp::make_optional("caller:" + principal);
  }
  bool allowed = false;
  {
    std::lock_guard<std::mutex> lock(config_mutex_);
    allowed = config_.allow_tasks_without_caller;
  }
  return allowed ? mcp::make_optional(std::string()) : nullopt;
}

bool McpServer::registerTaskTool(const Tool& tool, TaskToolHandler handler) {
  if (!handler) {
    return false;
  }
  // Listed like any other tool. Its calls never reach this handler: they
  // are answered with a task before any tool handler runs.
  const bool listed = registerTool(
      tool, [](const std::string&, const optional<Metadata>&, SessionContext&) {
        CallToolResult refused;
        refused.isError = true;
        refused.content.push_back(
            ExtendedContentBlock(TextContent("this tool runs only as a task")));
        return refused;
      });
  if (!listed) {
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(task_tools_mutex_);
    task_tools_[tool.name] = std::move(handler);
  }
  has_task_tools_ = true;
  return true;
}

jsonrpc::Response McpServer::handleTaskToolCall(
    const jsonrpc::Request& request,
    SessionContext& session,
    const TaskToolHandler& handler,
    const json::JsonValue& arguments) {
  // A task only for a 2026-07-28 request that declared it can take one:
  // this tool has no other way to answer, so anyone else is refused.
  if (!isModernRequest(request) ||
      !session.clientHasExtension(protocol::tasks::kExtensionId)) {
    return tasksExtensionRequired(request.id);
  }

  const auto owner = taskOwnerOf(session);
  if (!owner.has_value()) {
    // No caller to bind the task to, and binding it to no one is not
    // allowed: refused rather than made reachable by anyone with its id.
    return jsonrpc::Response::make_error(
        request.id,
        Error(jsonrpc::INVALID_REQUEST,
              "this tool runs as a task, which needs an authenticated caller"));
  }
  auto task = task_store_->create(owner.value());
  if (!task) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INTERNAL_ERROR,
                          "too many tasks are held for this caller"));
  }
  try {
    handler(arguments, task);
  } catch (const std::exception& e) {
    task->fail(Error(jsonrpc::INTERNAL_ERROR, e.what()));
  }

  // Answered with the task as it is now, which the store already holds:
  // a tasks/get for this id finds it the moment the id is known.
  auto created = task_store_->get(owner.value(), task->id());
  if (!created.has_value()) {
    return jsonrpc::Response::make_error(
        request.id,
        Error(jsonrpc::INTERNAL_ERROR, "the task could not be kept"));
  }
  return jsonrpc::Response::success(
      request.id, jsonrpc::ResponseResult(
                      protocol::tasks::createTaskResult(created.value())));
}

jsonrpc::Response McpServer::handleTaskMethod(const jsonrpc::Request& request,
                                              SessionContext& session) {
  // Defined only in 2026-07-28, and only for a caller that declared it.
  if (!isModernRequest(request)) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::METHOD_NOT_FOUND,
                          "Method not found: " + request.method));
  }
  if (!session.clientHasExtension(protocol::tasks::kExtensionId)) {
    return tasksExtensionRequired(request.id);
  }

  const json::JsonValue params = paramsOf(request);
  if (!params.isObject() || !params.contains("taskId") ||
      !params["taskId"].isString()) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS, "taskId is required"));
  }
  const std::string id = params["taskId"].getString();
  // A caller that can own no task has none to ask about.
  const std::string owner = taskOwnerOf(session).value_or("\x01none");
  // One that doesn't exist, has expired, or is another caller's: all the
  // same to the caller, so none can be told apart.
  const auto unknown = [&request]() {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS,
                          "Failed to retrieve task: Task not found"));
  };

  json::JsonValue ack = json::JsonValue::object();
  ack.set(protocol::modern::kResultTypeField,
          json::JsonValue(protocol::modern::kResultTypeComplete));

  if (request.method == protocol::tasks::kMethodGet) {
    auto task = task_store_->get(owner, id);
    if (!task.has_value()) {
      return unknown();
    }
    return jsonrpc::Response::success(
        request.id,
        jsonrpc::ResponseResult(protocol::tasks::getTaskResult(task.value())));
  }
  if (request.method == protocol::tasks::kMethodUpdate) {
    const json::JsonValue responses =
        params.contains(protocol::modern::kInputResponsesField)
            ? params[protocol::modern::kInputResponsesField]
            : json::JsonValue::object();
    if (!task_store_->update(owner, id, responses)) {
      return unknown();
    }
    return jsonrpc::Response::success(request.id, jsonrpc::ResponseResult(ack));
  }
  if (!task_store_->cancel(owner, id)) {
    return unknown();
  }
  return jsonrpc::Response::success(request.id, jsonrpc::ResponseResult(ack));
}

jsonrpc::Response McpServer::handleGetPrompt(const jsonrpc::Request& request,
                                             SessionContext& session) {
  // Extract prompt name and arguments
  if (!request.params.has_value()) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS, "Missing parameters"));
  }

  auto params = request.params.value();
  auto name_it = params.find("name");
  if (name_it == params.end() ||
      !holds_alternative<std::string>(name_it->second)) {
    return jsonrpc::Response::make_error(
        request.id, Error(jsonrpc::INVALID_PARAMS, "Invalid name parameter"));
  }

  std::string name = get<std::string>(name_it->second);

  optional<Metadata> arguments = argumentsOf(paramsOf(request));

  // Get prompt
  auto result = prompt_registry_->getPrompt(name, arguments, session);

  // Answered as JSON, not through Metadata: the flat map re-reads any
  // string that looks like JSON as the object it looks like, which would
  // turn a description such as "{}" into something that is not a string.
  try {
    return jsonrpc::Response::success(
        request.id, jsonrpc::ResponseResult(json::to_json(result)));
  } catch (const json::JsonException& e) {
    return jsonrpc::Response::make_error(
        request.id,
        Error(jsonrpc::INTERNAL_ERROR,
              std::string("Prompt result could not be encoded: ") + e.what()));
  }
}

// Background task management using dispatcher timers.
// Timers are owned by McpServer so they outlive this function; on each fire
// the callback re-arms the same timer to implement a periodic task without
// rebuilding timer objects.
void McpServer::startBackgroundTasks() {
  background_threads_running_ = true;

  const auto cleanup_interval = std::chrono::seconds(30);

  session_cleanup_timer_ =
      main_dispatcher_->createTimer([this, cleanup_interval]() {
        if (!background_threads_running_) {
          return;
        }
        session_manager_->cleanupExpiredSessions();
        // Re-arm for the next tick. The timer is a member, so firing is safe.
        session_cleanup_timer_->enableTimer(cleanup_interval);
      });
  session_cleanup_timer_->enableTimer(cleanup_interval);

  const auto update_interval = config_.resource_update_debounce;

  resource_update_timer_ =
      main_dispatcher_->createTimer([this, update_interval]() {
        if (!background_threads_running_) {
          return;
        }
        // Resource-update dispatch hooks in here when enabled.
        resource_update_timer_->enableTimer(update_interval);
      });
  resource_update_timer_->enableTimer(update_interval);
}

void McpServer::stopBackgroundTasks() {
  background_threads_running_ = false;
  // Disable immediately so a pending fire doesn't run after shutdown starts.
  // The guard above also prevents re-arming from inside the callback.
  if (session_cleanup_timer_) {
    session_cleanup_timer_->disableTimer();
  }
  if (resource_update_timer_) {
    resource_update_timer_->disableTimer();
  }
}

// ListenerCallbacks implementation (production pattern)
// These callbacks follow production connection acceptance flow:
// 1. Listener accepts raw socket
// 2. onAccept() called for socket-level processing
// 3. Connection created with transport and filters
// 4. onNewConnection() called with fully initialized connection

void McpServer::onAccept(network::ConnectionSocketPtr&& socket) {
  // CALLBACK FLOW: TcpListenerImpl → TcpActiveListener → McpServer
  // This is called when a raw socket is accepted but before connection is
  // created Following production pattern: we can reject connections early or
  // apply socket options

  // In the future, we could:
  // - Apply per-connection socket options
  // - Perform early rejection based on IP/port
  // - Select appropriate filter chain based on SNI

  // For now, we don't need socket-level processing
  // The TcpActiveListener will create the connection with appropriate transport
}

void McpServer::onNewConnection(network::ConnectionPtr&& connection) {
  // CALLBACK FLOW: TcpActiveListener → McpServer
  // This is called when a connection is fully established with transport and
  // filters Following production pattern: connection is ready for protocol
  // processing

  // CRITICAL FIX: Take ownership of the connection
  // The connection is passed by rvalue reference, meaning we must take
  // ownership or it will be destroyed when this function returns, closing the
  // connection!
  network::Connection* conn_ptr = connection.get();

  // Create session for this connection
  auto session = session_manager_->createSession(conn_ptr);

  if (!session) {
    // Max sessions reached. onNewConnection is only ever reached on the
    // HTTP+SSE listener path (stdio never goes through a listener), so the
    // peer is an HTTP client that has just opened the TCP connection and is
    // about to send its request. Rather than drop the socket silently --
    // which a client sees as a connection reset and usually treats as a hard
    // failure -- answer with a retryable HTTP 503 carrying Retry-After, then
    // close. A well-behaved client can then back off and retry.
    //
    // The response is written as a complete, pre-framed HTTP/1.1 message: the
    // HTTP codec filter's onWrite passes through any buffer already beginning
    // with "HTTP/" without re-framing it (the same seam HttpRoutingFilter
    // uses), and on a config-driven chain with no codec the raw bytes reach
    // the transport directly. Either way the client receives valid HTTP.
    //
    // Close with FlushWrite, not NoFlush, so the queued response actually
    // drains before the socket closes (NoFlush would discard it, leaving the
    // client with the very reset we are trying to avoid).
    static constexpr int kCapacityRetryAfterSeconds = 5;
    const std::string body =
        "{\"error\":\"server at maximum session capacity\"}";
    std::string response;
    response.reserve(160 + body.size());
    response += "HTTP/1.1 503 Service Unavailable\r\n";
    response +=
        "Retry-After: " + std::to_string(kCapacityRetryAfterSeconds) + "\r\n";
    response += "Content-Type: application/json\r\n";
    response += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    response += "Connection: close\r\n";
    response += "\r\n";
    response += body;

    OwnedBuffer response_buffer;
    response_buffer.add(response);
    connection->write(response_buffer, false);
    connection->close(network::ConnectionCloseType::FlushWrite);
    server_stats_.connections_rejected++;
    return;
  }

  // Register a per-connection lifecycle adapter so the close event tells us
  // exactly which connection is dying. The adapter is held alive by the
  // lifecycle_callbacks_ map until the close path hands it to the dispatcher
  // for deferred deletion.
  auto lifecycle_cb =
      std::make_unique<ConnectionLifecycleCallbacks>(*this, conn_ptr);
  connection->addConnectionCallbacks(*lifecycle_cb);
  lifecycle_callbacks_[conn_ptr] = std::move(lifecycle_cb);

  // Store connection-to-session mapping
  // Following production pattern: listener owns connections
  {
    std::lock_guard<std::mutex> lock(connection_sessions_mutex_);
    connection_sessions_[conn_ptr] = session;
  }

  // Update connection count.
  //
  // We bump the public stats here rather than wait for a Connected event
  // via the per-connection lifecycle adapter, because ConnectionImpl
  // never raises Connected for server-accepted sockets -- the event is
  // only raised on the client-side connect-completion path. onNewConnection
  // is the equivalent checkpoint for server: the socket is already
  // accepted and the filter chain is built by the time we run here, and
  // this call is on the dispatcher thread, so the atomic increments land
  // on the same thread that the decrement in onConnectionLifecycleEvent
  // runs on.
  server_stats_.connections_total++;
  server_stats_.connections_active++;

  // Arm the per-connection idle-read timer if the operator configured one.
  // The setter treats zero as "disabled", so gating here only documents
  // intent and avoids touching the timer state for the default build.
  if (config_.idle_read_timeout.count() > 0) {
    conn_ptr->setIdleReadTimeout(config_.idle_read_timeout);
  }

  // Store the connection to keep it alive
  // Following production pattern: server owns connections in dispatcher thread
  // No mutex needed - all operations happen in dispatcher thread
  // Connection will be removed from list when it closes via callbacks
  active_connections_.push_back(std::move(connection));

  // The connection is now ready for message processing
  // Messages will flow through filter chain to our onRequest/onNotification
  // handlers

  GOPHER_LOG_DEBUG("New connection established, session: {}", session->getId());
}

// Listener configuration-based server startup methods

VoidResult McpServer::createListenersFromConfig(
    const std::vector<mcp::config::ListenerConfig>& listeners) {
  // Initialize the application if not already done
  if (!initialized_) {
    initialize();  // Create dispatchers and workers (including main dispatcher)

    // Verify main dispatcher was created
    if (!main_dispatcher_) {
      GOPHER_LOG_ERROR("Failed to create main dispatcher");
      return makeVoidError(
          Error(jsonrpc::INTERNAL_ERROR, "Dispatcher initialization failed"));
    }
  }

  // Validate listener configurations
  for (const auto& listener_config : listeners) {
    try {
      listener_config.validate();
    } catch (const std::exception& e) {
      GOPHER_LOG_ERROR("Invalid listener config for '{}': {}",
                       listener_config.name, e.what());
      return makeVoidError(
          Error(jsonrpc::INVALID_PARAMS,
                "Invalid listener configuration: " + std::string(e.what())));
    }
  }

  // Store listeners for deferred creation in run()
  pending_listener_configs_ = listeners;

  GOPHER_LOG_INFO("Configured {} listener(s) for startup", listeners.size());
  return makeVoidSuccess();
}

void McpServer::startListener(
    const mcp::config::ListenerConfig& listener_config) {
  try {
    GOPHER_LOG_INFO("Starting listener '{}' on {}:{}", listener_config.name,
                    listener_config.address.socket_address.address,
                    listener_config.address.socket_address.port_value);

    // Create TcpActiveListener with the new constructor
    auto tcp_listener = std::make_unique<network::TcpActiveListener>(
        *main_dispatcher_, listener_config,
        *this  // We implement ListenerCallbacks
    );

    if (protocol_callbacks_) {
      tcp_listener->setProtocolCallbacks(*protocol_callbacks_);
    }

    // Enable the listener to start accepting connections
    tcp_listener->enable();

    // Store the listener
    tcp_listeners_.push_back(std::move(tcp_listener));

    GOPHER_LOG_DEBUG("Successfully started listener '{}'",
                     listener_config.name);

  } catch (const std::exception& e) {
    GOPHER_LOG_ERROR("Failed to start listener '{}': {}", listener_config.name,
                     e.what());
    // Continue with other listeners rather than failing entirely
  }
}

}  // namespace server
}  // namespace mcp
