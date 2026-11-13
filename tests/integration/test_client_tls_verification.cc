// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file test_client_tls_verification.cc
 * @brief An https:// server is reached only if its certificate checks out
 *
 * The client used to accept any certificate from an https:// server, so
 * anyone on the network path could pose as the server: read every request,
 * the application's Authorization header included, and answer in its
 * place. These tests stand a TLS server on 127.0.0.1 presenting, in turn,
 * certificates the client must refuse and one it must accept, and watch
 * what the server is able to read.
 */

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include "mcp/client/mcp_client.h"
#include "mcp/client/transport_probe.h"

namespace mcp {
namespace {

using namespace std::chrono_literals;

constexpr const char* kToken = "Bearer test-secret-token";

// --- a certificate authority made for the test --------------------------

struct KeyAndCert {
  EVP_PKEY* key{nullptr};
  X509* cert{nullptr};
};

EVP_PKEY* newKey() { return EVP_EC_gen("P-256"); }

/**
 * A certificate for `subject_alt_names` (e.g. "DNS:localhost,IP:127.0.0.1"),
 * signed by `issuer`, or by itself when there is none, valid from
 * `not_before` to `not_after` seconds from now.
 */
KeyAndCert makeCert(const std::string& common_name,
                    const std::string& subject_alt_names,
                    const KeyAndCert* issuer,
                    bool is_ca,
                    long not_before = -3600,
                    long not_after = 86400) {
  KeyAndCert made;
  made.key = newKey();
  made.cert = X509_new();
  X509_set_version(made.cert, 2);
  static long serial = 1;
  ASN1_INTEGER_set(X509_get_serialNumber(made.cert), serial++);
  X509_gmtime_adj(X509_getm_notBefore(made.cert), not_before);
  X509_gmtime_adj(X509_getm_notAfter(made.cert), not_after);
  X509_set_pubkey(made.cert, made.key);

  // Built apart and set, since OpenSSL 4 hands out the subject as const.
  X509_NAME* name = X509_NAME_new();
  X509_NAME_add_entry_by_txt(
      name, "CN", MBSTRING_ASC,
      reinterpret_cast<const unsigned char*>(common_name.c_str()), -1, -1, 0);
  X509_set_subject_name(made.cert, name);
  X509_NAME_free(name);
  X509* signer_cert = issuer ? issuer->cert : made.cert;
  EVP_PKEY* signer_key = issuer ? issuer->key : made.key;
  X509_set_issuer_name(made.cert, X509_get_subject_name(signer_cert));

  X509V3_CTX ctx;
  X509V3_set_ctx_nodb(&ctx);
  X509V3_set_ctx(&ctx, signer_cert, made.cert, nullptr, nullptr, 0);
  auto add = [&](int nid, const std::string& value) {
    X509_EXTENSION* ext =
        X509V3_EXT_conf_nid(nullptr, &ctx, nid, value.c_str());
    ASSERT_NE(ext, nullptr) << value;
    X509_add_ext(made.cert, ext, -1);
    X509_EXTENSION_free(ext);
  };
  if (is_ca) {
    add(NID_basic_constraints, "critical,CA:TRUE");
    add(NID_key_usage, "critical,keyCertSign,cRLSign");
  } else {
    add(NID_basic_constraints, "CA:FALSE");
    add(NID_subject_alt_name, subject_alt_names);
  }
  X509_sign(made.cert, signer_key, EVP_sha256());
  return made;
}

void freeKeyAndCert(KeyAndCert& kc) {
  X509_free(kc.cert);
  EVP_PKEY_free(kc.key);
  kc = KeyAndCert();
}

std::string writePem(const std::string& path, X509* cert) {
  FILE* f = std::fopen(path.c_str(), "w");
  PEM_write_X509(f, cert);
  std::fclose(f);
  return path;
}

// --- a TLS server that records what it can read --------------------------

/**
 * Accepts TLS connections on 127.0.0.1 with one certificate, reads what a
 * client that completed the handshake sends, and answers 404.
 */
class TlsServer {
 public:
  TlsServer(EVP_PKEY* key, X509* cert) {
    ctx_ = SSL_CTX_new(TLS_server_method());
    SSL_CTX_use_certificate(ctx_, cert);
    SSL_CTX_use_PrivateKey(ctx_, key);

    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    socklen_t len = sizeof(addr);
    ::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len);
    port_ = ntohs(addr.sin_port);
    ::listen(listen_fd_, 16);
    thread_ = std::thread([this]() { serve(); });
  }

  ~TlsServer() {
    stop_ = true;
    thread_.join();
    ::close(listen_fd_);
    SSL_CTX_free(ctx_);
  }

  uint16_t port() const { return port_; }

  /** Everything clients that completed a handshake sent. */
  std::string received() {
    std::lock_guard<std::mutex> lock(mutex_);
    return received_;
  }
  int handshakes() const { return handshakes_; }

 private:
  void serve() {
    while (!stop_) {
      pollfd pfd{listen_fd_, POLLIN, 0};
      if (::poll(&pfd, 1, 50) <= 0) {
        continue;
      }
      int fd = ::accept(listen_fd_, nullptr, nullptr);
      if (fd < 0) {
        continue;
      }
      timeval tv{2, 0};
      ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
      SSL* ssl = SSL_new(ctx_);
      SSL_set_fd(ssl, fd);
      if (SSL_accept(ssl) == 1) {
        ++handshakes_;
        std::string request;
        char buf[4096];
        while (request.find("\r\n\r\n") == std::string::npos) {
          int n = SSL_read(ssl, buf, sizeof(buf));
          if (n <= 0) {
            break;
          }
          request.append(buf, static_cast<size_t>(n));
        }
        {
          std::lock_guard<std::mutex> lock(mutex_);
          received_ += request;
        }
        const std::string reply =
            "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n"
            "Connection: close\r\n\r\n";
        SSL_write(ssl, reply.data(), static_cast<int>(reply.size()));
        SSL_shutdown(ssl);
      }
      ERR_clear_error();
      SSL_free(ssl);
      ::close(fd);
    }
  }

  SSL_CTX* ctx_{nullptr};
  int listen_fd_{-1};
  uint16_t port_{0};
  std::thread thread_;
  std::atomic<bool> stop_{false};
  std::atomic<int> handshakes_{0};
  std::mutex mutex_;
  std::string received_;
};

// --- the tests ------------------------------------------------------------

class ClientTlsVerificationTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    char dir_template[] = "/tmp/mcp-tls-test-XXXXXX";
    dir_ = ::mkdtemp(dir_template);
    ca_ = makeCert("Test CA", "", nullptr, /*is_ca=*/true);
    ca_file_ = writePem(dir_ + "/ca.pem", ca_.cert);
  }

  static void TearDownTestSuite() {
    freeKeyAndCert(ca_);
    std::remove(ca_file_.c_str());
    ::rmdir(dir_.c_str());
  }

  void TearDown() override {
    if (client_) {
      client_->shutdown();
      client_.reset();
    }
    for (auto& kc : made_) {
      freeKeyAndCert(kc);
    }
  }

  /** A server certificate, kept until the test ends. */
  KeyAndCert& serverCert(const std::string& cn,
                         const std::string& sans,
                         bool signed_by_ca,
                         long not_before = -3600,
                         long not_after = 86400) {
    made_.push_back(makeCert(cn, sans, signed_by_ca ? &ca_ : nullptr, false,
                             not_before, not_after));
    return made_.back();
  }

  /** Connects to `server` as an application with a bearer token would. */
  VoidResult connectTo(TlsServer& server,
                       const std::string& host = "127.0.0.1",
                       bool trust_test_ca = true,
                       bool skip_verify = false) {
    client::McpClientConfig config;
    config.client_name = "tls-test-client";
    config.client_version = "0.0.1";
    config.num_workers = 1;
    config.request_timeout = 3000ms;
    config.protocol_initialization_timeout = 3000ms;
    config.protocol_connection_timeout = 3000ms;
    config.streamable_http.fallback_probe_timeout = 700ms;
    config.http_headers["Authorization"] = kToken;
    if (trust_test_ca) {
      config.tls_ca_file = ca_file_;
    }
    config.tls_insecure_skip_verify = skip_verify;
    client_ = client::createMcpClient(config);
    EXPECT_NE(client_, nullptr);
    return client_->connect("https://" + host + ":" +
                            std::to_string(server.port()) + "/mcp");
  }

  /** The server read nothing: no request, and so no token. */
  void expectNothingRead(TlsServer& server) {
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(server.handshakes(), 0)
        << "the client completed a handshake with a server it cannot trust";
    const std::string seen = server.received();
    EXPECT_EQ(seen.find(kToken), std::string::npos)
        << "the token reached a server the client cannot trust";
    EXPECT_TRUE(seen.empty()) << "the server read:\n" << seen;
  }

  static std::string dir_;
  static KeyAndCert ca_;
  static std::string ca_file_;
  std::vector<KeyAndCert> made_;
  std::unique_ptr<client::McpClient> client_;
};

std::string ClientTlsVerificationTest::dir_;
KeyAndCert ClientTlsVerificationTest::ca_;
std::string ClientTlsVerificationTest::ca_file_;

// The reported case: a self-signed certificate, for another name, which
// neither the system nor the application trusts.
TEST_F(ClientTlsVerificationTest, ASelfSignedCertificateIsRefused) {
  auto& cert = serverCert("attacker.invalid", "DNS:attacker.invalid",
                          /*signed_by_ca=*/false);
  TlsServer server(cert.key, cert.cert);

  auto connected = connectTo(server, "127.0.0.1", /*trust_test_ca=*/false);
  EXPECT_FALSE(holds_alternative<std::nullptr_t>(connected));
  expectNothingRead(server);
}

// A certificate from a trusted CA is still not this server's when it is
// issued to some other host.
TEST_F(ClientTlsVerificationTest, ACertificateForAnotherHostIsRefused) {
  auto& cert = serverCert("attacker.invalid", "DNS:attacker.invalid",
                          /*signed_by_ca=*/true);
  TlsServer server(cert.key, cert.cert);

  auto connected = connectTo(server);
  EXPECT_FALSE(holds_alternative<std::nullptr_t>(connected));
  expectNothingRead(server);
}

// An IP address is matched against the certificate's IP entries, not
// against a DNS name spelling the same digits.
TEST_F(ClientTlsVerificationTest, AnIpAddressIsNotMatchedByADnsName) {
  auto& cert =
      serverCert("127.0.0.1", "DNS:127.0.0.1", /*signed_by_ca=*/true);
  TlsServer server(cert.key, cert.cert);

  auto connected = connectTo(server);
  EXPECT_FALSE(holds_alternative<std::nullptr_t>(connected));
  expectNothingRead(server);
}

TEST_F(ClientTlsVerificationTest, AnExpiredCertificateIsRefused) {
  auto& cert = serverCert("localhost", "DNS:localhost,IP:127.0.0.1",
                          /*signed_by_ca=*/true, -2 * 86400, -86400);
  TlsServer server(cert.key, cert.cert);

  auto connected = connectTo(server);
  EXPECT_FALSE(holds_alternative<std::nullptr_t>(connected));
  expectNothingRead(server);
}

// The CA the application names is the one that counts: a server it does
// not vouch for is refused even when its certificate is otherwise right.
TEST_F(ClientTlsVerificationTest, ACertificateFromAnotherCaIsRefused) {
  KeyAndCert other_ca = makeCert("Other CA", "", nullptr, /*is_ca=*/true);
  made_.push_back(other_ca);
  made_.push_back(makeCert("localhost", "DNS:localhost,IP:127.0.0.1",
                           &made_.back(), false));
  TlsServer server(made_.back().key, made_.back().cert);

  auto connected = connectTo(server);
  EXPECT_FALSE(holds_alternative<std::nullptr_t>(connected));
  expectNothingRead(server);
}

// And the server it does vouch for, at the address asked for, is reached:
// checking certificates must not cost the connections that should work.
TEST_F(ClientTlsVerificationTest, ATrustedCertificateForTheHostIsAccepted) {
  auto& cert = serverCert("localhost", "DNS:localhost,IP:127.0.0.1",
                          /*signed_by_ca=*/true);
  TlsServer server(cert.key, cert.cert);

  connectTo(server);
  std::this_thread::sleep_for(200ms);
  EXPECT_GT(server.handshakes(), 0) << "a trusted server was refused";
  EXPECT_NE(server.received().find("POST /mcp"), std::string::npos)
      << "the client did not send its request to the trusted server";
}

// Turning checking off, on purpose, still reaches a server it could not
// check: the switch exists for testing, and has to work there.
TEST_F(ClientTlsVerificationTest, SkippingVerificationAcceptsAnyCertificate) {
  auto& cert = serverCert("attacker.invalid", "DNS:attacker.invalid",
                          /*signed_by_ca=*/false);
  TlsServer server(cert.key, cert.cert);

  connectTo(server, "127.0.0.1", /*trust_test_ca=*/false,
            /*skip_verify=*/true);
  std::this_thread::sleep_for(200ms);
  EXPECT_GT(server.handshakes(), 0);
  EXPECT_NE(server.received().find("POST /mcp"), std::string::npos);
}

// --- the settings the client and its probes share -------------------------

TEST(ClientSslConfigTest, ChecksTheHostTheUrlNames) {
  client::ClientTlsPolicy tls;
  auto ssl = client::clientSslConfig("mcp.example.com:8443", tls);
  EXPECT_TRUE(ssl.verify_peer);
  ASSERT_TRUE(ssl.verify_hostname.has_value());
  EXPECT_EQ(ssl.verify_hostname.value(), "mcp.example.com");
  ASSERT_TRUE(ssl.sni_hostname.has_value());
  EXPECT_EQ(ssl.sni_hostname.value(), "mcp.example.com");
  EXPECT_FALSE(ssl.ca_cert_path.has_value())
      << "no CA named should mean the system's CAs";

  EXPECT_EQ(client::clientSslConfig("mcp.example.com", tls)
                .verify_hostname.value(),
            "mcp.example.com");
  EXPECT_EQ(client::clientSslConfig("127.0.0.1:8443", tls)
                .verify_hostname.value(),
            "127.0.0.1");
  EXPECT_EQ(client::clientSslConfig("[::1]:8443", tls).verify_hostname.value(),
            "::1");
  EXPECT_EQ(client::clientSslConfig("[2001:db8::1]", tls)
                .verify_hostname.value(),
            "2001:db8::1");
  EXPECT_EQ(client::clientSslConfig("user@mcp.example.com:443", tls)
                .verify_hostname.value(),
            "mcp.example.com");
}

TEST(ClientSslConfigTest, CarriesTheCaAndTheOptOut) {
  client::ClientTlsPolicy tls;
  tls.ca_file = "/etc/ssl/private-ca.pem";
  auto ssl = client::clientSslConfig("mcp.example.com", tls);
  ASSERT_TRUE(ssl.ca_cert_path.has_value());
  EXPECT_EQ(ssl.ca_cert_path.value(), "/etc/ssl/private-ca.pem");

  tls.verify_peer = false;
  EXPECT_FALSE(client::clientSslConfig("mcp.example.com", tls).verify_peer);
}

TEST(ClientSslConfigTest, AClientChecksByDefault) {
  client::McpClientConfig config;
  EXPECT_FALSE(config.tls_insecure_skip_verify);
  EXPECT_TRUE(config.tls_ca_file.empty());
  EXPECT_TRUE(client::ClientTlsPolicy().verify_peer);
}

}  // namespace
}  // namespace mcp
