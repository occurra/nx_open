// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/

#pragma once

#include <string>
#include <tuple>

#include <nx/reflect/serialization_utils.h>
#include <rapidjson/document.h>

namespace nx::reflect::json_detail {

NX_REFLECT_API std::string getStringRepresentation(const rapidjson::Value& val);
NX_REFLECT_API std::string parseErrorToString(const rapidjson::ParseResult& parseResult);

} // namespace nx::reflect::json_detail

//--------------------------------------------------------------------------------------------------

namespace nx::reflect::json {

/**
 * Deserializes JSON and serializes it back to omit extra spaces, tabs, line feeds.
 */
NX_REFLECT_API std::tuple<std::string, DeserializationResult> compactJson(
    const std::string_view json);

/**
 * Parses the text like rapidjson::Document::Parse, but refuses a text whose arrays and objects
 * nest deeper than 128 levels: rapidjson parses and walks a document recursively, so a deeper
 * text can overflow the stack.
 */
NX_REFLECT_API DeserializationResult
    parseDocument(std::string_view json, rapidjson::Document* document);

} // namespace nx::reflect::json
