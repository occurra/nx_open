// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/

#include "utils.h"

#include <rapidjson/encodedstream.h>
#include <rapidjson/memorystream.h>
#include <rapidjson/reader.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

namespace nx::reflect::json {

std::tuple<std::string, DeserializationResult> compactJson(const std::string_view json)
{
    using namespace rapidjson;

    Document document;
    if (auto result = parseDocument(json, &document); !result)
        return {std::string(), std::move(result)};

    StringBuffer buffer;
    Writer<StringBuffer> writer(buffer);
    document.Accept(writer);
    return std::make_tuple(
        std::string(buffer.GetString(), buffer.GetSize()),
        DeserializationResult(true));
}

namespace {

/** Gives each parse event to the document, and stops the parse deeper than 128 levels. */
class DepthLimitedHandler
{
public:
    DepthLimitedHandler(rapidjson::Document* document):
        m_document(document)
    {
    }

    bool Null() { return m_document->Null(); }
    bool Bool(bool b) { return m_document->Bool(b); }
    bool Int(int i) { return m_document->Int(i); }
    bool Uint(unsigned i) { return m_document->Uint(i); }
    bool Int64(int64_t i) { return m_document->Int64(i); }
    bool Uint64(uint64_t i) { return m_document->Uint64(i); }
    bool Double(double d) { return m_document->Double(d); }
    bool RawNumber(const char* s, rapidjson::SizeType n, bool copy)
    {
        return m_document->RawNumber(s, n, copy);
    }
    bool String(const char* s, rapidjson::SizeType n, bool copy)
    {
        return m_document->String(s, n, copy);
    }
    bool Key(const char* s, rapidjson::SizeType n, bool copy)
    {
        return m_document->Key(s, n, copy);
    }
    bool StartObject() { return ++m_depth <= kMaxDepth && m_document->StartObject(); }
    bool EndObject(rapidjson::SizeType n)
    {
        --m_depth;
        return m_document->EndObject(n);
    }
    bool StartArray() { return ++m_depth <= kMaxDepth && m_document->StartArray(); }
    bool EndArray(rapidjson::SizeType n)
    {
        --m_depth;
        return m_document->EndArray(n);
    }

private:
    static constexpr int kMaxDepth = 128;

    rapidjson::Document* m_document;
    int m_depth = 0;
};

} // namespace

DeserializationResult parseDocument(std::string_view json, rapidjson::Document* document)
{
    using namespace rapidjson;

    ParseResult result;
    const auto generator = [&](Document& target)
    {
        DepthLimitedHandler handler(&target);
        MemoryStream memory(json.data(), json.size());
        EncodedInputStream<UTF8<>, MemoryStream> stream(memory);
        result = Reader().Parse(stream, handler);
        return !result.IsError();
    };
    document->Populate(generator);

    // The handlers of Document never return false, thus a termination comes from the limit.
    if (result.Code() == kParseErrorTermination)
        return DeserializationResult(false, "JSON nesting is too deep", std::string());
    if (result.IsError())
    {
        return DeserializationResult(
            false,
            json_detail::parseErrorToString(result),
            std::string(json));
    }
    return DeserializationResult(true);
}

} // namespace nx::reflect::json

//--------------------------------------------------------------------------------------------------

namespace nx::reflect::json_detail {

static const char* toString(const rapidjson::ParseErrorCode& val)
{
    switch (val)
    {
        case rapidjson::kParseErrorDocumentEmpty:
            return "DocumentEmpty";
        case rapidjson::kParseErrorDocumentRootNotSingular:
            return "DocumentRootNotSingular";
        case rapidjson::kParseErrorValueInvalid:
            return "ValueInvalid";
        case rapidjson::kParseErrorObjectMissName:
            return "ObjectMissName";
        case rapidjson::kParseErrorObjectMissColon:
            return "ObjectMissColon";
        case rapidjson::kParseErrorObjectMissCommaOrCurlyBracket:
            return "ObjectMissCommaOrCurlyBracket";
        case rapidjson::kParseErrorArrayMissCommaOrSquareBracket:
            return "ArrayMissCommaOrSquareBracket";
        case rapidjson::kParseErrorStringUnicodeEscapeInvalidHex:
            return "StringUnicodeEscapeInvalidHex";
        case rapidjson::kParseErrorStringUnicodeSurrogateInvalid:
            return "StringUnicodeSurrogateInvalid";
        case rapidjson::kParseErrorStringEscapeInvalid:
            return "StringEscapeInvalid";
        case rapidjson::kParseErrorStringMissQuotationMark:
            return "StringMissQuotationMark";
        case rapidjson::kParseErrorStringInvalidEncoding:
            return "StringInvalidEncoding";
        case rapidjson::kParseErrorNumberTooBig:
            return "NumberTooBig";
        case rapidjson::kParseErrorNumberMissFraction:
            return "NumberMissFraction";
        case rapidjson::kParseErrorNumberMissExponent:
            return "NumberMissExponent";
        case rapidjson::kParseErrorTermination:
            return "Termination";
        case rapidjson::kParseErrorUnspecificSyntaxError:
            return "UnspecificSyntaxError";
        default:
            return "Unknown";
    }
}

using namespace rapidjson;

std::string getStringRepresentation(const Value& val)
{
    StringBuffer strbuf;
    strbuf.Clear();
    Writer<StringBuffer> writer(strbuf);
    val.Accept(writer);
    return strbuf.GetString();
}

std::string parseErrorToString(const rapidjson::ParseResult& parseResult)
{
    std::string str;
    str += "Parse error \"";
    str += toString(parseResult.Code());
    str += "\" at position ";
    str += std::to_string(parseResult.Offset());
    return str;
}

} // namespace nx::reflect::json_detail
