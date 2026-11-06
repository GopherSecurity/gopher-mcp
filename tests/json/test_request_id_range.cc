// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file test_request_id_range.cc
 * @brief Integer request ids and progress tokens keep all 64 bits
 *
 * JSON-RPC requires a response to carry its request's id unchanged, and MCP
 * allows any integer id. Ids were read through a 32-bit int and written back
 * through one, so 4294967297 came back as 1 and a client with requests 1 and
 * 4294967297 in flight could not tell their answers apart. Ids outside the
 * 64-bit range are refused rather than wrapped.
 */

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "mcp/json/json_bridge.h"
#include "mcp/json/json_serialization.h"
#include "mcp/types.h"

namespace mcp {
namespace {

using json::from_json;
using json::JsonException;
using json::JsonValue;
using json::to_json;

const std::vector<int64_t> kIds = {
    0,
    1,
    -1,
    2147483647LL,                         // 2^31 - 1
    2147483648LL,                         // 2^31
    4294967296LL,                         // 2^32
    4294967297LL,                         // 2^32 + 1
    1712345678901LL,                      // a millisecond timestamp
    9007199254740993LL,                   // 2^53 + 1
    std::numeric_limits<int64_t>::max(),  // INT64_MAX
    std::numeric_limits<int64_t>::min(),  // INT64_MIN
    -4294967297LL,
};

std::string requestWithId(const std::string& id) {
  return R"({"jsonrpc":"2.0","id":)" + id + R"(,"method":"ping"})";
}

// --- JsonValue accessors -------------------------------------------------

TEST(RequestIdRangeTest, GetInt64KeepsEveryInt64) {
  for (int64_t id : kIds) {
    EXPECT_EQ(JsonValue::parse(std::to_string(id)).getInt64(), id);
  }
}

TEST(RequestIdRangeTest, GetInt64RefusesValuesAboveInt64Max) {
  EXPECT_THROW(JsonValue::parse("9223372036854775808").getInt64(),
               JsonException);
  EXPECT_THROW(JsonValue::parse("18446744073709551615").getInt64(),
               JsonException);
  EXPECT_EQ(JsonValue::parse("18446744073709551615").getInt64(7), 7);
}

TEST(RequestIdRangeTest, GetIntRefusesValuesOutsideInt) {
  EXPECT_EQ(JsonValue::parse("2147483647").getInt(), 2147483647);
  EXPECT_EQ(JsonValue::parse("-2147483648").getInt(),
            std::numeric_limits<int>::min());
  EXPECT_THROW(JsonValue::parse("2147483648").getInt(), JsonException);
  EXPECT_THROW(JsonValue::parse("-2147483649").getInt(), JsonException);
  EXPECT_THROW(JsonValue::parse("4294967297").getInt(), JsonException);
  EXPECT_EQ(JsonValue::parse("4294967297").getInt(7), 7);
}

// --- request ids -----------------------------------------------------------

TEST(RequestIdRangeTest, RequestIdSurvivesParseAndSerialise) {
  for (int64_t id : kIds) {
    const std::string text = std::to_string(id);
    const auto request =
        from_json<jsonrpc::Request>(JsonValue::parse(requestWithId(text)));
    ASSERT_TRUE(holds_alternative<int64_t>(request.id)) << text;
    EXPECT_EQ(get<int64_t>(request.id), id) << text;

    const auto written = to_json(request);
    EXPECT_EQ(written["id"].getInt64(), id) << written.toString();
  }
}

// The answer to a request carries its id unchanged.
TEST(RequestIdRangeTest, ResponseCarriesTheRequestIdUnchanged) {
  for (int64_t id : kIds) {
    const auto request = from_json<jsonrpc::Request>(
        JsonValue::parse(requestWithId(std::to_string(id))));
    const auto response =
        jsonrpc::Response::success(request.id, jsonrpc::ResponseResult(true));
    EXPECT_EQ(to_json(response)["id"].getInt64(), id);

    const auto read_back = from_json<jsonrpc::Response>(to_json(response));
    ASSERT_TRUE(holds_alternative<int64_t>(read_back.id));
    EXPECT_EQ(get<int64_t>(read_back.id), id);
  }
}

// Ids 1 and 2^32 + 1 used to come back as the same id.
TEST(RequestIdRangeTest, IdsThatDifferAbove32BitsStayDistinct) {
  const auto one =
      from_json<jsonrpc::Request>(JsonValue::parse(requestWithId("1")));
  const auto big = from_json<jsonrpc::Request>(
      JsonValue::parse(requestWithId("4294967297")));
  ASSERT_TRUE(holds_alternative<int64_t>(one.id));
  ASSERT_TRUE(holds_alternative<int64_t>(big.id));
  EXPECT_NE(get<int64_t>(one.id), get<int64_t>(big.id));
  EXPECT_NE(to_json(one)["id"].toString(), to_json(big)["id"].toString());
}

TEST(RequestIdRangeTest, IdAboveInt64MaxIsRefused) {
  EXPECT_THROW(from_json<jsonrpc::Request>(
                   JsonValue::parse(requestWithId("9223372036854775808"))),
               JsonException);
  EXPECT_THROW(from_json<jsonrpc::Request>(
                   JsonValue::parse(requestWithId("18446744073709551615"))),
               JsonException);
}

TEST(RequestIdRangeTest, StringIdsAreUnaffected) {
  const auto request = from_json<jsonrpc::Request>(
      JsonValue::parse(requestWithId(R"("4294967297")")));
  ASSERT_TRUE(holds_alternative<std::string>(request.id));
  EXPECT_EQ(get<std::string>(request.id), "4294967297");
}

// --- progress tokens -------------------------------------------------------

TEST(RequestIdRangeTest, ProgressTokenKeepsEveryInt64) {
  for (int64_t token : kIds) {
    const std::string text =
        R"({"progressToken":)" + std::to_string(token) + R"(,"progress":1})";
    const auto notification =
        from_json<ProgressNotification>(JsonValue::parse(text));
    ASSERT_TRUE(holds_alternative<int64_t>(notification.progressToken));
    EXPECT_EQ(get<int64_t>(notification.progressToken), token);
    EXPECT_EQ(to_json(notification)["progressToken"].getInt64(), token);
  }
}

}  // namespace
}  // namespace mcp
