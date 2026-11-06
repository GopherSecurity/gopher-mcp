// Copyright 2025 Gopher Security, Inc.
// SPDX-License-Identifier: Apache-2.0

#include "mcp/json/json_serialization.h"

#include <cmath>
#include <limits>
#include <sstream>

#include "mcp/protocol/extensions.h"

namespace mcp {
namespace json {
namespace impl {

namespace {

// The caching hints a result carries in the 2026-07-28 revision, written
// only when set and read only when well-formed.
void addCacheHints(JsonObjectBuilder& builder, const CacheableResult& result) {
  if (result.ttlMs.has_value()) {
    builder.add("ttlMs", JsonValue(result.ttlMs.value()));
  }
  if (result.cacheScope.has_value()) {
    builder.add("cacheScope", result.cacheScope.value());
  }
}

// `_meta` on a content block or resource contents: a JSON object, kept as
// given so nested values survive. Anything but an object is refused.
void addMeta(JsonObjectBuilder& builder, const optional<JsonValue>& meta) {
  if (!meta.has_value()) {
    return;
  }
  if (!meta->isObject()) {
    throw JsonException("_meta must be a JSON object");
  }
  builder.add("_meta", meta.value());
}

optional<JsonValue> readMeta(const JsonValue& json) {
  if (!json.contains("_meta")) {
    return nullopt;
  }
  if (!json["_meta"].isObject()) {
    throw JsonException("_meta must be a JSON object");
  }
  return mcp::make_optional(json["_meta"]);
}

void readCacheHints(const JsonValue& json, CacheableResult& result) {
  if (json.contains("ttlMs") && json["ttlMs"].isInteger()) {
    result.ttlMs = json["ttlMs"].getInt64();
  }
  if (json.contains("cacheScope") && json["cacheScope"].isString()) {
    result.cacheScope = json["cacheScope"].getString();
  }
}

}  // namespace

// Serialize Error and ErrorData
JsonValue serialize_Error(const Error& error) {
  JsonObjectBuilder builder;
  builder.add("code", error.code).add("message", error.message);

  if (error.data.has_value()) {
    builder.add("data", to_json(error.data.value()));
  }

  return builder.build();
}

JsonValue serialize_ErrorData(const ErrorData& data) {
  JsonValue result;

  mcp::match(
      data, [&result](std::nullptr_t) { result = JsonValue::null(); },
      [&result](bool b) { result = JsonValue(b); },
      [&result](int i) { result = JsonValue(i); },
      [&result](double d) { result = JsonValue(d); },
      [&result](const std::string& s) { result = JsonValue(s); },
      [&result](const std::vector<std::string>& vec) {
        JsonArrayBuilder builder;
        for (const auto& s : vec) {
          builder.add(s);
        }
        result = builder.build();
      },
      [&result](const std::map<std::string, std::string>& map) {
        JsonObjectBuilder builder;
        for (const auto& kv : map) {
          builder.add(kv.first, kv.second);
        }
        result = builder.build();
      },
      [&result](const JsonValue& json) { result = json; });

  return result;
}

// Serialize jsonrpc types
JsonValue serialize_RequestId(const RequestId& id) {
  JsonValue result;

  mcp::match(
      id, [&result](const std::string& s) { result = JsonValue(s); },
      [&result](int64_t i) { result = JsonValue(i); });

  return result;
}

JsonValue serialize_Request(const jsonrpc::Request& request) {
  JsonObjectBuilder builder;
  builder.add("jsonrpc", request.jsonrpc)
      .add("id", to_json(request.id))
      .add("method", request.method);

  if (request.params_json.has_value()) {
    builder.add("params", request.params_json.value());
  } else if (request.params.has_value()) {
    builder.add("params", metadataToJson(request.params.value()));
  }

  return builder.build();
}

JsonValue serialize_Response(const jsonrpc::Response& response) {
  JsonObjectBuilder builder;
  builder.add("jsonrpc", response.jsonrpc).add("id", to_json(response.id));

  if (response.result.has_value()) {
    builder.add("result", to_json(response.result.value()));
  }

  if (response.error.has_value()) {
    builder.add("error", to_json(response.error.value()));
  }

  return builder.build();
}

JsonValue serialize_ResponseResult(const jsonrpc::ResponseResult& result) {
  JsonValue json_result;

  mcp::match(
      result,
      [&json_result](std::nullptr_t) { json_result = JsonValue::null(); },
      [&json_result](bool b) { json_result = JsonValue(b); },
      [&json_result](int i) { json_result = JsonValue(i); },
      [&json_result](double d) { json_result = JsonValue(d); },
      [&json_result](const std::string& s) { json_result = JsonValue(s); },
      [&json_result](const Metadata& m) { json_result = metadataToJson(m); },
      [&json_result](const std::vector<ContentBlock>& blocks) {
        JsonArrayBuilder builder;
        for (const auto& block : blocks) {
          builder.add(to_json(block));
        }
        json_result = builder.build();
      },
      [&json_result](const std::vector<Tool>& tools) {
        JsonArrayBuilder builder;
        for (const auto& tool : tools) {
          builder.add(to_json(tool));
        }
        json_result = builder.build();
      },
      [&json_result](const std::vector<Prompt>& prompts) {
        JsonArrayBuilder builder;
        for (const auto& prompt : prompts) {
          builder.add(to_json(prompt));
        }
        json_result = builder.build();
      },
      [&json_result](const std::vector<Resource>& resources) {
        JsonArrayBuilder builder;
        for (const auto& resource : resources) {
          builder.add(to_json(resource));
        }
        json_result = builder.build();
      },
      [&json_result](const ListResourcesResult& list_result) {
        // ListResourcesResult is a full result object with resources array
        json_result = to_json(list_result);
      },
      [&json_result](const ListToolsResult& list_result) {
        // ListToolsResult is a full result object with tools array
        json_result = to_json(list_result);
      },
      [&json_result](const ListPromptsResult& list_result) {
        // ListPromptsResult is a full result object with a prompts array
        json_result = to_json(list_result);
      },
      [&json_result](const ReadResourceResult& read_result) {
        // ReadResourceResult is a full result object with a contents array
        json_result = to_json(read_result);
      },
      [&json_result](const JsonValue& json_val) {
        // Direct JsonValue passthrough for arbitrary nested JSON responses
        json_result = json_val;
      });

  return json_result;
}

JsonValue serialize_Notification(const jsonrpc::Notification& notification) {
  JsonObjectBuilder builder;
  builder.add("jsonrpc", notification.jsonrpc)
      .add("method", notification.method);

  if (notification.params_json.has_value()) {
    builder.add("params", notification.params_json.value());
  } else if (notification.params.has_value()) {
    builder.add("params", metadataToJson(notification.params.value()));
  }

  return builder.build();
}

// Serialize content types
JsonValue serialize_TextContent(const TextContent& content) {
  JsonObjectBuilder builder;
  builder.add("type", "text").add("text", content.text);

  if (content.annotations.has_value()) {
    builder.add("annotations", to_json(content.annotations.value()));
  }
  addMeta(builder, content._meta);

  return builder.build();
}

JsonValue serialize_ImageContent(const ImageContent& content) {
  JsonObjectBuilder builder;
  builder.add("type", "image")
      .add("mimeType", content.mimeType)
      .add("data", content.data);
  if (content.annotations.has_value()) {
    builder.add("annotations", to_json(content.annotations.value()));
  }
  addMeta(builder, content._meta);
  return builder.build();
}

JsonValue serialize_AudioContent(const AudioContent& content) {
  JsonObjectBuilder builder;
  builder.add("type", "audio")
      .add("mimeType", content.mimeType)
      .add("data", content.data);
  if (content.annotations.has_value()) {
    builder.add("annotations", to_json(content.annotations.value()));
  }
  addMeta(builder, content._meta);
  return builder.build();
}

// The older ContentBlock form of a resource link, written the same way a
// ResourceLink is.
JsonValue serialize_ResourceContent(const ResourceContent& content) {
  return to_json(ResourceLink(content.resource));
}

ResourceContent deserialize_ResourceContent(const JsonValue& json) {
  // The shape this SDK used to write nests the resource; the spec's is flat.
  const JsonValue& linked =
      json.contains("resource") && json["resource"].isObject()
          ? json["resource"]
          : json;
  // A link names what it points at. Without a name it is not one, and is
  // refused rather than read as a link to nothing in particular.
  if (!linked.contains("name") || !linked["name"].isString()) {
    throw JsonException("a resource link needs a name");
  }
  ResourceContent content;
  content.resource = from_json<Resource>(linked);
  return content;
}

// Empty result
JsonValue serialize_EmptyResult(const EmptyResult&) {
  return JsonObjectBuilder().build();
}

EmptyResult deserialize_EmptyResult(const JsonValue&) { return EmptyResult(); }

// Schema serialization. Each form field is written with only the spec's
// keywords for its kind, and read forgivingly: a keyword of the wrong type
// is passed over rather than allowed to cost the form.
namespace {
optional<std::string> stringField(const JsonValue& json, const char* key) {
  if (json.contains(key) && json[key].isString()) {
    return json[key].getString();
  }
  return nullopt;
}
optional<double> numberField(const JsonValue& json, const char* key) {
  if (json.contains(key) && json[key].isNumber()) {
    return json[key].isInteger() ? static_cast<double>(json[key].getInt64())
                                 : json[key].getFloat();
  }
  return nullopt;
}
optional<int> intField(const JsonValue& json, const char* key) {
  if (json.contains(key) && json[key].isInteger()) {
    return static_cast<int>(json[key].getInt64());
  }
  return nullopt;
}
std::vector<std::string> stringsIn(const JsonValue& array) {
  std::vector<std::string> out;
  if (array.isArray()) {
    for (size_t i = 0; i < array.size(); ++i) {
      if (array[i].isString()) {
        out.push_back(array[i].getString());
      }
    }
  }
  return out;
}
/**
 * A number, as an integer when it is a whole one an integer can hold. The
 * range is checked before converting: converting a double outside it, such
 * as 1e100, is undefined.
 */
JsonValue numberJson(double value) {
  // 2^63, exactly representable as a double; the integers that fit are
  // those in [-2^63, 2^63).
  constexpr double kLimit = 9223372036854775808.0;
  if (std::isfinite(value) && value >= -kLimit && value < kLimit &&
      std::trunc(value) == value) {
    return JsonValue(static_cast<int64_t>(value));
  }
  return JsonValue(value);
}
/** {"const","title"} options, as titled choices are written. */
JsonValue titledOptions(const std::vector<std::string>& values,
                        const std::vector<std::string>& titles) {
  JsonValue options = JsonValue::array();
  for (size_t i = 0; i < values.size(); ++i) {
    JsonValue option = JsonValue::object();
    option.set("const", JsonValue(values[i]));
    option.set("title", JsonValue(i < titles.size() ? titles[i] : values[i]));
    options.push_back(option);
  }
  return options;
}
void readTitledOptions(const JsonValue& options,
                       std::vector<std::string>* values,
                       std::vector<std::string>* titles) {
  for (size_t i = 0; i < options.size(); ++i) {
    const auto& option = options[i];
    if (!option.isObject() || !option.contains("const") ||
        !option["const"].isString()) {
      continue;
    }
    values->push_back(option["const"].getString());
    titles->push_back(option.contains("title") && option["title"].isString()
                          ? option["title"].getString()
                          : option["const"].getString());
  }
}
JsonValue stringArray(const std::vector<std::string>& values) {
  JsonValue array = JsonValue::array();
  for (const auto& value : values) {
    array.push_back(JsonValue(value));
  }
  return array;
}
}  // namespace

// What tools, prompts, resources, templates and implementations say about
// themselves for people. Each field is written only when set, and read
// forgivingly: one of the wrong type is passed over rather than allowed to
// cost the list that holds it.
static Annotations readAnnotationsForgivingly(const JsonValue& json);

JsonValue serialize_Icon(const Icon& icon) {
  JsonObjectBuilder builder;
  builder.add("src", icon.src);
  if (icon.mimeType.has_value()) {
    builder.add("mimeType", icon.mimeType.value());
  }
  if (icon.sizes.has_value()) {
    builder.add("sizes", stringArray(icon.sizes.value()));
  }
  if (icon.theme.has_value()) {
    builder.add("theme", icon.theme.value());
  }
  return builder.build();
}

Icon deserialize_Icon(const JsonValue& json) {
  if (!json.isObject() || !json.contains("src") || !json["src"].isString()) {
    throw JsonException("an icon needs a string src");
  }
  Icon icon(json["src"].getString());
  icon.mimeType = stringField(json, "mimeType");
  if (json.contains("sizes") && json["sizes"].isArray()) {
    icon.sizes = stringsIn(json["sizes"]);
  }
  const auto theme = stringField(json, "theme");
  if (theme.has_value() && (*theme == "light" || *theme == "dark")) {
    icon.theme = theme;
  }
  return icon;
}

namespace {
void addIcons(JsonObjectBuilder& builder,
              const optional<std::vector<Icon>>& icons) {
  if (!icons.has_value()) {
    return;
  }
  JsonValue array = JsonValue::array();
  for (const auto& icon : icons.value()) {
    array.push_back(serialize_Icon(icon));
  }
  builder.add("icons", array);
}

/** The icons in json, an icon without a string src passed over. */
optional<std::vector<Icon>> readIcons(const JsonValue& json) {
  if (!json.contains("icons") || !json["icons"].isArray()) {
    return nullopt;
  }
  std::vector<Icon> icons;
  const auto& array = json["icons"];
  for (size_t i = 0; i < array.size(); ++i) {
    const auto& icon = array[i];
    if (icon.isObject() && icon.contains("src") && icon["src"].isString()) {
      icons.push_back(deserialize_Icon(icon));
    }
  }
  return icons;
}

optional<JsonValue> objectField(const JsonValue& json, const char* key) {
  if (json.contains(key) && json[key].isObject()) {
    return json[key];
  }
  return nullopt;
}

/**
 * The fields a resource link shares with a resource, beyond uri and name.
 * description and mimeType keep refusing a value of the wrong type, as
 * they always have.
 */
void addResourceFields(JsonObjectBuilder& builder, const Resource& resource) {
  if (resource.title.has_value()) {
    builder.add("title", resource.title.value());
  }
  if (resource.description.has_value()) {
    builder.add("description", resource.description.value());
  }
  if (resource.mimeType.has_value()) {
    builder.add("mimeType", resource.mimeType.value());
  }
  addIcons(builder, resource.icons);
  if (resource.size.has_value()) {
    builder.add("size", JsonValue(resource.size.value()));
  }
  if (resource.annotations.has_value()) {
    builder.add("annotations", to_json(resource.annotations.value()));
  }
}
void readResourceFields(const JsonValue& json, Resource& resource) {
  resource.title = stringField(json, "title");
  if (json.contains("description")) {
    resource.description = json["description"].getString();
  }
  if (json.contains("mimeType")) {
    resource.mimeType = json["mimeType"].getString();
  }
  resource.icons = readIcons(json);
  if (json.contains("size") && json["size"].isInteger()) {
    resource.size = json["size"].getInt64();
  }
  if (json.contains("annotations") && json["annotations"].isObject()) {
    resource.annotations = readAnnotationsForgivingly(json["annotations"]);
  }
}
}  // namespace

JsonValue serialize_Implementation(const Implementation& implementation) {
  JsonObjectBuilder builder;
  builder.add("name", implementation.name);
  builder.add("version", implementation.version);
  if (implementation.title.has_value()) {
    builder.add("title", implementation.title.value());
  }
  if (implementation.description.has_value()) {
    builder.add("description", implementation.description.value());
  }
  if (implementation.websiteUrl.has_value()) {
    builder.add("websiteUrl", implementation.websiteUrl.value());
  }
  addIcons(builder, implementation.icons);
  addMeta(builder, implementation._meta);
  return builder.build();
}

// A name is what makes it an implementation; a peer that leaves out its
// version, or sends one of the wrong type, is still named.
Implementation deserialize_Implementation(const JsonValue& json) {
  Implementation implementation;
  implementation.name = json.at("name").getString();
  implementation.version = stringField(json, "version").value_or("");
  implementation.title = stringField(json, "title");
  implementation.description = stringField(json, "description");
  implementation.websiteUrl = stringField(json, "websiteUrl");
  implementation.icons = readIcons(json);
  implementation._meta = objectField(json, "_meta");
  return implementation;
}

JsonValue serialize_StringSchema(const StringSchema& schema) {
  JsonValue json = JsonValue::object();
  json.set("type", JsonValue("string"));
  if (schema.title.has_value())
    json.set("title", JsonValue(*schema.title));
  if (schema.description.has_value())
    json.set("description", JsonValue(*schema.description));
  if (schema.minLength.has_value())
    json.set("minLength", JsonValue(*schema.minLength));
  if (schema.maxLength.has_value())
    json.set("maxLength", JsonValue(*schema.maxLength));
  if (schema.format.has_value())
    json.set("format", JsonValue(*schema.format));
  if (schema.defaultValue.has_value())
    json.set("default", JsonValue(*schema.defaultValue));
  return json;
}

StringSchema deserialize_StringSchema(const JsonValue& json) {
  StringSchema schema;
  schema.title = stringField(json, "title");
  schema.description = stringField(json, "description");
  schema.minLength = intField(json, "minLength");
  schema.maxLength = intField(json, "maxLength");
  schema.format = stringField(json, "format");
  schema.defaultValue = stringField(json, "default");
  return schema;
}

JsonValue serialize_NumberSchema(const NumberSchema& schema) {
  JsonValue json = JsonValue::object();
  json.set("type", JsonValue(schema.type == "integer" ? "integer" : "number"));
  if (schema.title.has_value())
    json.set("title", JsonValue(*schema.title));
  if (schema.description.has_value())
    json.set("description", JsonValue(*schema.description));
  if (schema.minimum.has_value())
    json.set("minimum", numberJson(*schema.minimum));
  if (schema.maximum.has_value())
    json.set("maximum", numberJson(*schema.maximum));
  if (schema.defaultValue.has_value())
    json.set("default", numberJson(*schema.defaultValue));
  return json;
}

NumberSchema deserialize_NumberSchema(const JsonValue& json) {
  NumberSchema schema;
  schema.type = stringField(json, "type").value_or("number") == "integer"
                    ? "integer"
                    : "number";
  schema.title = stringField(json, "title");
  schema.description = stringField(json, "description");
  schema.minimum = numberField(json, "minimum");
  schema.maximum = numberField(json, "maximum");
  schema.defaultValue = numberField(json, "default");
  return schema;
}

JsonValue serialize_BooleanSchema(const BooleanSchema& schema) {
  JsonValue json = JsonValue::object();
  json.set("type", JsonValue("boolean"));
  if (schema.title.has_value())
    json.set("title", JsonValue(*schema.title));
  if (schema.description.has_value())
    json.set("description", JsonValue(*schema.description));
  if (schema.defaultValue.has_value())
    json.set("default", JsonValue(*schema.defaultValue));
  return json;
}

BooleanSchema deserialize_BooleanSchema(const JsonValue& json) {
  BooleanSchema schema;
  schema.title = stringField(json, "title");
  schema.description = stringField(json, "description");
  if (json.contains("default") && json["default"].isBoolean()) {
    schema.defaultValue = json["default"].getBool();
  }
  return schema;
}

JsonValue serialize_EnumSchema(const EnumSchema& schema) {
  JsonValue json = JsonValue::object();
  const bool titled = schema.titles.has_value();
  if (schema.multiple) {
    json.set("type", JsonValue("array"));
  } else {
    json.set("type", JsonValue("string"));
  }
  if (schema.title.has_value())
    json.set("title", JsonValue(*schema.title));
  if (schema.description.has_value())
    json.set("description", JsonValue(*schema.description));

  if (schema.multiple) {
    if (schema.minItems.has_value())
      json.set("minItems", JsonValue(*schema.minItems));
    if (schema.maxItems.has_value())
      json.set("maxItems", JsonValue(*schema.maxItems));
    JsonValue items = JsonValue::object();
    if (titled) {
      items.set("anyOf", titledOptions(schema.values, *schema.titles));
    } else {
      items.set("type", JsonValue("string"));
      items.set("enum", stringArray(schema.values));
    }
    json.set("items", items);
    if (schema.defaultValues.has_value())
      json.set("default", stringArray(*schema.defaultValues));
    return json;
  }

  if (titled && !schema.enumNames) {
    json.set("oneOf", titledOptions(schema.values, *schema.titles));
  } else {
    json.set("enum", stringArray(schema.values));
    if (titled) {
      json.set("enumNames", stringArray(*schema.titles));
    }
  }
  if (schema.defaultValue.has_value())
    json.set("default", JsonValue(*schema.defaultValue));
  return json;
}

EnumSchema deserialize_EnumSchema(const JsonValue& json) {
  EnumSchema schema;
  schema.type = "string";
  schema.title = stringField(json, "title");
  schema.description = stringField(json, "description");

  if (stringField(json, "type").value_or("") == "array") {
    schema.multiple = true;
    schema.minItems = intField(json, "minItems");
    schema.maxItems = intField(json, "maxItems");
    const JsonValue items = json.contains("items") && json["items"].isObject()
                                ? json["items"]
                                : JsonValue::object();
    if (items.contains("anyOf") && items["anyOf"].isArray()) {
      std::vector<std::string> titles;
      readTitledOptions(items["anyOf"], &schema.values, &titles);
      schema.titles = titles;
    } else if (items.contains("enum")) {
      schema.values = stringsIn(items["enum"]);
    }
    if (json.contains("default") && json["default"].isArray()) {
      schema.defaultValues = stringsIn(json["default"]);
    }
    return schema;
  }

  if (json.contains("oneOf") && json["oneOf"].isArray()) {
    std::vector<std::string> titles;
    readTitledOptions(json["oneOf"], &schema.values, &titles);
    schema.titles = titles;
  } else if (json.contains("enum")) {
    schema.values = stringsIn(json["enum"]);
    if (json.contains("enumNames") && json["enumNames"].isArray()) {
      schema.titles = stringsIn(json["enumNames"]);
      schema.enumNames = true;
    }
  }
  schema.defaultValue = stringField(json, "default");
  return schema;
}

JsonValue serialize_PrimitiveSchemaDefinition(
    const PrimitiveSchemaDefinition& def) {
  JsonValue result;
  mcp::match(
      def, [&result](const StringSchema& s) { result = to_json(s); },
      [&result](const NumberSchema& n) { result = to_json(n); },
      [&result](const BooleanSchema& b) { result = to_json(b); },
      [&result](const EnumSchema& e) { result = to_json(e); });
  return result;
}

/** Whether a form field is a choice: one of a set, or several. */
static bool isChoiceField(const JsonValue& json) {
  const std::string type = stringField(json, "type").value_or("");
  if (type == "string") {
    return json.contains("enum") || json.contains("oneOf");
  }
  if (type == "array") {
    if (!json.contains("items") || !json["items"].isObject()) {
      return false;
    }
    const auto& items = json["items"];
    return items.contains("enum") || items.contains("anyOf");
  }
  return false;
}

PrimitiveSchemaDefinition deserialize_PrimitiveSchemaDefinition(
    const JsonValue& json) {
  const std::string type = stringField(json, "type").value_or("");
  if (isChoiceField(json)) {
    return from_json<EnumSchema>(json);
  }
  if (type == "number" || type == "integer") {
    return from_json<NumberSchema>(json);
  }
  if (type == "boolean") {
    return from_json<BooleanSchema>(json);
  }
  if (type == "array") {
    throw JsonException(
        "an array form field must hold string choices (items with enum or "
        "anyOf)");
  }
  return from_json<StringSchema>(json);
}

JsonValue serialize_ContentBlock(const ContentBlock& block) {
  JsonValue result;

  mcp::match(
      block, [&result](const TextContent& text) { result = to_json(text); },
      [&result](const ImageContent& image) { result = to_json(image); },
      [&result](const ResourceContent& resource) {
        result = to_json(resource);
      });

  return result;
}

// Serialize Tool
JsonValue serialize_Tool(const Tool& tool) {
  JsonObjectBuilder builder;
  builder.add("name", tool.name);

  if (tool.title.has_value()) {
    builder.add("title", tool.title.value());
  }

  if (tool.description.has_value()) {
    builder.add("description", tool.description.value());
  }

  if (tool.inputSchema.has_value()) {
    // inputSchema is already JsonValue
    builder.add("inputSchema", tool.inputSchema.value());
  } else {
    // Every tool has one, whether or not whoever registered it said so.
    // A tool taking no arguments is an object with no properties, and
    // leaving the key out entirely costs more than the tool that omitted
    // it: a peer validating a tool list rejects the whole list, putting
    // every other tool on the server out of reach.
    JsonObjectBuilder empty_schema;
    empty_schema.add("type", "object");
    builder.add("inputSchema", empty_schema.build());
  }

  if (tool.outputSchema.has_value()) {
    builder.add("outputSchema", tool.outputSchema.value());
  }

  if (tool.annotations.has_value()) {
    builder.add("annotations", to_json(tool.annotations.value()));
  }

  addIcons(builder, tool.icons);

  if (tool._meta.has_value() && tool._meta->isObject()) {
    builder.add("_meta", tool._meta.value());
  }

  return builder.build();
}

// Serialize Prompt
JsonValue serialize_Prompt(const Prompt& prompt) {
  JsonObjectBuilder builder;
  builder.add("name", prompt.name);

  if (prompt.title.has_value()) {
    builder.add("title", prompt.title.value());
  }

  if (prompt.description.has_value()) {
    builder.add("description", prompt.description.value());
  }

  if (prompt.arguments.has_value()) {
    JsonArrayBuilder args;
    for (const auto& arg : prompt.arguments.value()) {
      JsonObjectBuilder argBuilder;
      argBuilder.add("name", arg.name);
      if (arg.title.has_value()) {
        argBuilder.add("title", arg.title.value());
      }
      if (arg.description.has_value()) {
        argBuilder.add("description", arg.description.value());
      }
      argBuilder.add("required", arg.required);
      args.add(argBuilder.build());
    }
    builder.add("arguments", args.build());
  }

  addIcons(builder, prompt.icons);
  addMeta(builder, prompt._meta);

  return builder.build();
}

// Serialize Resource
JsonValue serialize_Resource(const Resource& resource) {
  JsonObjectBuilder builder;
  builder.add("uri", resource.uri);
  builder.add("name", resource.name);
  addResourceFields(builder, resource);
  addMeta(builder, resource._meta);
  return builder.build();
}

// Serialize Metadata
JsonValue serialize_Metadata(const Metadata& metadata) {
  return metadataToJson(metadata);
}

// Deserialize Error and ErrorData
Error deserialize_Error(const JsonValue& json) {
  Error error;
  error.code = json.at("code").getInt();
  error.message = json.at("message").getString();

  if (json.contains("data")) {
    error.data = from_json<ErrorData>(json["data"]);
  }

  return error;
}

ErrorData deserialize_ErrorData(const JsonValue& json) {
  // Each simple alternative is used only when it holds the value exactly;
  // anything else is kept as the JSON it arrived as.
  if (json.isNull()) {
    return ErrorData(nullptr);
  }
  if (json.isBoolean()) {
    return ErrorData(json.getBool());
  }
  if (json.isInteger()) {
    const int64_t value = json.getInt64();
    if (value >= std::numeric_limits<int>::min() &&
        value <= std::numeric_limits<int>::max()) {
      return ErrorData(static_cast<int>(value));
    }
    return ErrorData(json);
  }
  if (json.isFloat()) {
    return ErrorData(json.getFloat());
  }
  if (json.isString()) {
    return ErrorData(json.getString());
  }
  if (json.isArray()) {
    std::vector<std::string> vec;
    for (size_t i = 0; i < json.size(); ++i) {
      if (!json[i].isString()) {
        return ErrorData(json);
      }
      vec.push_back(json[i].getString());
    }
    return ErrorData(vec);
  }
  if (json.isObject()) {
    std::map<std::string, std::string> map;
    for (const auto& key : json.keys()) {
      if (!json[key].isString()) {
        return ErrorData(json);
      }
      map[key] = json[key].getString();
    }
    return ErrorData(map);
  }
  return ErrorData(json);
}

// Deserialize jsonrpc types
RequestId deserialize_RequestId(const JsonValue& json) {
  if (json.isString()) {
    return RequestId(json.getString());
  } else if (json.isInteger()) {
    // All 64 bits: the reply must carry the id unchanged. getInt64 refuses
    // an integer beyond int64 rather than wrapping it.
    return RequestId(json.getInt64());
  }
  throw JsonException("Invalid RequestId type");
}

jsonrpc::Request deserialize_Request(const JsonValue& json) {
  jsonrpc::Request request;
  request.jsonrpc = json.at("jsonrpc").getString();
  request.id = from_json<RequestId>(json.at("id"));
  request.method = json.at("method").getString();

  if (json.contains("params")) {
    request.params_json = json["params"];
    request.params = jsonToMetadata(json["params"]);
  }

  return request;
}

jsonrpc::Response deserialize_Response(const JsonValue& json) {
  jsonrpc::Response response;
  response.jsonrpc = json.at("jsonrpc").getString();
  response.id = from_json<RequestId>(json.at("id"));

  if (json.contains("result")) {
    response.result = from_json<jsonrpc::ResponseResult>(json["result"]);
  }

  if (json.contains("error")) {
    response.error = from_json<Error>(json["error"]);
  }

  return response;
}

namespace {

// Whether a content block can be held as a ContentBlock without losing any
// of it. An embedded resource, audio and anything newer cannot, and a
// result carrying one is kept as the JSON it came as instead.
bool fitsContentBlock(const JsonValue& json) {
  if (!json.isObject() || !json.contains("type") || !json["type"].isString()) {
    return false;
  }
  const std::string type = json["type"].getString();
  if (type == "text" || type == "image") {
    return true;
  }
  if (type == "resource_link") {
    // The older ContentBlock holds a link as a Resource, which has no room
    // for a title, a size or annotations. A link carrying any of them is
    // kept as JSON so they are not dropped.
    return json.contains("name") && json["name"].isString() &&
           !json.contains("title") && !json.contains("size") &&
           !json.contains("annotations") && !json.contains("_meta");
  }
  // A link in the shape this SDK used to write.
  return type == "resource" && json.contains("resource") &&
         json["resource"].isObject() && json["resource"].contains("name");
}

}  // namespace

jsonrpc::ResponseResult deserialize_ResponseResult(const JsonValue& json) {
  if (json.isNull()) {
    return jsonrpc::ResponseResult(nullptr);
  } else if (json.isBoolean()) {
    return jsonrpc::ResponseResult(json.getBool());
  } else if (json.isInteger()) {
    return jsonrpc::ResponseResult(json.getInt());
  } else if (json.isFloat()) {
    return jsonrpc::ResponseResult(json.getFloat());
  } else if (json.isString()) {
    return jsonrpc::ResponseResult(json.getString());
  } else if (json.isObject()) {
    // Check if it's a specific type based on fields present
    if (fitsContentBlock(json)) {
      // It's a single ContentBlock
      std::vector<ContentBlock> blocks;
      blocks.push_back(from_json<ContentBlock>(json));
      return jsonrpc::ResponseResult(blocks);
    }
    // Check if it's a ListResourcesResult - has "resources" array field
    if (json.contains("resources") && json["resources"].isArray()) {
      return jsonrpc::ResponseResult(from_json<ListResourcesResult>(json));
    }
    // Check if it's a ListToolsResult (has "tools" array)
    if (json.contains("tools") && json["tools"].isArray()) {
      return jsonrpc::ResponseResult(from_json<ListToolsResult>(json));
    }
    // A ListPromptsResult has a "prompts" array
    if (json.contains("prompts") && json["prompts"].isArray()) {
      return jsonrpc::ResponseResult(from_json<ListPromptsResult>(json));
    }
    // Check if it's a ReadResourceResult - has a "contents" array field.
    // Note: CallToolResult uses "content" (singular); ReadResourceResult uses
    // "contents" (plural), so the two do not collide here.
    if (json.contains("contents") && json["contents"].isArray()) {
      return jsonrpc::ResponseResult(from_json<ReadResourceResult>(json));
    }
    // Any other object is kept as it came. Flattening it into Metadata
    // would stringify every nested value, and a result like initialize is
    // nested all the way down.
    return jsonrpc::ResponseResult(json);
  } else if (json.isArray() && json.size() > 0) {
    // Determine array type by examining first element
    const auto& first = json[0];

    if (first.isObject()) {
      if (first.contains("type")) {
        bool all_fit = true;
        size_t size = json.size();
        for (size_t i = 0; i < size && all_fit; ++i) {
          all_fit = fitsContentBlock(json[i]);
        }
        if (all_fit) {
          // Array of ContentBlocks
          std::vector<ContentBlock> blocks;
          for (size_t i = 0; i < size; ++i) {
            blocks.push_back(from_json<ContentBlock>(json[i]));
          }
          return jsonrpc::ResponseResult(blocks);
        }
      } else if (first.contains("name") && !first.contains("uri")) {
        // Both Tools and Prompts have "name" but not "uri"
        // Distinguish by checking for type-specific optional fields:
        // - Tool has "inputSchema" field
        // - Prompt has "arguments" field
        // If neither is present, check all elements for the distinguishing
        // field
        bool has_input_schema = false;
        bool has_arguments = false;
        size_t size = json.size();
        for (size_t i = 0; i < size; ++i) {
          if (json[i].contains("inputSchema")) {
            has_input_schema = true;
            break;
          }
          if (json[i].contains("arguments")) {
            has_arguments = true;
            break;
          }
        }

        if (has_input_schema || (!has_arguments && !has_input_schema)) {
          // Array of Tools - default to Tool if no distinguishing field found
          // since most tools have inputSchema in practice
          std::vector<Tool> tools;
          for (size_t i = 0; i < size; ++i) {
            tools.push_back(from_json<Tool>(json[i]));
          }
          return jsonrpc::ResponseResult(tools);
        } else {
          // Array of Prompts - has "arguments" field
          std::vector<Prompt> prompts;
          for (size_t i = 0; i < size; ++i) {
            prompts.push_back(from_json<Prompt>(json[i]));
          }
          return jsonrpc::ResponseResult(prompts);
        }
      } else if (first.contains("uri")) {
        // Array of Resources
        std::vector<Resource> resources;
        size_t size = json.size();
        for (size_t i = 0; i < size; ++i) {
          resources.push_back(from_json<Resource>(json[i]));
        }
        return jsonrpc::ResponseResult(resources);
      }
    }

    // Any other array is kept as it came, for the same reason.
    return jsonrpc::ResponseResult(json);
  } else if (json.isArray()) {
    // Empty, so there is nothing to tell its type by; still an array.
    return jsonrpc::ResponseResult(json);
  }

  // Default to null
  return jsonrpc::ResponseResult(nullptr);
}

jsonrpc::Notification deserialize_Notification(const JsonValue& json) {
  jsonrpc::Notification notification;
  notification.jsonrpc = json.at("jsonrpc").getString();
  notification.method = json.at("method").getString();

  if (json.contains("params")) {
    notification.params_json = json["params"];
    notification.params = jsonToMetadata(json["params"]);
  }

  return notification;
}

// Deserialize content types
ContentBlock deserialize_ContentBlock(const JsonValue& json) {
  std::string type = json.at("type").getString();

  if (type == "text") {
    return ContentBlock(from_json<TextContent>(json));
  } else if (type == "image") {
    return ContentBlock(from_json<ImageContent>(json));
  } else if (type == "resource_link") {
    return ContentBlock(from_json<ResourceContent>(json));
  } else if (type == "resource" && json.contains("resource") &&
             json["resource"].isObject() && json["resource"].contains("name")) {
    // A link in the shape this SDK used to write. An embedded resource
    // carries contents, which have no name, and does not fit here.
    return ContentBlock(from_json<ResourceContent>(json));
  }

  throw JsonException("Unknown content block type: " + type);
}

// Deserialize Tool
Tool deserialize_Tool(const JsonValue& json) {
  Tool tool;
  tool.name = json.at("name").getString();

  if (json.contains("description")) {
    tool.description = json["description"].getString();
  }

  if (json.contains("inputSchema")) {
    // ToolInputSchema is JsonValue
    tool.inputSchema = json["inputSchema"];
  }

  // Kept as given. What a schema says is checked where the result is, not
  // here, where one malformed schema would make the whole list unreadable.
  if (json.contains("outputSchema") && json["outputSchema"].isObject()) {
    tool.outputSchema = json["outputSchema"];
  }

  // The same for what a tool says about itself: a field of the wrong type
  // is passed over, not allowed to cost the list every other tool.
  if (json.contains("title") && json["title"].isString()) {
    tool.title = json["title"].getString();
  }
  if (json.contains("annotations") && json["annotations"].isObject()) {
    tool.annotations = from_json<ToolAnnotations>(json["annotations"]);
  }
  tool.icons = readIcons(json);
  if (json.contains("_meta") && json["_meta"].isObject()) {
    tool._meta = json["_meta"];
  }

  return tool;
}

// Deserialize Resource
Resource deserialize_Resource(const JsonValue& json) {
  Resource resource;
  resource.uri = json.at("uri").getString();

  if (json.contains("name")) {
    resource.name = json["name"].getString();
  }

  readResourceFields(json, resource);
  resource._meta = objectField(json, "_meta");

  return resource;
}

// Deserialize Metadata
Metadata deserialize_Metadata(const JsonValue& json) {
  return jsonToMetadata(json);
}

// Deserialize Prompt
Prompt deserialize_Prompt(const JsonValue& json) {
  Prompt prompt;
  prompt.name = json.at("name").getString();

  prompt.title = stringField(json, "title");

  if (json.contains("description")) {
    prompt.description = json["description"].getString();
  }

  if (json.contains("arguments")) {
    std::vector<PromptArgument> args;
    const auto& argsArray = json["arguments"];
    size_t size = argsArray.size();
    for (size_t i = 0; i < size; ++i) {
      PromptArgument arg;
      arg.name = argsArray[i].at("name").getString();
      arg.title = stringField(argsArray[i], "title");
      if (argsArray[i].contains("description")) {
        arg.description = argsArray[i]["description"].getString();
      }
      if (argsArray[i].contains("required")) {
        arg.required = argsArray[i]["required"].getBool();
      }
      args.push_back(arg);
    }
    prompt.arguments = args;
  }

  prompt.icons = readIcons(json);
  prompt._meta = objectField(json, "_meta");

  return prompt;
}

// Deserialize Extended Content Types
TextContent deserialize_TextContent(const JsonValue& json) {
  TextContent content;
  content.text = json.at("text").getString();
  // Add annotations if present
  if (json.contains("annotations")) {
    content.annotations = from_json<Annotations>(json["annotations"]);
  }
  content._meta = readMeta(json);
  return content;
}

ImageContent deserialize_ImageContent(const JsonValue& json) {
  ImageContent content;
  content.data = json.at("data").getString();
  content.mimeType = json.at("mimeType").getString();
  if (json.contains("annotations") && json["annotations"].isObject()) {
    content.annotations = from_json<Annotations>(json["annotations"]);
  }
  content._meta = readMeta(json);
  return content;
}

AudioContent deserialize_AudioContent(const JsonValue& json) {
  AudioContent content;
  content.data = json.at("data").getString();
  content.mimeType = json.at("mimeType").getString();
  if (json.contains("annotations") && json["annotations"].isObject()) {
    content.annotations = from_json<Annotations>(json["annotations"]);
  }
  content._meta = readMeta(json);
  return content;
}

JsonValue serialize_ResourceLink(const ResourceLink& link) {
  JsonObjectBuilder builder;
  builder.add("type", "resource_link")
      .add("uri", link.uri)
      .add("name", link.name);
  addResourceFields(builder, link);
  addMeta(builder, link._meta);
  return builder.build();
}

ResourceLink deserialize_ResourceLink(const JsonValue& json) {
  ResourceLink link;
  link.uri = json.at("uri").getString();
  link.name = json.at("name").getString();
  readResourceFields(json, link);
  link._meta = readMeta(json);

  return link;
}

JsonValue serialize_EmbeddedResource(const EmbeddedResource& embedded) {
  JsonValue contents;
  bool has_uri = false;
  mcp::match(
      embedded.resource,
      [&contents, &has_uri](const TextResourceContents& text) {
        has_uri = text.uri.has_value();
        contents = to_json(text);
      },
      [&contents, &has_uri](const BlobResourceContents& blob) {
        has_uri = blob.uri.has_value();
        contents = to_json(blob);
      });
  // The spec requires the contents to say which resource they are. Refused
  // here rather than written without one, which a peer would reject.
  if (!has_uri) {
    throw JsonException("an embedded resource needs a uri");
  }

  JsonObjectBuilder builder;
  builder.add("type", "resource").add("resource", contents);
  if (embedded.annotations.has_value()) {
    builder.add("annotations", to_json(embedded.annotations.value()));
  }
  addMeta(builder, embedded._meta);
  return builder.build();
}

EmbeddedResource deserialize_EmbeddedResource(const JsonValue& json) {
  // Held to the spec: a uri, and exactly one of text or blob. Contents with
  // both would otherwise be read as whichever came first, silently.
  const auto& contents = json.at("resource");
  if (!contents.isObject()) {
    throw JsonException("an embedded resource's contents must be an object");
  }
  if (!contents.contains("uri") || !contents["uri"].isString()) {
    throw JsonException("an embedded resource needs a uri");
  }
  const bool has_text = contents.contains("text");
  const bool has_blob = contents.contains("blob");
  if (has_text == has_blob) {
    throw JsonException(
        "an embedded resource needs exactly one of text or blob");
  }

  EmbeddedResource embedded;
  if (has_text) {
    embedded.resource = from_json<TextResourceContents>(contents);
  } else {
    embedded.resource = from_json<BlobResourceContents>(contents);
  }

  if (json.contains("annotations") && json["annotations"].isObject()) {
    embedded.annotations = from_json<Annotations>(json["annotations"]);
  }
  embedded._meta = readMeta(json);

  return embedded;
}

namespace {

// Whether a "type": "resource" block carries a resource's contents, which
// is what the spec means by it, rather than a link in the shape this SDK
// used to write, which nests a named resource instead.
bool carriesContents(const JsonValue& json) {
  if (!json.contains("resource") || !json["resource"].isObject()) {
    return false;
  }
  const auto& resource = json["resource"];
  return resource.contains("text") || resource.contains("blob");
}

// Whether a "type": "resource" block is a link in the shape this SDK used to
// write: a named resource, flat or nested under "resource", with no contents.
bool isOldStyleLink(const JsonValue& json) {
  if (carriesContents(json)) {
    return false;
  }
  const JsonValue& linked =
      json.contains("resource") && json["resource"].isObject()
          ? json["resource"]
          : json;
  return linked.contains("uri") && linked["uri"].isString() &&
         linked.contains("name") && linked["name"].isString();
}

}  // namespace

ExtendedContentBlock deserialize_ExtendedContentBlock(const JsonValue& json) {
  std::string type = json.at("type").getString();

  if (type == "text") {
    return ExtendedContentBlock(from_json<TextContent>(json));
  } else if (type == "image") {
    return ExtendedContentBlock(from_json<ImageContent>(json));
  } else if (type == "audio") {
    return ExtendedContentBlock(from_json<AudioContent>(json));
  } else if (type == "resource_link") {
    return ExtendedContentBlock(from_json<ResourceLink>(json));
  } else if (type == "resource") {
    if (isOldStyleLink(json)) {
      return ExtendedContentBlock(
          ResourceLink(from_json<ResourceContent>(json).resource));
    }
    // Everything else is read as the spec's embedded resource, which
    // refuses contents that are missing a uri or a text or blob.
    return ExtendedContentBlock(from_json<EmbeddedResource>(json));
  }

  throw JsonException("Unknown extended content block type: " + type);
}

// ===== Extended Content Block Serialization =====

JsonValue serialize_ExtendedContentBlock(const ExtendedContentBlock& block) {
  JsonValue result;

  mcp::match(
      block, [&result](const TextContent& text) { result = to_json(text); },
      [&result](const ImageContent& image) { result = to_json(image); },
      [&result](const AudioContent& audio) { result = to_json(audio); },
      [&result](const ResourceLink& link) { result = to_json(link); },
      [&result](const EmbeddedResource& embedded) {
        result = to_json(embedded);
      });

  return result;
}

// ===== Request Types Serialization =====

// Initialize and session requests
JsonValue serialize_InitializeRequest(const InitializeRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  builder.add("protocolVersion", request.protocolVersion)
      .add("capabilities", to_json(request.capabilities));
  if (request.clientInfo.has_value()) {
    builder.add("clientInfo", to_json(request.clientInfo.value()));
  }
  return builder.build();
}

JsonValue serialize_PingRequest(const PingRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  return builder.build();
}

JsonValue serialize_CompleteRequest(const CompleteRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  if (mcp::holds_alternative<PromptReference>(request.ref)) {
    builder.add("ref", to_json(mcp::get<PromptReference>(request.ref)));
  } else {
    builder.add("ref",
                to_json(mcp::get<ResourceTemplateReference>(request.ref)));
  }
  JsonObjectBuilder argument;
  argument.add("name", request.argument.name)
      .add("value", request.argument.value);
  builder.add("argument", argument.build());
  if (request.context.has_value()) {
    JsonObjectBuilder context;
    if (request.context->arguments.has_value()) {
      JsonObjectBuilder arguments;
      for (const auto& chosen : request.context->arguments.value()) {
        arguments.add(chosen.first, chosen.second);
      }
      context.add("arguments", arguments.build());
    }
    builder.add("context", context.build());
  }
  addMeta(builder, request._meta);
  return builder.build();
}

JsonValue serialize_SetLevelRequest(const SetLevelRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  builder.add("level", enums::LoggingLevel::to_string(request.level));
  return builder.build();
}

// Tool requests
JsonValue serialize_CallToolRequest(const CallToolRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  builder.add("name", request.name);

  if (request.arguments.has_value()) {
    builder.add("arguments", to_json(request.arguments.value()));
  }

  return builder.build();
}

JsonValue serialize_ListToolsRequest(const ListToolsRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  if (request.cursor.has_value()) {
    builder.add("cursor", request.cursor.value());
  }
  return builder.build();
}

// Prompt requests
JsonValue serialize_PromptMessage(const PromptMessage& message) {
  JsonObjectBuilder builder;
  builder.add("role", enums::Role::to_string(message.role));

  // Handle variant content
  mcp::match(
      message.content,
      [&builder](const TextContent& text) {
        builder.add("content", to_json(text));
      },
      [&builder](const ImageContent& image) {
        builder.add("content", to_json(image));
      },
      [&builder](const AudioContent& audio) {
        builder.add("content", to_json(audio));
      },
      [&builder](const EmbeddedResource& embedded) {
        builder.add("content", to_json(embedded));
      },
      [&builder](const ResourceLink& link) {
        builder.add("content", to_json(link));
      });

  return builder.build();
}

JsonValue serialize_GetPromptRequest(const GetPromptRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  builder.add("name", request.name);

  if (request.arguments.has_value()) {
    builder.add("arguments", to_json(request.arguments.value()));
  }

  return builder.build();
}

JsonValue serialize_ListPromptsRequest(const ListPromptsRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  if (request.cursor.has_value()) {
    builder.add("cursor", request.cursor.value());
  }
  return builder.build();
}

// Resource requests
JsonValue serialize_ResourceTemplate(const ResourceTemplate& resourceTemplate) {
  JsonObjectBuilder builder;
  builder.add("uriTemplate", resourceTemplate.uriTemplate)
      .add("name", resourceTemplate.name);

  if (resourceTemplate.description.has_value()) {
    builder.add("description", resourceTemplate.description.value());
  }

  if (resourceTemplate.title.has_value()) {
    builder.add("title", resourceTemplate.title.value());
  }

  if (resourceTemplate.mimeType.has_value()) {
    builder.add("mimeType", resourceTemplate.mimeType.value());
  }

  addIcons(builder, resourceTemplate.icons);

  if (resourceTemplate.annotations.has_value()) {
    builder.add("annotations", to_json(resourceTemplate.annotations.value()));
  }

  if (resourceTemplate._meta.has_value() &&
      resourceTemplate._meta->isObject()) {
    builder.add("_meta", resourceTemplate._meta.value());
  }

  return builder.build();
}

JsonValue serialize_ReadResourceRequest(const ReadResourceRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  builder.add("uri", request.uri);
  return builder.build();
}

JsonValue serialize_ListResourcesRequest(const ListResourcesRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  if (request.cursor.has_value()) {
    builder.add("cursor", request.cursor.value());
  }
  return builder.build();
}

JsonValue serialize_ListResourceTemplatesRequest(
    const ListResourceTemplatesRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  if (request.cursor.has_value()) {
    builder.add("cursor", request.cursor.value());
  }
  return builder.build();
}

JsonValue serialize_SubscribeRequest(const SubscribeRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  builder.add("uri", request.uri);
  return builder.build();
}

JsonValue serialize_UnsubscribeRequest(const UnsubscribeRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  builder.add("uri", request.uri);
  return builder.build();
}

// Root requests
JsonValue serialize_Root(const Root& root) {
  JsonObjectBuilder builder;
  builder.add("uri", root.uri);

  if (root.name.has_value()) {
    builder.add("name", root.name.value());
  }

  return builder.build();
}

JsonValue serialize_ListRootsRequest(const ListRootsRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  return builder.build();
}

// Message requests
JsonValue serialize_CreateMessageRequest(const CreateMessageRequest& request) {
  JsonObjectBuilder builder;

  // Add base class ID if present
  if ((mcp::holds_alternative<std::string>(request.id) &&
       !mcp::get<std::string>(request.id).empty()) ||
      mcp::holds_alternative<int64_t>(request.id)) {
    builder.add("id", to_json(request.id));
  }

  // Serialize messages array
  JsonArrayBuilder messages;
  for (const auto& msg : request.messages) {
    messages.add(to_json(msg));
  }
  builder.add("messages", messages.build());

  if (request.modelPreferences.has_value()) {
    builder.add("modelPreferences", to_json(request.modelPreferences.value()));
  }

  if (request.systemPrompt.has_value()) {
    builder.add("systemPrompt", request.systemPrompt.value());
  }

  if (request.includeContext.has_value()) {
    builder.add("includeContext", to_json(request.includeContext.value()));
  }

  if (request.temperature.has_value()) {
    builder.add("temperature", request.temperature.value());
  }

  if (request.maxTokens.has_value()) {
    builder.add("maxTokens", request.maxTokens.value());
  }

  if (request.stopSequences.has_value()) {
    JsonArrayBuilder stops;
    for (const auto& seq : request.stopSequences.value()) {
      stops.add(seq);
    }
    builder.add("stopSequences", stops.build());
  }

  if (request.metadata.has_value()) {
    builder.add("metadata", to_json(request.metadata.value()));
  }

  return builder.build();
}

// An elicitation's params, as they travel in either revision:
//   {"mode"?: "form", "message": "...",
//    "requestedSchema": {"type": "object", "properties": {...},
//                        "required"?: [...]}}
JsonValue serialize_ElicitRequest(const ElicitRequest& request) {
  JsonObjectBuilder builder;

  // A URL sends the user somewhere instead of showing a form, so it carries
  // a url in place of the form's fields.
  if (request.mode.has_value() && request.mode.value() == "url") {
    if (!request.url.has_value()) {
      throw JsonException("a URL-mode elicitation needs a url");
    }
    builder.add("mode", "url");
    builder.add("message", request.message);
    builder.add("url", request.url.value());
    if (request.elicitationId.has_value()) {
      builder.add("elicitationId", request.elicitationId.value());
    }
    return builder.build();
  }
  if (request.mode.has_value()) {
    if (request.mode.value() != "form") {
      throw JsonException("unsupported elicitation mode: " +
                          request.mode.value());
    }
    builder.add("mode", request.mode.value());
  }
  builder.add("message", request.message);

  JsonObjectBuilder properties;
  for (const auto& field : request.requestedSchema.properties) {
    properties.add(field.first, to_json(field.second));
  }
  JsonObjectBuilder schema;
  schema.add("type", "object").add("properties", properties.build());
  if (request.requestedSchema.required.has_value()) {
    JsonArrayBuilder required;
    for (const auto& name : request.requestedSchema.required.value()) {
      required.add(name);
    }
    schema.add("required", required.build());
  }
  builder.add("requestedSchema", schema.build());

  return builder.build();
}

// ===== Response/Result Types Serialization =====

// Initialize and session results
JsonValue serialize_InitializeResult(const InitializeResult& result) {
  JsonObjectBuilder builder;
  builder.add("protocolVersion", result.protocolVersion)
      .add("capabilities", to_json(result.capabilities));

  if (result.serverInfo.has_value()) {
    builder.add("serverInfo", to_json(result.serverInfo.value()));
  }

  if (result.instructions.has_value()) {
    builder.add("instructions", result.instructions.value());
  }

  return builder.build();
}

JsonValue serialize_CompleteResult(const CompleteResult& result) {
  JsonObjectBuilder builder;
  JsonObjectBuilder completionBuilder;

  JsonArrayBuilder values;
  for (const auto& val : result.completion.values) {
    values.add(val);
  }
  completionBuilder.add("values", values.build());

  if (result.completion.total.has_value()) {
    completionBuilder.add("total", numberJson(result.completion.total.value()));
  }

  completionBuilder.add("hasMore", result.completion.hasMore);
  builder.add("completion", completionBuilder.build());

  return builder.build();
}

// Tool results
JsonValue serialize_CallToolResult(const CallToolResult& result) {
  JsonObjectBuilder builder;

  JsonArrayBuilder content;
  for (const auto& block : result.content) {
    content.add(to_json(block));
  }
  builder.add("content", content.build());

  if (result.isError) {
    builder.add("isError", result.isError);
  }

  // Any JSON value, as 2026-07-28 allows. Which revisions may be sent what
  // is the server's to decide before it gets here.
  if (result.structuredContent.has_value()) {
    builder.add("structuredContent", result.structuredContent.value());
  }

  return builder.build();
}

JsonValue serialize_ListToolsResult(const ListToolsResult& result) {
  JsonObjectBuilder builder;

  JsonArrayBuilder tools;
  for (const auto& tool : result.tools) {
    tools.add(to_json(tool));
  }
  builder.add("tools", tools.build());

  if (result.nextCursor.has_value()) {
    builder.add("nextCursor", result.nextCursor.value());
  }

  addCacheHints(builder, result);

  return builder.build();
}

// Prompt results
JsonValue serialize_GetPromptResult(const GetPromptResult& result) {
  JsonObjectBuilder builder;

  if (result.description.has_value()) {
    builder.add("description", result.description.value());
  }

  JsonArrayBuilder messages;
  for (const auto& msg : result.messages) {
    messages.add(to_json(msg));
  }
  builder.add("messages", messages.build());

  return builder.build();
}

JsonValue serialize_ListPromptsResult(const ListPromptsResult& result) {
  JsonObjectBuilder builder;

  JsonArrayBuilder prompts;
  for (const auto& prompt : result.prompts) {
    prompts.add(to_json(prompt));
  }
  builder.add("prompts", prompts.build());

  if (result.nextCursor.has_value()) {
    builder.add("nextCursor", result.nextCursor.value());
  }

  addCacheHints(builder, result);

  return builder.build();
}

// Resource results
JsonValue serialize_ReadResourceResult(const ReadResourceResult& result) {
  JsonObjectBuilder builder;

  JsonArrayBuilder contents;
  for (const auto& content : result.contents) {
    mcp::match(
        content,
        [&contents](const TextResourceContents& text) {
          contents.add(to_json(text));
        },
        [&contents](const BlobResourceContents& blob) {
          contents.add(to_json(blob));
        });
  }
  builder.add("contents", contents.build());

  addCacheHints(builder, result);

  return builder.build();
}

JsonValue serialize_ListResourcesResult(const ListResourcesResult& result) {
  JsonObjectBuilder builder;

  JsonArrayBuilder resources;
  for (const auto& resource : result.resources) {
    resources.add(to_json(resource));
  }
  builder.add("resources", resources.build());

  if (result.nextCursor.has_value()) {
    builder.add("nextCursor", result.nextCursor.value());
  }

  addCacheHints(builder, result);

  return builder.build();
}

JsonValue serialize_ListResourceTemplatesResult(
    const ListResourceTemplatesResult& result) {
  JsonObjectBuilder builder;

  JsonArrayBuilder templates;
  for (const auto& tmpl : result.resourceTemplates) {
    templates.add(to_json(tmpl));
  }
  builder.add("resourceTemplates", templates.build());

  if (result.nextCursor.has_value()) {
    builder.add("nextCursor", result.nextCursor.value());
  }

  addCacheHints(builder, result);

  return builder.build();
}

// Root results
JsonValue serialize_ListRootsResult(const ListRootsResult& result) {
  JsonObjectBuilder builder;

  JsonArrayBuilder roots;
  for (const auto& root : result.roots) {
    roots.add(to_json(root));
  }
  builder.add("roots", roots.build());

  return builder.build();
}

// Message results
JsonValue serialize_CreateMessageResult(const CreateMessageResult& result) {
  JsonObjectBuilder builder;
  builder.add("role", enums::Role::to_string(result.role));

  // Serialize content
  mcp::match(
      result.content,
      [&builder](const TextContent& text) {
        builder.add("content", to_json(text));
      },
      [&builder](const ImageContent& image) {
        builder.add("content", to_json(image));
      },
      [&builder](const AudioContent& audio) {
        builder.add("content", to_json(audio));
      });

  builder.add("model", result.model);

  if (result.stopReason.has_value()) {
    builder.add("stopReason", result.stopReason.value());
  }

  return builder.build();
}

JsonValue serialize_ElicitResult(const ElicitResult& result) {
  JsonObjectBuilder builder;

  switch (result.action) {
    case ElicitAction::Accept:
      builder.add("action", "accept");
      break;
    case ElicitAction::Decline:
      builder.add("action", "decline");
      break;
    case ElicitAction::Cancel:
      builder.add("action", "cancel");
      break;
  }

  // What the user entered goes back only with an accept.
  if (result.action == ElicitAction::Accept && result.content.has_value()) {
    JsonObjectBuilder content;
    for (const auto& field : result.content.value()) {
      mcp::match(
          field.second,
          [&](const std::string& s) { content.add(field.first, s); },
          [&](int64_t i) { content.add(field.first, JsonValue(i)); },
          [&](double d) { content.add(field.first, d); },
          [&](bool b) { content.add(field.first, b); },
          [&](const std::vector<std::string>& list) {
            JsonArrayBuilder values;
            for (const auto& value : list) {
              values.add(value);
            }
            content.add(field.first, values.build());
          });
    }
    builder.add("content", content.build());
  }

  return builder.build();
}

// ===== Notification Types Serialization =====

JsonValue serialize_CancelledNotification(
    const CancelledNotification& notification) {
  JsonObjectBuilder builder;
  builder.add("requestId", to_json(notification.requestId));

  if (notification.reason.has_value()) {
    builder.add("reason", notification.reason.value());
  }

  return builder.build();
}

JsonValue serialize_ProgressNotification(
    const ProgressNotification& notification) {
  JsonObjectBuilder builder;
  // ProgressToken is the same type as RequestId
  builder
      .add("progressToken",
           to_json(static_cast<RequestId>(notification.progressToken)))
      .add("progress", numberJson(notification.progress));

  if (notification.total.has_value()) {
    builder.add("total", numberJson(notification.total.value()));
  }

  if (notification.message.has_value()) {
    builder.add("message", notification.message.value());
  }

  return builder.build();
}

JsonValue serialize_InitializedNotification(
    const InitializedNotification& notification) {
  (void)notification;  // Empty params
  return JsonObjectBuilder().build();
}

JsonValue serialize_RootsListChangedNotification(
    const RootsListChangedNotification& notification) {
  (void)notification;  // Empty params
  return JsonObjectBuilder().build();
}

JsonValue serialize_LoggingMessageNotification(
    const LoggingMessageNotification& notification) {
  JsonObjectBuilder builder;
  builder.add("level", enums::LoggingLevel::to_string(notification.level));

  if (notification.logger.has_value()) {
    builder.add("logger", notification.logger.value());
  }

  mcp::match(
      notification.data,
      [&builder](const std::string& s) { builder.add("data", s); },
      [&builder](const Metadata& m) { builder.add("data", to_json(m)); });

  return builder.build();
}

JsonValue serialize_ResourceUpdatedNotification(
    const ResourceUpdatedNotification& notification) {
  JsonObjectBuilder builder;
  builder.add("uri", notification.uri);
  return builder.build();
}

JsonValue serialize_ResourceListChangedNotification(
    const ResourceListChangedNotification& notification) {
  (void)notification;  // Empty params
  return JsonObjectBuilder().build();
}

JsonValue serialize_ToolListChangedNotification(
    const ToolListChangedNotification& notification) {
  (void)notification;  // Empty params
  return JsonObjectBuilder().build();
}

JsonValue serialize_PromptListChangedNotification(
    const PromptListChangedNotification& notification) {
  (void)notification;  // Empty params
  return JsonObjectBuilder().build();
}

// ===== Core Data Structures Serialization =====

// Resources
JsonValue serialize_ResourceContents(const ResourceContents& contents) {
  JsonObjectBuilder builder;

  if (contents.uri.has_value()) {
    builder.add("uri", contents.uri.value());
  }

  if (contents.mimeType.has_value()) {
    builder.add("mimeType", contents.mimeType.value());
  }

  return builder.build();
}

JsonValue serialize_TextResourceContents(const TextResourceContents& contents) {
  JsonObjectBuilder builder;
  builder.add("text", contents.text);

  if (contents.uri.has_value()) {
    builder.add("uri", contents.uri.value());
  }

  if (contents.mimeType.has_value()) {
    builder.add("mimeType", contents.mimeType.value());
  }

  addMeta(builder, contents._meta);

  return builder.build();
}

JsonValue serialize_BlobResourceContents(const BlobResourceContents& contents) {
  JsonObjectBuilder builder;
  builder.add("blob", contents.blob);

  if (contents.uri.has_value()) {
    builder.add("uri", contents.uri.value());
  }

  if (contents.mimeType.has_value()) {
    builder.add("mimeType", contents.mimeType.value());
  }

  addMeta(builder, contents._meta);

  return builder.build();
}

// Messages
JsonValue serialize_Message(const Message& message) {
  JsonObjectBuilder builder;
  builder.add("role", enums::Role::to_string(message.role));
  builder.add("content", to_json(message.content));
  return builder.build();
}

JsonValue serialize_SamplingMessage(const SamplingMessage& message) {
  JsonObjectBuilder builder;
  builder.add("role", enums::Role::to_string(message.role));

  mcp::match(
      message.content,
      [&builder](const TextContent& text) {
        builder.add("content", to_json(text));
      },
      [&builder](const ImageContent& image) {
        builder.add("content", to_json(image));
      },
      [&builder](const AudioContent& audio) {
        builder.add("content", to_json(audio));
      });

  return builder.build();
}

JsonValue serialize_ModelPreferences(const ModelPreferences& prefs) {
  JsonObjectBuilder builder;

  if (prefs.hints.has_value()) {
    JsonArrayBuilder hints;
    for (const auto& hint : prefs.hints.value()) {
      hints.add(to_json(hint));
    }
    builder.add("hints", hints.build());
  }

  if (prefs.costPriority.has_value()) {
    builder.add("costPriority", prefs.costPriority.value());
  }

  if (prefs.speedPriority.has_value()) {
    builder.add("speedPriority", prefs.speedPriority.value());
  }

  if (prefs.intelligencePriority.has_value()) {
    builder.add("intelligencePriority", prefs.intelligencePriority.value());
  }

  return builder.build();
}

JsonValue serialize_ModelHint(const ModelHint& hint) {
  JsonObjectBuilder builder;

  if (hint.name.has_value()) {
    builder.add("name", hint.name.value());
  }

  return builder.build();
}

// Annotations
JsonValue serialize_Annotations(const Annotations& annotations) {
  JsonObjectBuilder builder;

  if (annotations.audience.has_value()) {
    JsonArrayBuilder audience;
    for (const auto& role : annotations.audience.value()) {
      audience.add(enums::Role::to_string(role));
    }
    builder.add("audience", audience.build());
  }

  if (annotations.priority.has_value()) {
    builder.add("priority", annotations.priority.value());
  }

  if (annotations.lastModified.has_value()) {
    builder.add("lastModified", annotations.lastModified.value());
  }

  return builder.build();
}

JsonValue serialize_ToolAnnotations(const ToolAnnotations& annotations) {
  // Only what was set, so a client applies the spec's defaults rather than
  // values nobody chose; and only what the spec defines for a tool.
  JsonObjectBuilder builder;
  if (annotations.title.has_value()) {
    builder.add("title", annotations.title.value());
  }
  if (annotations.readOnlyHint.has_value()) {
    builder.add("readOnlyHint", annotations.readOnlyHint.value());
  }
  if (annotations.destructiveHint.has_value()) {
    builder.add("destructiveHint", annotations.destructiveHint.value());
  }
  if (annotations.idempotentHint.has_value()) {
    builder.add("idempotentHint", annotations.idempotentHint.value());
  }
  if (annotations.openWorldHint.has_value()) {
    builder.add("openWorldHint", annotations.openWorldHint.value());
  }
  return builder.build();
}

// References
JsonValue serialize_PromptReference(const PromptReference& ref) {
  JsonObjectBuilder builder;
  builder.add("type", ref.type).add("name", ref.name);
  if (ref.title.has_value()) {
    builder.add("title", ref.title.value());
  }
  return builder.build();
}

JsonValue serialize_ResourceTemplateReference(
    const ResourceTemplateReference& ref) {
  JsonObjectBuilder builder;
  builder.add("type", ref.type).add("uri", ref.uri);
  return builder.build();
}

// ===== Capability Types Serialization =====

namespace {
/** The entries of a map whose values are objects; anything else, none. */
JsonValue objectEntries(const JsonValue& map) {
  JsonValue kept = JsonValue::object();
  if (map.isObject()) {
    for (const auto& name : map.keys()) {
      if (map[name].isObject()) {
        kept.set(name, map[name]);
      }
    }
  }
  return kept;
}
}  // namespace

// experimental and extensions: maps to objects of settings, each written
// when set and read from any peer, an entry of the wrong shape passed over
// rather than allowed to cost the handshake.
static void addCapabilityMaps(JsonObjectBuilder& builder,
                              const optional<JsonValue>& experimental,
                              const optional<JsonValue>& extensions) {
  if (experimental.has_value()) {
    builder.add("experimental", objectEntries(experimental.value()));
  }
  if (extensions.has_value()) {
    builder.add(protocol::extensions::kField,
                protocol::extensions::sanitized(extensions.value()));
  }
}

static void readCapabilityMaps(const JsonValue& json,
                               optional<JsonValue>& experimental,
                               optional<JsonValue>& extensions) {
  if (json.contains("experimental") && json["experimental"].isObject()) {
    experimental = objectEntries(json["experimental"]);
  }
  if (json.contains(protocol::extensions::kField) &&
      json[protocol::extensions::kField].isObject()) {
    extensions =
        protocol::extensions::sanitized(json[protocol::extensions::kField]);
  }
}

JsonValue serialize_ServerCapabilities(const ServerCapabilities& caps) {
  // Every capability goes out as an object with boolean flags inside, and
  // one that is not declared is left out rather than written as false.
  JsonObjectBuilder builder;

  addCapabilityMaps(builder, caps.experimental, caps.extensions);

  if (caps.resources.has_value()) {
    mcp::match(
        caps.resources.value(),
        [&builder](bool declared) {
          if (declared) {
            builder.add("resources", JsonValue::object());
          }
        },
        [&builder](const ResourcesCapability& res) {
          builder.add("resources", to_json(res));
        });
  }

  if (caps.tools.has_value() && static_cast<bool>(caps.tools.value())) {
    JsonValue tools = JsonValue::object();
    if (caps.tools->listChanged.has_value()) {
      tools.set("listChanged", JsonValue(caps.tools->listChanged.value()));
    }
    builder.add("tools", tools);
  }

  if (caps.prompts.has_value() && static_cast<bool>(caps.prompts.value())) {
    builder.add("prompts", to_json(caps.prompts.value()));
  }

  if (caps.logging.has_value() && static_cast<bool>(caps.logging.value())) {
    builder.add("logging", JsonValue::object());
  }

  if (caps.completions.has_value()) {
    builder.add("completions", to_json(caps.completions.value()));
  }

  return builder.build();
}

JsonValue serialize_ClientCapabilities(const ClientCapabilities& caps) {
  JsonObjectBuilder builder;

  addCapabilityMaps(builder, caps.experimental, caps.extensions);

  if (caps.sampling.has_value()) {
    builder.add("sampling", to_json(caps.sampling.value()));
  }

  if (caps.roots.has_value()) {
    builder.add("roots", to_json(caps.roots.value()));
  }

  if (caps.elicitation.has_value()) {
    builder.add("elicitation", to_json(caps.elicitation.value()));
  }

  return builder.build();
}

JsonValue serialize_ElicitationCapability(
    const ElicitationCapability& capability) {
  JsonObjectBuilder builder;

  if (capability.form.has_value()) {
    builder.add("form", JsonValue::object());
  }

  if (capability.url.has_value()) {
    builder.add("url", JsonValue::object());
  }

  return builder.build();
}

JsonValue serialize_RootsCapability(const RootsCapability& cap) {
  JsonObjectBuilder builder;

  if (cap.listChanged.has_value()) {
    builder.add("listChanged", to_json(cap.listChanged.value()));
  }

  return builder.build();
}

JsonValue serialize_ResourcesCapability(const ResourcesCapability& cap) {
  JsonObjectBuilder builder;

  if (cap.subscribe.has_value()) {
    builder.add("subscribe", cap.subscribe.value());
  }

  if (cap.listChanged.has_value()) {
    builder.add("listChanged", cap.listChanged.value());
  }

  return builder.build();
}

JsonValue serialize_PromptsCapability(const PromptsCapability& cap) {
  JsonObjectBuilder builder;

  if (cap.listChanged.has_value()) {
    builder.add("listChanged", cap.listChanged.value());
  }

  return builder.build();
}

JsonValue serialize_EmptyCapability(const EmptyCapability& cap) {
  JsonObjectBuilder builder;
  for (const auto& kv : cap) {
    // EmptyCapability is a map of string to JsonValue
    builder.add(kv.first, kv.second);
  }
  return builder.build();
}

JsonValue serialize_SamplingParams(const SamplingParams& params) {
  JsonObjectBuilder builder;

  if (params.temperature.has_value()) {
    builder.add("temperature", params.temperature.value());
  }

  if (params.maxTokens.has_value()) {
    builder.add("maxTokens", params.maxTokens.value());
  }

  if (params.stopSequences.has_value()) {
    JsonArrayBuilder stops;
    for (const auto& seq : params.stopSequences.value()) {
      stops.add(seq);
    }
    builder.add("stopSequences", stops.build());
  }

  if (params.metadata.has_value()) {
    builder.add("metadata", serialize_Metadata(params.metadata.value()));
  }

  return builder.build();
}

// ===== Helper Functions Serialization =====

// Serialize enums
// Removed enum serializers - use template specializations

// Serialize pagination info
// Removed serializePaginationInfo - use serialize(optional<Cursor>) directly

// Removed serialize(Implementation) - use template specialization

// Note: ProgressToken and RequestId are the same type, so we reuse
// serialize(RequestId)

// ===== Deserialization of Request Types =====

InitializeRequest deserialize_InitializeRequest(const JsonValue& json) {
  InitializeRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }

  request.protocolVersion = json.at("protocolVersion").getString();
  request.capabilities = from_json<ClientCapabilities>(json.at("capabilities"));

  if (json.contains("clientInfo")) {
    request.clientInfo = from_json<Implementation>(json["clientInfo"]);
  }

  return request;
}

PingRequest deserialize_PingRequest(const JsonValue& json) {
  PingRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }

  return request;
}

CompleteRequest deserialize_CompleteRequest(const JsonValue& json) {
  CompleteRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }
  // What is being completed, and which argument of it, are the request:
  // without either it asks nothing, and is refused.
  const JsonValue& ref = json.at("ref");
  const auto type = stringField(ref, "type");
  if (type.has_value() && *type == "ref/prompt") {
    request.ref = from_json<PromptReference>(ref);
  } else if (type.has_value() && *type == "ref/resource") {
    request.ref = from_json<ResourceTemplateReference>(ref);
  } else {
    throw JsonException("ref must be a ref/prompt or a ref/resource");
  }

  const JsonValue& argument = json.at("argument");
  const auto name = stringField(argument, "name");
  const auto value = stringField(argument, "value");
  if (!name.has_value() || !value.has_value()) {
    throw JsonException("argument needs a string name and value");
  }
  request.argument.name = name.value();
  request.argument.value = value.value();

  // The arguments already chosen, read forgivingly: one that isn't a
  // string is passed over.
  if (json.contains("context") && json["context"].isObject()) {
    CompleteRequest::Context context;
    const auto& given = json["context"];
    if (given.contains("arguments") && given["arguments"].isObject()) {
      std::map<std::string, std::string> arguments;
      for (const auto& key : given["arguments"].keys()) {
        const auto chosen = stringField(given["arguments"], key.c_str());
        if (chosen.has_value()) {
          arguments[key] = chosen.value();
        }
      }
      context.arguments = arguments;
    }
    request.context = context;
  }
  request._meta = readMeta(json);

  return request;
}

SetLevelRequest deserialize_SetLevelRequest(const JsonValue& json) {
  SetLevelRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }
  auto level_str = json.at("level").getString();
  auto level = enums::LoggingLevel::from_string(level_str);
  if (!level.has_value()) {
    throw JsonException("Invalid logging level: " + level_str);
  }
  request.level = level.value();
  return request;
}

CallToolRequest deserialize_CallToolRequest(const JsonValue& json) {
  CallToolRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }
  request.name = json.at("name").getString();

  if (json.contains("arguments")) {
    request.arguments = from_json<Metadata>(json["arguments"]);
  }

  return request;
}

ListToolsRequest deserialize_ListToolsRequest(const JsonValue& json) {
  ListToolsRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }
  if (json.contains("cursor")) {
    request.cursor = json["cursor"].getString();
  }
  return request;
}

PromptMessage deserialize_PromptMessage(const JsonValue& json) {
  PromptMessage message;

  auto role_str = json.at("role").getString();
  auto role = enums::Role::from_string(role_str);
  if (!role.has_value()) {
    throw JsonException("Invalid role: " + role_str);
  }
  message.role = role.value();

  const auto& content = json.at("content");
  if (content.isObject() && content.contains("type")) {
    std::string type = content["type"].getString();
    if (type == "text") {
      message.content = from_json<TextContent>(content);
    } else if (type == "image") {
      message.content = from_json<ImageContent>(content);
    } else if (type == "audio") {
      message.content = from_json<AudioContent>(content);
    } else if (type == "resource") {
      message.content = from_json<EmbeddedResource>(content);
    } else if (type == "resource_link") {
      message.content = from_json<ResourceLink>(content);
    }
  } else if (content.isString()) {
    // Plain text content
    TextContent text;
    text.text = content.getString();
    message.content = text;
  }

  return message;
}

GetPromptRequest deserialize_GetPromptRequest(const JsonValue& json) {
  GetPromptRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }
  request.name = json.at("name").getString();

  if (json.contains("arguments")) {
    request.arguments = from_json<Metadata>(json["arguments"]);
  }

  return request;
}

ListPromptsRequest deserialize_ListPromptsRequest(const JsonValue& json) {
  ListPromptsRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }
  if (json.contains("cursor")) {
    request.cursor = json["cursor"].getString();
  }
  return request;
}

// Annotations read one field at a time, each kept if it is usable and
// passed over if it is not, so one bad field costs only itself. For lists
// read from any server; content blocks keep refusing malformed annotations.
static Annotations readAnnotationsForgivingly(const JsonValue& json) {
  Annotations annotations;
  if (json.contains("audience") && json["audience"].isArray()) {
    std::vector<enums::Role::Value> audience;
    const auto& roles = json["audience"];
    for (size_t i = 0; i < roles.size(); ++i) {
      if (!roles[i].isString()) {
        continue;
      }
      auto role = enums::Role::from_string(roles[i].getString());
      if (role.has_value()) {
        audience.push_back(role.value());
      }
    }
    annotations.audience = audience;
  }
  if (json.contains("priority") &&
      (json["priority"].isFloat() || json["priority"].isInteger())) {
    annotations.priority =
        json["priority"].isFloat()
            ? json["priority"].getFloat()
            : static_cast<double>(json["priority"].getInt64());
  }
  if (json.contains("lastModified") && json["lastModified"].isString()) {
    annotations.lastModified = json["lastModified"].getString();
  }
  return annotations;
}

ResourceTemplate deserialize_ResourceTemplate(const JsonValue& json) {
  ResourceTemplate tmpl;
  tmpl.uriTemplate = json.at("uriTemplate").getString();
  tmpl.name = json.at("name").getString();

  if (json.contains("description") && json["description"].isString()) {
    tmpl.description = json["description"].getString();
  }

  if (json.contains("mimeType") && json["mimeType"].isString()) {
    tmpl.mimeType = json["mimeType"].getString();
  }

  // What a template says about itself is read forgivingly: a field of the
  // wrong type is passed over rather than allowed to cost the whole list.
  if (json.contains("title") && json["title"].isString()) {
    tmpl.title = json["title"].getString();
  }
  tmpl.icons = readIcons(json);
  if (json.contains("annotations") && json["annotations"].isObject()) {
    tmpl.annotations = readAnnotationsForgivingly(json["annotations"]);
  }
  if (json.contains("_meta") && json["_meta"].isObject()) {
    tmpl._meta = json["_meta"];
  }

  return tmpl;
}

ReadResourceRequest deserialize_ReadResourceRequest(const JsonValue& json) {
  ReadResourceRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }
  request.uri = json.at("uri").getString();
  return request;
}

ListResourcesRequest deserialize_ListResourcesRequest(const JsonValue& json) {
  ListResourcesRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }
  if (json.contains("cursor")) {
    request.cursor = json["cursor"].getString();
  }
  return request;
}

ListResourceTemplatesRequest deserialize_ListResourceTemplatesRequest(
    const JsonValue& json) {
  ListResourceTemplatesRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }
  if (json.contains("cursor")) {
    request.cursor = json["cursor"].getString();
  }
  return request;
}

SubscribeRequest deserialize_SubscribeRequest(const JsonValue& json) {
  SubscribeRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }
  request.uri = json.at("uri").getString();
  return request;
}

UnsubscribeRequest deserialize_UnsubscribeRequest(const JsonValue& json) {
  UnsubscribeRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }
  request.uri = json.at("uri").getString();
  return request;
}

Root deserialize_Root(const JsonValue& json) {
  Root root;
  root.uri = json.at("uri").getString();

  if (json.contains("name")) {
    root.name = json["name"].getString();
  }

  return root;
}

ListRootsRequest deserialize_ListRootsRequest(const JsonValue& json) {
  ListRootsRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }

  return request;
}

CreateMessageRequest deserialize_CreateMessageRequest(const JsonValue& json) {
  CreateMessageRequest request;

  // Deserialize base class ID if present
  if (json.contains("id")) {
    request.id = from_json<RequestId>(json["id"]);
  }

  const auto& messages = json.at("messages");
  size_t size = messages.size();
  for (size_t i = 0; i < size; ++i) {
    request.messages.push_back(from_json<SamplingMessage>(messages[i]));
  }

  if (json.contains("modelPreferences")) {
    request.modelPreferences =
        from_json<ModelPreferences>(json["modelPreferences"]);
  }

  if (json.contains("systemPrompt")) {
    request.systemPrompt = json["systemPrompt"].getString();
  }

  if (json.contains("includeContext")) {
    request.includeContext = from_json<Metadata>(json["includeContext"]);
  }

  if (json.contains("temperature")) {
    request.temperature = json["temperature"].getFloat();
  }

  if (json.contains("maxTokens")) {
    request.maxTokens = json["maxTokens"].getInt();
  }

  if (json.contains("stopSequences")) {
    std::vector<std::string> stops;
    const auto& stopsArray = json["stopSequences"];
    size_t stopSize = stopsArray.size();
    for (size_t i = 0; i < stopSize; ++i) {
      stops.push_back(stopsArray[i].getString());
    }
    request.stopSequences = stops;
  }

  if (json.contains("metadata")) {
    request.metadata = from_json<Metadata>(json["metadata"]);
  }

  return request;
}

ElicitRequest deserialize_ElicitRequest(const JsonValue& json) {
  ElicitRequest request;

  if (json.contains("mode")) {
    if (!json["mode"].isString()) {
      throw JsonException("an elicitation's mode must be a string");
    }
    const std::string mode = json["mode"].getString();
    if (mode == "url") {
      if (!json.contains("url") || !json["url"].isString() ||
          !json.contains("message") || !json["message"].isString()) {
        throw JsonException("a URL-mode elicitation needs a url and a message");
      }
      request.mode = mode;
      request.message = json["message"].getString();
      request.url = json["url"].getString();
      if (json.contains("elicitationId") && json["elicitationId"].isString()) {
        request.elicitationId = json["elicitationId"].getString();
      }
      return request;
    }
    if (mode != "form") {
      throw JsonException("unsupported elicitation mode: " + mode);
    }
    request.mode = mode;
  }

  request.message = json.at("message").getString();

  const auto& schema = json.at("requestedSchema");
  if (!schema.isObject() || !schema.contains("type") ||
      !schema["type"].isString() || schema["type"].getString() != "object" ||
      !schema.contains("properties") || !schema["properties"].isObject()) {
    throw JsonException(
        "an elicitation's requestedSchema must be {\"type\": \"object\", "
        "\"properties\": {...}}");
  }
  const auto& properties = schema["properties"];
  for (const auto& name : properties.keys()) {
    // Only the primitive types a form can hold. Anything else is refused
    // rather than read as a string, which would put a different form in
    // front of the user than the one the server asked for.
    const auto& property = properties[name];
    const std::string type = property.isObject() && property.contains("type") &&
                                     property["type"].isString()
                                 ? property["type"].getString()
                                 : std::string();
    const bool choice_list = type == "array" && isChoiceField(property);
    if (type != "string" && type != "number" && type != "integer" &&
        type != "boolean" && !choice_list) {
      throw JsonException(
          "elicitation field " + name +
          " is not a string, number, integer, boolean or list of choices");
    }
    request.requestedSchema.properties[name] =
        from_json<PrimitiveSchemaDefinition>(property);
  }
  if (schema.contains("required")) {
    const auto& required = schema["required"];
    if (!required.isArray()) {
      throw JsonException("an elicitation's required must be an array");
    }
    std::vector<std::string> names;
    for (size_t i = 0; i < required.size(); ++i) {
      names.push_back(required[i].getString());
    }
    request.requestedSchema.required = names;
  }

  return request;
}

// ===== Deserialization of Response/Result Types =====

InitializeResult deserialize_InitializeResult(const JsonValue& json) {
  InitializeResult result;
  result.protocolVersion = json.at("protocolVersion").getString();
  result.capabilities = from_json<ServerCapabilities>(json.at("capabilities"));

  if (json.contains("serverInfo")) {
    result.serverInfo = from_json<Implementation>(json["serverInfo"]);
  }

  if (json.contains("instructions")) {
    result.instructions = json["instructions"].getString();
  }

  return result;
}

CompleteResult deserialize_CompleteResult(const JsonValue& json) {
  CompleteResult result;

  const auto& completion = json.at("completion");
  const auto& values = completion.at("values");
  size_t size = values.size();
  for (size_t i = 0; i < size; ++i) {
    result.completion.values.push_back(values[i].getString());
  }

  result.completion.total = numberField(completion, "total");

  if (completion.contains("hasMore") && completion["hasMore"].isBoolean()) {
    result.completion.hasMore = completion["hasMore"].getBool();
  }

  return result;
}

CallToolResult deserialize_CallToolResult(const JsonValue& json) {
  CallToolResult result;

  const auto& content = json.at("content");
  size_t size = content.size();
  for (size_t i = 0; i < size; ++i) {
    result.content.push_back(from_json<ExtendedContentBlock>(content[i]));
  }

  if (json.contains("isError")) {
    result.isError = json["isError"].getBool();
  }

  // Any JSON value, null included: present and null is not the same as
  // absent.
  if (json.contains("structuredContent")) {
    result.structuredContent = json["structuredContent"];
  }

  return result;
}

ListToolsResult deserialize_ListToolsResult(const JsonValue& json) {
  ListToolsResult result;

  const auto& tools = json.at("tools");
  size_t size = tools.size();
  for (size_t i = 0; i < size; ++i) {
    result.tools.push_back(from_json<Tool>(tools[i]));
  }

  // Opaque, and passed back exactly: an empty one is still a cursor.
  if (json.contains("nextCursor") && json["nextCursor"].isString()) {
    result.nextCursor = json["nextCursor"].getString();
  }

  readCacheHints(json, result);

  return result;
}

GetPromptResult deserialize_GetPromptResult(const JsonValue& json) {
  GetPromptResult result;

  if (json.contains("description")) {
    result.description = json["description"].getString();
  }

  const auto& messages = json.at("messages");
  size_t size = messages.size();
  for (size_t i = 0; i < size; ++i) {
    result.messages.push_back(from_json<PromptMessage>(messages[i]));
  }

  return result;
}

ListPromptsResult deserialize_ListPromptsResult(const JsonValue& json) {
  ListPromptsResult result;

  const auto& prompts = json.at("prompts");
  size_t size = prompts.size();
  for (size_t i = 0; i < size; ++i) {
    result.prompts.push_back(from_json<Prompt>(prompts[i]));
  }

  if (json.contains("nextCursor") && json["nextCursor"].isString()) {
    result.nextCursor = json["nextCursor"].getString();
  }

  readCacheHints(json, result);

  return result;
}

variant<TextResourceContents, BlobResourceContents>
deserialize_ResourceContents(const JsonValue& json) {
  if (json.contains("text")) {
    return from_json<TextResourceContents>(json);
  } else if (json.contains("blob")) {
    return from_json<BlobResourceContents>(json);
  }
  throw JsonException("Invalid resource contents");
}

TextResourceContents deserialize_TextResourceContents(const JsonValue& json) {
  TextResourceContents contents;
  contents.text = json.at("text").getString();

  if (json.contains("uri")) {
    contents.uri = json["uri"].getString();
  }

  if (json.contains("mimeType")) {
    contents.mimeType = json["mimeType"].getString();
  }

  contents._meta = readMeta(json);

  return contents;
}

BlobResourceContents deserialize_BlobResourceContents(const JsonValue& json) {
  BlobResourceContents contents;
  contents.blob = json.at("blob").getString();

  if (json.contains("uri")) {
    contents.uri = json["uri"].getString();
  }

  if (json.contains("mimeType")) {
    contents.mimeType = json["mimeType"].getString();
  }

  contents._meta = readMeta(json);

  return contents;
}

ReadResourceResult deserialize_ReadResourceResult(const JsonValue& json) {
  ReadResourceResult result;

  const auto& contents = json.at("contents");
  size_t size = contents.size();
  for (size_t i = 0; i < size; ++i) {
    result.contents.push_back(deserialize_ResourceContents(contents[i]));
  }

  readCacheHints(json, result);

  return result;
}

ListResourcesResult deserialize_ListResourcesResult(const JsonValue& json) {
  ListResourcesResult result;

  const auto& resources = json.at("resources");
  size_t size = resources.size();
  for (size_t i = 0; i < size; ++i) {
    result.resources.push_back(from_json<Resource>(resources[i]));
  }

  if (json.contains("nextCursor") && json["nextCursor"].isString()) {
    result.nextCursor = json["nextCursor"].getString();
  }

  readCacheHints(json, result);

  return result;
}

ListResourceTemplatesResult deserialize_ListResourceTemplatesResult(
    const JsonValue& json) {
  ListResourceTemplatesResult result;

  const auto& templates = json.at("resourceTemplates");
  size_t size = templates.size();
  for (size_t i = 0; i < size; ++i) {
    result.resourceTemplates.push_back(
        from_json<ResourceTemplate>(templates[i]));
  }

  if (json.contains("nextCursor") && json["nextCursor"].isString()) {
    result.nextCursor = json["nextCursor"].getString();
  }

  readCacheHints(json, result);

  return result;
}

ListRootsResult deserialize_ListRootsResult(const JsonValue& json) {
  ListRootsResult result;

  const auto& roots = json.at("roots");
  size_t size = roots.size();
  for (size_t i = 0; i < size; ++i) {
    result.roots.push_back(from_json<Root>(roots[i]));
  }

  return result;
}

CreateMessageResult deserialize_CreateMessageResult(const JsonValue& json) {
  CreateMessageResult result;

  auto role_str = json.at("role").getString();
  auto role = enums::Role::from_string(role_str);
  if (!role.has_value()) {
    throw JsonException("Invalid role: " + role_str);
  }
  result.role = role.value();

  const auto& content = json.at("content");
  if (content.isObject() && content.contains("type")) {
    std::string type = content["type"].getString();
    if (type == "text") {
      result.content = from_json<TextContent>(content);
    } else if (type == "image") {
      result.content = from_json<ImageContent>(content);
    } else if (type == "audio") {
      result.content = from_json<AudioContent>(content);
    }
  }

  result.model = json.at("model").getString();

  if (json.contains("stopReason")) {
    result.stopReason = json["stopReason"].getString();
  }

  return result;
}

ElicitResult deserialize_ElicitResult(const JsonValue& json) {
  ElicitResult result;

  const auto& action = json.at("action");
  const std::string name = action.isString() ? action.getString() : "";
  if (name == "accept") {
    result.action = ElicitAction::Accept;
  } else if (name == "decline") {
    result.action = ElicitAction::Decline;
  } else if (name == "cancel") {
    result.action = ElicitAction::Cancel;
  } else {
    throw JsonException("unknown elicitation action: " + action.toString());
  }

  // Content means something only with an accept; with anything else there
  // is nothing the user entered, whatever the answer carries.
  if (result.action != ElicitAction::Accept || !json.contains("content")) {
    return result;
  }
  const auto& content = json["content"];
  if (!content.isObject()) {
    throw JsonException("an elicitation's content must be an object");
  }
  std::map<std::string, ElicitContentValue> fields;
  for (const auto& key : content.keys()) {
    const auto& value = content[key];
    if (value.isString()) {
      fields[key] = value.getString();
    } else if (value.isBoolean()) {
      fields[key] = value.getBool();
    } else if (value.isInteger()) {
      fields[key] = value.getInt64();
    } else if (value.isFloat()) {
      fields[key] = value.getFloat();
    } else if (value.isArray()) {
      std::vector<std::string> list;
      for (size_t i = 0; i < value.size(); ++i) {
        if (!value[i].isString()) {
          throw JsonException("elicitation content field " + key +
                              " holds something other than strings");
        }
        list.push_back(value[i].getString());
      }
      fields[key] = list;
    } else {
      throw JsonException("elicitation content field " + key +
                          " is not a string, number, boolean or list");
    }
  }
  result.content = fields;
  return result;
}

// ===== Deserialization of Notification Types =====

CancelledNotification deserialize_CancelledNotification(const JsonValue& json) {
  CancelledNotification notif;
  notif.requestId = from_json<RequestId>(json.at("requestId"));

  if (json.contains("reason")) {
    notif.reason = json["reason"].getString();
  }

  return notif;
}

ProgressNotification deserialize_ProgressNotification(const JsonValue& json) {
  ProgressNotification notif;

  const auto& token = json.at("progressToken");
  if (token.isString()) {
    notif.progressToken = ProgressToken(token.getString());
  } else if (token.isInteger()) {
    notif.progressToken = ProgressToken(token.getInt64());
  }

  const auto progress = numberField(json, "progress");
  if (!progress.has_value()) {
    throw JsonException("progress must be a number");
  }
  notif.progress = progress.value();
  notif.total = numberField(json, "total");
  notif.message = stringField(json, "message");

  return notif;
}

InitializedNotification deserialize_InitializedNotification(
    const JsonValue& json) {
  (void)json;
  return InitializedNotification();
}

RootsListChangedNotification deserialize_RootsListChangedNotification(
    const JsonValue& json) {
  (void)json;
  return RootsListChangedNotification();
}

LoggingMessageNotification deserialize_LoggingMessageNotification(
    const JsonValue& json) {
  LoggingMessageNotification notif;

  auto level_str = json.at("level").getString();
  auto level = enums::LoggingLevel::from_string(level_str);
  if (!level.has_value()) {
    throw JsonException("Invalid logging level: " + level_str);
  }
  notif.level = level.value();

  if (json.contains("logger")) {
    notif.logger = json["logger"].getString();
  }

  const auto& data = json.at("data");
  if (data.isString()) {
    notif.data = variant<std::string, Metadata>(data.getString());
  } else if (data.isObject()) {
    notif.data = variant<std::string, Metadata>(from_json<Metadata>(data));
  }

  return notif;
}

ResourceUpdatedNotification deserialize_ResourceUpdatedNotification(
    const JsonValue& json) {
  ResourceUpdatedNotification notif;
  notif.uri = json.at("uri").getString();
  return notif;
}

ResourceListChangedNotification deserialize_ResourceListChangedNotification(
    const JsonValue& json) {
  (void)json;
  return ResourceListChangedNotification();
}

ToolListChangedNotification deserialize_ToolListChangedNotification(
    const JsonValue& json) {
  (void)json;
  return ToolListChangedNotification();
}

PromptListChangedNotification deserialize_PromptListChangedNotification(
    const JsonValue& json) {
  (void)json;
  return PromptListChangedNotification();
}

// ===== Deserialization of Core Data Structures =====

Message deserialize_Message(const JsonValue& json) {
  Message message;

  auto role_str = json.at("role").getString();
  auto role = enums::Role::from_string(role_str);
  if (!role.has_value()) {
    throw JsonException("Invalid role: " + role_str);
  }
  message.role = role.value();

  message.content = from_json<ContentBlock>(json.at("content"));

  return message;
}

SamplingMessage deserialize_SamplingMessage(const JsonValue& json) {
  SamplingMessage message;

  auto role_str = json.at("role").getString();
  auto role = enums::Role::from_string(role_str);
  if (!role.has_value()) {
    throw JsonException("Invalid role: " + role_str);
  }
  message.role = role.value();

  const auto& content = json.at("content");
  if (content.isObject() && content.contains("type")) {
    std::string type = content["type"].getString();
    if (type == "text") {
      message.content = from_json<TextContent>(content);
    } else if (type == "image") {
      message.content = from_json<ImageContent>(content);
    } else if (type == "audio") {
      message.content = from_json<AudioContent>(content);
    }
  }

  return message;
}

ModelPreferences deserialize_ModelPreferences(const JsonValue& json) {
  ModelPreferences prefs;

  if (json.contains("hints")) {
    std::vector<ModelHint> hints;
    const auto& hintsArray = json["hints"];
    size_t size = hintsArray.size();
    for (size_t i = 0; i < size; ++i) {
      hints.push_back(from_json<ModelHint>(hintsArray[i]));
    }
    prefs.hints = hints;
  }

  if (json.contains("costPriority")) {
    prefs.costPriority = json["costPriority"].getFloat();
  }

  if (json.contains("speedPriority")) {
    prefs.speedPriority = json["speedPriority"].getFloat();
  }

  if (json.contains("intelligencePriority")) {
    prefs.intelligencePriority = json["intelligencePriority"].getFloat();
  }

  return prefs;
}

ModelHint deserialize_ModelHint(const JsonValue& json) {
  ModelHint hint;

  if (json.contains("name")) {
    hint.name = json["name"].getString();
  }

  return hint;
}

Annotations deserialize_Annotations(const JsonValue& json) {
  Annotations annotations;

  if (json.contains("audience")) {
    std::vector<enums::Role::Value> audience;
    const auto& audienceArray = json["audience"];
    size_t size = audienceArray.size();
    for (size_t i = 0; i < size; ++i) {
      auto role = enums::Role::from_string(audienceArray[i].getString());
      if (role.has_value()) {
        audience.push_back(role.value());
      }
    }
    annotations.audience = audience;
  }

  if (json.contains("priority")) {
    annotations.priority = json["priority"].getFloat();
  }

  if (json.contains("lastModified") && json["lastModified"].isString()) {
    annotations.lastModified = json["lastModified"].getString();
  }

  return annotations;
}

ToolAnnotations deserialize_ToolAnnotations(const JsonValue& json) {
  // A hint of the wrong type is as good as absent; anything the spec does
  // not define is left alone.
  ToolAnnotations annotations;
  if (json.contains("title") && json["title"].isString()) {
    annotations.title = json["title"].getString();
  }
  auto hint = [&json](const char* key, optional<bool>& out) {
    if (json.contains(key) && json[key].isBoolean()) {
      out = json[key].getBool();
    }
  };
  hint("readOnlyHint", annotations.readOnlyHint);
  hint("destructiveHint", annotations.destructiveHint);
  hint("idempotentHint", annotations.idempotentHint);
  hint("openWorldHint", annotations.openWorldHint);
  return annotations;
}

PromptReference deserialize_PromptReference(const JsonValue& json) {
  PromptReference ref;
  ref.type = json.at("type").getString();
  ref.name = json.at("name").getString();
  ref.title = stringField(json, "title");
  return ref;
}

ResourceTemplateReference deserialize_ResourceTemplateReference(
    const JsonValue& json) {
  ResourceTemplateReference ref;
  ref.type = json.at("type").getString();
  ref.uri = json.at("uri").getString();
  return ref;
}

// ===== Deserialization of Capability Types =====

namespace {

// A capability's flag, as the spec writes it: a boolean. Older peers of
// this SDK wrote an object in its place, which declared it.
optional<bool> capabilityFlag(const JsonValue& capability,
                              const std::string& name) {
  if (!capability.isObject() || !capability.contains(name)) {
    return nullopt;
  }
  const auto& flag = capability[name];
  if (flag.isBoolean()) {
    return mcp::make_optional(flag.getBool());
  }
  if (flag.isObject()) {
    return mcp::make_optional(true);
  }
  return nullopt;
}

}  // namespace

ServerCapabilities deserialize_ServerCapabilities(const JsonValue& json) {
  ServerCapabilities caps;

  readCapabilityMaps(json, caps.experimental, caps.extensions);

  // A capability is declared by an object, `{}` or `{"listChanged": true}`,
  // and older servers sent a bare bool instead. A bool false, or anything
  // else, declares nothing.
  if (json.contains("resources")) {
    const auto& res = json["resources"];
    if (res.isBoolean()) {
      caps.resources = variant<bool, ResourcesCapability>(res.getBool());
    } else if (res.isObject()) {
      caps.resources = variant<bool, ResourcesCapability>(
          from_json<ResourcesCapability>(res));
    }
  }

  if (json.contains("tools")) {
    const auto& tools = json["tools"];
    if (tools.isBoolean() || tools.isObject()) {
      ToolsCapability capability(tools.isObject() || tools.getBool());
      capability.listChanged = capabilityFlag(tools, "listChanged");
      caps.tools = capability;
    }
  }

  if (json.contains("prompts")) {
    const auto& prompts = json["prompts"];
    if (prompts.isBoolean()) {
      caps.prompts = PromptsCapability(prompts.getBool());
    } else if (prompts.isObject()) {
      caps.prompts = from_json<PromptsCapability>(prompts);
    }
  }

  if (json.contains("logging")) {
    const auto& logging = json["logging"];
    if (logging.isBoolean() || logging.isObject()) {
      caps.logging = LoggingCapability(logging.isObject() || logging.getBool());
    }
  }

  if (json.contains("completions") && json["completions"].isObject()) {
    caps.completions = from_json<EmptyCapability>(json["completions"]);
  }

  return caps;
}

ClientCapabilities deserialize_ClientCapabilities(const JsonValue& json) {
  ClientCapabilities caps;

  readCapabilityMaps(json, caps.experimental, caps.extensions);

  if (json.contains("sampling")) {
    caps.sampling = from_json<SamplingParams>(json["sampling"]);
  }

  if (json.contains("roots")) {
    caps.roots = from_json<RootsCapability>(json["roots"]);
  }

  if (json.contains("elicitation")) {
    caps.elicitation = from_json<ElicitationCapability>(json["elicitation"]);
  }

  return caps;
}

ElicitationCapability deserialize_ElicitationCapability(const JsonValue& json) {
  ElicitationCapability capability;

  if (!json.isObject()) {
    return capability;
  }

  if (json.contains("form")) {
    capability.form = EmptyCapability();
  }

  if (json.contains("url")) {
    capability.url = EmptyCapability();
  }

  if (!capability.form.has_value() && !capability.url.has_value()) {
    capability.form = EmptyCapability();
  }

  return capability;
}

RootsCapability deserialize_RootsCapability(const JsonValue& json) {
  RootsCapability cap;

  if (json.contains("listChanged") &&
      !(json["listChanged"].isBoolean() && !json["listChanged"].getBool())) {
    cap.listChanged = from_json<EmptyCapability>(json["listChanged"]);
  }

  return cap;
}

ResourcesCapability deserialize_ResourcesCapability(const JsonValue& json) {
  ResourcesCapability cap;
  cap.subscribe = capabilityFlag(json, "subscribe");
  cap.listChanged = capabilityFlag(json, "listChanged");
  return cap;
}

PromptsCapability deserialize_PromptsCapability(const JsonValue& json) {
  PromptsCapability cap;
  cap.listChanged = capabilityFlag(json, "listChanged");
  return cap;
}

EmptyCapability deserialize_EmptyCapability(const JsonValue& json) {
  EmptyCapability cap;

  // Flags such as `listChanged` are a bool on the wire, not an object.
  // Present is what is being declared; there are no keys to carry.
  if (!json.isObject()) {
    return cap;
  }

  for (const auto& key : json.keys()) {
    // EmptyCapability is a map of string to JsonValue
    cap[key] = json[key];
  }

  return cap;
}

SamplingParams deserialize_SamplingParams(const JsonValue& json) {
  SamplingParams params;

  if (json.contains("temperature")) {
    params.temperature = json["temperature"].getFloat();
  }

  if (json.contains("maxTokens")) {
    params.maxTokens = json["maxTokens"].getInt();
  }

  if (json.contains("stopSequences")) {
    std::vector<std::string> stops;
    const auto& stopsArray = json["stopSequences"];
    size_t size = stopsArray.size();
    for (size_t i = 0; i < size; ++i) {
      stops.push_back(stopsArray[i].getString());
    }
    params.stopSequences = stops;
  }

  if (json.contains("metadata")) {
    params.metadata = from_json<Metadata>(json["metadata"]);
  }

  return params;
}

// ===== Helper Functions Deserialization =====

// All helper functions removed - using template specializations in header

}  // namespace impl
}  // namespace json
}  // namespace mcp
