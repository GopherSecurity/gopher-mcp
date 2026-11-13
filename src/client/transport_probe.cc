// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * Working out which protocol era a server speaks.
 */

#include "mcp/client/transport_probe.h"

#include "mcp/json/json_bridge.h"
#include "mcp/logging/log_macros.h"
#include "mcp/network/transport_socket.h"
#include "mcp/protocol/protocol_versions.h"
#include "mcp/transport/https_sse_transport_factory.h"

#undef GOPHER_LOG_COMPONENT
#define GOPHER_LOG_COMPONENT "client"

namespace mcp {
namespace client {

namespace {

/** True when the error's data names the version complaint by name. */
bool namesUnsupportedVersion(const json::JsonValue& error) {
  const auto mentions = [](const std::string& text) {
    return text.find(modern_error::kUnsupportedProtocolVersionName) !=
           std::string::npos;
  };

  if (error.contains("data")) {
    const auto& data = error["data"];
    if (data.isString() && mentions(data.getString())) {
      return true;
    }
    if (data.isObject() && data.contains("type") && data["type"].isString() &&
        mentions(data["type"].getString())) {
      return true;
    }
  }
  // Some servers put it in the message instead. Reading both costs
  // nothing and means the classification does not depend on which one a
  // given implementation chose.
  return error.contains("message") && error["message"].isString() &&
         mentions(error["message"].getString());
}

}  // namespace

bool isModernRefusal(int status_code, const std::string& body) {
  // Only these three, which are the ones the revision's own fallback rule
  // names: a modern server refusing an introduction it has no concept of
  // answers with one of them. Anything else is a different conversation,
  // and reading a 500 or a 200 this way would stop the ladder over
  // something that says nothing about the era.
  if (status_code != 400 && status_code != 404 && status_code != 405) {
    return false;
  }
  if (body.empty()) {
    return false;
  }

  json::JsonValue parsed;
  try {
    parsed = json::JsonValue::parse(body);
  } catch (const std::exception&) {
    // A body that is not JSON is not a JSON-RPC refusal. A plain 404
    // page is the ordinary case.
    return false;
  }

  if (!parsed.isObject() || !parsed.contains("error")) {
    return false;
  }

  // An `error` that is not an object is not a JSON-RPC error, whatever
  // it says. This project's own 404 for an unknown path is
  // {"error":"not_found"} — reading that as a modern server would have
  // a client refuse to fall back to the transport that would have
  // worked.
  const auto& error = parsed["error"];
  if (!error.isObject()) {
    return false;
  }

  if (error.contains("code") && error["code"].isInteger()) {
    const int code = error["code"].getInt();
    if (code == modern_error::kHeaderMismatch ||
        code == modern_error::kMethodNotFound ||
        code == modern_error::kUnsupportedProtocolVersion ||
        code == modern_error::kMissingRequiredClientCapability) {
      return true;
    }
  }

  return namesUnsupportedVersion(error);
}

bool isInitializeAnswer(int status_code,
                        const std::string& content_type,
                        const std::string& body) {
  if (status_code < 200 || status_code >= 300) {
    return false;
  }
  // A stream is where the answer will be, and asking for the body to
  // prove it would mean reading the stream to find out whether to open
  // one.
  if (content_type.find("text/event-stream") != std::string::npos) {
    return true;
  }

  json::JsonValue parsed;
  try {
    parsed = json::JsonValue::parse(body);
  } catch (const std::exception&) {
    return false;
  }
  // A result, not merely something well-formed: 202 with an empty body
  // is the older transport accepting a message rather than answering
  // it.
  return parsed.isObject() && parsed.contains("result");
}

namespace {

/** The versions a modern refusal named, if it named any. */
std::vector<std::string> supportedVersionsIn(const std::string& body) {
  std::vector<std::string> supported;
  json::JsonValue parsed;
  try {
    parsed = json::JsonValue::parse(body);
  } catch (const std::exception&) {
    return supported;
  }
  if (!parsed.isObject() || !parsed.contains("error") ||
      !parsed["error"].isObject()) {
    return supported;
  }
  const auto& error = parsed["error"];
  if (!error.contains("data") || !error["data"].isObject()) {
    return supported;
  }
  const auto& data = error["data"];
  if (!data.contains(protocol::modern::kSupportedVersionsField) ||
      !data[protocol::modern::kSupportedVersionsField].isArray()) {
    return supported;
  }
  const auto& listed = data[protocol::modern::kSupportedVersionsField];
  for (size_t i = 0; i < listed.size(); ++i) {
    if (listed[i].isString()) {
      supported.push_back(listed[i].getString());
    }
  }
  return supported;
}

/**
 * What a discovery answer says the server serves.
 *
 * Answering this method is not by itself evidence of an era: it is
 * mandatory for every server and is deliberately served to callers of
 * both, so a server that has never heard of the newest revision answers
 * it too. What decides is the list — a server that does not name a
 * modern revision is telling this client to talk to it the older way.
 *
 * @return False when this is not a discovery answer at all.
 */
bool discoveredVersions(int status_code,
                        const std::string& body,
                        std::vector<std::string>* supported) {
  if (status_code < 200 || status_code >= 300) {
    return false;
  }
  json::JsonValue parsed;
  try {
    parsed = json::JsonValue::parse(body);
  } catch (const std::exception&) {
    return false;
  }
  if (!parsed.isObject() || !parsed.contains("result") ||
      !parsed["result"].isObject()) {
    return false;
  }

  const auto& result = parsed["result"];
  if (result.contains("supportedVersions") &&
      result["supportedVersions"].isArray()) {
    const auto& listed = result["supportedVersions"];
    for (size_t i = 0; i < listed.size(); ++i) {
      if (listed[i].isString()) {
        supported->push_back(listed[i].getString());
      }
    }
  }
  return true;
}

/** Whether any of these is a revision of the newest era. */
bool namesAModernVersion(const std::vector<std::string>& versions) {
  for (const auto& version : versions) {
    if (protocol::modern::isModernVersion(version)) {
      return true;
    }
  }
  return false;
}

}  // namespace

transport::HttpSseTransportSocketConfig::SslConfig clientSslConfig(
    const std::string& authority, const ClientTlsPolicy& tls) {
  // The host: what is between brackets for an IPv6 address, otherwise
  // what comes before the port, after any user information.
  std::string host = authority.substr(authority.rfind('@') == std::string::npos
                                          ? 0
                                          : authority.rfind('@') + 1);
  if (!host.empty() && host[0] == '[') {
    const size_t close = host.find(']');
    host = host.substr(1, close == std::string::npos ? std::string::npos
                                                     : close - 1);
  } else {
    const size_t colon = host.rfind(':');
    if (colon != std::string::npos) {
      host = host.substr(0, colon);
    }
  }

  transport::HttpSseTransportSocketConfig::SslConfig ssl;
  ssl.verify_peer = tls.verify_peer;
  if (!tls.ca_file.empty()) {
    ssl.ca_cert_path = mcp::make_optional(tls.ca_file);
  }
  ssl.alpn_protocols = std::vector<std::string>{"http/1.1"};
  if (!host.empty()) {
    ssl.sni_hostname = mcp::make_optional(host);
    ssl.verify_hostname = mcp::make_optional(host);
  }
  return ssl;
}

/**
 * The client that carries a probe to this URL.
 *
 * Shared by both rungs: which transport a probe needs is a property of
 * the URL, not of the question being asked, and two copies of that
 * decision would be two chances to get the TLS one wrong.
 */
std::unique_ptr<http::HttpAsyncClient> buildProbeClient(
    const std::string& url,
    event::Dispatcher& dispatcher,
    network::SocketInterface& socket_interface,
    const ClientTlsPolicy& tls) {
  const bool secure = probeRequiresTls(url);

  std::unique_ptr<network::TransportSocketFactoryBase> factory;
  if (secure) {
    transport::HttpSseTransportSocketConfig config;
    config.mode = transport::HttpSseTransportSocketConfig::Mode::CLIENT;
    config.underlying_transport =
        transport::HttpSseTransportSocketConfig::UnderlyingTransport::SSL;
    // Judged exactly as the connection this is deciding for will be
    // judged, by the same function: a probe held to another standard
    // would refuse a server the connection accepts, or the reverse.
    const size_t host_start = 8;
    size_t host_end = url.find_first_of("/?#", host_start);
    if (host_end == std::string::npos) {
      host_end = url.size();
    }
    config.ssl_config = mcp::make_optional(
        clientSslConfig(url.substr(host_start, host_end - host_start), tls));
    factory = transport::createHttpsSseTransportFactory(config, dispatcher);
  } else {
    factory.reset(new network::RawBufferTransportSocketFactory());
  }

  return std::unique_ptr<http::HttpAsyncClient>(new http::HttpAsyncClient(
      dispatcher, socket_interface, std::move(factory)));
}

ClassicProbe::~ClassicProbe() = default;

ModernProbe::ModernProbe(event::Dispatcher& dispatcher,
                         network::SocketInterface& socket_interface,
                         std::string client_name,
                         std::string client_version,
                         std::chrono::milliseconds timeout,
                         ClientTlsPolicy tls)
    : dispatcher_(dispatcher),
      socket_interface_(socket_interface),
      timeout_(timeout),
      client_name_(std::move(client_name)),
      client_version_(std::move(client_version)),
      tls_(std::move(tls)) {}

ModernProbe::~ModernProbe() = default;

void ModernProbe::settle(const ProbeResult& result) {
  if (!done_) {
    return;
  }
  if (deadline_) {
    deadline_->disableTimer();
  }
  auto done = std::move(done_);
  done_ = nullptr;
  done(result);
}

void ModernProbe::probe(const std::string& url, ProbeCallback done) {
  done_ = std::move(done);
  http_ = buildProbeClient(url, dispatcher_, socket_interface_, tls_);

  const std::string version = protocol::kProtocolVersion20260728;

  // Everything this revision requires of a request, because a server
  // that validates them is exactly the server this is trying to find:
  // one that answers a request missing them would be answering
  // something else.
  http::HttpRequest request;
  request.method = "POST";
  request.url = url;
  request.headers["Content-Type"] = "application/json";
  request.headers["Accept"] = "application/json, text/event-stream";
  request.headers[protocol::modern::kProtocolVersionHeader] = version;
  request.headers[protocol::modern::kMethodHeader] =
      protocol::modern::kMethodServerDiscover;
  request.body =
      std::string("{\"jsonrpc\":\"2.0\",\"id\":\"discover-1\",\"method\":\"") +
      protocol::modern::kMethodServerDiscover + "\",\"params\":{\"_meta\":{\"" +
      protocol::modern::kMetaProtocolVersion + "\":\"" + version + "\",\"" +
      protocol::modern::kMetaClientInfo + "\":{\"name\":\"" + client_name_ +
      "\",\"version\":\"" + client_version_ + "\"},\"" +
      protocol::modern::kMetaClientCapabilities + "\":{}}}}";

  deadline_ = dispatcher_.createTimer([this]() {
    GOPHER_LOG_DEBUG("No answer to the discovery within {}ms",
                     timeout_.count());
    settle(ProbeResult::unreachable("no answer within " +
                                    std::to_string(timeout_.count()) + "ms"));
  });
  deadline_->enableTimer(timeout_);

  const bool sent = http_->send(
      request,
      [this](http::HttpResponse response) {
        std::vector<std::string> discovered;
        if (discoveredVersions(response.status_code, response.body,
                               &discovered)) {
          if (namesAModernVersion(discovered)) {
            settle(ProbeResult::modern(std::move(discovered)));
            return;
          }
          // It answered, and named nothing this client would have to
          // stop for. Every server answers this method, so an answer
          // listing only older revisions is a server saying "talk to me
          // the older way" — and the rung below is where that is done.
          settle(ProbeResult::notModern(response.status_code,
                                        std::move(response.body)));
          return;
        }
        if (isModernRefusal(response.status_code, response.body)) {
          // It refused in a way only this era refuses, which is the
          // same evidence — and it may have said what it does serve.
          settle(ProbeResult::modern(supportedVersionsIn(response.body)));
          return;
        }
        settle(ProbeResult::notModern(response.status_code,
                                      std::move(response.body)));
      },
      [this](const std::string& error) {
        settle(ProbeResult::unreachable(error));
      });

  if (!sent) {
    settle(ProbeResult::unreachable("could not be asked: " + url));
  }
}

void NoModernProbe::probe(const std::string& url, ProbeCallback done) {
  (void)url;
  GOPHER_LOG_DEBUG("Modern probe not built; treating the server as not modern");
  if (done) {
    done(ProbeResult::notModern(0, std::string()));
  }
}

ClassicProbe::ClassicProbe(event::Dispatcher& dispatcher,
                           network::SocketInterface& socket_interface,
                           std::string protocol_version,
                           std::string client_name,
                           std::string client_version,
                           std::chrono::milliseconds timeout,
                           ClientTlsPolicy tls)
    : dispatcher_(dispatcher),
      socket_interface_(socket_interface),
      timeout_(timeout),
      protocol_version_(std::move(protocol_version)),
      client_name_(std::move(client_name)),
      client_version_(std::move(client_version)),
      tls_(std::move(tls)) {}

bool probeRequiresTls(const std::string& url) {
  // A question asked in plaintext of a server expecting TLS is not a
  // question that gets an answer, and the silence would be read as this
  // server not speaking anything — which is the wrong conclusion drawn
  // from the wrong evidence.
  return url.size() >= 8 && url.compare(0, 8, "https://") == 0;
}

void ClassicProbe::probe(const std::string& url, ProbeCallback done) {
  done_ = std::move(done);
  http_ = buildProbeClient(url, dispatcher_, socket_interface_, tls_);

  // The introduction, spelled the way this transport spells it: both
  // content types accepted, because a server may answer either with a
  // body or with a stream, and refusing one of them here would be
  // asking a narrower question than the one being asked.
  http::HttpRequest request;
  request.method = "POST";
  request.url = url;
  request.headers["Content-Type"] = "application/json";
  request.headers["Accept"] = "application/json, text/event-stream";
  request.body =
      "{\"jsonrpc\":\"2.0\",\"id\":0,\"method\":\"initialize\","
      "\"params\":{\"protocolVersion\":\"" +
      protocol_version_ + "\",\"capabilities\":{},\"clientInfo\":{\"name\":\"" +
      client_name_ + "\",\"version\":\"" + client_version_ + "\"}}}";

  // Its own deadline, because the client underneath has none: a server
  // that accepts a connection and then says nothing would otherwise
  // hold every rung below this one.
  deadline_ = dispatcher_.createTimer([this]() {
    GOPHER_LOG_DEBUG("No answer to the introduction within {}ms",
                     timeout_.count());
    settle(ProbeResult::unreachable("no answer within " +
                                    std::to_string(timeout_.count()) + "ms"));
  });
  deadline_->enableTimer(timeout_);

  const bool sent = http_->send(
      request,
      [this](http::HttpResponse response) {
        std::string session_id;
        auto it = response.headers.find("mcp-session-id");
        if (it == response.headers.end()) {
          it = response.headers.find("Mcp-Session-Id");
        }
        if (it != response.headers.end()) {
          session_id = it->second;
        }
        std::string content_type;
        auto type_it = response.headers.find("content-type");
        if (type_it == response.headers.end()) {
          type_it = response.headers.find("Content-Type");
        }
        if (type_it != response.headers.end()) {
          content_type = type_it->second;
        }
        settle(ProbeResult::notModern(
            response.status_code, std::move(response.body),
            std::move(session_id), std::move(content_type)));
      },
      [this](const std::string& error) {
        settle(ProbeResult::unreachable(error));
      },
      [](int status_code, const std::map<std::string, std::string>& headers) {
        // An answer that arrives as a stream is an answer, and waiting
        // for it to finish is waiting for the server to stop talking.
        // Everything the ladder needs is in the headers by now: the
        // status, the kind of answer, and the session it was given.
        auto type = headers.find("content-type");
        if (type == headers.end()) {
          type = headers.find("Content-Type");
        }
        (void)status_code;
        return type != headers.end() &&
               type->second.find("text/event-stream") != std::string::npos;
      });

  if (!sent) {
    settle(ProbeResult::unreachable("could not be asked: " + url));
  }
}

void ClassicProbe::settle(const ProbeResult& result) {
  if (deadline_) {
    deadline_->disableTimer();
  }
  // Taken before it is called, so that whichever of the answer and the
  // deadline lost the race finds nothing left to report to.
  ProbeCallback done = std::move(done_);
  done_ = nullptr;
  if (done) {
    done(result);
  }
}

}  // namespace client
}  // namespace mcp
