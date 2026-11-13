// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file http_sse_transport_socket.cc
 * @brief HTTP+SSE Transport Socket implementation following layered
 * architecture
 *
 * This implementation provides a clean transport layer that:
 * - Handles raw I/O operations only
 * - Delegates protocol processing to filter chain
 * - Manages underlying transport (TCP/SSL/STDIO)
 * - Maintains clear layer separation
 */

#include "mcp/transport/http_sse_transport_socket.h"

#include <iostream>

#include "mcp/filter/http_codec_filter.h"
#include "mcp/filter/sse_codec_filter.h"
#include "mcp/logging/log_macros.h"
#include "mcp/network/address_impl.h"
#include "mcp/network/connection_impl.h"
#include "mcp/transport/ssl_context.h"
#include "mcp/transport/ssl_transport_socket.h"
#include "mcp/transport/stdio_transport_socket.h"
#include "mcp/transport/tcp_transport_socket.h"

namespace mcp {
namespace transport {

// ===== HttpSseTransportSocket Implementation =====

HttpSseTransportSocket::HttpSseTransportSocket(
    const HttpSseTransportSocketConfig& config,
    event::Dispatcher& dispatcher,
    std::unique_ptr<network::FilterManager> filter_manager)
    : config_(config),
      dispatcher_(dispatcher),
      filter_manager_(std::move(filter_manager)),
      last_activity_time_(std::chrono::steady_clock::now()) {
  initialize();
}

HttpSseTransportSocket::~HttpSseTransportSocket() {
  // Cancel all timers
  if (connect_timer_) {
    connect_timer_->disableTimer();
  }
  if (idle_timer_) {
    idle_timer_->disableTimer();
  }

  // NOTE: Do NOT call closeSocket() on underlying_transport_ here.
  // The transport socket's callbacks_ pointer points to the ConnectionImpl,
  // which is already destroyed by the time this destructor runs (we're in
  // ConnectionImplBase::~ConnectionImplBase). Calling closeSocket() would
  // trigger raiseEvent() on a destroyed object, causing pure virtual calls.
  // The ConnectionImpl::~ConnectionImpl already handles proper close operations
  // before reaching this point.
}

void HttpSseTransportSocket::initialize() {
  // Create underlying transport based on configuration
  // Note: For SSL, we let the exception propagate as it's not implemented
  if (config_.underlying_transport ==
      HttpSseTransportSocketConfig::UnderlyingTransport::SSL) {
    // SSL not implemented, let exception propagate
    underlying_transport_ = createUnderlyingTransport();
  } else {
    // For other transports, catch exceptions and continue
    try {
      underlying_transport_ = createUnderlyingTransport();
    } catch (const std::exception& e) {
      failure_reason_ =
          std::string("Failed to create underlying transport: ") + e.what();
      // Continue without underlying transport for testing
    }
  }

  // Create timers - these might fail if not in dispatcher thread
  try {
    connect_timer_ = dispatcher_.createTimer([this]() { onConnectTimeout(); });
    idle_timer_ = dispatcher_.createTimer([this]() { onIdleTimeout(); });
  } catch (const std::exception& e) {
    // Timers couldn't be created, continue without them for testing
    // This can happen when not running in the proper dispatcher context
  }
}

std::unique_ptr<network::TransportSocket>
HttpSseTransportSocket::createUnderlyingTransport() {
  switch (config_.underlying_transport) {
    case HttpSseTransportSocketConfig::UnderlyingTransport::TCP: {
      // Create TCP transport socket
      TcpTransportSocketConfig tcp_config;
      return std::make_unique<TcpTransportSocket>(dispatcher_, tcp_config);
    }

    case HttpSseTransportSocketConfig::UnderlyingTransport::SSL: {
      // Create TCP transport socket first
      TcpTransportSocketConfig tcp_config;
      tcp_config.tcp_nodelay = true;
      tcp_config.tcp_keepalive = true;
      tcp_config.connect_timeout = std::chrono::milliseconds(30000);
      tcp_config.io_timeout = std::chrono::milliseconds(60000);
      auto tcp_socket =
          std::make_unique<TcpTransportSocket>(dispatcher_, tcp_config);

      // Create SSL context config
      SslContextConfig ssl_ctx_config;
      ssl_ctx_config.is_client =
          (config_.mode == HttpSseTransportSocketConfig::Mode::CLIENT);
      // A client checks the server it reaches unless told otherwise; a
      // server asks clients for certificates only when configured to.
      ssl_ctx_config.verify_peer = ssl_ctx_config.is_client;
      ssl_ctx_config.protocols = {"TLSv1.2", "TLSv1.3"};
      ssl_ctx_config.alpn_protocols = {
          "h2", "http/1.1"};  // Support HTTP/2 and HTTP/1.1

      // Apply SSL config if provided
      if (config_.ssl_config.has_value()) {
        const auto& ssl_cfg = config_.ssl_config.value();
        ssl_ctx_config.verify_peer = ssl_cfg.verify_peer;
        if (ssl_cfg.ca_cert_path.has_value()) {
          ssl_ctx_config.ca_cert_file = ssl_cfg.ca_cert_path.value();
        }
        if (ssl_cfg.client_cert_path.has_value()) {
          ssl_ctx_config.cert_chain_file = ssl_cfg.client_cert_path.value();
        }
        if (ssl_cfg.client_key_path.has_value()) {
          ssl_ctx_config.private_key_file = ssl_cfg.client_key_path.value();
        }
        if (ssl_cfg.sni_hostname.has_value()) {
          ssl_ctx_config.sni_hostname = ssl_cfg.sni_hostname.value();
        }
        if (ssl_cfg.verify_hostname.has_value()) {
          ssl_ctx_config.verify_hostname = ssl_cfg.verify_hostname.value();
        }
        if (ssl_cfg.alpn_protocols.has_value()) {
          ssl_ctx_config.alpn_protocols = ssl_cfg.alpn_protocols.value();
        }
      }

      // Get or create SSL context
      auto ctx_result =
          SslContextManager::getInstance().getOrCreateContext(ssl_ctx_config);
      if (holds_alternative<Error>(ctx_result)) {
        throw std::runtime_error("Failed to create SSL context: " +
                                 get<Error>(ctx_result).message);
      }

      // Determine SSL role
      auto role = ssl_ctx_config.is_client
                      ? SslTransportSocket::InitialRole::Client
                      : SslTransportSocket::InitialRole::Server;

      // Create SSL transport socket wrapping TCP
      return std::make_unique<SslTransportSocket>(
          std::move(tcp_socket), get<SslContextSharedPtr>(ctx_result), role,
          dispatcher_);
    }

    case HttpSseTransportSocketConfig::UnderlyingTransport::STDIO: {
      // Create STDIO transport socket
      StdioTransportSocketConfig stdio_config;
      return std::make_unique<StdioTransportSocket>(stdio_config);
    }

    default:
      throw std::runtime_error("Unknown underlying transport type");
  }
}

void HttpSseTransportSocket::setTransportSocketCallbacks(
    network::TransportSocketCallbacks& callbacks) {
  assertInDispatcherThread();
  callbacks_ = &callbacks;

  // Set callbacks on underlying transport if it exists
  if (underlying_transport_) {
    underlying_transport_->setTransportSocketCallbacks(callbacks);
  }
}

void HttpSseTransportSocket::setFilterManager(
    std::unique_ptr<network::FilterManager> filter_manager) {
  assertInDispatcherThread();
  filter_manager_ = std::move(filter_manager);
}

bool HttpSseTransportSocket::canFlushClose() {
  // Can flush close if write buffer is empty
  return write_buffer_.length() == 0;
}

VoidResult HttpSseTransportSocket::connect(network::Socket& socket) {
  assertInDispatcherThread();

  if (connected_ || connecting_) {
    return VoidResult(Error(-1, "Already connected or connecting"));
  }

  connecting_ = true;
  stats_.connect_attempts++;

  // Start connect timer
  startConnectTimer();

  // Initiate connection on underlying transport
  if (underlying_transport_) {
    auto result = underlying_transport_->connect(socket);
    if (result.index() ==
        1) {  // Error is at index 1 in variant<nullptr_t, Error>
      connecting_ = false;
      cancelConnectTimer();
      auto error = mcp::get<Error>(result);
      failure_reason_ = "Underlying transport connect failed: " + error.message;
      return result;
    }
  }

  return VoidResult(nullptr);
}

void HttpSseTransportSocket::closeSocket(network::ConnectionEvent event) {
  assertInDispatcherThread();

  if (closing_) {
    return;  // Already closing
  }

  closing_ = true;
  connected_ = false;
  connecting_ = false;

  // Cancel all timers
  cancelConnectTimer();
  cancelIdleTimer();

  // Notify filter manager of close
  if (filter_manager_) {
    // Filter manager doesn't have onConnectionEvent, skip for now
  }

  // Close underlying transport safely
  if (underlying_transport_) {
    try {
      underlying_transport_->closeSocket(event);
    } catch (const std::exception& e) {
      GOPHER_LOG_ERROR("Exception in underlying transport closeSocket: {}",
                       e.what());
    } catch (...) {
      GOPHER_LOG_ERROR("Unknown exception in underlying transport closeSocket");
    }
    // Clear the transport pointer to prevent double-close
    underlying_transport_.reset();
  }

  // Notify callbacks
  if (callbacks_) {
    callbacks_->raiseEvent(event);
  }
}

TransportIoResult HttpSseTransportSocket::doRead(Buffer& buffer) {
  assertInDispatcherThread();

  if (!connected_) {
    return TransportIoResult::error(Error(-1, "Not connected"));
  }

  // Reset idle timer on activity (only if we have an idle timeout configured)
  if (config_.idle_timeout.count() > 0) {
    resetIdleTimer();
  }
  last_activity_time_ = std::chrono::steady_clock::now();

  // Read from underlying transport
  TransportIoResult result = TransportIoResult::success(0);

  if (underlying_transport_) {
    // Read into our internal buffer first
    result = underlying_transport_->doRead(read_buffer_);

    if (result.error_) {
      failure_reason_ = result.error_->message;
      return result;
    }

    stats_.bytes_received += result.bytes_processed_;
  }

  // Process through filter manager if we have data
  if (read_buffer_.length() > 0 && filter_manager_) {
    result = processFilterManagerRead(buffer);
  } else if (read_buffer_.length() > 0) {
    // No filter manager, pass through directly
    // Move from read_buffer_ INTO buffer
    read_buffer_.move(buffer);
    result.bytes_processed_ = buffer.length();
  }

  return result;
}

TransportIoResult HttpSseTransportSocket::doWrite(Buffer& buffer,
                                                  bool end_stream) {
  assertInDispatcherThread();

  if (!connected_) {
    return TransportIoResult::error(Error(-1, "Not connected"));
  }

  // Reset idle timer on activity
  resetIdleTimer();
  last_activity_time_ = std::chrono::steady_clock::now();

  TransportIoResult result = TransportIoResult::success(0);

  // Process through filter manager first
  if (filter_manager_) {
    result = processFilterManagerWrite(buffer, end_stream);
    if (result.error_) {
      return result;
    }
  } else {
    // No filter manager, buffer directly for write
    // FIX: Move from buffer INTO write_buffer_ (not the other way around)
    buffer.move(write_buffer_);
    result.bytes_processed_ = write_buffer_.length();
  }

  // Write to underlying transport
  if (underlying_transport_ && write_buffer_.length() > 0) {
    auto write_result =
        underlying_transport_->doWrite(write_buffer_, end_stream);

    if (write_result.error_) {
      failure_reason_ = write_result.error_->message;
      return write_result;
    }

    stats_.bytes_sent += write_result.bytes_processed_;
    result.bytes_processed_ = write_result.bytes_processed_;
    result.action_ = write_result.action_;
  }

  return result;
}

void HttpSseTransportSocket::onConnected() {
  assertInDispatcherThread();

  connecting_ = false;
  connected_ = true;
  stats_.connect_time = std::chrono::steady_clock::now();

  // Cancel connect timer
  cancelConnectTimer();

  // Start idle timer
  startIdleTimer();

  // Notify filter manager
  if (filter_manager_) {
    // Filter manager doesn't have onConnectionEvent, skip for now
  }

  // Notify underlying transport
  if (underlying_transport_) {
    underlying_transport_->onConnected();
  }

  // Notify callbacks - but only if underlying transport doesn't defer the event
  // (e.g., SSL transport defers until handshake completes)
  if (callbacks_ && (!underlying_transport_ ||
                     !underlying_transport_->defersConnectedEvent())) {
    callbacks_->raiseEvent(network::ConnectionEvent::Connected);
  }
}

TransportIoResult HttpSseTransportSocket::processFilterManagerRead(
    Buffer& buffer) {
  // Process data through read filters
  network::FilterStatus status = network::FilterStatus::Continue;

  // Move data from read buffer to filter manager
  if (filter_manager_) {
    // Filter manager processes data through filters
    // For now, just pass through
  }

  // Check filter status
  if (status == network::FilterStatus::StopIteration) {
    return TransportIoResult::success(0, TransportIoResult::CONTINUE);
  }

  // Move processed data to output buffer
  // FIX: Move from read_buffer_ INTO buffer (not the other way around)
  read_buffer_.move(buffer);

  return TransportIoResult::success(buffer.length(),
                                    TransportIoResult::CONTINUE);
}

TransportIoResult HttpSseTransportSocket::processFilterManagerWrite(
    Buffer& buffer, bool end_stream) {
  // Process data through write filters
  network::FilterStatus status = network::FilterStatus::Continue;

  if (filter_manager_) {
    // Filter manager processes data through filters
    // For now, just pass through
  }

  // Check filter status
  if (status == network::FilterStatus::StopIteration) {
    return TransportIoResult::success(0, TransportIoResult::CONTINUE);
  }

  // Move processed data to write buffer
  // FIX: Move from buffer INTO write_buffer_ (not the other way around)
  buffer.move(write_buffer_);

  return TransportIoResult::success(write_buffer_.length(),
                                    TransportIoResult::CONTINUE);
}

void HttpSseTransportSocket::onConnectTimeout() {
  failure_reason_ = "Connect timeout";
  closeSocket(network::ConnectionEvent::LocalClose);
}

void HttpSseTransportSocket::onIdleTimeout() {
  auto now = std::chrono::steady_clock::now();
  auto idle_duration = std::chrono::duration_cast<std::chrono::milliseconds>(
      now - last_activity_time_);

  if (idle_duration >= config_.idle_timeout) {
    failure_reason_ = "Idle timeout";
    closeSocket(network::ConnectionEvent::LocalClose);
  } else {
    // Reschedule timer for remaining time
    auto remaining = config_.idle_timeout - idle_duration;
    idle_timer_->enableTimer(remaining);
  }
}

void HttpSseTransportSocket::startConnectTimer() {
  if (connect_timer_ && config_.connect_timeout.count() > 0) {
    connect_timer_->enableTimer(config_.connect_timeout);
  }
}

void HttpSseTransportSocket::cancelConnectTimer() {
  if (connect_timer_) {
    connect_timer_->disableTimer();
  }
}

void HttpSseTransportSocket::startIdleTimer() {
  if (idle_timer_ && config_.idle_timeout.count() > 0) {
    idle_timer_->enableTimer(config_.idle_timeout);
  }
}

void HttpSseTransportSocket::resetIdleTimer() {
  cancelIdleTimer();
  startIdleTimer();
}

void HttpSseTransportSocket::cancelIdleTimer() {
  if (idle_timer_) {
    idle_timer_->disableTimer();
  }
}

// ===== HttpSseTransportSocketFactory Implementation =====

HttpSseTransportSocketFactory::HttpSseTransportSocketFactory(
    const HttpSseTransportSocketConfig& config, event::Dispatcher& dispatcher)
    : config_(config), dispatcher_(dispatcher) {}

bool HttpSseTransportSocketFactory::implementsSecureTransport() const {
  return config_.underlying_transport ==
         HttpSseTransportSocketConfig::UnderlyingTransport::SSL;
}

network::TransportSocketPtr
HttpSseTransportSocketFactory::createTransportSocket() const {
  // Create without filter manager for now
  return std::make_unique<HttpSseTransportSocket>(
      config_, const_cast<event::Dispatcher&>(dispatcher_), nullptr);
}

network::TransportSocketPtr
HttpSseTransportSocketFactory::createTransportSocket(
    network::TransportSocketOptionsSharedPtr options) const {
  // Options could modify the configuration
  // For now, just create with default config
  return createTransportSocket();
}

// ===== HttpSseTransportBuilder Implementation =====

HttpSseTransportBuilder& HttpSseTransportBuilder::withMode(
    HttpSseTransportSocketConfig::Mode mode) {
  config_.mode = mode;
  return *this;
}

HttpSseTransportBuilder& HttpSseTransportBuilder::withServerAddress(
    const std::string& address) {
  config_.server_address = address;
  return *this;
}

HttpSseTransportBuilder& HttpSseTransportBuilder::withSsl(
    const HttpSseTransportSocketConfig::SslConfig& ssl) {
  config_.underlying_transport =
      HttpSseTransportSocketConfig::UnderlyingTransport::SSL;
  config_.ssl_config = ssl;
  return *this;
}

HttpSseTransportBuilder& HttpSseTransportBuilder::withConnectTimeout(
    std::chrono::milliseconds timeout) {
  config_.connect_timeout = timeout;
  return *this;
}

HttpSseTransportBuilder& HttpSseTransportBuilder::withIdleTimeout(
    std::chrono::milliseconds timeout) {
  config_.idle_timeout = timeout;
  return *this;
}

HttpSseTransportBuilder& HttpSseTransportBuilder::withHttpFilter(
    bool is_server) {
  add_http_filter_ = true;
  is_server_ = is_server;
  return *this;
}

HttpSseTransportBuilder& HttpSseTransportBuilder::withSseFilter(
    bool is_server) {
  add_sse_filter_ = true;
  is_server_ = is_server;
  return *this;
}

std::unique_ptr<HttpSseTransportSocket> HttpSseTransportBuilder::build() {
  // For now, create without filter manager
  // TODO: Add filter manager support once the interface is defined

  return std::make_unique<HttpSseTransportSocket>(config_, dispatcher_,
                                                  nullptr);
}

std::unique_ptr<HttpSseTransportSocketFactory>
HttpSseTransportBuilder::buildFactory() {
  // Create factory without filter support for now
  return std::make_unique<HttpSseTransportSocketFactory>(config_, dispatcher_);
}

}  // namespace transport
}  // namespace mcp