// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file json_value_impl.h
 * @brief The C API's JSON value, shared by the files that look inside it
 *
 * Internal header, not part of the public API. A JSON number is held as an
 * exact int64_t when it is an integer that fits, and as a double otherwise,
 * so request ids and progress tokens above 2^53 survive the C API.
 */

#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include "mcp/c_api/mcp_c_types.h"

struct mcp_json_value_impl {
  mcp_json_type_t type;
  std::variant<std::monostate,                                    // null
               bool,                                              // boolean
               double,                                            // number
               std::string,                                       // string
               std::vector<mcp_json_value_t>,                     // array
               std::unordered_map<std::string, mcp_json_value_t>, // object
               int64_t  // number that is an exact integer
               >
      value;

  mcp_json_value_impl() : type(MCP_JSON_TYPE_NULL), value(std::monostate{}) {}
};
