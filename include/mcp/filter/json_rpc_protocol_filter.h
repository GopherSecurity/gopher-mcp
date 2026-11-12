// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "mcp/buffer.h"
#include "mcp/event/event_loop.h"
#include "mcp/filter/filter_context.h"
#include "mcp/filter/message_size_limit.h"
#include "mcp/json/json_bridge.h"
#include "mcp/message_dispatch_context.h"
#include "mcp/network/filter.h"
#include "mcp/types.h"

namespace mcp {
namespace filter {

/**
 * MCP JSON-RPC Protocol Filter
 *
 * Following production layered architecture:
 * - This filter handles ONLY JSON-RPC protocol processing
 * - Sits above HTTP/SSE filters in the protocol stack
 * - Does NOT handle transport or HTTP concerns
 *
 * Filter Chain Architecture:
 * ```
 * [TCP Socket] → [HTTP Filter] → [SSE Filter] → [MCP JSON-RPC Filter] →
 * [Application] (Raw I/O)      (HTTP layer)    (SSE layer)     (JSON-RPC layer)
 * (Business logic)
 * ```
 *
 * Responsibilities:
 * - Parse JSON-RPC messages (requests, responses, notifications)
 * - Validate JSON-RPC protocol compliance
 * - Route messages to appropriate callbacks
 * - Generate JSON-RPC formatted responses
 * - Handle protocol-level errors
 *
 */
class JsonRpcProtocolFilter : public network::Filter {
 public:
  /**
   * Message handler for JSON-RPC protocol events
   * Application layer implements this to handle business logic
   */
  class MessageHandler {
   public:
    virtual ~MessageHandler() = default;

    /**
     * Called when a JSON-RPC request is received
     * @param request The parsed request
     */
    virtual void onRequest(const jsonrpc::Request& request) = 0;

    /**
     * Called when a JSON-RPC notification is received
     * @param notification The parsed notification
     */
    virtual void onNotification(const jsonrpc::Notification& notification) = 0;

    /**
     * Called when a JSON-RPC response is received
     * @param response The parsed response
     */
    virtual void onResponse(const jsonrpc::Response& response) = 0;

    /**
     * Called on JSON-RPC protocol error
     * @param error The error details
     */
    virtual void onProtocolError(const Error& error) = 0;

    /**
     * Context-carrying variants. The filter that parsed the message builds
     * a per-message context (origin connection + a reply path through this
     * filter's own encoder) and dispatches through these; the defaults
     * forward to the context-free hooks so existing handlers keep working.
     * Handlers that forward toward McpProtocolCallbacks should override
     * these and propagate the context so origin information travels with
     * the message all the way to the application layer. Distinct names
     * (not overloads) keep existing handlers outside the
     * -Woverloaded-virtual hiding trap.
     */
    virtual void onRequestWithContext(const jsonrpc::Request& request,
                                      MessageDispatchContext& context) {
      (void)context;
      onRequest(request);
    }

    virtual void onNotificationWithContext(
        const jsonrpc::Notification& notification,
        MessageDispatchContext& context) {
      (void)context;
      onNotification(notification);
    }

    /**
     * A response, with where it came from. A server needs the origin to
     * accept an answer to a question it asked only from the client it asked.
     */
    virtual void onResponseWithContext(const jsonrpc::Response& response,
                                       MessageDispatchContext& context) {
      (void)context;
      onResponse(response);
    }
  };

  /**
   * Encoder interface for sending JSON-RPC messages
   * Used by application layer to send messages
   */
  class Encoder {
   public:
    virtual ~Encoder() = default;

    /**
     * Encode and send a JSON-RPC request
     * @param request The request to send
     * @return Success or error
     */
    virtual VoidResult encodeRequest(const jsonrpc::Request& request) = 0;

    /**
     * Encode and send a JSON-RPC notification
     * @param notification The notification to send
     * @return Success or error
     */
    virtual VoidResult encodeNotification(
        const jsonrpc::Notification& notification) = 0;

    /**
     * Encode and send a JSON-RPC response
     * @param response The response to send
     * @return Success or error
     */
    virtual VoidResult encodeResponse(const jsonrpc::Response& response) = 0;
  };

  /**
   * Constructor with FilterCreationContext for config-driven filter chains
   * @param context Filter creation context containing dispatcher, callbacks,
   * and transport metadata
   * @param config Filter-specific configuration
   */
  JsonRpcProtocolFilter(const filter::FilterCreationContext& context,
                        const json::JsonValue& config);

  /**
   * Constructor (legacy)
   * @param handler Application message handler for protocol events
   * @param dispatcher Event dispatcher for async operations
   * @param is_server True for server mode, false for client mode
   */
  JsonRpcProtocolFilter(MessageHandler& handler,
                        event::Dispatcher& dispatcher,
                        bool is_server);

  ~JsonRpcProtocolFilter()
      override;  // Defined in .cc to avoid incomplete type issues

  // Network filter interface
  network::FilterStatus onData(Buffer& data, bool end_stream) override;
  network::FilterStatus onNewConnection() override;
  network::FilterStatus onWrite(Buffer& data, bool end_stream) override;

  // Filter initialization
  void initializeReadFilterCallbacks(
      network::ReadFilterCallbacks& callbacks) override;
  void initializeWriteFilterCallbacks(
      network::WriteFilterCallbacks& callbacks) override;

  /**
   * Get the encoder for sending messages
   * @return Reference to the encoder
   */
  Encoder& encoder();

  /**
   * Set message framing mode
   * @param use_framing True to use length-prefixed framing
   */
  void setUseFraming(bool use_framing);

  // Largest message the filter accepts by default, in bytes: the SDK-wide
  // message limit, which the HTTP codec also applies to bodies, so a body it
  // lets through is not refused here.
  static constexpr size_t kDefaultMaxMessageSize = kMaxMcpMessageSize;

  /**
   * Set the largest message the filter accepts
   *
   * A length prefix announcing more, or a newline-delimited message growing
   * past it, is reported as a protocol error and the connection is closed;
   * the filter then ignores any further input.
   *
   * @param max_message_size Limit in bytes
   */
  void setMaxMessageSize(size_t max_message_size);

 private:
  class EncoderImpl;
  friend class EncoderImpl;  // Allow encoder to access private members

  // Per-message dispatch context handed to the MessageHandler: origin is
  // this filter's connection, reply path is this filter's encoder. Nested
  // (like EncoderImpl) so it can read write_callbacks_.
  class DispatchContextImpl;
  friend class DispatchContextImpl;

  /**
   * Parse messages from buffer
   * @param buffer Data buffer containing JSON messages
   */
  void parseMessages(Buffer& buffer);

  /**
   * Parse a single JSON-RPC message
   * @param json_str JSON string to parse
   * @return True if parsed successfully
   */
  bool parseMessage(const std::string& json_str);

  /**
   * Dispatch a parsed JSON-RPC message
   * @param json_val Parsed JSON value
   * @return True if message shape was valid
   */
  bool dispatchMessage(const json::JsonValue& json_val);

  /**
   * Refuse a message over max_message_size_: report it, drop what is
   * buffered, close the connection and ignore further input
   * @param size The size announced or reached
   */
  void rejectOversizedMessage(size_t size);

  /**
   * Frame outgoing message with length prefix if needed
   * @param data Buffer containing message to frame
   */
  void frameMessage(Buffer& data);

  // Protocol callback bridge (using MessageHandler interface)
  std::unique_ptr<MessageHandler> protocol_bridge_;

  MessageHandler& handler_;
  event::Dispatcher& dispatcher_;
  bool is_server_;
  bool use_framing_{false};
  size_t max_message_size_{kDefaultMaxMessageSize};
  bool oversized_message_rejected_{false};

  std::string partial_message_;
  std::unique_ptr<EncoderImpl> encoder_;

  // Filter callbacks
  network::WriteFilterCallbacks* write_callbacks_{nullptr};

  // Statistics
  uint64_t requests_received_{0};
  uint64_t responses_received_{0};
  uint64_t notifications_received_{0};
  uint64_t protocol_errors_{0};
};

}  // namespace filter
}  // namespace mcp