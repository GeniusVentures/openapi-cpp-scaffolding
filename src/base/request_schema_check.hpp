/**
 * @file       request_schema_check.hpp
 * @brief      Request body checked against the operation's OpenAPI request schema
 * @date       2026-12-24
 *
 * One helper for every generated create and update handler. The generator
 * hands it the operation's request schema (JSON type, enum, nullable,
 * required, properties, items and the date-time format) and it answers the
 * first reason the body is not allowed, naming the field and the allowed
 * values, or empty when the body is allowed. Only what makes a row unreadable
 * for the generated client is refused: formats the client does not decode
 * (uuid, email, uri, date) and keys the schema does not list are left alone.
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <regex>
#include <sstream>
#include <string>

#include <nlohmann/json.hpp>

namespace genius::os
{

namespace detail
{

///
/// The date-time grammar of the generated client's parser, so the server
/// refuses exactly the strings that client cannot read. No calendar range
/// check: the client has none either, it reads 2026-02-30 as 2026-03-02.
///
inline bool IsDateTime(const std::string& text)
{
    static const std::regex kPattern(
        R"(^([+-]?\d{4,6})-?(\d\d)-?(\d\d)(?:[ T](\d\d)(?::?(\d\d)(?::?(\d\d)(?:[.,](\d+))?)?)?( ?[zZ]| ?([-+])(\d\d)(?::?(\d\d))?)?)?$)");
    return std::regex_match(text, kPattern);
}

///
/// True when the value has the schema's JSON type. An integer field takes a
/// float only when it is whole (2.0), which the client decodes as 2.
///
inline bool HasType(const nlohmann::json& value, const std::string& type)
{
    if (type == "string")
    {
        return value.is_string();
    }
    if (type == "integer")
    {
        return value.is_number_integer() ||
               (value.is_number_float() && std::floor(value.get<double>()) == value.get<double>());
    }
    if (type == "number")
    {
        return value.is_number();
    }
    if (type == "boolean")
    {
        return value.is_boolean();
    }
    if (type == "array")
    {
        return value.is_array();
    }
    if (type == "object")
    {
        return value.is_object();
    }
    return true;
}

inline std::string WithArticle(const std::string& type)
{
    const bool an = type == "integer" || type == "array" || type == "object";
    return (an ? "an " : "a ") + type;
}

///
/// The enum members as the client sees them, each in its JSON spelling.
///
inline std::string JoinDumped(const nlohmann::json& members)
{
    std::ostringstream text;
    for (auto it = members.begin(); it != members.end(); ++it)
    {
        if (it != members.begin())
        {
            text << ", ";
        }
        text << it->dump();
    }
    return text.str();
}

inline std::string JoinPath(const std::string& parent, const std::string& name)
{
    return parent.empty() ? name : parent + "." + name;
}

///
/// The first reason the value is not allowed by the schema node, or empty.
/// A node without a type accepts anything, null included.
///
inline std::optional<std::string>
CheckNode(const nlohmann::json& schema, const nlohmann::json& value, const std::string& path, bool requireRequired)
{
    const auto type = schema.find("type");
    const bool typed = type != schema.end();

    if (value.is_null())
    {
        if (!typed || schema.value("nullable", false))
        {
            return std::nullopt;
        }
        return path + " must not be null";
    }
    if (typed && !HasType(value, type->get_ref<const std::string&>()))
    {
        return path + " must be " + WithArticle(type->get_ref<const std::string&>()) + "; got " + value.dump();
    }
    const auto allowed = schema.find("enum");
    if (allowed != schema.end() && std::find(allowed->begin(), allowed->end(), value) == allowed->end())
    {
        return path + " must be one of [" + JoinDumped(*allowed) + "]; got " + value.dump();
    }
    const auto format = schema.find("format");
    if (format != schema.end() && value.is_string() && *format == "date-time" &&
        !IsDateTime(value.get_ref<const std::string&>()))
    {
        return path + " must be a date-time string; got " + value.dump();
    }

    if (value.is_object())
    {
        const auto required = schema.find("required");
        if (requireRequired && required != schema.end())
        {
            for (const auto& name : *required)
            {
                if (!value.contains(name.get_ref<const std::string&>()))
                {
                    return JoinPath(path, name.get_ref<const std::string&>()) + " is required";
                }
            }
        }
        const auto properties = schema.find("properties");
        if (properties != schema.end())
        {
            for (auto property = properties->begin(); property != properties->end(); ++property)
            {
                const auto member = value.find(property.key());
                if (member == value.end())
                {
                    continue;
                }
                const std::optional<std::string> refusal =
                    CheckNode(property.value(), *member, JoinPath(path, property.key()), requireRequired);
                if (refusal)
                {
                    return refusal;
                }
            }
        }
    }
    const auto items = schema.find("items");
    if (value.is_array() && items != schema.end())
    {
        for (std::size_t index = 0; index < value.size(); ++index)
        {
            const std::optional<std::string> refusal =
                CheckNode(*items, value.at(index), path + "[" + std::to_string(index) + "]", requireRequired);
            if (refusal)
            {
                return refusal;
            }
        }
    }
    return std::nullopt;
}

}  // namespace detail

///
/// The first reason a request body is not allowed by the operation's request
/// schema (the text the generator emitted), naming the field and the allowed
/// values, or empty when the body is allowed. requireRequired is true for a
/// create and false for an update, whose body may omit fields.
///
inline std::optional<std::string>
CheckRequestSchema(const char* schemaJson, const nlohmann::json& body, bool requireRequired)
{
    if (!body.is_object())
    {
        return "body must be a JSON object; got " + body.dump();
    }
    return detail::CheckNode(nlohmann::json::parse(schemaJson), body, "", requireRequired);
}

}  // namespace genius::os
