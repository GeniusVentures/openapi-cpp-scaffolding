/**
 * @file       test_row_access.cpp
 * @brief      RowAccess unit tests: tenant scoping, field filtering, projection
 * @date       2026-12-10
 * @author     GeniusVentures
 *
 * Covers the rules the generated CRUD stubs delegate to gnus::base:
 * tenant mismatch, the legacy "default" backfill (RowTenant and
 * BackfillTenantDefaults), the empty-tenant envelope, update/create field
 * filtering including the server-owned reserved-field guard, and response
 * projection including a nested page. Field lists mirror the shape of the
 * generated SpecConstants arrays (std::array<std::string_view, N>).
 */

#include "base/RowAccess.hpp"

#include <array>
#include <string>
#include <string_view>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace
{

/// User-shaped declared fields, as the generated model constants emit them.
constexpr std::array<std::string_view, 3> kUserCreateFields{
    "email", "display_name", "person_id"};
constexpr std::array<std::string_view, 4> kUserUpdateFields{
    "email", "display_name", "person_id", "role_ids"};
constexpr std::array<std::string_view, 5> kUserFields{
    "id", "tenant_id", "email", "display_name", "created_at"};
constexpr std::array<std::string_view, 2> kUserPageFields{"data", "pagination"};

nlohmann::json StoredUser(const std::string& tenant)
{
    nlohmann::json row;
    row["id"] = "user-1";
    row["tenant_id"] = tenant;
    row["email"] = "user@example.test";
    row["password_hash"] = "deadbeef";
    row["password_salt"] = "cafebabe";
    row["password_iterations"] = 100000;
    return row;
}

} // namespace

TEST(RowAccessTest, RowBelongsToTenant_MismatchIsFalse)
{
    const nlohmann::json row = StoredUser("default");
    EXPECT_FALSE(gnus::base::RowBelongsToTenant(row, "beta"));
    EXPECT_TRUE(gnus::base::RowBelongsToTenant(row, "default"));
}

TEST(RowAccessTest, RowTenant_MissingTenantBackfillsToDefault)
{
    nlohmann::json row = StoredUser("beta");
    row.erase("tenant_id");
    EXPECT_EQ(gnus::base::RowTenant(row), "default");
    EXPECT_TRUE(gnus::base::RowBelongsToTenant(row, "default"));
    EXPECT_FALSE(gnus::base::RowBelongsToTenant(row, "beta"));
}

TEST(RowAccessTest, RowBelongsToTenant_EmptyCallerTenantNeverMatches)
{
    const nlohmann::json row = StoredUser("");
    EXPECT_FALSE(gnus::base::RowBelongsToTenant(row, ""));
    EXPECT_EQ(gnus::base::RowTenant(row), "");
}

TEST(RowAccessTest, EmptyTenantError_IsTheUnauthorizedEnvelope)
{
    const nlohmann::json body =
        nlohmann::json::parse(gnus::base::EmptyTenantError());
    EXPECT_EQ(body["error"]["code"], "UNAUTHORIZED");
    EXPECT_FALSE(body["error"]["message"].get<std::string>().empty());
}

TEST(RowAccessTest, ParseRow_CorruptValueFailsClosed)
{
    EXPECT_EQ(gnus::base::ParseRow("not json {"), std::nullopt);
    EXPECT_EQ(gnus::base::ParseRow("[1,2]"), std::nullopt);
    const auto row = gnus::base::ParseRow(StoredUser("beta").dump());
    EXPECT_TRUE(row.has_value());
    // clang-tidy models value_or as safe; ASSERT on optionals is not modeled.
    const auto parsed = row.value_or(nlohmann::json::object());
    EXPECT_EQ(parsed["tenant_id"], "beta");
}

TEST(RowAccessTest, MergeDeclaredFields_UpdateCopiesOnlyDeclared)
{
    nlohmann::json row = StoredUser("beta");
    row["display_name"] = "Old Name";
    const nlohmann::json patch = nlohmann::json::parse(R"({
        "display_name": "New Name",
        "tenant_id": "default",
        "password_hash": "x",
        "password_salt": "y",
        "password_iterations": 1,
        "id": "forged",
        "created_at": "2000-01-01T00:00:00Z"
    })");
    gnus::base::MergeDeclaredFields(row, patch, kUserUpdateFields);
    EXPECT_EQ(row["display_name"], "New Name");
    EXPECT_EQ(row["tenant_id"], "beta");
    EXPECT_EQ(row["password_hash"], "deadbeef");
    EXPECT_EQ(row["password_salt"], "cafebabe");
    EXPECT_EQ(row["password_iterations"], 100000);
    EXPECT_EQ(row["id"], "user-1");
}

TEST(RowAccessTest, MergeDeclaredFields_CreateBuildsOnlyDeclared)
{
    const nlohmann::json body = nlohmann::json::parse(R"({
        "email": "beta@example.test",
        "display_name": "Beta",
        "tenant_id": "default",
        "password_hash": "x",
        "role_ids": ["r-1"]
    })");
    nlohmann::json row = nlohmann::json::object();
    gnus::base::MergeDeclaredFields(row, body, kUserCreateFields);
    // The caller's stamped fields overwrite whatever the copy produced.
    row["id"] = "stamped";
    row["tenant_id"] = "beta";
    EXPECT_EQ(row.size(), 4u);
    EXPECT_EQ(row["email"], "beta@example.test");
    EXPECT_EQ(row["display_name"], "Beta");
    EXPECT_EQ(row["tenant_id"], "beta");
    EXPECT_FALSE(row.contains("password_hash"));
    EXPECT_FALSE(row.contains("role_ids"));
}

TEST(RowAccessTest,
     MergeDeclaredFields_DeclaredReservedFieldsStayServerOwned)
{
    // A spec whose request schema declares the server-owned fields must
    // still not make them client-settable: the guard in MergeDeclaredFields
    // skips them even when the field list names them.
    constexpr std::array<std::string_view, 7> kLeakyUpdateFields{
        "display_name", "id", "tenant_id", "organization_id", "created_at",
        "updated_at", "deleted_at"};
    nlohmann::json row = StoredUser("beta");
    row["organization_id"] = "org-1";
    const nlohmann::json patch = nlohmann::json::parse(R"({
        "display_name": "New Name",
        "id": "forged",
        "tenant_id": "default",
        "organization_id": "evil",
        "created_at": "2000-01-01T00:00:00Z",
        "updated_at": "1999-01-01T00:00:00Z",
        "deleted_at": "2001-01-01T00:00:00Z"
    })");
    gnus::base::MergeDeclaredFields(row, patch, kLeakyUpdateFields);
    EXPECT_EQ(row["display_name"], "New Name");
    EXPECT_EQ(row["id"], "user-1");
    EXPECT_EQ(row["tenant_id"], "beta");
    EXPECT_EQ(row["organization_id"], "org-1");
    EXPECT_FALSE(row.contains("created_at"));
    EXPECT_FALSE(row.contains("updated_at"));
    // deleted_at is the soft-delete marker the response schemas project;
    // a client must not be able to set it either.
    EXPECT_FALSE(row.contains("deleted_at"));
}

TEST(RowAccessTest, BackfillTenantDefaults_FillsMissingTenancyFields)
{
    nlohmann::json legacy = StoredUser("beta");
    legacy.erase("tenant_id");
    gnus::base::BackfillTenantDefaults(legacy);
    EXPECT_EQ(legacy["tenant_id"], gnus::base::kDefaultTenant);
    EXPECT_EQ(legacy["organization_id"], gnus::base::kDefaultTenant);

    nlohmann::json stamped = StoredUser("beta");
    stamped["organization_id"] = "org-1";
    gnus::base::BackfillTenantDefaults(stamped);
    EXPECT_EQ(stamped["tenant_id"], "beta");
    EXPECT_EQ(stamped["organization_id"], "org-1");
}

TEST(RowAccessTest, MergeDeclaredFields_NonObjectSourceCopiesNothing)
{
    nlohmann::json row = StoredUser("beta");
    const nlohmann::json notAnObject = nlohmann::json::parse("[1,2,3]");
    gnus::base::MergeDeclaredFields(row, notAnObject, kUserUpdateFields);
    EXPECT_EQ(row["email"], "user@example.test");
}

TEST(RowAccessTest, ProjectDeclaredFields_StripsUndeclaredStoredFields)
{
    const nlohmann::json projected =
        gnus::base::ProjectDeclaredFields(StoredUser("beta"), kUserFields);
    EXPECT_EQ(projected.size(), 3u);
    EXPECT_EQ(projected["id"], "user-1");
    EXPECT_EQ(projected["tenant_id"], "beta");
    EXPECT_EQ(projected["email"], "user@example.test");
    EXPECT_FALSE(projected.contains("password_hash"));
    EXPECT_FALSE(projected.contains("password_salt"));
    EXPECT_FALSE(projected.contains("password_iterations"));
}

TEST(RowAccessTest, ProjectDeclaredFields_NestedPageProjectsItemsAndTopLevel)
{
    nlohmann::json page;
    nlohmann::json items = nlohmann::json::array();
    items.push_back(StoredUser("beta"));
    items.push_back(StoredUser("beta"));
    page["data"] = items;
    page["pagination"] = nlohmann::json::parse(R"({"limit":50,"has_more":false})");
    page["undeclared_top"] = "leak";

    const nlohmann::json projectedPage =
        gnus::base::ProjectDeclaredFields(page, kUserPageFields);
    ASSERT_TRUE(projectedPage.contains("data"));
    EXPECT_FALSE(projectedPage.contains("undeclared_top"));
    EXPECT_EQ(projectedPage["pagination"]["limit"], 50);
    for (const auto& item : projectedPage["data"])
    {
        const nlohmann::json projectedItem =
            gnus::base::ProjectDeclaredFields(item, kUserFields);
        EXPECT_EQ(projectedItem["tenant_id"], "beta");
        EXPECT_FALSE(projectedItem.contains("password_hash"));
        EXPECT_FALSE(projectedItem.contains("password_salt"));
    }
}

TEST(RowAccessTest, ProjectDeclaredFields_NoFieldsProjectsEmpty)
{
    const nlohmann::json projected =
        gnus::base::ProjectDeclaredFields(StoredUser("beta"),
                                          gnus::base::kNoFields);
    EXPECT_TRUE(projected.is_object());
    EXPECT_EQ(projected.size(), 0u);
}
