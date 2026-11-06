// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

/**
 * @file test_json_nesting_depth.cc
 * @brief JsonValue::parse refuses documents nested deeper than the limit
 *
 * Serialising, copying and comparing a JsonValue recurse once per level of
 * nesting, so a document nested deep enough exhausts the stack the first time
 * one of them runs. parse() is where every inbound message enters, so that is
 * where excessive nesting is refused.
 */

#include <string>

#include <gtest/gtest.h>

#include "mcp/json/json_bridge.h"

namespace mcp {
namespace {

using json::JsonException;
using json::JsonValue;

const int kLimit = JsonValue::kMaxNestingDepth;

std::string nestedArrays(int depth) {
  return std::string(depth, '[') + std::string(depth, ']');
}

std::string nestedObjects(int depth) {
  std::string text;
  for (int i = 0; i < depth; ++i) {
    text += "{\"a\":";
  }
  text += "1";
  text += std::string(depth, '}');
  return text;
}

TEST(JsonNestingDepthTest, ArraysAtLimitParse) {
  auto value = JsonValue::parse(nestedArrays(kLimit));
  EXPECT_TRUE(value.isArray());
  EXPECT_EQ(value.toString(), nestedArrays(kLimit));
}

TEST(JsonNestingDepthTest, ArraysOverLimitAreRefused) {
  EXPECT_THROW(JsonValue::parse(nestedArrays(kLimit + 1)), JsonException);
}

TEST(JsonNestingDepthTest, ObjectsAtLimitParse) {
  auto value = JsonValue::parse(nestedObjects(kLimit));
  EXPECT_TRUE(value.isObject());
}

TEST(JsonNestingDepthTest, ObjectsOverLimitAreRefused) {
  EXPECT_THROW(JsonValue::parse(nestedObjects(kLimit + 1)), JsonException);
}

// Arrays and objects count together toward the one limit.
TEST(JsonNestingDepthTest, MixedNestingCountsBothKinds) {
  std::string at_limit;
  std::string closing;
  for (int i = 0; i < kLimit; ++i) {
    if (i % 2 == 0) {
      at_limit += "[";
      closing = "]" + closing;
    } else {
      at_limit += "{\"k\":";
      closing = "}" + closing;
    }
  }
  EXPECT_NO_THROW(JsonValue::parse(at_limit + "0" + closing));
  EXPECT_THROW(JsonValue::parse("[" + at_limit + "0" + closing + "]"),
               JsonException);
}

// The reported request: a JSON-RPC message whose argument nests far past
// anything a message needs. It is refused at parse time, so nothing later
// gets to recurse through it.
TEST(JsonNestingDepthTest, DeeplyNestedRequestIsRefused) {
  const std::string request =
      R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"echo","arguments":{"x":)" +
      nestedArrays(120000) + "}}}";
  try {
    JsonValue::parse(request);
    FAIL() << "a 120,000-deep request was accepted";
  } catch (const JsonException& e) {
    EXPECT_NE(std::string(e.what()).find("nesting"), std::string::npos)
        << e.what();
  }
}

// Width is not depth: a large flat document still parses.
TEST(JsonNestingDepthTest, WideShallowDocumentParses) {
  std::string text = "[";
  for (int i = 0; i < 100000; ++i) {
    text += i == 0 ? "[]" : ",[]";
  }
  text += "]";
  auto value = JsonValue::parse(text);
  EXPECT_EQ(value.size(), 100000u);
}

// Depth is measured per branch, not summed over siblings.
TEST(JsonNestingDepthTest, SiblingsAtLimitParse) {
  const std::string branch = nestedArrays(kLimit - 1);
  EXPECT_NO_THROW(JsonValue::parse("[" + branch + "," + branch + "]"));
}

// Ordinary parse errors are still reported as before.
TEST(JsonNestingDepthTest, MalformedInputStillFails) {
  EXPECT_THROW(JsonValue::parse("[[1,2"), JsonException);
  EXPECT_THROW(JsonValue::parse("{\"a\":}"), JsonException);
}

}  // namespace
}  // namespace mcp
