// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file ssl_transport_socket.cc
 * @brief Production-grade SSL/TLS transport socket implementation
 *
 * Design principles for production-grade SSL implementation:
 * - Thread confinement: All operations in dispatcher thread (no locks)
 * - State machine driven: Clear state transitions with validation
 * - Async-first: Support for async certificate validation and selection
 * - Observable: Comprehensive metrics and error tracking
 * - Performant: Optimized buffer management and I/O operations
 * - Resilient: Robust error handling and recovery
 *
 * Key architectural improvements:
 * - PostIoAction pattern for consistent I/O result handling
 * - Comprehensive error queue drainage
 * - Session resumption with statistics
 * - Optimized read/write with chunking
 * - Extended socket info for debugging
 */

#include "mcp/transport/ssl_transport_socket.h"

#include <algorithm>
#include <sstream>

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#undef GOPHER_LOG_COMPONENT
#define GOPHER_LOG_COMPONENT "ssl_transport"
#include "mcp/logging/log_macros.h"

using mcp::TransportIoResult;

namespace mcp {
namespace transport {

namespace {

// ============================================================================
// Constants (optimized for performance)
// ============================================================================

// Maximum bytes to read/write in a single SSL operation
// 16KB balances memory usage and throughput
constexpr size_t kSslMaxReadChunk = 16384;
constexpr size_t kSslMaxWriteChunk = 16384;
constexpr size_t kMaxEncryptedReadPerEvent = 64 * 1024;
constexpr size_t kMaxPlaintextReadPerEvent = 64 * 1024;
constexpr int kMaxMoveToBioIterations = 16;
constexpr auto kShutdownRetryDelay = std::chrono::milliseconds(10);
constexpr uint32_t kMaxShutdownRetries = 100;

// Maximum handshake attempts before giving up
constexpr uint32_t kMaxHandshakeAttempts = 100;

// Handshake timeout
constexpr std::chrono::seconds kHandshakeTimeout{60};

// Size of BIO buffers (0 means use default)
constexpr int kBioBufferSize = 0;

// ============================================================================
// SSL Error Handling Utilities
// ============================================================================
//
// drainOpenSSLErrorQueue() lives in detail:: so unit tests can reach it
// directly (the null-guard logic against OpenSSL 3.x is critical to verify).
// The other helpers stay in an anonymous namespace.

}  // namespace

namespace detail {

void clearOpenSSLErrorQueue() { ERR_clear_error(); }

std::string drainOpenSSLErrorQueue() {
  std::string error_details;
  bool first = true;

  // Drain all errors from the queue for comprehensive diagnostics
  while (uint64_t err = ERR_get_error()) {
    if (!first) {
      error_details += " | ";
    }
    first = false;

    char buf[256];
    ERR_error_string_n(err, buf, sizeof(buf));

    // Null-guard ERR_*_error_string() return values. ERR_func_error_string()
    // was deprecated in OpenSSL 3.0 and always returns NULL there;
    // ERR_lib_error_string() can also return NULL for synthetic errors.
    // Streaming a NULL const char* into an ostream is UB (libc++ calls
    // strlen(NULL) and segfaults). We still call ERR_func_error_string()
    // for older OpenSSL builds; suppress the 3.x deprecation noise.
    const char* lib_str = ERR_lib_error_string(err);
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
    const char* func_str = ERR_func_error_string(err);
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    std::stringstream ss;
    ss << "err=" << err << " lib=" << (lib_str ? lib_str : "unknown")
       << " func=" << (func_str ? func_str : "unknown") << " reason=" << buf;
    error_details += ss.str();
  }

  return error_details.empty() ? "No OpenSSL errors in queue" : error_details;
}

}  // namespace detail

namespace {

/**
 * Get SSL error reason with comprehensive details
 * Includes both SSL error code and any queued errors
 */
std::string getSslErrorDetails(SSL* ssl, int ret) {
  int ssl_error = SSL_get_error(ssl, ret);
  std::string base_error;

  switch (ssl_error) {
    case SSL_ERROR_NONE:
      base_error = "No error";
      break;
    case SSL_ERROR_ZERO_RETURN:
      base_error = "SSL connection closed";
      break;
    case SSL_ERROR_WANT_READ:
      base_error = "SSL wants read";
      break;
    case SSL_ERROR_WANT_WRITE:
      base_error = "SSL wants write";
      break;
    case SSL_ERROR_WANT_CONNECT:
      base_error = "SSL wants connect";
      break;
    case SSL_ERROR_WANT_ACCEPT:
      base_error = "SSL wants accept";
      break;
    case SSL_ERROR_WANT_X509_LOOKUP:
      base_error = "SSL wants X509 lookup";
      break;
    case SSL_ERROR_SYSCALL:
      base_error = "SSL syscall error";
      break;
    case SSL_ERROR_SSL:
      base_error = "SSL protocol error";
      break;
    default:
      base_error = "Unknown SSL error: " + std::to_string(ssl_error);
  }

  // Append any queued errors for complete picture
  std::string queue_errors = detail::drainOpenSSLErrorQueue();
  if (!queue_errors.empty() && queue_errors != "No OpenSSL errors in queue") {
    base_error += " [" + queue_errors + "]";
  }

  return base_error;
}

/**
 * Convert SSL verification result to string
 * For debugging certificate validation issues
 */
std::string getVerifyResultString(long verify_result) {
  if (verify_result == X509_V_OK) {
    return "OK";
  }

  const char* reason = X509_verify_cert_error_string(verify_result);
  return reason ? std::string(reason)
                : "Unknown verify error: " + std::to_string(verify_result);
}

}  // namespace

// ============================================================================
// SSL Statistics for observability
// ============================================================================

struct SslTransportSocket::Stats {
  // Handshake statistics
  uint64_t handshakes_started{0};
  uint64_t handshakes_completed{0};
  uint64_t handshakes_failed{0};
  uint64_t handshake_timeouts{0};

  // Session statistics
  uint64_t sessions_reused{0};
  uint64_t sessions_new{0};

  // Certificate statistics
  uint64_t cert_verify_failed{0};
  uint64_t no_certificate{0};
  uint64_t cert_validation_failed{0};

  // I/O statistics
  uint64_t bytes_encrypted{0};
  uint64_t bytes_decrypted{0};
  uint64_t read_errors{0};
  uint64_t write_errors{0};

  // Protocol statistics
  uint64_t alpn_negotiated{0};
  uint64_t alpn_fallback{0};

  // Performance statistics
  std::chrono::milliseconds total_handshake_time{0};
  std::chrono::milliseconds last_handshake_time{0};
};

// ============================================================================
// SslTransportSocket Implementation
// ============================================================================

SslTransportSocket::SslTransportSocket(network::TransportSocketPtr inner_socket,
                                       SslContextSharedPtr ssl_context,
                                       InitialRole role,
                                       event::Dispatcher& dispatcher)
    : inner_socket_(std::move(inner_socket)),
      ssl_context_(ssl_context),
      initial_role_(role),
      dispatcher_(dispatcher),
      stats_(std::make_unique<Stats>()) {
  /**
   * Initialization Flow:
   * 1. Create optimized I/O buffers
   * 2. Create state machine with proper mode
   * 3. Register state change listener
   * 4. Configure state machine with actions
   * 5. Initialize handshake timer
   */

  // Initialize buffers with reserve for performance
  read_buffer_ = std::make_unique<OwnedBuffer>();
  write_buffer_ = std::make_unique<OwnedBuffer>();
  bio_carryover_ = std::make_unique<OwnedBuffer>();
  bio_write_carryover_ = std::make_unique<OwnedBuffer>();

  // Buffers will grow as needed during handshake

  // Create state machine based on role
  if (initial_role_ == InitialRole::Client) {
    state_machine_ =
        SslStateMachineFactory::createClientStateMachine(dispatcher_);
    configureClientStateMachine();
  } else {
    state_machine_ =
        SslStateMachineFactory::createServerStateMachine(dispatcher_);
    configureServerStateMachine();
  }

  // Register for state change notifications
  state_listener_id_ = state_machine_->addStateChangeListener(
      [this](SslSocketState old_state, SslSocketState new_state) {
        onStateChanged(old_state, new_state);
      });

  // Create handshake timer (but don't start yet)
  handshake_timer_ =
      dispatcher_.createTimer([this]() { onHandshakeTimeout(); });
}

SslTransportSocket::~SslTransportSocket() {
  /**
   * Cleanup Flow:
   * 1. Cancel any pending operations
   * 2. Unregister listeners
   * 3. Clean up SSL resources
   * 4. Log final statistics
   */

  // Cancel pending timers
  if (handshake_timer_) {
    handshake_timer_->disableTimer();
  }
  if (handshake_retry_timer_) {
    handshake_retry_timer_->disableTimer();
  }
  if (shutdown_retry_timer_) {
    shutdown_retry_timer_->disableTimer();
  }

  // Unregister state listener
  if (state_listener_id_ && state_machine_) {
    state_machine_->removeStateChangeListener(state_listener_id_);
  }

  // Clean up SSL resources
  if (ssl_) {
    // Ensure graceful shutdown if still connected
    if (state_machine_->isConnected() && !shutdown_sent_) {
      detail::clearOpenSSLErrorQueue();
      SSL_shutdown(ssl_);
    }

    // Free SSL object (also frees BIOs)
    SSL_free(ssl_);
    ssl_ = nullptr;
  }

  // Log final statistics for debugging
  logFinalStatistics();
}

// ============================================================================
// Transport Socket Interface Implementation
// ============================================================================

void SslTransportSocket::setTransportSocketCallbacks(
    network::TransportSocketCallbacks& callbacks) {
  transport_callbacks_ = &callbacks;

  // Pass callbacks through to inner socket
  if (inner_socket_) {
    inner_socket_->setTransportSocketCallbacks(callbacks);
  }
}

std::string SslTransportSocket::protocol() const {
  // Return negotiated ALPN protocol if available
  if (!negotiated_protocol_.empty()) {
    return negotiated_protocol_;
  }

  // Return SSL/TLS version if connected
  if (ssl_ && state_machine_->isConnected()) {
    const char* version = SSL_get_version(ssl_);
    return version ? std::string(version) : "TLS";
  }

  return "TLS";
}

bool SslTransportSocket::canFlushClose() {
  /**
   * Logic for flush close:
   * Can flush close if:
   * - Not initialized yet
   * - Already closed
   * - Graceful shutdown complete
   */
  auto state = state_machine_->getCurrentState();
  return state == SslSocketState::Uninitialized ||
         state == SslSocketState::Closed ||
         state == SslSocketState::ShutdownComplete ||
         (shutdown_sent_ && shutdown_received_);
}

VoidResult SslTransportSocket::connect(network::Socket& socket) {
  /**
   * Connection Flow:
   * 1. Validate state
   * 2. Update statistics
   * 3. Transition states
   * 4. Delegate to inner socket
   */

  // Validate state
  if (state_machine_->getCurrentState() != SslSocketState::Uninitialized) {
    return makeVoidError(
        Error{0, "SSL socket already connected or connecting"});
  }

  // Update statistics
  stats_->handshakes_started++;

  // State transitions
  state_machine_->transition(SslSocketState::Initialized);
  state_machine_->transition(SslSocketState::Connecting);

  // Delegate TCP connection to inner socket
  auto result = inner_socket_->connect(socket);
  if (holds_alternative<Error>(result)) {
    stats_->handshakes_failed++;
    failure_reason_ = get<Error>(result).message;
    state_machine_->transition(SslSocketState::Error);
    return result;
  }

  return makeVoidSuccess();
}

void SslTransportSocket::closeSocket(network::ConnectionEvent event) {
  /**
   * Close Flow:
   * 1. Cancel all pending timers/callbacks to prevent use-after-free
   * 2. Send close_notify if connected (best effort, no followup)
   * 3. Transition directly to Closed state
   * 4. Close inner socket
   *
   * IMPORTANT: This is a "hard close" - we don't schedule any callbacks
   * like scheduleShutdownCheck() because the socket is about to be destroyed.
   * Scheduling callbacks that capture 'this' would cause use-after-free.
   */

  auto state = state_machine_->getCurrentState();
  GOPHER_LOG_DEBUG("closeSocket current state={}", static_cast<int>(state));

  // Guard: Don't process if already closed (prevents double-close issues
  // when called from destructor chain)
  if (state == SslSocketState::Closed) {
    GOPHER_LOG_DEBUG("closeSocket: already closed, skipping");
    return;
  }

  // Cancel any pending timers that might reference this object
  if (handshake_timer_) {
    handshake_timer_->disableTimer();
  }
  if (handshake_retry_timer_) {
    handshake_retry_timer_->disableTimer();
  }
  if (shutdown_retry_timer_) {
    shutdown_retry_timer_->disableTimer();
  }

  // Send close_notify if connected (best effort, don't wait for peer's
  // response)
  if (state == SslSocketState::Connected && ssl_ && !shutdown_sent_) {
    detail::clearOpenSSLErrorQueue();
    SSL_shutdown(ssl_);  // Best effort, ignore return value
    shutdown_sent_ = true;
    moveFromBio();  // Flush the close_notify to the network
  } else if (state_machine_->isHandshaking()) {
    // Cancel handshake
    stats_->handshakes_failed++;
    cancelHandshake();
  }

  // Transition directly to Closed state - don't schedule any followup callbacks
  state_machine_->transition(SslSocketState::Closed);

  // Close inner socket
  if (inner_socket_) {
    inner_socket_->closeSocket(event);
  }
}

void SslTransportSocket::onConnected() {
  /**
   * TCP Connected Flow:
   * 1. Notify inner socket that TCP is connected
   * 2. Transition to TcpConnected
   * 3. Initialize SSL structures
   * 4. Start handshake timer
   * 5. Begin handshake process
   */
  GOPHER_LOG_DEBUG("onConnected called, state={}",
                   static_cast<int>(state_machine_->getCurrentState()));

  // Guard: Only process if we haven't started the connection process yet
  auto current_state = state_machine_->getCurrentState();
  if (current_state != SslSocketState::Connecting &&
      current_state != SslSocketState::Uninitialized &&
      current_state != SslSocketState::Initialized) {
    GOPHER_LOG_DEBUG(
        "Already connected/connecting, ignoring duplicate onConnected");
    return;
  }

  // CRITICAL: Notify inner socket that TCP connection is established.
  // This allows the inner socket (TcpTransportSocket) to transition to
  // Connected state, enabling reads and writes during SSL handshake.
  if (inner_socket_) {
    GOPHER_LOG_DEBUG("Notifying inner socket");
    inner_socket_->onConnected();
  }

  // Transition state
  state_machine_->transition(SslSocketState::TcpConnected);

  // Initialize SSL connection
  auto result = initializeSsl();
  if (holds_alternative<Error>(result)) {
    handleSslError(get<Error>(result).message);
    return;
  }

  // Start handshake timer for timeout protection
  handshake_timer_->enableTimer(kHandshakeTimeout);

  // Start handshake in next event loop iteration
  std::weak_ptr<bool> alive = alive_;
  dispatcher_.post([this, alive]() {
    if (alive.expired())
      return;
    if (initial_role_ == InitialRole::Client) {
      initiateClientHandshake();
    } else {
      initiateServerHandshake();
    }
  });
}

TransportIoResult SslTransportSocket::doRead(Buffer& buffer) {
  /**
   * Read Flow (optimized):
   * 1. Check state
   * 2. If connected, perform optimized SSL read
   * 3. If handshaking, read data from inner socket and feed to BIO
   * 4. If pre-handshake (TcpConnected, etc.), return stop() to wait
   * 5. If error/closed, return close()
   *
   * CRITICAL FIX: When a read event fires during SSL handshake, we must read
   * data from the underlying TCP socket and feed it to the SSL BIO. Without
   * this, handshake data (ServerHello, Certificate, etc.) never reaches the
   * SSL state machine, causing the handshake to stall.
   *
   * The previous implementation returned stop() during handshake without
   * reading, which caused the timer-based polling to see EAGAIN (no data)
   * because the read event was already "consumed" by the event loop.
   *
   * ADDITIONAL FIX: Handle pre-handshake states (TcpConnected, Initialized,
   * Connecting) by returning stop() instead of close(). These states occur
   * briefly before the handshake starts and should not close the connection.
   */
  GOPHER_LOG_DEBUG("doRead called");

  auto state = state_machine_->getCurrentState();

  // Fast path: if connected, do normal SSL read
  if (state == SslSocketState::Connected) {
    auto result = performOptimizedSslRead(buffer);
    GOPHER_LOG_DEBUG("doRead result: bytes={}, action={}",
                     result.bytes_processed_, static_cast<int>(result.action_));
    return result;
  }

  GOPHER_LOG_DEBUG("doRead: not connected, state={}", static_cast<int>(state));

  // Handle handshaking states - read from inner socket and continue handshake
  if (state_machine_->isHandshaking()) {
    // Still handshaking - read data from inner socket and continue handshake
    // This is critical: when the event loop triggers a read event, we must
    // actually read the data from the TCP socket into the SSL BIO
    GOPHER_LOG_DEBUG(
        "doRead: handshaking, reading data and continuing handshake");

    // Read data from inner socket and feed to BIO
    size_t bytes_read = moveToBio();
    GOPHER_LOG_DEBUG("doRead: moveToBio read {} bytes during handshake",
                     bytes_read);

    if (bytes_read > 0) {
      // New data available, continue handshake
      performHandshakeStep();
    }

    // No application data yet during handshake
    return TransportIoResult::stop();
  }

  // Handle pre-handshake states - return stop() to wait for handshake to start
  // These states occur briefly after TCP connects but before SSL handshake
  // begins
  if (state == SslSocketState::TcpConnected ||
      state == SslSocketState::Initialized ||
      state == SslSocketState::Connecting ||
      state == SslSocketState::Uninitialized) {
    GOPHER_LOG_DEBUG("doRead: pre-handshake state, returning stop()");
    return TransportIoResult::stop();
  }

  // Error or closed states - return close()
  GOPHER_LOG_DEBUG("doRead: error/closed state, returning close()");
  return TransportIoResult::close();
}

TransportIoResult SslTransportSocket::doWrite(Buffer& buffer, bool end_stream) {
  /**
   * Write Flow (optimized):
   * 1. Check state
   * 2. Buffer if handshaking
   * 3. Perform optimized SSL write
   * 4. Handle end_stream
   */

  auto state = state_machine_->getCurrentState();

  if (state != SslSocketState::Connected) {
    if (state_machine_->isHandshaking()) {
      // Buffer data during handshake
      size_t buffered = buffer.length();
      write_buffer_->move(buffer);
      return TransportIoResult::success(buffered);
    }
    // Connection closed or error
    return TransportIoResult::close();
  }

  // Perform optimized SSL write
  auto result = performOptimizedSslWrite(buffer, end_stream);

  // Handle end_stream
  if (end_stream && buffer.length() == 0) {
    initiateShutdown();
  }

  return result;
}

// ============================================================================
// SSL Initialization and Configuration
// ============================================================================

VoidResult SslTransportSocket::initializeSsl() {
  /**
   * SSL Initialization:
   * 1. Create SSL object
   * 2. Create optimized BIO pair
   * 3. Configure SSL options
   * 4. Set up info callback for debugging
   * 5. Configure based on role
   */

  // Create SSL connection object
  ssl_ = ssl_context_->newSsl();
  if (!ssl_) {
    return makeVoidError(Error{
        0, "Failed to create SSL object: " + detail::drainOpenSSLErrorQueue()});
  }

  // Create BIO pair with specified buffer size
  if (!BIO_new_bio_pair(&internal_bio_, kBioBufferSize, &network_bio_,
                        kBioBufferSize)) {
    SSL_free(ssl_);
    ssl_ = nullptr;
    return makeVoidError(Error{
        0, "Failed to create BIO pair: " + detail::drainOpenSSLErrorQueue()});
  }

  // Attach BIOs to SSL
  SSL_set_bio(ssl_, internal_bio_, internal_bio_);

  // Set SSL info callback for debugging
  SSL_set_info_callback(ssl_, [](const SSL* ssl, int where, int ret) {
    // Log SSL state changes for debugging
    if (where & SSL_CB_HANDSHAKE_START) {
      // Handshake started
    } else if (where & SSL_CB_HANDSHAKE_DONE) {
      // Handshake completed
    }
  });

  // Configure based on role
  if (initial_role_ == InitialRole::Client) {
    configureClientSsl();
  } else {
    configureServerSsl();
  }

  // Record handshake start
  handshake_start_ = std::chrono::steady_clock::now();
  handshake_attempts_ = 0;

  return makeVoidSuccess();
}

void SslTransportSocket::configureClientSsl() {
  /**
   * Client Configuration:
   * 1. Set connect state
   * 2. Configure SNI
   * 3. Enable session resumption
   * 4. Set ALPN protocols
   */

  // Set client mode
  SSL_set_connect_state(ssl_);

  const auto& config = ssl_context_->getConfig();

  // Configure SNI
  if (!config.sni_hostname.empty()) {
    GOPHER_LOG_DEBUG("Setting SNI hostname: {}", config.sni_hostname);
    SSL_set_tlsext_host_name(ssl_, config.sni_hostname.c_str());
  } else {
    GOPHER_LOG_DEBUG("WARNING: No SNI hostname configured!");
  }

  // The certificate must be issued to the host this meant to reach, not
  // merely by a trusted CA: an IP address is compared with the
  // certificate's IP entries, a name with its DNS names.
  if (config.verify_peer && !config.verify_hostname.empty()) {
    const std::string& host = config.verify_hostname;
    X509_VERIFY_PARAM* param = SSL_get0_param(ssl_);
    const bool is_ip = X509_VERIFY_PARAM_set1_ip_asc(param, host.c_str()) == 1;
    if (!is_ip) {
      SSL_set_hostflags(ssl_, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
      if (SSL_set1_host(ssl_, host.c_str()) != 1) {
        // verifyPeerCertificate checks the host again, so this cannot
        // let a connection through unchecked.
        GOPHER_LOG_ERROR("Could not set the host to verify: {}", host);
      }
    }
  }

  // Enable session resumption
  SSL_set_session(
      ssl_, nullptr);  // Will attempt to resume if context has cached session

  // Set ALPN protocols if configured
  if (!config.alpn_protocols.empty()) {
    std::string alpn_protocols;
    for (const auto& protocol : config.alpn_protocols) {
      alpn_protocols.push_back(static_cast<char>(protocol.size()));
      alpn_protocols.append(protocol);
    }
    SSL_set_alpn_protos(
        ssl_, reinterpret_cast<const unsigned char*>(alpn_protocols.data()),
        alpn_protocols.size());
  }
}

void SslTransportSocket::configureServerSsl() {
  /**
   * Server Configuration:
   * 1. Set accept state
   * 2. Configure client certificate request
   * 3. Set ALPN protocols
   * 4. Configure session tickets
   */

  // Set server mode
  SSL_set_accept_state(ssl_);

  const auto& config = ssl_context_->getConfig();

  // Request client certificate if configured
  if (config.verify_peer) {
    SSL_set_verify(ssl_, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
                   nullptr);
  }

  // Set ALPN protocols if configured
  if (!config.alpn_protocols.empty()) {
    // Server ALPN configuration handled at context level
  }
}

// ============================================================================
// State Machine Configuration
// ============================================================================

void SslTransportSocket::configureClientStateMachine() {
  /**
   * Configure client state machine
   */

  // Entry action for ClientHandshakeInit
  state_machine_->setEntryAction(
      SslSocketState::ClientHandshakeInit,
      [this](SslSocketState state, std::function<void()> done) {
        performHandshakeStep();
        done();
      });

  // Entry action for HandshakeWantRead
  state_machine_->setEntryAction(
      SslSocketState::HandshakeWantRead,
      [this](SslSocketState state, std::function<void()> done) {
        scheduleIoWait(true, false);
        done();
      });

  // Entry action for HandshakeWantWrite
  state_machine_->setEntryAction(
      SslSocketState::HandshakeWantWrite,
      [this](SslSocketState state, std::function<void()> done) {
        scheduleIoWait(false, true);
        done();
      });
}

void SslTransportSocket::configureServerStateMachine() {
  /**
   * Configure server state machine
   */

  // Entry action for ServerHandshakeInit
  state_machine_->setEntryAction(
      SslSocketState::ServerHandshakeInit,
      [this](SslSocketState state, std::function<void()> done) {
        performHandshakeStep();
        done();
      });

  // Entry action for HandshakeWantRead
  state_machine_->setEntryAction(
      SslSocketState::HandshakeWantRead,
      [this](SslSocketState state, std::function<void()> done) {
        scheduleIoWait(true, false);
        done();
      });

  // Entry action for HandshakeWantWrite
  state_machine_->setEntryAction(
      SslSocketState::HandshakeWantWrite,
      [this](SslSocketState state, std::function<void()> done) {
        scheduleIoWait(false, true);
        done();
      });
}

// ============================================================================
// Handshake Management
// ============================================================================

void SslTransportSocket::initiateClientHandshake() {
  state_machine_->transition(
      SslSocketState::ClientHandshakeInit,
      [this](bool success, const std::string& error) {
        if (!success) {
          handleSslError("Failed to initiate client handshake: " + error);
        }
      });
}

void SslTransportSocket::initiateServerHandshake() {
  state_machine_->transition(
      SslSocketState::ServerHandshakeInit,
      [this](bool success, const std::string& error) {
        if (!success) {
          handleSslError("Failed to initiate server handshake: " + error);
        }
      });
}

void SslTransportSocket::performHandshakeStep() {
  /**
   * Handshake Step:
   * 1. Check attempt limit
   * 2. Move pending data
   * 3. Perform handshake
   * 4. Handle result with action pattern
   */

  handshake_attempts_++;
  GOPHER_LOG_DEBUG("performHandshakeStep attempt={}", handshake_attempts_);

  // Prevent infinite handshake attempts
  if (handshake_attempts_ > kMaxHandshakeAttempts) {
    handleSslError("Handshake exceeded maximum attempts: " +
                   std::to_string(kMaxHandshakeAttempts));
    return;
  }

  // Move data between socket and BIOs
  size_t bytes_to_bio = moveToBio();
  GOPHER_LOG_DEBUG("moveToBio returned {} bytes", bytes_to_bio);

  // Perform handshake
  detail::clearOpenSSLErrorQueue();
  int ret = SSL_do_handshake(ssl_);
  GOPHER_LOG_DEBUG("SSL_do_handshake returned {}", ret);

  // Debug: check BIO state immediately after handshake
  size_t bio_pending = BIO_ctrl_pending(network_bio_);
  GOPHER_LOG_DEBUG("BIO_ctrl_pending(network_bio_)={}", bio_pending);
  GOPHER_LOG_DEBUG("ssl_={}, network_bio_={}", (void*)ssl_,
                   (void*)network_bio_);

  // Move generated data to socket
  size_t bytes_from_bio = moveFromBio();
  GOPHER_LOG_DEBUG("moveFromBio returned {} bytes", bytes_from_bio);

  // CRITICAL FIX: After sending data, signal that we want to read the response
  // This triggers event_active() which ensures the read callback fires on the
  // next event loop iteration, even if the data arrived while we were
  // processing. Without this, level-triggered events might not fire for data
  // that arrived during the current callback processing.
  if (bytes_from_bio > 0 && transport_callbacks_) {
    GOPHER_LOG_DEBUG("Signaling socket is readable after sending {} bytes",
                     bytes_from_bio);
    transport_callbacks_->setTransportSocketIsReadable();
  }

  if (ret == 1) {
    // Handshake complete
    GOPHER_LOG_DEBUG("Handshake complete!");
    onHandshakeComplete();
    return;
  }

  // Check error and determine next action
  int ssl_error = SSL_get_error(ssl_, ret);
  GOPHER_LOG_DEBUG("SSL_get_error={}", ssl_error);
  auto action = handleHandshakeResult(ssl_error);

  // Handle PostIoAction result
  if (action == TransportIoResult::PostIoAction::CLOSE) {
    GOPHER_LOG_DEBUG("Handshake failed, closing");
    handleSslError(getSslErrorDetails(ssl_, ret));
  }
}

TransportIoResult::PostIoAction SslTransportSocket::handleHandshakeResult(
    int ssl_error) {
  /**
   * Handle handshake result with PostIoAction pattern
   */

  switch (ssl_error) {
    case SSL_ERROR_WANT_READ: {
      auto current = state_machine_->getCurrentState();
      GOPHER_LOG_DEBUG("Need more data (WANT_READ), current state={}",
                       static_cast<int>(current));
      // If already in HandshakeWantRead, just schedule retry directly
      // Otherwise, transition to HandshakeWantRead (which will trigger
      // scheduleHandshakeRetry)
      if (current == SslSocketState::HandshakeWantRead) {
        GOPHER_LOG_DEBUG(
            "Already in HandshakeWantRead, scheduling retry directly");
        scheduleHandshakeRetry();
      } else {
        GOPHER_LOG_DEBUG("Scheduling transition to HandshakeWantRead");
        state_machine_->scheduleTransition(SslSocketState::HandshakeWantRead);
      }
      return TransportIoResult::PostIoAction::CONTINUE;
    }

    case SSL_ERROR_WANT_WRITE:
      GOPHER_LOG_DEBUG(
          "Need to write more (WANT_WRITE), scheduling transition to "
          "HandshakeWantWrite");
      // Use scheduleTransition to avoid "transition already in progress" error
      state_machine_->scheduleTransition(SslSocketState::HandshakeWantWrite);
      return TransportIoResult::PostIoAction::CONTINUE;

    case SSL_ERROR_WANT_X509_LOOKUP:
      // Async certificate validation needed
      state_machine_->transition(SslSocketState::CertificateValidating);
      // TODO: Implement async certificate validation
      return TransportIoResult::PostIoAction::CLOSE;

    default:
      // Handshake failed
      stats_->handshakes_failed++;
      return TransportIoResult::PostIoAction::CLOSE;
  }
}

void SslTransportSocket::onHandshakeComplete() {
  /**
   * Handshake Complete:
   * 1. Cancel handshake timer
   * 2. Update statistics
   * 3. Extract connection info
   * 4. Verify peer
   * 5. Transition to connected
   * 6. Flush buffered writes
   */

  handshake_complete_ = true;

  // Cancel handshake timers
  if (handshake_timer_) {
    handshake_timer_->disableTimer();
  }
  if (handshake_retry_timer_) {
    handshake_retry_timer_->disableTimer();
  }

  // Update statistics
  auto handshake_duration = std::chrono::steady_clock::now() - handshake_start_;
  stats_->handshakes_completed++;
  stats_->last_handshake_time =
      std::chrono::duration_cast<std::chrono::milliseconds>(handshake_duration);
  stats_->total_handshake_time += stats_->last_handshake_time;

  // Check if session was reused
  if (SSL_session_reused(ssl_)) {
    stats_->sessions_reused++;
  } else {
    stats_->sessions_new++;
  }

  // Extract connection information
  extractConnectionInfo();

  // Verify peer certificate
  if (ssl_context_->getConfig().verify_peer) {
    if (!verifyPeerCertificate()) {
      return;  // Error already handled
    }
  }

  // Transition to connected
  state_machine_->transition(
      SslSocketState::Connected,
      [this](bool success, const std::string& error) {
        if (!success) {
          handleSslError("Failed to transition to Connected: " + error);
          return;
        }

        // Notify callbacks
        if (handshake_callbacks_) {
          handshake_callbacks_->onSslHandshakeComplete();
        }

        // Flush buffered writes
        flushBufferedWrites();
      });
}

void SslTransportSocket::extractConnectionInfo() {
  /**
   * Extract comprehensive connection information
   */

  X509* peer_cert = SSL_get_peer_certificate(ssl_);
  if (peer_cert) {
    // Extract subject
    char subject[256];
    X509_NAME_oneline(X509_get_subject_name(peer_cert), subject,
                      sizeof(subject));
    peer_cert_info_ = std::string(subject);

    // Extract SAN (Subject Alternative Names)
    extractSubjectAltNames(peer_cert);

    X509_free(peer_cert);
  } else {
    stats_->no_certificate++;
  }

  // Get negotiated ALPN protocol
  const unsigned char* alpn_data = nullptr;
  unsigned int alpn_len = 0;
  SSL_get0_alpn_selected(ssl_, &alpn_data, &alpn_len);
  if (alpn_data && alpn_len > 0) {
    negotiated_protocol_ =
        std::string(reinterpret_cast<const char*>(alpn_data), alpn_len);
    stats_->alpn_negotiated++;
  } else {
    stats_->alpn_fallback++;
  }

  // Get cipher suite
  const SSL_CIPHER* cipher = SSL_get_current_cipher(ssl_);
  if (cipher) {
    cipher_suite_ = SSL_CIPHER_get_name(cipher);
  }

  // Get TLS version
  tls_version_ = SSL_get_version(ssl_);
}

void SslTransportSocket::extractSubjectAltNames(X509* cert) {
  /**
   * Extract SANs from certificate for validation
   */

  subject_alt_names_.clear();

  GENERAL_NAMES* san_names = static_cast<GENERAL_NAMES*>(
      X509_get_ext_d2i(cert, NID_subject_alt_name, nullptr, nullptr));

  if (san_names) {
    int san_count = sk_GENERAL_NAME_num(san_names);
    for (int i = 0; i < san_count; ++i) {
      GENERAL_NAME* san = sk_GENERAL_NAME_value(san_names, i);
      if (san->type == GEN_DNS) {
        ASN1_STRING* dns_name = san->d.dNSName;
        if (dns_name) {
          std::string name(
              reinterpret_cast<const char*>(ASN1_STRING_get0_data(dns_name)),
              ASN1_STRING_length(dns_name));
          subject_alt_names_.push_back(name);
        }
      }
    }
    GENERAL_NAMES_free(san_names);
  }
}

bool SslTransportSocket::verifyPeerCertificate() {
  /**
   * Enhanced peer verification
   */

  // Get verification result
  long verify_result = SSL_get_verify_result(ssl_);

  if (verify_result != X509_V_OK) {
    stats_->cert_verify_failed++;
    std::string error_reason = getVerifyResultString(verify_result);
    handleSslError("Peer certificate verification failed: " + error_reason);
    return false;
  }

  // The handshake has already compared the certificate with the host, but
  // that rests on configureClientSsl having set it; checked here too, so
  // a connection whose host could not be set is refused, not let through.
  const auto& config = ssl_context_->getConfig();
  if (initial_role_ == InitialRole::Client && !config.verify_hostname.empty()) {
    X509* peer = SSL_get1_peer_certificate(ssl_);
    const std::string& host = config.verify_hostname;
    bool matches = false;
    if (peer) {
      // -1 says host is not an IP address, so it is a name.
      const int ip_match = X509_check_ip_asc(peer, host.c_str(), 0);
      matches = ip_match == -1
                    ? X509_check_host(peer, host.c_str(), host.size(),
                                      X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS,
                                      nullptr) == 1
                    : ip_match == 1;
      X509_free(peer);
    }
    if (!matches) {
      stats_->cert_verify_failed++;
      handleSslError("Peer certificate is not issued to " + host);
      return false;
    }
  }

  return true;
}

void SslTransportSocket::onHandshakeTimeout() {
  /**
   * Handle handshake timeout
   */

  stats_->handshake_timeouts++;
  handleSslError("SSL handshake timeout");
}

void SslTransportSocket::cancelHandshake() {
  /**
   * Cancel ongoing handshake
   */

  if (handshake_timer_) {
    handshake_timer_->disableTimer();
  }

  state_machine_->transition(SslSocketState::Closed);

  if (handshake_callbacks_) {
    handshake_callbacks_->onSslHandshakeFailed("Handshake cancelled");
  }
}

// ============================================================================
// Optimized SSL I/O Operations
// ============================================================================

TransportIoResult SslTransportSocket::performOptimizedSslRead(Buffer& buffer) {
  /**
   * Optimized SSL Read:
   * 1. Move encrypted data from socket to BIO
   * 2. Read in chunks for better performance
   * 3. Handle partial reads and errors
   * 4. Update statistics
   */

  // Move encrypted data from socket to BIO
  moveToBio();

  size_t total_bytes_read = 0;
  bool keep_reading = true;
  bool eof = false;
  bool budget_exhausted = false;

  while (keep_reading) {
    if (total_bytes_read >= kMaxPlaintextReadPerEvent) {
      budget_exhausted = true;
      break;
    }

    // Prepare buffer slice for read
    RawSlice slice;
    size_t slice_size = std::min(kSslMaxReadChunk,
                                 kMaxPlaintextReadPerEvent - total_bytes_read);

    if (slice_size == 0) {
      // Buffer full
      break;
    }

    void* data = buffer.reserveSingleSlice(slice_size, slice);

    // Read from SSL
    detail::clearOpenSSLErrorQueue();
    int ret = SSL_read(ssl_, data, slice.len_);

    if (ret > 0) {
      // Data read successfully
      GOPHER_LOG_DEBUG(
          "Read {} decrypted bytes: {}", ret,
          std::string(static_cast<const char*>(data), std::min(ret, 200)));
      buffer.commit(slice, ret);
      total_bytes_read += ret;
      stats_->bytes_decrypted += ret;

      if (total_bytes_read >= kMaxPlaintextReadPerEvent) {
        budget_exhausted = true;
        keep_reading = false;
        break;
      }

      // Check if more data is immediately available (optimization)
      if (SSL_pending(ssl_) == 0) {
        keep_reading = false;
      }
    } else {
      // Check error
      int ssl_error = SSL_get_error(ssl_, ret);

      switch (ssl_error) {
        case SSL_ERROR_WANT_READ:
          if (total_bytes_read >= kMaxPlaintextReadPerEvent) {
            budget_exhausted = true;
            keep_reading = false;
            break;
          }

          // SSL has drained the readable BIO. Try to refill it from any
          // carried-over bytes and/or fresh socket data. If we managed to feed
          // more encrypted data, keep decrypting so a response larger than the
          // BIO capacity drains fully within this read instead of stalling
          // (and instead of stranding carried-over bytes when the socket has
          // no further read event to trigger us again).
          if (moveToBio() == 0) {
            // Nothing left to feed; genuinely need more data from the socket.
            keep_reading = false;
          }
          break;

        case SSL_ERROR_ZERO_RETURN:
          // SSL connection closed cleanly
          eof = true;
          shutdown_received_ = true;
          state_machine_->transition(SslSocketState::ShutdownReceived);
          keep_reading = false;
          break;

        default:
          // Error occurred
          stats_->read_errors++;
          failure_reason_ = getSslErrorDetails(ssl_, ret);
          state_machine_->transition(SslSocketState::Error);
          return TransportIoResult::close();
      }
    }
  }

  if (eof) {
    return TransportIoResult::endStream(total_bytes_read);
  }

  if (budget_exhausted && transport_callbacks_) {
    transport_callbacks_->setTransportSocketIsReadable();
  }

  return total_bytes_read > 0 ? TransportIoResult::success(total_bytes_read)
                              : TransportIoResult::stop();
}

TransportIoResult SslTransportSocket::performOptimizedSslWrite(
    Buffer& buffer, bool end_stream) {
  /**
   * Optimized SSL Write:
   * 1. Write in chunks for better performance
   * 2. Handle partial writes
   * 3. Flush encrypted data to socket
   * 4. Update statistics
   */

  size_t total_bytes_written = 0;

  while (buffer.length() > 0) {
    // Get data to write (chunk for performance)
    size_t write_size = std::min(buffer.length(), kSslMaxWriteChunk);

    // Get slices from buffer
    constexpr size_t max_slices = 16;
    RawSlice slices[max_slices];
    size_t num_slices = buffer.getRawSlices(slices, max_slices);

    if (num_slices == 0) {
      break;
    }

    // Calculate actual write size from first slice
    size_t actual_write = std::min(write_size, slices[0].len_);

    // Write to SSL
    detail::clearOpenSSLErrorQueue();
    int ret = SSL_write(ssl_, slices[0].mem_, actual_write);

    if (ret > 0) {
      // Data written successfully
      buffer.drain(ret);
      total_bytes_written += ret;
      stats_->bytes_encrypted += ret;

      // Flush encrypted data to socket immediately
      moveFromBio();
    } else {
      // Check error
      int ssl_error = SSL_get_error(ssl_, ret);

      switch (ssl_error) {
        case SSL_ERROR_WANT_WRITE:
          // BIO buffer full, flush and retry
          moveFromBio();

          // If we've written something, return success
          if (total_bytes_written > 0) {
            return TransportIoResult::success(total_bytes_written);
          }
          return TransportIoResult::stop();

        case SSL_ERROR_WANT_READ:
          // Renegotiation requested (unusual during write)
          if (total_bytes_written > 0) {
            return TransportIoResult::success(total_bytes_written);
          }
          return TransportIoResult::stop();

        default:
          // Error occurred
          stats_->write_errors++;
          failure_reason_ = getSslErrorDetails(ssl_, ret);
          state_machine_->transition(SslSocketState::Error);
          return TransportIoResult::close();
      }
    }
  }

  // Final flush of encrypted data
  moveFromBio();

  return TransportIoResult::success(total_bytes_written);
}

size_t SslTransportSocket::writeToNetworkBio(Buffer& buffer) {
  /**
   * Write as much of `buffer` as the network BIO will accept, draining the
   * bytes that were written. The unaccepted remainder (if the BIO fills) is
   * left at the front of `buffer` so the caller can preserve it. A memory BIO
   * may accept a slice only partially, which also means it is now full.
   */
  size_t written_total = 0;

  while (buffer.length() > 0) {
    constexpr size_t max_slices = 16;
    RawSlice slices[max_slices];
    size_t num_slices = buffer.getRawSlices(slices, max_slices);

    bool bio_full = false;
    size_t drained_this_pass = 0;
    for (size_t i = 0; i < num_slices; ++i) {
      if (slices[i].len_ == 0) {
        continue;
      }
      int written = BIO_write(network_bio_, slices[i].mem_, slices[i].len_);
      if (written > 0) {
        written_total += written;
        drained_this_pass += static_cast<size_t>(written);
        if (static_cast<size_t>(written) < slices[i].len_) {
          // Partial write: the BIO is now full.
          bio_full = true;
          break;
        }
      } else {
        // BIO_write returned <= 0: no room left.
        bio_full = true;
        break;
      }
    }

    // Remove only the bytes the BIO actually accepted; the rest stays queued.
    if (drained_this_pass > 0) {
      buffer.drain(drained_this_pass);
    }

    if (bio_full || drained_this_pass == 0) {
      break;
    }
  }

  return written_total;
}

size_t SslTransportSocket::moveToBio() {
  /**
   * Move data from socket to BIO
   *
   * IMPORTANT: This function must loop to drain all available data from the
   * socket. A single doRead() may not return all pending data, especially for
   * large TLS records (up to 16KB + headers). Without looping, SSL handshakes
   * and data reads can stall waiting for data that's already in the TCP buffer.
   *
   * Backpressure: the network BIO is a fixed-size memory buffer. When it fills
   * before we have written everything we read, the leftover bytes MUST be
   * preserved (in bio_carryover_) and re-fed before any further socket read.
   * Dropping them corrupts the TLS byte stream, which truncates large
   * responses and tears down the connection. (This was the original bug:
   * bytes read from the socket but rejected by a full BIO were silently lost.)
   *
   * The loop continues until:
   * - doRead() returns 0 bytes (EAGAIN/EWOULDBLOCK - socket buffer empty)
   * - doRead() returns an error
   * - the network BIO fills up (remainder carried over for the next call)
   */

  size_t total_written = 0;
  int iterations = 0;
  size_t total_read_from_socket = 0;

  // First, flush bytes carried over from a previous call. These were already
  // consumed from the kernel socket buffer, so they take priority over fresh
  // reads to keep the encrypted stream in order.
  if (bio_carryover_->length() > 0) {
    total_written += writeToNetworkBio(*bio_carryover_);
    if (bio_carryover_->length() > 0) {
      // BIO still has no room. Wait for SSL_read to drain it before pulling
      // any more from the socket (doing so would reorder the stream).
      GOPHER_LOG_DEBUG(
          "moveToBio: BIO full, {} carried-over bytes still queued",
          bio_carryover_->length());
      return total_written;
    }
  }

  while (iterations++ < kMaxMoveToBioIterations &&
         total_read_from_socket < kMaxEncryptedReadPerEvent) {
    // Read from inner socket
    OwnedBuffer temp_buffer;
    auto result = inner_socket_->doRead(temp_buffer);

    // Check if we got any data
    size_t bytes_read = temp_buffer.length();
    if (bytes_read == 0) {
      // No more data available (EAGAIN/EWOULDBLOCK or EOF)
      // This is the normal exit condition - socket buffer is drained
      break;
    }

    GOPHER_LOG_DEBUG("moveToBio: read {} bytes from socket (iteration {})",
                     bytes_read, iterations);
    total_read_from_socket += bytes_read;

    // Write to the network BIO; anything it cannot accept is left in
    // temp_buffer.
    total_written += writeToNetworkBio(temp_buffer);

    if (temp_buffer.length() > 0) {
      // BIO is full. Preserve the unwritten remainder instead of dropping it;
      // it will be flushed first on the next call once SSL_read frees space.
      size_t carried = temp_buffer.length();
      temp_buffer.move(*bio_carryover_);
      GOPHER_LOG_DEBUG("moveToBio: BIO full, carried over {} bytes", carried);
      break;
    }

    // Check for read error (not EAGAIN)
    if (result.action_ == TransportIoResult::CLOSE) {
      GOPHER_LOG_DEBUG("moveToBio: socket read indicated close");
      break;
    }
  }

  if (iterations > kMaxMoveToBioIterations ||
      total_read_from_socket >= kMaxEncryptedReadPerEvent) {
    GOPHER_LOG_DEBUG(
        "moveToBio: event budget exhausted (iterations={}, encrypted_read={}, "
        "written={})",
        iterations - 1, total_read_from_socket, total_written);
    if (transport_callbacks_) {
      transport_callbacks_->setTransportSocketIsReadable();
    }
  }

  GOPHER_LOG_DEBUG("moveToBio: total {} bytes written to BIO", total_written);
  return total_written;
}

size_t SslTransportSocket::moveFromBio() {
  /**
   * Move data from BIO to socket (optimized)
   */

  size_t total_written = 0;

  // Bytes already removed from OpenSSL's BIO must be written first; reading
  // fresh BIO bytes before these would reorder the encrypted stream.
  if (bio_write_carryover_->length() > 0) {
    const std::string pending_bytes = bio_write_carryover_->toString();
    auto result = inner_socket_->doWrite(*bio_write_carryover_, false);
    const size_t bytes_written = std::min<size_t>(
        static_cast<size_t>(result.bytes_processed_), pending_bytes.size());
    total_written += bytes_written;
    GOPHER_LOG_DEBUG(
        "moveFromBio carryover doWrite bytes_processed={}, remaining={}, "
        "action={}",
        result.bytes_processed_, bio_write_carryover_->length(),
        static_cast<int>(result.action_));

    if (bytes_written < pending_bytes.size()) {
      auto carryover = std::make_unique<OwnedBuffer>();
      carryover->add(pending_bytes.data() + bytes_written,
                     pending_bytes.size() - bytes_written);
      bio_write_carryover_ = std::move(carryover);
    } else {
      bio_write_carryover_ = std::make_unique<OwnedBuffer>();
    }

    if (result.action_ == TransportIoResult::CLOSE || !result.ok() ||
        bytes_written < pending_bytes.size()) {
      return total_written;
    }
  }

  // Check pending data
  size_t pending = BIO_ctrl_pending(network_bio_);
  GOPHER_LOG_DEBUG("moveFromBio pending={}", pending);
  if (pending == 0) {
    return total_written;
  }

  // Read from BIO
  OwnedBuffer temp_buffer;
  RawSlice slice;
  void* data = temp_buffer.reserveSingleSlice(pending, slice);
  int read = BIO_read(network_bio_, data, slice.len_);
  GOPHER_LOG_DEBUG("moveFromBio BIO_read returned {}", read);

  if (read <= 0) {
    return 0;
  }

  std::string bio_bytes(static_cast<const char*>(data), read);
  temp_buffer.commit(slice, read);
  GOPHER_LOG_DEBUG("moveFromBio buffer length after commit={}",
                   temp_buffer.length());

  // Write to inner socket
  auto result = inner_socket_->doWrite(temp_buffer, false);
  GOPHER_LOG_DEBUG("moveFromBio doWrite bytes_processed={}, action={}",
                   result.bytes_processed_, static_cast<int>(result.action_));
  const size_t bytes_written = std::min<size_t>(
      static_cast<size_t>(result.bytes_processed_), bio_bytes.size());
  total_written += bytes_written;

  if (bytes_written < bio_bytes.size()) {
    const size_t carried = bio_bytes.size() - bytes_written;
    bio_write_carryover_->add(bio_bytes.data() + bytes_written, carried);
    GOPHER_LOG_DEBUG("moveFromBio carried over {} encrypted bytes", carried);
  }

  return total_written;
}

// ============================================================================
// Shutdown Management
// ============================================================================

void SslTransportSocket::initiateShutdown() {
  /**
   * Initiate SSL shutdown
   */

  if (!ssl_ || shutdown_sent_) {
    return;
  }

  state_machine_->transition(SslSocketState::ShutdownInitiated);

  // Send close_notify
  detail::clearOpenSSLErrorQueue();
  int ret = SSL_shutdown(ssl_);

  if (ret == 0) {
    // close_notify sent
    shutdown_sent_ = true;
    state_machine_->transition(SslSocketState::ShutdownSent);

    // Flush data
    moveFromBio();

    // Schedule check for peer's close_notify
    shutdown_retry_count_ = 0;
    scheduleShutdownCheck();
  } else if (ret == 1) {
    // Bidirectional shutdown complete
    shutdown_sent_ = true;
    shutdown_received_ = true;
    state_machine_->transition(SslSocketState::ShutdownComplete);
    state_machine_->scheduleTransition(SslSocketState::Closed);
  } else {
    // Error
    int ssl_error = SSL_get_error(ssl_, ret);
    if (ssl_error != SSL_ERROR_WANT_READ && ssl_error != SSL_ERROR_WANT_WRITE) {
      state_machine_->transition(SslSocketState::Error);
    }
  }
}

void SslTransportSocket::scheduleShutdownCheck() {
  /**
   * Schedule periodic check for shutdown completion
   */

  if (!shutdown_retry_timer_) {
    std::weak_ptr<bool> alive = alive_;
    shutdown_retry_timer_ = dispatcher_.createTimer([this, alive]() {
      if (alive.expired())
        return;

      auto state = state_machine_->getCurrentState();
      if (state != SslSocketState::ShutdownSent) {
        return;
      }

      if (!ssl_ || shutdown_retry_count_ >= kMaxShutdownRetries) {
        state_machine_->transition(SslSocketState::Closed);
        return;
      }

      ++shutdown_retry_count_;
      detail::clearOpenSSLErrorQueue();
      int ret = SSL_shutdown(ssl_);
      if (ret == 1) {
        shutdown_received_ = true;
        state_machine_->transition(SslSocketState::ShutdownComplete);
        state_machine_->scheduleTransition(SslSocketState::Closed);
      } else {
        scheduleShutdownCheck();
      }
    });
  }

  shutdown_retry_timer_->enableTimer(kShutdownRetryDelay);
}

// ============================================================================
// Event Handling and Callbacks
// ============================================================================

void SslTransportSocket::onStateChanged(SslSocketState old_state,
                                        SslSocketState new_state) {
  /**
   * Handle state changes
   */
  GOPHER_LOG_DEBUG("onStateChanged: {} -> {}", static_cast<int>(old_state),
                   static_cast<int>(new_state));

  switch (new_state) {
    case SslSocketState::Connected:
      GOPHER_LOG_DEBUG("State is Connected, transport_callbacks_={}",
                       (transport_callbacks_ ? "set" : "NULL"));
      if (transport_callbacks_) {
        GOPHER_LOG_DEBUG("Raising ConnectionEvent::Connected");
        transport_callbacks_->raiseEvent(network::ConnectionEvent::Connected);
        GOPHER_LOG_DEBUG("ConnectionEvent::Connected raised");
      }
      break;

    case SslSocketState::HandshakeWantRead:
    case SslSocketState::HandshakeWantWrite:
      scheduleHandshakeRetry();
      break;

    case SslSocketState::Error:
      if (transport_callbacks_) {
        transport_callbacks_->raiseEvent(network::ConnectionEvent::RemoteClose);
      }
      break;

    case SslSocketState::Closed:
      if (transport_callbacks_) {
        transport_callbacks_->raiseEvent(network::ConnectionEvent::LocalClose);
      }
      break;

    default:
      break;
  }
}

void SslTransportSocket::scheduleIoWait(bool wait_for_read,
                                        bool wait_for_write) {
  /**
   * Schedule I/O wait (should use file events in production)
   */
  scheduleHandshakeRetry();
}

void SslTransportSocket::scheduleHandshakeRetry() {
  /**
   * Schedule handshake retry with exponential backoff
   */
  GOPHER_LOG_DEBUG("scheduleHandshakeRetry, this={}", (void*)this);

  if (!handshake_retry_timer_) {
    handshake_retry_timer_ = dispatcher_.createTimer([this]() {
      GOPHER_LOG_DEBUG("retry timer fired, this={}", (void*)this);
      performHandshakeStep();
    });
  }

  // Use exponential backoff
  auto delay = std::min(std::chrono::milliseconds(10) * (1 << retry_count_),
                        std::chrono::milliseconds(1000));
  retry_count_++;

  GOPHER_LOG_DEBUG("enabling retry timer with delay={}ms", delay.count());
  handshake_retry_timer_->enableTimer(delay);
}

void SslTransportSocket::handleSslError(const std::string& reason) {
  /**
   * Handle SSL error
   */

  // Surface the failure at warning level so TLS errors aren't silent at the
  // default log level. Previously this only stored failure_reason_ for
  // post-mortem retrieval, which made handshake/read failures invisible.
  GOPHER_LOG_WARN("SSL error: {}", reason);

  failure_reason_ = reason;

  // Cancel timers
  if (handshake_timer_) {
    handshake_timer_->disableTimer();
  }
  if (handshake_retry_timer_) {
    handshake_retry_timer_->disableTimer();
  }

  // Update statistics
  if (!handshake_complete_) {
    stats_->handshakes_failed++;
  }

  // Transition to error state
  state_machine_->transition(SslSocketState::Error);

  // Notify callbacks
  if (handshake_callbacks_ && !handshake_complete_) {
    handshake_callbacks_->onSslHandshakeFailed(reason);
  }
}

void SslTransportSocket::flushBufferedWrites() {
  /**
   * Flush buffered writes after handshake
   */

  if (write_buffer_->length() > 0) {
    std::weak_ptr<bool> alive = alive_;
    dispatcher_.post([this, alive]() {
      if (alive.expired())
        return;
      if (state_machine_->isConnected() && write_buffer_->length() > 0) {
        auto result = performOptimizedSslWrite(*write_buffer_, false);
        if (result.action_ == TransportIoResult::CLOSE) {
          closeSocket(network::ConnectionEvent::LocalClose);
        }
      }
    });
  }
}

void SslTransportSocket::logFinalStatistics() {
  /**
   * Log final statistics for debugging
   */

  // In production, this would integrate with stats/metrics system
  // For now, we could log to debug output if enabled
}

// ============================================================================
// Extended Information Methods
// ============================================================================

std::string SslTransportSocket::getPeerCertificateInfo() const {
  if (!state_machine_->isConnected() || peer_cert_info_.empty()) {
    return "";
  }
  return peer_cert_info_;
}

std::string SslTransportSocket::getNegotiatedProtocol() const {
  if (!state_machine_->isConnected()) {
    return "";
  }
  return negotiated_protocol_;
}

std::vector<std::string> SslTransportSocket::getSubjectAltNames() const {
  return subject_alt_names_;
}

std::string SslTransportSocket::getCipherSuite() const { return cipher_suite_; }

std::string SslTransportSocket::getTlsVersion() const { return tls_version_; }

SslTransportSocket::SslStats SslTransportSocket::getStatistics() const {
  SslStats stats;
  stats.handshakes_started = stats_->handshakes_started;
  stats.handshakes_completed = stats_->handshakes_completed;
  stats.handshakes_failed = stats_->handshakes_failed;
  stats.sessions_reused = stats_->sessions_reused;
  stats.bytes_encrypted = stats_->bytes_encrypted;
  stats.bytes_decrypted = stats_->bytes_decrypted;
  return stats;
}

// ============================================================================
// SslTransportSocketFactory Implementation
// ============================================================================

SslTransportSocketFactory::SslTransportSocketFactory(
    std::unique_ptr<network::TransportSocketFactoryBase> inner_factory,
    const SslContextConfig& ssl_config,
    event::Dispatcher& dispatcher)
    : inner_factory_(std::move(inner_factory)), dispatcher_(dispatcher) {
  // Create SSL context with caching
  auto result = SslContextManager::getInstance().getOrCreateContext(ssl_config);
  if (holds_alternative<Error>(result)) {
    throw std::runtime_error("Failed to create SSL context: " +
                             get<Error>(result).message);
  }
  ssl_context_ = get<SslContextSharedPtr>(result);

  // Determine role
  role_ = ssl_config.is_client ? SslTransportSocket::InitialRole::Client
                               : SslTransportSocket::InitialRole::Server;
}

network::TransportSocketPtr SslTransportSocketFactory::createTransportSocket(
    network::TransportSocketOptionsSharedPtr options) const {
  // Create inner transport socket
  auto client_factory = dynamic_cast<network::ClientTransportSocketFactory*>(
      inner_factory_.get());
  if (!client_factory) {
    throw std::runtime_error(
        "Inner factory must be a ClientTransportSocketFactory");
  }
  auto inner_socket = client_factory->createTransportSocket(options);

  // Wrap with SSL
  return std::make_unique<SslTransportSocket>(std::move(inner_socket),
                                              ssl_context_, role_, dispatcher_);
}

}  // namespace transport
}  // namespace mcp
