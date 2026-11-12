// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * JSON-RPC Protocol Filter Implementation
 *
 * Following production architecture patterns:
 * - Pure protocol processing, no I/O or transport concerns
 * - Clean separation between protocol layers
 * - Stateless message processing
 */

#include "mcp/filter/json_rpc_protocol_filter.h"

#include <sstream>
#include <vector>

#include "mcp/json/json_serialization.h"
#include "mcp/logging/log_macros.h"
#include "mcp/mcp_connection_manager.h"
#include "mcp/network/connection.h"

namespace mcp {
namespace filter {

// Temporary adapter class for context-based construction
// TODO: Remove this when implementing standard network filter interface
class SimpleMessageHandler : public JsonRpcProtocolFilter::MessageHandler {
 public:
  void onRequest(const jsonrpc::Request& request) override {
    // For now, just pass through to next filter via onData
    // TODO: Implement proper filter chain communication
  }

  void onNotification(const jsonrpc::Notification& notification) override {
    // For now, just pass through to next filter via onData
    // TODO: Implement proper filter chain communication
  }

  void onResponse(const jsonrpc::Response& response) override {
    // For now, just pass through to next filter via onData
    // TODO: Implement proper filter chain communication
  }

  void onProtocolError(const Error& error) override {
    // For now, just log error
    // TODO: Implement proper error handling
  }
};

// Bridge class that forwards JSON-RPC callbacks to real protocol callbacks
class ProtocolCallbackBridge : public JsonRpcProtocolFilter::MessageHandler {
 public:
  explicit ProtocolCallbackBridge(McpProtocolCallbacks& callbacks)
      : callbacks_(callbacks) {}

  void onRequest(const jsonrpc::Request& request) override {
    GOPHER_LOG_DEBUG("ProtocolCallbackBridge forwarding request: {}",
                     request.method);
    callbacks_.onRequest(request);
  }

  void onNotification(const jsonrpc::Notification& notification) override {
    GOPHER_LOG_DEBUG("ProtocolCallbackBridge forwarding notification: {}",
                     notification.method);
    callbacks_.onNotification(notification);
  }

  void onResponse(const jsonrpc::Response& response) override {
    GOPHER_LOG_DEBUG("ProtocolCallbackBridge forwarding response");
    callbacks_.onResponse(response);
  }

  void onProtocolError(const Error& error) override {
    GOPHER_LOG_ERROR("ProtocolCallbackBridge forwarding error: {}",
                     error.message);
    callbacks_.onError(error);
  }

  // Propagate the per-message origin so config-driven chains (which install
  // this bridge via the FilterCreationContext constructor) reply on the
  // connection the message arrived on. Without these overrides the default
  // forwarding strips the context and the application layer falls onto its
  // degraded context-free path — on a listener-only server that means the
  // reply is never written at all.
  void onRequestWithContext(const jsonrpc::Request& request,
                            MessageDispatchContext& context) override {
    callbacks_.onRequestWithContext(request, context);
  }

  void onNotificationWithContext(const jsonrpc::Notification& notification,
                                 MessageDispatchContext& context) override {
    callbacks_.onNotificationWithContext(notification, context);
  }

  void onResponseWithContext(const jsonrpc::Response& response,
                             MessageDispatchContext& context) override {
    callbacks_.onResponseWithContext(response, context);
  }

 private:
  McpProtocolCallbacks& callbacks_;
};

// Helper function to get static callback instance
// TODO: Remove this static approach and implement proper dependency injection
static JsonRpcProtocolFilter::MessageHandler& getStaticMessageHandler() {
  static SimpleMessageHandler instance;
  return instance;
}

// EncoderImpl - Internal implementation of the encoder interface
// Forward declare to access write_callbacks_
class JsonRpcProtocolFilter::EncoderImpl
    : public JsonRpcProtocolFilter::Encoder {
 public:
  EncoderImpl(JsonRpcProtocolFilter& parent) : parent_(parent) {}

  VoidResult encodeRequest(const jsonrpc::Request& request) override {
    // Convert request to JSON
    auto json_val = json::to_json(request);
    std::string json_str = json_val.toString();

    // Add framing or delimiter based on configuration
    if (!parent_.use_framing_) {
      json_str += "\n";
    }

    // Create buffer and write through filter chain
    auto buffer = std::make_unique<OwnedBuffer>();
    buffer->add(json_str);

    // Trigger write through filter manager
    // This will flow through the filter chain in reverse order
    // Write directly to connection following production pattern
    // This replaces the deprecated injectWriteDataToFilterChain method
    if (parent_.write_callbacks_) {
      parent_.write_callbacks_->connection().write(*buffer, false);
    }

    return makeVoidSuccess();
  }

  VoidResult encodeNotification(
      const jsonrpc::Notification& notification) override {
    // Convert notification to JSON
    auto json_val = json::to_json(notification);
    std::string json_str = json_val.toString();

    // Add framing or delimiter
    if (!parent_.use_framing_) {
      json_str += "\n";
    }

    // Create buffer and write through filter chain
    auto buffer = std::make_unique<OwnedBuffer>();
    buffer->add(json_str);

    // Write directly to connection following production pattern
    // This replaces the deprecated injectWriteDataToFilterChain method
    if (parent_.write_callbacks_) {
      parent_.write_callbacks_->connection().write(*buffer, false);
    }

    return makeVoidSuccess();
  }

  VoidResult encodeResponse(const jsonrpc::Response& response) override {
    // Convert response to JSON
    auto json_val = json::to_json(response);
    std::string json_str = json_val.toString();

    // Add framing or delimiter
    if (!parent_.use_framing_) {
      json_str += "\n";
    }

    // Create buffer and write through filter chain
    auto buffer = std::make_unique<OwnedBuffer>();
    buffer->add(json_str);

    // Write directly to connection following production pattern
    // This replaces the deprecated injectWriteDataToFilterChain method
    if (parent_.write_callbacks_) {
      parent_.write_callbacks_->connection().write(*buffer, false);
    }

    return makeVoidSuccess();
  }

 private:
  JsonRpcProtocolFilter& parent_;
};

// DispatchContextImpl - per-message origin + reply path for the handler.
//
// Why the encoder is the reply path: the response must be framed exactly
// like any other outbound message on the connection the request arrived on
// (newline-delimited or length-prefixed, per this filter's configuration).
// Routing the reply through the parsing filter's own encoder pairs decode
// and encode on the same connection, so a handler can never answer on a
// different connection than the one that asked.
//
// Stack-constructed immediately before each dispatch; dies when the
// dispatch returns, which is what makes a stale origin unrepresentable.
class JsonRpcProtocolFilter::DispatchContextImpl
    : public MessageDispatchContext {
 public:
  explicit DispatchContextImpl(JsonRpcProtocolFilter& parent)
      : parent_(parent) {}

  network::Connection* originConnection() const override {
    return parent_.write_callbacks_ ? &parent_.write_callbacks_->connection()
                                    : nullptr;
  }

  const std::string& transportSessionId() const override {
    // A bare JSON-RPC chain has no transport session concept; composite
    // transports (HTTP+SSE) supply their own context with the stream id.
    static const std::string empty;
    return empty;
  }

  VoidResult sendResponse(const jsonrpc::Response& response) override {
    // Fail loudly when the reply path is gone. The null check alone is not
    // enough: write_callbacks_ is set once at chain init and never cleared,
    // while ConnectionImpl::write on a non-open connection silently returns
    // — so without the state check a reply to a client that already hung up
    // would report success while nothing went out.
    if (!parent_.write_callbacks_ ||
        parent_.write_callbacks_->connection().state() !=
            network::ConnectionState::Open) {
      Error err;
      err.code = jsonrpc::INTERNAL_ERROR;
      err.message = "response dropped: origin connection is gone";
      return makeVoidError(err);
    }
    return parent_.encoder_->encodeResponse(response);
  }

 private:
  JsonRpcProtocolFilter& parent_;
};

// JsonRpcProtocolFilter implementation

JsonRpcProtocolFilter::JsonRpcProtocolFilter(MessageHandler& handler,
                                             event::Dispatcher& dispatcher,
                                             bool is_server)
    : handler_(handler),
      dispatcher_(dispatcher),
      is_server_(is_server),
      encoder_(std::make_unique<EncoderImpl>(*this)) {
  GOPHER_LOG_DEBUG("Created JsonRpcProtocolFilter - mode: {}, framing: {}",
                   is_server_ ? "server" : "client",
                   use_framing_ ? "enabled" : "disabled");
}

// Helper function to create protocol callback bridge
static std::unique_ptr<JsonRpcProtocolFilter::MessageHandler>
createProtocolBridge(McpProtocolCallbacks& callbacks) {
  return std::make_unique<ProtocolCallbackBridge>(callbacks);
}

// Constructor with FilterCreationContext for config-driven filter chains
JsonRpcProtocolFilter::JsonRpcProtocolFilter(
    const filter::FilterCreationContext& context, const json::JsonValue& config)
    : protocol_bridge_(createProtocolBridge(context.callbacks)),
      handler_(*protocol_bridge_),
      dispatcher_(context.dispatcher),
      is_server_(context.isServer()) {
  // Create a bridge from JSON-RPC callbacks to the real protocol callbacks
  // This replaces the no-op static callbacks with proper data flow
  encoder_ = std::make_unique<EncoderImpl>(*this);

  GOPHER_LOG_DEBUG(
      "Created JsonRpcProtocolFilter (context-based) - mode: {}, framing: {}",
      is_server_ ? "server" : "client", use_framing_ ? "enabled" : "disabled");
}

JsonRpcProtocolFilter::~JsonRpcProtocolFilter() {
  // Destructor defined here where EncoderImpl is complete
}

JsonRpcProtocolFilter::Encoder& JsonRpcProtocolFilter::encoder() {
  return *encoder_;
}

void JsonRpcProtocolFilter::setUseFraming(bool use_framing) {
  use_framing_ = use_framing;
  GOPHER_LOG_DEBUG("Configuration applied - framing: {}",
                   use_framing_ ? "enabled" : "disabled");
}

void JsonRpcProtocolFilter::setMaxMessageSize(size_t max_message_size) {
  max_message_size_ = max_message_size;
}

void JsonRpcProtocolFilter::rejectOversizedMessage(size_t size) {
  GOPHER_LOG_WARNING(
      "JSON-RPC message of {} bytes exceeds the {} byte limit; closing the "
      "connection",
      size, max_message_size_);
  oversized_message_rejected_ = true;
  partial_message_.clear();
  partial_message_.shrink_to_fit();

  Error error;
  error.code = jsonrpc::INVALID_REQUEST;
  error.message = "Message of " + std::to_string(size) +
                  " bytes exceeds the limit of " +
                  std::to_string(max_message_size_) + " bytes";
  protocol_errors_++;
  handler_.onProtocolError(error);

  // Nothing after an oversized message can be framed reliably, so the
  // connection cannot be resynchronised.
  if (write_callbacks_) {
    write_callbacks_->connection().close(network::ConnectionCloseType::NoFlush);
  }
}

void JsonRpcProtocolFilter::initializeReadFilterCallbacks(
    network::ReadFilterCallbacks& callbacks) {
  // Store read callbacks for potential use
  // JSON-RPC filter doesn't need special read initialization
}

void JsonRpcProtocolFilter::initializeWriteFilterCallbacks(
    network::WriteFilterCallbacks& callbacks) {
  // Store write callbacks for encoder use
  // This allows the encoder to inject data into the filter chain
  write_callbacks_ = &callbacks;
}

network::FilterStatus JsonRpcProtocolFilter::onData(Buffer& data,
                                                    bool end_stream) {
  GOPHER_LOG_TRACE("onData called - buffer size: {}, end_stream: {}",
                   data.length(), end_stream);
  GOPHER_LOG_FLOW_DEBUG(
      "JSON-RPC parser received bytes={} end_stream={} partial_before={}",
      data.length(), end_stream ? "true" : "false", partial_message_.size());

  if (oversized_message_rejected_) {
    data.drain(data.length());
    return network::FilterStatus::StopIteration;
  }

  // Streamable HTTP POST bodies are complete JSON documents. They may be
  // pretty-printed and contain whitespace newlines, which are not message
  // delimiters in HTTP body mode. Prefer parsing the full end-of-stream body as
  // one JSON value; fall back to newline-delimited parsing when it is not a
  // single JSON document, preserving stream/NDJSON behavior.
  if (end_stream && !use_framing_) {
    std::string body = partial_message_ + data.toString();
    data.drain(data.length());
    if (body.size() > max_message_size_) {
      rejectOversizedMessage(body.size());
      return network::FilterStatus::StopIteration;
    }

    const auto first = body.find_first_not_of(" \t\r\n");
    const auto last = body.find_last_not_of(" \t\r\n");
    if (first != std::string::npos) {
      std::string trimmed = body.substr(first, last - first + 1);
      try {
        auto json_val = json::JsonValue::parse(trimmed);
        GOPHER_LOG_FLOW_DEBUG(
            "JSON-RPC parser treating end_stream body as single message "
            "bytes={}",
            trimmed.size());
        dispatchMessage(json_val);
        partial_message_.clear();
        return network::FilterStatus::Continue;
      } catch (const json::JsonException& e) {
        std::vector<json::JsonValue> ndjson_messages;
        bool valid_ndjson = true;
        std::istringstream lines(trimmed);
        std::string line;
        while (std::getline(lines, line)) {
          const auto line_first = line.find_first_not_of(" \t\r");
          if (line_first == std::string::npos) {
            continue;
          }
          const auto line_last = line.find_last_not_of(" \t\r");
          const std::string line_trimmed =
              line.substr(line_first, line_last - line_first + 1);
          try {
            ndjson_messages.push_back(json::JsonValue::parse(line_trimmed));
          } catch (const json::JsonException&) {
            valid_ndjson = false;
            break;
          }
        }

        if (valid_ndjson && !ndjson_messages.empty()) {
          GOPHER_LOG_FLOW_DEBUG(
              "JSON-RPC parser treating end_stream body as NDJSON messages "
              "count={}",
              ndjson_messages.size());
          for (const auto& json_val : ndjson_messages) {
            dispatchMessage(json_val);
          }
        } else {
          Error error;
          error.code = jsonrpc::PARSE_ERROR;
          error.message = "JSON parse error: " + std::string(e.what());
          protocol_errors_++;
          handler_.onProtocolError(error);
        }
        partial_message_.clear();
        return network::FilterStatus::Continue;
      }
    } else {
      partial_message_.clear();
      return network::FilterStatus::Continue;
    }
  }

  // Parse JSON-RPC messages from the data buffer
  // This data has already been processed by lower protocol layers (HTTP/SSE)
  parseMessages(data);
  if (oversized_message_rejected_) {
    return network::FilterStatus::StopIteration;
  }

  // If end_stream and we have partial data, try to parse it as a complete
  // message This handles HTTP requests where the body doesn't end with a
  // newline
  if (end_stream && !partial_message_.empty() && !use_framing_) {
    GOPHER_LOG_FLOW_DEBUG(
        "JSON-RPC parser flushing partial message bytes={} on end_stream",
        partial_message_.size());
    parseMessage(partial_message_);
    partial_message_.clear();
  }

  return network::FilterStatus::Continue;
}

network::FilterStatus JsonRpcProtocolFilter::onNewConnection() {
  // Reset state for new connection
  partial_message_.clear();
  oversized_message_rejected_ = false;
  requests_received_ = 0;
  responses_received_ = 0;
  notifications_received_ = 0;
  protocol_errors_ = 0;

  return network::FilterStatus::Continue;
}

network::FilterStatus JsonRpcProtocolFilter::onWrite(Buffer& data,
                                                     bool end_stream) {
  (void)end_stream;

  // Frame outgoing messages if configured
  if (use_framing_) {
    frameMessage(data);
  }

  return network::FilterStatus::Continue;
}

void JsonRpcProtocolFilter::parseMessages(Buffer& buffer) {
  // Convert buffer to string and drain it
  std::string buffer_str = buffer.toString();
  buffer.drain(buffer.length());

  // Add to partial message buffer
  partial_message_ += buffer_str;

  if (use_framing_) {
    // Parse with message framing (4-byte length prefix, big-endian)
    while (partial_message_.length() >= 4) {
      // Read length prefix
      uint32_t msg_len = 0;
      msg_len |= (static_cast<uint8_t>(partial_message_[0]) << 24);
      msg_len |= (static_cast<uint8_t>(partial_message_[1]) << 16);
      msg_len |= (static_cast<uint8_t>(partial_message_[2]) << 8);
      msg_len |= static_cast<uint8_t>(partial_message_[3]);

      // Refuse the frame on its announced length, before buffering it.
      if (msg_len > max_message_size_) {
        rejectOversizedMessage(msg_len);
        return;
      }

      // In size_t, so a length near 2^32 cannot wrap the comparison and
      // make the loop take a message while consuming nothing.
      const size_t frame_len = 4 + static_cast<size_t>(msg_len);
      if (partial_message_.length() < frame_len) {
        // Not enough data yet, wait for more
        break;
      }

      // Extract complete message
      std::string json_str = partial_message_.substr(4, msg_len);
      partial_message_.erase(0, frame_len);

      // Parse the JSON-RPC message
      parseMessage(json_str);
    }
  } else {
    // Parse newline-delimited JSON
    size_t pos = 0;
    while ((pos = partial_message_.find('\n')) != std::string::npos) {
      if (pos > max_message_size_) {
        rejectOversizedMessage(pos);
        return;
      }
      std::string line = partial_message_.substr(0, pos);
      partial_message_.erase(0, pos + 1);

      if (!line.empty()) {
        parseMessage(line);
      }
    }
    // A message still waiting for its newline may not grow past the limit.
    if (partial_message_.length() > max_message_size_) {
      rejectOversizedMessage(partial_message_.length());
      return;
    }
  }
}

bool JsonRpcProtocolFilter::parseMessage(const std::string& json_str) {
  GOPHER_LOG_TRACE("JsonRpcProtocolFilter attempting to parse: {}", json_str);
  GOPHER_LOG_FLOW_DEBUG("JSON-RPC parser parsing message bytes={}",
                        json_str.size());
  try {
    // Parse JSON string
    auto json_val = json::JsonValue::parse(json_str);
    return dispatchMessage(json_val);

  } catch (const json::JsonException& e) {
    // JSON parse error
    Error error;
    error.code = jsonrpc::PARSE_ERROR;
    error.message = "JSON parse error: " + std::string(e.what());
    protocol_errors_++;
    handler_.onProtocolError(error);
    return false;

  } catch (const std::exception& e) {
    // Other errors
    Error error;
    error.code = jsonrpc::INTERNAL_ERROR;
    error.message = "Internal error: " + std::string(e.what());
    protocol_errors_++;
    handler_.onProtocolError(error);
    return false;
  }
}

bool JsonRpcProtocolFilter::dispatchMessage(const json::JsonValue& json_val) {
  try {
    // Determine message type and dispatch to callbacks
    if (json_val.contains("method")) {
      if (json_val.contains("id")) {
        // JSON-RPC Request
        jsonrpc::Request request = json::from_json<jsonrpc::Request>(json_val);
        GOPHER_LOG_FLOW_DEBUG("JSON-RPC parser dispatch request method={}",
                              request.method);
        GOPHER_LOG_DEBUG("JsonRpcFilter dispatching request for method: {}",
                         request.method);
        requests_received_++;
        DispatchContextImpl context(*this);
        handler_.onRequestWithContext(request, context);
      } else {
        // JSON-RPC Notification
        jsonrpc::Notification notification =
            json::from_json<jsonrpc::Notification>(json_val);
        GOPHER_LOG_FLOW_DEBUG("JSON-RPC parser dispatch notification method={}",
                              notification.method);
        notifications_received_++;
        DispatchContextImpl context(*this);
        handler_.onNotificationWithContext(notification, context);
      }
    } else if (json_val.contains("result") || json_val.contains("error")) {
      // JSON-RPC Response
      GOPHER_LOG_DEBUG("Parsing response...");
      jsonrpc::Response response = json::from_json<jsonrpc::Response>(json_val);
      GOPHER_LOG_DEBUG("Calling handler_.onResponse");
      responses_received_++;
      DispatchContextImpl context(*this);
      handler_.onResponseWithContext(response, context);
    } else {
      // Invalid JSON-RPC message
      Error error;
      error.code = jsonrpc::INVALID_REQUEST;
      error.message = "Invalid JSON-RPC message format";
      protocol_errors_++;
      handler_.onProtocolError(error);
      return false;
    }

    return true;

  } catch (const json::JsonException& e) {
    Error error;
    error.code = jsonrpc::PARSE_ERROR;
    error.message = "JSON parse error: " + std::string(e.what());
    protocol_errors_++;
    handler_.onProtocolError(error);
    return false;

  } catch (const std::exception& e) {
    Error error;
    error.code = jsonrpc::INTERNAL_ERROR;
    error.message = "Internal error: " + std::string(e.what());
    protocol_errors_++;
    handler_.onProtocolError(error);
    return false;
  }
}

void JsonRpcProtocolFilter::frameMessage(Buffer& data) {
  if (!use_framing_ || data.length() == 0) {
    return;
  }

  // Get message content
  std::string message_content = data.toString();
  size_t msg_len = message_content.length();

  // Create new buffer with length prefix
  auto framed_buffer = std::make_unique<OwnedBuffer>();

  // Add 4-byte length prefix (big-endian)
  uint8_t len_bytes[4];
  len_bytes[0] = (msg_len >> 24) & 0xFF;
  len_bytes[1] = (msg_len >> 16) & 0xFF;
  len_bytes[2] = (msg_len >> 8) & 0xFF;
  len_bytes[3] = msg_len & 0xFF;

  framed_buffer->add(len_bytes, 4);
  framed_buffer->add(message_content);

  // Replace original buffer content
  data.drain(data.length());
  framed_buffer->move(data);
}

}  // namespace filter
}  // namespace mcp
