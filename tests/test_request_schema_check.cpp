/**
 * @file       test_request_schema_check.cpp
 * @brief      Request body checked against the operation's request schema
 * @date       2026-12-24
 *
 * One case per kind of refusal the helper makes (enum value, JSON type,
 * integer with a fraction, date-time outside the client's grammar, null
 * where the spec has no nullable, missing required field on create, body
 * that is not an object, nested object, array item) and per kind that must
 * pass (32 hex id, null where allowed, second-resolution and zone-less
 * date-times, a fraction of any length, unknown key, integral float, empty
 * update body).
 */

#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "base/request_schema_check.hpp"

namespace
{

using json = nlohmann::json;

///
/// The shape a generated create schema has: required fields, a string enum,
/// every JSON type, a date-time, a nullable uuid, a nested object, arrays
/// and a free-form object. The same text the generator emits for an
/// operation.
///
constexpr const char* kTaskSchema = R"json({"type":"object","required":["title","status"],"properties":{"title":{"type":"string"},"status":{"type":"string","enum":["todo","done"]},"count":{"type":"integer"},"ratio":{"type":"number"},"flag":{"type":"boolean"},"due_at":{"type":"string","format":"date-time"},"assignee_id":{"type":"string","format":"uuid","nullable":true},"email":{"type":"string","format":"email"},"tags":{"type":"array","items":{"type":"string"}},"price":{"type":"object","required":["amount"],"properties":{"amount":{"type":"integer"},"currency":{"type":"string"}}},"items":{"type":"array","items":{"type":"object","properties":{"seat":{"type":"integer","nullable":true},"note":{"type":"string"}}}},"meta":{"type":"object"}}})json";

constexpr const char* kHexId = "11111111111111111111111111111111";
constexpr std::size_t kLongFractionDigits = 100000;  // Exhausts a backtracking matcher's stack

std::optional<std::string> Check(const json& body,
                                 bool requireRequired = false,
                                 const char* schema = kTaskSchema)
{
    return genius::os::CheckRequestSchema(schema, body, requireRequired);
}

void ExpectPasses(const json& body,
                  bool requireRequired = false,
                  const char* schema = kTaskSchema)
{
    const std::optional<std::string> refusal = Check(body, requireRequired, schema);
    EXPECT_FALSE(refusal.has_value()) << (refusal ? *refusal : std::string());
}

void ExpectRefusal(const std::string& message,
                   const json& body,
                   bool requireRequired = false,
                   const char* schema = kTaskSchema)
{
    const std::optional<std::string> refusal = Check(body, requireRequired, schema);
    EXPECT_EQ(message, refusal.value_or(""));
}

TEST(RequestSchemaCheckTest, EnumValueTheSpecDoesNotListIsRefused)
{
    ExpectRefusal(R"(status must be one of ["todo", "done"]; got "archived")",
                  json{{"title", "t"}, {"status", "archived"}});
}

TEST(RequestSchemaCheckTest, EnumOfOtherJsonTypesComparesByValue)
{
    constexpr const char* kLevelSchema =
        R"json({"type":"object","properties":{"level":{"type":"integer","enum":[1,2,3]}}})json";

    ExpectRefusal("level must be one of [1, 2, 3]; got 4", json{{"level", 4}}, false, kLevelSchema);
    ExpectPasses(json{{"level", 2}}, false, kLevelSchema);
}

TEST(RequestSchemaCheckTest, TypeIsCheckedBeforeTheEnum)
{
    ExpectRefusal("status must be a string; got 5", json{{"status", 5}});
}

TEST(RequestSchemaCheckTest, StringFieldTakesOnlyAString)
{
    ExpectRefusal("title must be a string; got 5", json{{"title", 5}});
}

TEST(RequestSchemaCheckTest, IntegerFieldTakesNoFraction)
{
    ExpectRefusal("count must be an integer; got 2.5", json{{"count", 2.5}});
    ExpectRefusal(R"(count must be an integer; got "two")", json{{"count", "two"}});
}

TEST(RequestSchemaCheckTest, BooleanNumberArrayAndObjectFieldsTakeTheirType)
{
    ExpectRefusal(R"(flag must be a boolean; got "yes")", json{{"flag", "yes"}});
    ExpectRefusal(R"(ratio must be a number; got "2")", json{{"ratio", "2"}});
    ExpectRefusal(R"(tags must be an array; got "a")", json{{"tags", "a"}});
    ExpectRefusal("price must be an object; got 5", json{{"price", 5}});
}

TEST(RequestSchemaCheckTest, DateTimeOutsideTheClientGrammarIsRefused)
{
    ExpectRefusal(R"(due_at must be a date-time string; got "yesterday")",
                  json{{"due_at", "yesterday"}});
    ExpectRefusal(R"(due_at must be a date-time string; got "15/09/2026")",
                  json{{"due_at", "15/09/2026"}});
}

TEST(RequestSchemaCheckTest, NullWhereTheSpecHasNoNullableIsRefused)
{
    ExpectRefusal("title must not be null", json{{"title", nullptr}});
    ExpectRefusal("tags[1] must not be null", json{{"tags", json::array({"a", nullptr})}});
}

TEST(RequestSchemaCheckTest, RequiredFieldIsRefusedOnCreateOnly)
{
    ExpectRefusal("title is required", json{{"status", "todo"}}, true);
    ExpectPasses(json{{"status", "todo"}}, false);
}

TEST(RequestSchemaCheckTest, BodyThatIsNotAnObjectIsRefused)
{
    ExpectRefusal("body must be a JSON object; got [1,2]", json{1, 2});
    ExpectRefusal(R"(body must be a JSON object; got "text")", json("text"));
    ExpectRefusal("body must be a JSON object; got null", json(nullptr));
}

TEST(RequestSchemaCheckTest, NestedObjectFieldIsRefusedByPath)
{
    ExpectRefusal(R"(price.amount must be an integer; got "ten")",
                  json{{"price", json{{"amount", "ten"}}}});
    ExpectRefusal("price.amount is required",
                  json{{"title", "t"}, {"status", "todo"}, {"price", json::object()}}, true);
}

TEST(RequestSchemaCheckTest, ArrayItemIsRefusedByIndex)
{
    ExpectRefusal("tags[1] must be a string; got 5", json{{"tags", json::array({"a", 5})}});
    ExpectRefusal(R"(items[0].seat must be an integer; got "two")",
                  json{{"items", json::array({json{{"seat", "two"}}})}});
}

TEST(RequestSchemaCheckTest, ThirtyTwoHexIdPasses)
{
    ExpectPasses(json{{"assignee_id", kHexId}});
}

TEST(RequestSchemaCheckTest, NullWhereTheSpecAllowsItPasses)
{
    ExpectPasses(json{{"assignee_id", nullptr}});
    ExpectPasses(json{{"items", json::array({json{{"seat", nullptr}}})}});
}

TEST(RequestSchemaCheckTest, DateTimesTheClientCanParsePass)
{
    ExpectPasses(json{{"due_at", "2026-09-15T00:00:00Z"}});
    ExpectPasses(json{{"due_at", "2026-09-15T00:00:00"}});
    ExpectPasses(json{{"due_at", "2026-09-15"}});
    ExpectPasses(json{{"due_at", "2026-09-15 10:30"}});
    ExpectPasses(json{{"due_at", "2026-09-15T10:30:00.123Z"}});
    ExpectPasses(json{{"due_at", "2026-09-15T10:30:00+05:30"}});
    ExpectPasses(json{{"due_at", "2024-02-29"}});
    ExpectPasses(json{{"due_at", "20260915T132700"}});
    ExpectPasses(json{{"due_at", "2026-09-15 13:27:00,123Z"}});
    ExpectPasses(json{{"due_at", "-123450101 00:00:00 Z"}});
}

TEST(RequestSchemaCheckTest, LongFractionPasses)
{
    ExpectPasses(json{{"due_at", "2026-12-24T10:00:00." + std::string(kLongFractionDigits, '1') + "Z"}});
}

TEST(RequestSchemaCheckTest, LongFractionWithABadTailIsRefused)
{
    const std::string text = "2026-12-24T10:00:00." + std::string(kLongFractionDigits, '1') + "X";

    ExpectRefusal(R"(due_at must be a date-time string; got ")" + text + R"(")", json{{"due_at", text}});
}

TEST(RequestSchemaCheckTest, UnknownKeyIsIgnored)
{
    ExpectPasses(json{{"title", "t"},
                      {"status", "todo"},
                      {"whatever", json{{"nested", json::array({1, nullptr})}}}},
                 true);
}

TEST(RequestSchemaCheckTest, IntegralFloatPassesAsInteger)
{
    ExpectPasses(json{{"count", 2.0}});
}

TEST(RequestSchemaCheckTest, EmptyUpdateBodyPasses)
{
    ExpectPasses(json::object(), false);
}

TEST(RequestSchemaCheckTest, FormatsTheClientDoesNotDecodeAreNotEnforced)
{
    ExpectPasses(json{{"email", "not-an-address"}});
}

TEST(RequestSchemaCheckTest, FreeFormObjectTakesAnyContent)
{
    ExpectPasses(json{{"meta", json{{"anything", json::array({1, json{{"x", nullptr}}})}}}});
    // Typed properties next to additionalProperties: the typed ones still count,
    // the extra key is kept as today.
    ExpectPasses(json{{"items", json::array({json{{"seat", 2}, {"custom", "x"}}})}});
}

TEST(RequestSchemaCheckTest, ValidCreateBodyPasses)
{
    const json body = {{"title", "t"},
                       {"status", "done"},
                       {"count", 3},
                       {"ratio", 1.5},
                       {"flag", false},
                       {"due_at", "2026-12-24T10:00:00Z"},
                       {"assignee_id", kHexId},
                       {"tags", {"a", "b"}},
                       {"price", {{"amount", 5}, {"currency", "USD"}}}};
    ExpectPasses(body, true);
}

}  // namespace
