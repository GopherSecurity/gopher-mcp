// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * HTTP Codec Filter Implementation
 *
 * Following production architecture:
 * - Handles HTTP/1.1 protocol processing for both client and server modes
 * - Completely separate from transport layer
 * - Works with any transport socket that provides raw I/O
 * - Integrates with HttpCodecStateMachine for state management
 */

#include "mcp/filter/http_codec_filter.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <sstream>

#include "mcp/filter/message_size_limit.h"
#if MCP_HAS_LLHTTP
#include "mcp/http/llhttp_parser.h"
#endif
#include "mcp/http/response_writer.h"
#include "mcp/logging/log_macros.h"
#include "mcp/network/connection.h"

namespace mcp {
namespace filter {

namespace {
// A body may not exceed the SDK-wide message limit, which the JSON-RPC filter
// above this codec applies too.
constexpr size_t kMaxHttpBodyChunkSize = kMaxMcpMessageSize;
constexpr size_t kMaxHttpBodySize = kMaxMcpMessageSize;

std::string toLowerHeaderName(std::string value) {
  std::transform(
      value.begin(), value.end(), value.begin(),
      [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}
}  // namespace

bool isValidClientHeader(const std::string& name, const std::string& value) {
  auto has_invalid_byte = [](const std::string& text) {
    return text.find_first_of("\r\n\0", 0, 3) != std::string::npos;
  };
  return !name.empty() && !value.empty() && !has_invalid_byte(name) &&
         !has_invalid_byte(value);
}

bool isGeneratedClientHeader(const std::string& name) {
  // A name starting with a colon is not a header at all — it is how this
  // codec has always spelled the parts of the request line. Saying one
  // out loud on the wire would be a header nobody asked for.
  if (!name.empty() && name[0] == ':') {
    return true;
  }
  const std::string lower = toLowerHeaderName(name);
  return lower == "host" || lower == "content-length" ||
         lower == "transfer-encoding" || lower == "connection" ||
         lower == "accept" || lower == "content-type" ||
         lower == "user-agent" || lower == "cache-control";
}

namespace {
void appendClientHeaders(std::ostringstream& request,
                         const std::map<std::string, std::string>& headers) {
  for (const auto& header : headers) {
    if (!isValidClientHeader(header.first, header.second) ||
        isGeneratedClientHeader(header.first)) {
      continue;
    }
    request << header.first << ": " << header.second << "\r\n";
  }
}
}  // namespace

// HttpFilterChainBridge implementation

HttpCodecFilter::HttpFilterChainBridge::HttpFilterChainBridge(
    HttpCodecFilter& parent_filter)
    : parent_filter_(parent_filter) {
  GOPHER_LOG_DEBUG("HttpFilterChainBridge created");
}

void HttpCodecFilter::HttpFilterChainBridge::onHeaders(
    const std::map<std::string, std::string>& headers, bool keep_alive) {
  GOPHER_LOG_DEBUG("HttpFilterChainBridge::onHeaders - received {} headers",
                   headers.size());

  (void)headers;
  (void)keep_alive;
}

void HttpCodecFilter::HttpFilterChainBridge::onBody(const std::string& data,
                                                    bool end_stream) {
  GOPHER_LOG_DEBUG(
      "HttpFilterChainBridge::onBody - received {} bytes, end_stream={}",
      data.length(), end_stream);

  if (!data.empty()) {
    forwardBodyToNextFilter(data, end_stream);
  }
}

void HttpCodecFilter::HttpFilterChainBridge::onMessageComplete() {
  GOPHER_LOG_DEBUG("HttpFilterChainBridge::onMessageComplete");
}

void HttpCodecFilter::HttpFilterChainBridge::onError(const std::string& error) {
  GOPHER_LOG_ERROR("HttpFilterChainBridge::onError - {}", error);
  // Error handling - could inject error into filter chain if needed
}

void HttpCodecFilter::HttpFilterChainBridge::forwardBodyToNextFilter(
    const std::string& body, bool end_stream) {
  if (!parent_filter_.read_callbacks_ || body.empty()) {
    return;
  }

  GOPHER_LOG_TRACE("HttpFilterChainBridge forwarding body chunk: {}", body);

  OwnedBuffer buffer;
  buffer.add(body);
  parent_filter_.read_callbacks_->injectReadDataToFilterChain(buffer,
                                                              end_stream);
}

// Constructor
HttpCodecFilter::HttpCodecFilter(MessageCallbacks& callbacks,
                                 event::Dispatcher& dispatcher,
                                 bool is_server)
    : message_callbacks_(&callbacks),
      dispatcher_(dispatcher),
      is_server_(is_server) {
  GOPHER_LOG_DEBUG("HttpCodecFilter CONSTRUCTOR is_server={}", is_server_);
  // Initialize HTTP parser callbacks
  parser_callbacks_ = std::make_unique<ParserCallbacks>(*this);

  // Create HTTP/1.1 parser using llhttp
  // Parser type depends on mode: REQUEST for server, RESPONSE for client
#if MCP_HAS_LLHTTP
  http::HttpParserType parser_type = is_server_
                                         ? http::HttpParserType::REQUEST
                                         : http::HttpParserType::RESPONSE;
  parser_ = std::make_unique<http::LLHttpParser>(
      parser_type, parser_callbacks_.get(), http::HttpVersion::HTTP_1_1);
#else
  // llhttp not available - parser will be null
  // HTTP codec operations will fail at runtime
  GOPHER_LOG_WARN(
      "HttpCodecFilter created without llhttp support - HTTP parsing disabled");
#endif

  // Initialize message encoder
  message_encoder_ = std::make_unique<MessageEncoderImpl>(*this);

  // Initialize HTTP codec state machine.
  // Client-side body_timeout is disabled (0 == no timeout): an SSE response
  // body is an open-ended stream that may stay silent between events for
  // longer than a request/response body timeout would tolerate. Servers keep
  // the bounded timeout — request bodies are expected to complete promptly.
  HttpCodecStateMachineConfig config;
  config.is_server = is_server_;
  config.header_timeout = std::chrono::milliseconds(30000);
  config.body_timeout = is_server_ ? std::chrono::milliseconds(60000)
                                   : std::chrono::milliseconds(0);
  config.idle_timeout = std::chrono::milliseconds(120000);
  config.enable_keep_alive = true;
  config.state_change_callback =
      [this](const HttpCodecStateTransitionContext& ctx) {
        onCodecStateChange(ctx);
      };
  config.error_callback = [this](const std::string& error) {
    onCodecError(error);
  };

  state_machine_ = std::make_unique<HttpCodecStateMachine>(dispatcher_, config);

  // Initialize stream context for first request
  // HTTP/1.1 uses stream_id 0 (only one stream per connection)
  current_stream_ = stream_manager_.getOrCreateContext(0);
}

// Constructor with FilterCreationContext for config-driven filter chains
HttpCodecFilter::HttpCodecFilter(const filter::FilterCreationContext& context,
                                 const json::JsonValue& config)
    : message_callbacks_(nullptr),
      dispatcher_(context.dispatcher),
      is_server_(context.isServer()) {
  // Create the filter bridge - this will be used to coordinate body forwarding
  filter_bridge_ = std::make_unique<HttpFilterChainBridge>(*this);
  message_callbacks_ = filter_bridge_.get();

  // Initialize HTTP parser callbacks
  parser_callbacks_ = std::make_unique<ParserCallbacks>(*this);

  // Create HTTP/1.1 parser using llhttp
#if MCP_HAS_LLHTTP
  http::HttpParserType parser_type = is_server_
                                         ? http::HttpParserType::REQUEST
                                         : http::HttpParserType::RESPONSE;
  parser_ = std::make_unique<http::LLHttpParser>(
      parser_type, parser_callbacks_.get(), http::HttpVersion::HTTP_1_1);
#else
  // llhttp not available - parser will be null
  GOPHER_LOG_WARN(
      "HttpCodecFilter created without llhttp support - HTTP parsing disabled");
#endif

  // Initialize message encoder
  message_encoder_ = std::make_unique<MessageEncoderImpl>(*this);

  // Initialize HTTP codec state machine.
  // Client-side body_timeout is disabled (0) for the same reason as the
  // other constructor: SSE streams may sit idle between server-pushed events.
  // TODO: Extract timeout values from config parameter
  HttpCodecStateMachineConfig sm_config;
  sm_config.is_server = is_server_;
  sm_config.header_timeout = std::chrono::milliseconds(30000);
  sm_config.body_timeout = is_server_ ? std::chrono::milliseconds(60000)
                                      : std::chrono::milliseconds(0);
  sm_config.idle_timeout = std::chrono::milliseconds(120000);
  sm_config.enable_keep_alive = true;
  sm_config.state_change_callback =
      [this](const HttpCodecStateTransitionContext& ctx) {
        onCodecStateChange(ctx);
      };
  sm_config.error_callback = [this](const std::string& error) {
    onCodecError(error);
  };

  state_machine_ =
      std::make_unique<HttpCodecStateMachine>(dispatcher_, sm_config);

  // Initialize stream context for first request
  current_stream_ = stream_manager_.getOrCreateContext(0);
}

HttpCodecFilter::~HttpCodecFilter() = default;

// network::ReadFilter interface
network::FilterStatus HttpCodecFilter::onNewConnection() {
  // State machine starts in appropriate state based on mode
  // Server: WaitingForRequest, Client: Idle
  // Initialize stream context for HTTP/1.1 (stream_id 0)
  current_stream_ = stream_manager_.getOrCreateContext(0);
  return network::FilterStatus::Continue;
}

network::FilterStatus HttpCodecFilter::onData(Buffer& data, bool end_stream) {
  GOPHER_LOG_DEBUG(
      "HttpCodecFilter::onData called with {} bytes, end_stream={}",
      data.length(), end_stream);

  if (request_processing_paused_) {
    // A response is still going out, so nothing that arrives now can be
    // answered yet. Hold the bytes and parse them once the gate opens.
    if (data.length() > 0) {
      bufferGatedInput(data);
    }
    // End-of-file is not something to hold: the peer going away is how a
    // streaming exchange learns it should stop, and that has to be acted on
    // while there is still something to stop.
    if (end_stream && gate_callbacks_) {
      GOPHER_LOG_DEBUG("HttpCodecFilter: peer half-closed while gated");
      gate_callbacks_->onGatedEof();
    }
    return network::FilterStatus::StopIteration;
  }

  // Check if we need to reset for next message
  if (state_machine_->currentState() == HttpCodecState::Closed) {
    // Reset for next message if connection was closed
    state_machine_->resetForNextRequest();
    // Get new stream context for next request
    current_stream_ =
        stream_manager_.getOrCreateContext(0);  // HTTP/1.1 uses stream_id 0
    current_stream_->reset();
  }

  // Ensure we have a stream context
  if (!current_stream_) {
    current_stream_ = stream_manager_.getOrCreateContext(0);
  }

  // Process HTTP data
  dispatch(data);

  GOPHER_LOG_DEBUG(
      "HttpCodecFilter::onData completed, remaining data: {} bytes",
      data.length());

  return network::FilterStatus::Continue;
}

// network::WriteFilter interface
network::FilterStatus HttpCodecFilter::onWrite(Buffer& data, bool end_stream) {
  GOPHER_LOG_DEBUG(
      "HttpCodecFilter::onWrite called with {} bytes, is_server={}",
      data.length(), is_server_);

  // A request that is not one of the two this codec sends by itself.
  // Asked for on the per-request header map, because that is the channel
  // a request's own headers already travel on and there is nothing else
  // that arrives with a write. Stripped before the headers go out — see
  // isGeneratedClientHeader.
  const std::map<std::string, std::string>& effective_headers =
      client_header_source_ ? *client_header_source_ : client_headers_;
  std::string bodyless_method;
  if (!is_server_) {
    auto method_it = effective_headers.find(":method");
    if (method_it != effective_headers.end() && method_it->second != "POST") {
      bodyless_method = method_it->second;
    }
  }

  // Following production pattern: format HTTP message in-place
  // Don't early return for empty data in client mode - the SSE GET and
  // the requests that are about the conversation rather than a message
  // in it both have no body.
  if (data.length() == 0 && bodyless_method.empty() &&
      (is_server_ || !use_sse_get_ || sse_get_sent_)) {
    return network::FilterStatus::Continue;
  }

  if (is_server_) {
    // For server mode, this is a response that needs HTTP framing
    // Check if we're in a state where we can send a response
    auto current_state = state_machine_->currentState();

    // Allow sending response in most server states
    if (current_state != HttpCodecState::Closed &&
        current_state != HttpCodecState::Error) {
      // Save the original response body
      size_t body_length = data.length();
      std::string body_data(
          static_cast<const char*>(data.linearize(body_length)), body_length);

      // Check if data is already HTTP-formatted (from routing filter)
      // If so, pass through without adding more HTTP framing
      if (body_data.length() >= 5 && body_data.compare(0, 5, "HTTP/") == 0) {
        GOPHER_LOG_DEBUG(
            "HttpCodecFilter::onWrite - data already HTTP formatted, "
            "passing through");
        return network::FilterStatus::Continue;
      }

      // Clear the buffer to build formatted HTTP response
      data.drain(body_length);

      // Response framing is an explicit decision, never a guess about what
      // the payload looks like. Anything that wants a streamed body opens
      // one through the response writer; whatever arrives here is a complete
      // answer and is framed with a Content-Length.
      http::ResponseWriter::Options options;
      // http_major is always 1; http_minor distinguishes 1.0 from 1.1.
      options.http_1_1 = !current_stream_ || current_stream_->http_minor != 0;
      options.keep_alive = !current_stream_ || current_stream_->keep_alive;

      GOPHER_LOG_TRACE("onWrite: Content-Length={} body_preview={}...",
                       body_length, body_data.substr(0, 50));

      http::ResponseWriter::HeaderList headers{
          {"Content-Type", "application/json"}, {"Cache-Control", "no-cache"}};
      // Whether a browser may read this answer is decided by whoever
      // judged the request, not here. Unset — client mode, and anyone
      // using the codec on its own — means no such headers at all.
      if (response_headers_) {
        for (const auto& header : response_headers_()) {
          headers.emplace_back(header.first, header.second);
        }
      }

      http::ResponseWriter writer(options);
      writer.startUnary(static_cast<int>(http::HttpStatusCode::OK), headers,
                        body_data);
      writer.drainTo(data);

      // Update state machine
      state_machine_->handleEvent(HttpCodecEvent::ResponseBegin);
      if (end_stream) {
        state_machine_->handleEvent(HttpCodecEvent::ResponseComplete);
      }
    }
  } else {
    // Client mode: format as HTTP request (GET for SSE init, POST for messages)
    auto current_state = state_machine_->currentState();

    GOPHER_LOG_DEBUG(
        "HttpCodecFilter::onWrite client state={}, data_len={}, "
        "use_sse_get={}, sse_get_sent={}",
        HttpCodecStateMachine::getStateName(current_state), data.length(),
        use_sse_get_, sse_get_sent_);

    // Check if we can send a request
    // Client can send when idle or while waiting for response (HTTP pipelining)
    // HTTP/1.1 allows multiple requests to be sent before receiving responses
    // Also allow sending while receiving SSE response body - SSE is a
    // continuous stream and we need to be able to POST to message endpoint on
    // same connection
    if (current_state == HttpCodecState::Idle ||
        current_state == HttpCodecState::WaitingForResponse ||
        current_state == HttpCodecState::ReceivingResponseBody) {
      // Check if this is an SSE GET initialization request
      // SSE GET is triggered by empty data with use_sse_get_ flag
      bool is_sse_get = use_sse_get_ && !sse_get_sent_ && data.length() == 0;
      GOPHER_LOG_DEBUG("HttpCodecFilter is_sse_get={}", is_sse_get);
      if (is_sse_get) {
        bodyless_method.clear();
      }

      // Save the original request body (JSON-RPC) if any
      size_t body_length = data.length();
      std::string body_data;
      if (body_length > 0) {
        body_data = std::string(
            static_cast<const char*>(data.linearize(body_length)), body_length);
        // Clear the buffer to build formatted HTTP request
        data.drain(body_length);
      }

      // Build HTTP request
      std::ostringstream request;

      if (is_sse_get) {
        // SSE initialization: GET request with no body
        request << "GET " << client_path_ << " HTTP/1.1\r\n";
        request << "Host: " << client_host_ << "\r\n";
        request << "Accept: text/event-stream\r\n";
        request << "Cache-Control: no-cache\r\n";
        request << "Connection: keep-alive\r\n";
        request << "User-Agent: gopher-mcp/1.0\r\n";
        appendClientHeaders(request, effective_headers);
        request << "\r\n";

        sse_get_sent_ = true;
        GOPHER_LOG_DEBUG("HttpCodecFilter sending SSE GET request to {}",
                         client_path_);
      } else if (!bodyless_method.empty()) {
        // A request about the conversation rather than a message in it —
        // opening a stream, or ending a session. No body, so no
        // Content-Type and no Content-Length either: a length of zero
        // and no length at all are different things to a server reading
        // this, and only one of them is what was meant.
        //
        // What is asked for can be said too, on the same map: a request
        // for a stream and a request to end a session are the same shape
        // wanting different answers.
        std::string accept = "application/json, text/event-stream";
        auto accept_it = effective_headers.find(":accept");
        if (accept_it != effective_headers.end() &&
            !accept_it->second.empty()) {
          accept = accept_it->second;
        }
        request << bodyless_method << " " << client_path_ << " HTTP/1.1\r\n";
        request << "Host: " << client_host_ << "\r\n";
        request << "Accept: " << accept << "\r\n";
        request << "Connection: keep-alive\r\n";
        request << "User-Agent: gopher-mcp/1.0\r\n";
        appendClientHeaders(request, effective_headers);
        request << "\r\n";

        GOPHER_LOG_DEBUG("HttpCodecFilter sending {} {}", bodyless_method,
                         client_path_);
      } else {
        // Regular POST request with JSON-RPC body
        // Use message_endpoint_ if available (from SSE endpoint event)
        std::string post_path = client_path_;
        if (has_message_endpoint_) {
          // Extract path from full URL (message_endpoint_ is a full URL)
          // Find the path after the host (after :// and the first /)
          size_t proto_pos = message_endpoint_.find("://");
          if (proto_pos != std::string::npos) {
            size_t path_pos = message_endpoint_.find('/', proto_pos + 3);
            if (path_pos != std::string::npos) {
              post_path = message_endpoint_.substr(path_pos);
            }
          } else {
            // No protocol, assume it's already a path
            post_path = message_endpoint_;
          }
        }
        GOPHER_LOG_DEBUG("HttpCodecFilter POST path: {}", post_path);

        request << "POST " << post_path << " HTTP/1.1\r\n";
        request << "Host: " << client_host_ << "\r\n";
        request << "Content-Type: application/json\r\n";
        request << "Content-Length: " << body_length << "\r\n";
        // MCP servers may require both Accept types
        // Always include both to maximize compatibility
        request << "Accept: application/json, text/event-stream\r\n";
        request << "Connection: keep-alive\r\n";
        request << "User-Agent: gopher-mcp/1.0\r\n";
        appendClientHeaders(request, effective_headers);
        request << "\r\n";
        request << body_data;
      }

      // Add formatted request to buffer
      std::string request_str = request.str();
      data.add(request_str.c_str(), request_str.length());

      GOPHER_LOG_DEBUG(
          "HttpCodecFilter client sending HTTP request (len={}): {}...",
          request_str.length(), request_str.substr(0, 200));

      // Update state machine - only transition if we're in Idle state
      // For pipelined requests (when already WaitingForResponse), just send
      // without additional state transitions
      if (current_state == HttpCodecState::Idle) {
        state_machine_->handleEvent(HttpCodecEvent::RequestBegin);
        state_machine_->handleEvent(HttpCodecEvent::RequestComplete);
      }
    }
  }
  return network::FilterStatus::Continue;
}

void HttpCodecFilter::bufferGatedInput(Buffer& data) {
  const size_t incoming = data.length();
  if (incoming == 0) {
    return;
  }

  if (gated_input_.length() + incoming > gated_input_limit_) {
    // Nothing useful can be said on the wire here: a response is already in
    // flight, so an error status would land in the middle of its body.
    data.drain(incoming);
    if (!gate_overflowed_) {
      gate_overflowed_ = true;
      GOPHER_LOG_WARN(
          "HttpCodecFilter: gated input exceeded {} bytes, closing transport",
          gated_input_limit_);
      if (gate_callbacks_) {
        gate_callbacks_->onGatedInputOverflow();
      }
    }
    return;
  }

  data.move(gated_input_);
}

void HttpCodecFilter::pauseRequestProcessing() {
  if (request_processing_paused_) {
    return;
  }
  request_processing_paused_ = true;
  gate_overflowed_ = false;
  GOPHER_LOG_DEBUG("HttpCodecFilter: request processing paused");
}

void HttpCodecFilter::resumeRequestProcessing() {
  if (!request_processing_paused_) {
    return;
  }
  request_processing_paused_ = false;
  GOPHER_LOG_DEBUG("HttpCodecFilter: request processing resumed, {} bytes held",
                   gated_input_.length());

  // The parser stopped itself mid-buffer when the gate shut; let it go on.
  if (parser_ && parser_->getStatus() == http::ParserStatus::Paused) {
    parser_->resume();
  }

  if (gated_input_.length() == 0) {
    return;
  }

  // Feed what was held back through the normal path so those requests are
  // answered in the order they arrived. dispatch() may shut the gate again
  // partway through, in which case whatever is left goes back into the
  // buffer and waits for the next resume.
  OwnedBuffer pending;
  gated_input_.move(pending);
  onData(pending, /*end_stream=*/false);
}

// Process incoming HTTP data
void HttpCodecFilter::dispatch(Buffer& data) {
  size_t data_len = data.length();
  if (data_len == 0) {
    return;
  }

  // Get linearized data for parsing
  const char* raw_data = static_cast<const char*>(data.linearize(data_len));

  // Parse HTTP data
  size_t consumed = parser_->execute(raw_data, data_len);

  // Drain consumed data from buffer
  data.drain(consumed);

  if (parser_->getStatus() == http::ParserStatus::Paused) {
    // A response stream opened while these bytes were being parsed. Take
    // custody of the remainder so nothing downstream mistakes it for body
    // data, and leave it for resumeRequestProcessing to work through.
    GOPHER_LOG_DEBUG("HttpCodecFilter: parser paused with {} bytes unparsed",
                     data.length());
    bufferGatedInput(data);
    return;
  }

  if (pending_parser_error_.has_value()) {
    std::string error = std::move(pending_parser_error_.value());
    pending_parser_error_.reset();
    handleParserError(error);
    return;
  }

  // Check for parser errors
  if (parser_->getStatus() == http::ParserStatus::Error) {
    handleParserError(parser_->getError());
  }
}

void HttpCodecFilter::handleParserError(const std::string& error) {
  state_machine_->handleEvent(HttpCodecEvent::ParseError);
  MessageCallbacks* callbacks = message_callbacks_;
  if (callbacks) {
    std::weak_ptr<LifetimeToken> lifetime = lifetime_token_;
    dispatcher_.post([lifetime, callbacks, error]() {
      if (lifetime.expired()) {
        return;
      }
      callbacks->onError(error);
    });
  }
}

void HttpCodecFilter::sendMessageData(Buffer& data) {
  // This method transfers the accumulated message buffer to the data buffer
  // It should be called after headers (and optionally body) have been added
  //
  // CRITICAL: Do NOT call connection().write() here - causes infinite
  // recursion! We're already in the write path, just transfer the buffer
  // contents

  if (message_buffer_.length() > 0) {
    // Move message buffer content to data
    data.move(message_buffer_);
  }

  // The caller is responsible for writing the data through the appropriate path
  // This avoids recursion issues when called from within the filter chain
}

// ParserCallbacks implementation
http::ParserCallbackResult HttpCodecFilter::ParserCallbacks::onMessageBegin() {
  // Event depends on mode: RequestBegin for server, ResponseBegin for client
  if (parent_.is_server_) {
    parent_.state_machine_->handleEvent(HttpCodecEvent::RequestBegin);
  } else {
    parent_.state_machine_->handleEvent(HttpCodecEvent::ResponseBegin);
  }

  // Ensure we have a stream context
  if (!parent_.current_stream_) {
    parent_.current_stream_ = parent_.stream_manager_.getOrCreateContext(0);
  }

  // Reset stream context for new message
  parent_.current_stream_->reset();
  current_header_field_.clear();
  current_header_value_.clear();
  if (parent_.is_server_ && parent_.request_start_) {
    parent_.request_start_();
  }
  return http::ParserCallbackResult::Success;
}

http::ParserCallbackResult HttpCodecFilter::ParserCallbacks::onUrl(
    const char* data, size_t length) {
  // Server mode: store URL for request
  if (parent_.is_server_ && parent_.current_stream_) {
    parent_.current_stream_->url = std::string(data, length);
    parent_.current_stream_->headers["url"] = parent_.current_stream_->url;
    // Extract path from URL
    parent_.current_stream_->path = parent_.current_stream_->url;
  }
  return http::ParserCallbackResult::Success;
}

http::ParserCallbackResult HttpCodecFilter::ParserCallbacks::onStatus(
    const char* data, size_t length) {
  // Client mode: store status for response
  if (!parent_.is_server_ && parent_.current_stream_) {
    parent_.current_stream_->status = std::string(data, length);
    parent_.current_stream_->headers["status"] =
        parent_.current_stream_->status;
  }
  return http::ParserCallbackResult::Success;
}

http::ParserCallbackResult HttpCodecFilter::ParserCallbacks::onHeaderField(
    const char* data, size_t length) {
  // If we have a pending header value, store it
  if (!current_header_field_.empty() && !current_header_value_.empty() &&
      parent_.current_stream_) {
    // Convert to lowercase for case-insensitive comparison
    std::string lower_field = current_header_field_;
    std::transform(lower_field.begin(), lower_field.end(), lower_field.begin(),
                   ::tolower);
    parent_.current_stream_->headers[lower_field] = current_header_value_;
    current_header_value_.clear();
  }

  current_header_field_ = std::string(data, length);
  return http::ParserCallbackResult::Success;
}

http::ParserCallbackResult HttpCodecFilter::ParserCallbacks::onHeaderValue(
    const char* data, size_t length) {
  current_header_value_.append(data, length);
  return http::ParserCallbackResult::Success;
}

http::ParserCallbackResult
HttpCodecFilter::ParserCallbacks::onHeadersComplete() {
  if (!parent_.current_stream_) {
    return http::ParserCallbackResult::Error;
  }

  // Store last header
  if (!current_header_field_.empty() && !current_header_value_.empty()) {
    std::string lower_field = current_header_field_;
    std::transform(lower_field.begin(), lower_field.end(), lower_field.begin(),
                   ::tolower);
    parent_.current_stream_->headers[lower_field] = current_header_value_;
  }

  // Store HTTP version from the request for use in response
  auto version = parent_.parser_->httpVersion();
  parent_.current_stream_->http_major =
      (version == http::HttpVersion::HTTP_1_0) ? 1 : 1;
  parent_.current_stream_->http_minor =
      (version == http::HttpVersion::HTTP_1_0) ? 0 : 1;

  // Store Accept header for response formatting
  auto accept_it = parent_.current_stream_->headers.find("accept");
  if (accept_it != parent_.current_stream_->headers.end()) {
    parent_.current_stream_->accept_header = accept_it->second;
  }

  // Add HTTP method to headers for routing filter
  if (parent_.is_server_) {
    http::HttpMethod method = parent_.parser_->httpMethod();
    std::string method_str;
    switch (method) {
      case http::HttpMethod::GET:
        method_str = "GET";
        break;
      case http::HttpMethod::POST:
        method_str = "POST";
        break;
      case http::HttpMethod::PUT:
        method_str = "PUT";
        break;
      case http::HttpMethod::DELETE:
        method_str = "DELETE";
        break;
      case http::HttpMethod::HEAD:
        method_str = "HEAD";
        break;
      case http::HttpMethod::OPTIONS:
        method_str = "OPTIONS";
        break;
      case http::HttpMethod::PATCH:
        method_str = "PATCH";
        break;
      case http::HttpMethod::CONNECT:
        method_str = "CONNECT";
        break;
      case http::HttpMethod::TRACE:
        method_str = "TRACE";
        break;
      default:
        method_str = "UNKNOWN";
        break;
    }
    parent_.current_stream_->headers[":method"] = method_str;
    parent_.current_stream_->method = method_str;
  } else {
    // Client mode: surface numeric response status as :status pseudo-header.
    // Callers (HttpAsyncClient, etc.) need the numeric code, not just the
    // reason phrase that onStatus already captures into headers["status"].
    auto status_code = static_cast<uint16_t>(parent_.parser_->statusCode());
    parent_.current_stream_->headers[":status"] = std::to_string(status_code);
  }

  // Check keep-alive
  parent_.current_stream_->keep_alive = parent_.parser_->shouldKeepAlive();

  // Determine if message has body based on Content-Length or Transfer-Encoding
  bool has_body = false;
  auto content_length_it =
      parent_.current_stream_->headers.find("content-length");
  auto transfer_encoding_it =
      parent_.current_stream_->headers.find("transfer-encoding");

  if (content_length_it != parent_.current_stream_->headers.end()) {
    int content_length = std::stoi(content_length_it->second);
    has_body = (content_length > 0);
  } else if (transfer_encoding_it != parent_.current_stream_->headers.end() &&
             transfer_encoding_it->second.find("chunked") !=
                 std::string::npos) {
    has_body = true;
  }

  // Set body expectation for state machine based on mode
  if (parent_.is_server_) {
    parent_.state_machine_->setExpectRequestBody(has_body);
  } else {
    parent_.state_machine_->setExpectResponseBody(has_body);
  }

  // Trigger headers complete event based on mode
  if (parent_.is_server_) {
    parent_.state_machine_->handleEvent(HttpCodecEvent::RequestHeadersComplete);
  } else {
    parent_.state_machine_->handleEvent(
        HttpCodecEvent::ResponseHeadersComplete);
  }

  // Notify callbacks
  if (parent_.message_callbacks_) {
    parent_.message_callbacks_->onHeaders(parent_.current_stream_->headers,
                                          parent_.current_stream_->keep_alive);
  }

  // Handling those headers may have opened a response stream, which shuts
  // the gate. Stop the parser here rather than returning: anything else in
  // this buffer is a pipelined request that cannot be answered until the
  // stream in front of it finishes, and without this it would be parsed and
  // dispatched before the gate ever took effect.
  if (parent_.request_processing_paused_) {
    return parent_.parser_->pause();
  }

  return http::ParserCallbackResult::Success;
}

http::ParserCallbackResult HttpCodecFilter::ParserCallbacks::onBody(
    const char* data, size_t length) {
  GOPHER_LOG_DEBUG("ParserCallbacks::onBody - received {} bytes", length);

  if (length == 0) {
    return http::ParserCallbackResult::Success;
  }

  if (data == nullptr || length > kMaxHttpBodyChunkSize) {
    GOPHER_LOG_ERROR(
        "HTTP body chunk rejected: data_present={} length={} max={}",
        data != nullptr, length, kMaxHttpBodyChunkSize);
    parent_.pending_parser_error_ = "HTTP body chunk exceeds codec limit";
    return http::ParserCallbackResult::Error;
  }

  // For client mode (receiving responses), forward body data immediately
  // This is critical for SSE streams which never complete
  if (!parent_.is_server_ && parent_.message_callbacks_) {
    try {
      std::string body_chunk(data, length);
      GOPHER_LOG_DEBUG(
          "HttpCodecFilter forwarding body chunk: {}...",
          body_chunk.substr(0, std::min(body_chunk.length(), (size_t)100)));
      parent_.message_callbacks_->onBody(body_chunk, false);
    } catch (const std::bad_alloc&) {
      GOPHER_LOG_ERROR("HTTP body chunk allocation failed: length={}", length);
      parent_.pending_parser_error_ = "HTTP body chunk allocation failed";
      return http::ParserCallbackResult::Error;
    }

    // Client response bodies are streamed to the next filter as chunks. Do not
    // retain them in current_stream_->body because SSE responses can stay open
    // indefinitely, and onMessageComplete would also forward a duplicate copy
    // for finite responses.
    parent_.state_machine_->handleEvent(HttpCodecEvent::ResponseBodyData);
    return http::ParserCallbackResult::Success;
  }

  if (parent_.current_stream_) {
    const size_t current_body_size = parent_.current_stream_->body.length();
    if (current_body_size > kMaxHttpBodySize ||
        length > kMaxHttpBodySize - current_body_size) {
      GOPHER_LOG_ERROR("HTTP body rejected: accumulated={} incoming={} max={}",
                       current_body_size, length, kMaxHttpBodySize);
      parent_.pending_parser_error_ = "HTTP body exceeds codec limit";
      return http::ParserCallbackResult::Error;
    }

    try {
      parent_.current_stream_->body.append(data, length);
      GOPHER_LOG_DEBUG("ParserCallbacks::onBody - total body now {} bytes",
                       parent_.current_stream_->body.length());
    } catch (const std::bad_alloc&) {
      GOPHER_LOG_ERROR("HTTP body accumulation allocation failed: length={}",
                       length);
      parent_.pending_parser_error_ =
          "HTTP body accumulation allocation failed";
      return http::ParserCallbackResult::Error;
    }
  }
  // Trigger body data event based on mode
  if (parent_.is_server_) {
    parent_.state_machine_->handleEvent(HttpCodecEvent::RequestBodyData);
  } else {
    parent_.state_machine_->handleEvent(HttpCodecEvent::ResponseBodyData);
  }
  return http::ParserCallbackResult::Success;
}

http::ParserCallbackResult
HttpCodecFilter::ParserCallbacks::onMessageComplete() {
  GOPHER_LOG_DEBUG(
      "ParserCallbacks::onMessageComplete - is_server={} body_len={}",
      parent_.is_server_,
      parent_.current_stream_ ? parent_.current_stream_->body.length() : 0);
  // Trigger message complete event based on mode
  if (parent_.is_server_) {
    parent_.state_machine_->handleEvent(HttpCodecEvent::RequestComplete);
  } else {
    parent_.state_machine_->handleEvent(HttpCodecEvent::ResponseComplete);
  }

  // Send body to callbacks
  if (parent_.current_stream_ && !parent_.current_stream_->body.empty()) {
    GOPHER_LOG_DEBUG("ParserCallbacks::onMessageComplete - forwarding body");
    if (parent_.message_callbacks_) {
      parent_.message_callbacks_->onBody(parent_.current_stream_->body, true);
    }
  } else {
    GOPHER_LOG_DEBUG(
        "ParserCallbacks::onMessageComplete - NO BODY to forward!");
  }

  if (parent_.message_callbacks_) {
    parent_.message_callbacks_->onMessageComplete();
  }

  // Dispatching the request may have opened a response stream. This is the
  // message boundary, so stopping here leaves any pipelined request behind
  // it untouched until the response in front of it is done.
  if (parent_.request_processing_paused_) {
    return parent_.parser_->pause();
  }

  return http::ParserCallbackResult::Success;
}

http::ParserCallbackResult HttpCodecFilter::ParserCallbacks::onChunkHeader(
    size_t chunk_size) {
  // Handle chunked encoding if needed
  return http::ParserCallbackResult::Success;
}

http::ParserCallbackResult HttpCodecFilter::ParserCallbacks::onChunkComplete() {
  return http::ParserCallbackResult::Success;
}

void HttpCodecFilter::ParserCallbacks::onError(const std::string& error) {
  parent_.pending_parser_error_ = error;
}

// MessageEncoderImpl implementation
void HttpCodecFilter::MessageEncoderImpl::encodeHeaders(
    const std::string& status_code_or_method,
    const std::map<std::string, std::string>& headers,
    bool end_stream,
    const std::string& path) {
  // Ensure we have a stream context for encoding
  if (!parent_.current_stream_) {
    parent_.current_stream_ = parent_.stream_manager_.getOrCreateContext(0);
  }

  std::ostringstream message;

  if (parent_.is_server_) {
    // Server mode: encode response using the same HTTP version as the request
    parent_.state_machine_->handleEvent(HttpCodecEvent::ResponseBegin);

    int status_code = std::stoi(status_code_or_method);

    // Use the HTTP version from the request for transparent protocol handling
    std::ostringstream version_str;
    if (parent_.current_stream_) {
      version_str << "HTTP/"
                  << static_cast<int>(parent_.current_stream_->http_major)
                  << "."
                  << static_cast<int>(parent_.current_stream_->http_minor);
    } else {
      version_str << "HTTP/1.1";  // Default fallback
    }
    // Reason phrase comes from the shared status table so every code the
    // codec can emit renders correctly, not just a handful.
    message << version_str.str() << " " << status_code << " "
            << http::httpStatusCodeToString(
                   static_cast<http::HttpStatusCode>(status_code))
            << "\r\n";
  } else {
    // Client mode: encode request using configured version
    parent_.state_machine_->handleEvent(HttpCodecEvent::RequestBegin);

    // Use the configured HTTP version for requests
    std::ostringstream version_str;
    if (parent_.current_stream_) {
      version_str << "HTTP/"
                  << static_cast<int>(parent_.current_stream_->http_major)
                  << "."
                  << static_cast<int>(parent_.current_stream_->http_minor);
    } else {
      version_str << "HTTP/1.1";  // Default fallback
    }
    message << status_code_or_method << " " << path << " " << version_str.str()
            << "\r\n";
  }

  // Add headers
  for (const auto& header : headers) {
    message << header.first << ": " << header.second << "\r\n";
  }

  // End headers
  message << "\r\n";

  // Store headers in message buffer for both server and client
  std::string message_str = message.str();
  parent_.message_buffer_.add(message_str.c_str(), message_str.length());

  if (end_stream) {
    if (parent_.is_server_) {
      parent_.state_machine_->handleEvent(HttpCodecEvent::ResponseComplete);
    } else {
      parent_.state_machine_->handleEvent(HttpCodecEvent::RequestComplete);
    }
  }
}

void HttpCodecFilter::MessageEncoderImpl::encodeData(Buffer& data,
                                                     bool end_stream) {
  // DON'T call sendMessageData here - we're already in onWrite context
  // The data is already in the buffer being processed by onWrite
  // Just update state machine

  if (end_stream) {
    if (parent_.is_server_) {
      parent_.state_machine_->handleEvent(HttpCodecEvent::ResponseComplete);
    } else {
      parent_.state_machine_->handleEvent(HttpCodecEvent::RequestComplete);
    }
  }
}

// State machine callback handlers
void HttpCodecFilter::onCodecStateChange(
    const HttpCodecStateTransitionContext& context) {
  // Handle state changes as needed
  // For example, logging, metrics, or connection management
}

void HttpCodecFilter::onCodecError(const std::string& error) {
  // Handle codec-level errors
  if (message_callbacks_) {
    message_callbacks_->onError("HTTP codec error: " + error);
  }
}

}  // namespace filter
}  // namespace mcp
