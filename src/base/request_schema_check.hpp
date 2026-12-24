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
#include <sstream>
#include <string>

#include <nlohmann/json.hpp>

namespace genius::os
{

namespace detail
{

constexpr std::size_t kTwoDigits = 2;
constexpr std::size_t kMinYearDigits = 4;
constexpr std::size_t kMaxYearDigits = 6;

inline bool IsDigit(char c)
{
    return c >= '0' && c <= '9';
}

///
/// The character at pos, or NUL past the end: NUL is neither a digit, a
/// separator nor a zone mark, so every check below simply fails there.
///
inline char At(const std::string& text, std::size_t pos)
{
    return pos < text.size() ? text[pos] : '\0';
}

inline bool DigitsAt(const std::string& text, std::size_t pos)
{
    return IsDigit(At(text, pos)) && IsDigit(At(text, pos + 1u));
}

///
/// Everything after the year: an optional hyphen and the two-digit month,
/// the same for the day, then up to the end an optional time (a space or T,
/// the two-digit hour, then each optionally a colon and two digits for the
/// minute and the second, then optionally a dot or comma and the fraction)
/// and an optional zone (Z, z or a signed two-digit hour, optionally a
/// colon and two-digit minutes, after an optional space). Each optional
/// part is taken when its digits are there and left when they are not; what
/// is left over then fails the end check.
///
inline bool RestOfDateTime(const std::string& text, std::size_t pos)
{
    if (At(text, pos) == '-')
    {
        ++pos;
    }
    if (!DigitsAt(text, pos))
    {
        return false;
    }
    pos += kTwoDigits;
    if (At(text, pos) == '-')
    {
        ++pos;
    }
    if (!DigitsAt(text, pos))
    {
        return false;
    }
    pos += kTwoDigits;
    const char timeSeparator = At(text, pos);
    if (timeSeparator != ' ' && timeSeparator != 'T')
    {
        return pos == text.size();
    }
    ++pos;
    if (!DigitsAt(text, pos))
    {
        return false;
    }
    pos += kTwoDigits;
    std::size_t next = pos + ((At(text, pos) == ':') ? 1u : 0u);
    if (DigitsAt(text, next))
    {
        pos = next + kTwoDigits;
        next = pos + ((At(text, pos) == ':') ? 1u : 0u);
        if (DigitsAt(text, next))
        {
            pos = next + kTwoDigits;
            const char dot = At(text, pos);
            if (dot == '.' || dot == ',')
            {
                std::size_t end = pos + 1u;
                while (IsDigit(At(text, end)))
                {
                    ++end;
                }
                if (end == pos + 1u)
                {
                    return false;
                }
                pos = end;
            }
        }
    }
    const std::size_t zone = pos + ((At(text, pos) == ' ') ? 1u : 0u);
    const char zoneMark = At(text, zone);
    if (zoneMark == 'z' || zoneMark == 'Z')
    {
        pos = zone + 1u;
    }
    else if (zoneMark == '+' || zoneMark == '-')
    {
        if (!DigitsAt(text, zone + 1u))
        {
            return false;
        }
        pos = zone + 1u + kTwoDigits;
        next = pos + ((At(text, pos) == ':') ? 1u : 0u);
        if (DigitsAt(text, next))
        {
            pos = next + kTwoDigits;
        }
    }
    return pos == text.size();
}

///
/// The date-time grammar of the generated client's parser, so the server
/// refuses exactly the strings that client cannot read: a signed year of
/// four to six digits, then RestOfDateTime. The year's length is the only
/// choice to try, so the work is linear in the text and the stack stays
/// flat. No calendar range check: the client has none either, it reads
/// 2026-02-30 as 2026-03-02.
///
inline bool IsDateTime(const std::string& text)
{
    const std::size_t sign = (At(text, 0u) == '+' || At(text, 0u) == '-') ? 1u : 0u;
    std::size_t digits = sign;
    while (IsDigit(At(text, digits)))
    {
        ++digits;
    }
    for (std::size_t year = kMinYearDigits; year <= kMaxYearDigits && sign + year <= digits; ++year)
    {
        if (RestOfDateTime(text, sign + year))
        {
            return true;
        }
    }
    return false;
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
