// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstddef>

namespace mcp {
namespace filter {

// Largest MCP message, in bytes, that the SDK accepts from a peer. The HTTP
// codec holds a request or response body to it, and the JSON-RPC filter holds
// each message to it by default, so a body the codec lets through is never
// refused by the JSON-RPC layer above it.
constexpr size_t kMaxMcpMessageSize = 16 * 1024 * 1024;

}  // namespace filter
}  // namespace mcp
