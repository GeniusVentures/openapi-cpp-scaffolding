/**
 * @file       test_generated_plugin_request_schema.cpp
 * @brief      Generated create/update handlers refuse a body the request schema does not allow
 * @date       2026-12-24
 *
 * Drives generated plugins through RouteTyped and
 * HttpStatusForResult with a recording storage engine: a refused body
 * answers 400 INVALID_REQUEST naming the field and the allowed values and
 * writes nothing, a valid body is stored, and a missing row still answers
 * 404 before the body is looked at.
 */

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <boost/beast/http/status.hpp>
#include <nlohmann/json.hpp>

#include "base/http_status_for_result.hpp"
#include "locations/generated/locations_plugin.hpp"
#include "operations/generated/operations_plugin.hpp"
#include "singleton/CServiceLocator.hpp"
#include "singleton/HandlerResult.hpp"
#include "singleton/PluginManager.hpp"
#include "storage/IStorageEngine.hpp"

namespace
{

using json = nlohmann::json;

constexpr const char* kTasksPath = "/api/v1/tasks";
constexpr const char* kTaskId = "11111111111111111111111111111111";
constexpr const char* kStoredTask =
    R"({"id":"11111111111111111111111111111111","title":"stored","status":"todo","priority":"low","tenant_id":"default","organization_id":"default","created_at":"2026-12-24T00:00:00Z","updated_at":"2026-12-24T00:00:00Z"})";

///
/// Recording storage engine: every Put is kept so a refusal can be proven to
/// have written nothing; TryGet answers the configured result.
///
class RecordingEngine final : public IStorageEngine
{
public:
    ReadResult m_nextRead = ReadResult::NotFound;  ///< Result of every TryGet
    std::string m_storedValue;                     ///< Value returned on Found
    std::vector<std::pair<std::string, std::string>> m_puts;  ///< Every Put

    bool Put(const std::string& key, const std::string& value) noexcept override
    {
        m_puts.emplace_back(key, value);
        return true;
    }

    bool Get(const std::string& /*key*/, std::string& /*value_out*/) noexcept override
    {
        return false;
    }

    ReadResult TryGet(const std::string& /*key*/, std::string& value_out) noexcept override
    {
        if (m_nextRead == ReadResult::Found)
        {
            value_out = m_storedValue;
        }
        return m_nextRead;
    }

    bool Delete(const std::string& /*key*/) noexcept override
    {
        return true;
    }

    std::vector<std::pair<std::string, std::string>> Scan(const std::string& /*prefix*/) noexcept override
    {
        return {};
    }

    bool WriteBatch(const std::vector<std::pair<std::string, std::string>>& /*puts*/,
                    const std::vector<std::string>& /*deletes*/) noexcept override
    {
        return true;
    }

    void RegisterChangeCallback(ChangeCallback /*callback*/) noexcept override {}
};

class GeneratedRequestSchemaTest : public ::testing::Test
{
protected:
    RecordingEngine m_engine;
    PluginManager m_pm;
    CServiceLocator m_locator;
    std::shared_ptr<OperationsPlugin> m_plugin;
    RequestContext m_ctx;

    void SetUp() override
    {
        m_locator.RegisterService(Fnv1a("PluginManager"), &m_pm);
        m_locator.RegisterService(Fnv1a("StorageEngine"), &m_engine);

        m_plugin = std::make_shared<OperationsPlugin>();
        ASSERT_TRUE(m_plugin->Initialize(m_locator));

        m_ctx.tenantId = "default";
        m_ctx.organizationId = "default";
        m_ctx.userId = "11111111111111111111111111111111";
    }

    HandlerResult Post(const std::string& body)
    {
        return m_pm.RouteTyped(m_ctx, "POST", kTasksPath, body);
    }

    HandlerResult Patch(const std::string& body)
    {
        return m_pm.RouteTyped(m_ctx, "PATCH", std::string(kTasksPath) + "/" + kTaskId, body);
    }

    void StoredTask()
    {
        m_engine.m_nextRead = ReadResult::Found;
        m_engine.m_storedValue = kStoredTask;
    }

    static void ExpectRefused(const HandlerResult& result, const std::string& message)
    {
        EXPECT_EQ(ResultCategory::InvalidArgument, result.GetCategory()) << result.GetBody();
        EXPECT_EQ(boost::beast::http::status::bad_request, genius::os::HttpStatusForResult(result));
        const json doc = json::parse(result.GetBody(), nullptr, false);
        ASSERT_TRUE(doc.is_object() && doc.contains("error")) << result.GetBody();
        EXPECT_EQ("INVALID_REQUEST", doc["error"].value("code", "")) << result.GetBody();
        EXPECT_EQ(message, doc["error"].value("message", "")) << result.GetBody();
    }
};

TEST_F(GeneratedRequestSchemaTest, LocationStatusIsCheckedBeforeCreateAndUpdate)
{
    LocationsPlugin locations;
    ASSERT_TRUE(locations.Initialize(m_locator));
    const std::string path = "/api/v1/locations";
    const std::string message = R"(status must be one of ["active", "inactive", "coming_soon"]; got "open")";

    ExpectRefused(m_pm.RouteTyped(m_ctx, "POST", path, R"({"name":"X","type":"store","status":"open"})"), message);
    EXPECT_TRUE(m_engine.m_puts.empty());

    const auto created = m_pm.RouteTyped(m_ctx, "POST", path, R"({"name":"X","type":"store","status":"active"})");
    ASSERT_EQ(boost::beast::http::status::created, genius::os::HttpStatusForResult(created));
    ASSERT_EQ(1u, m_engine.m_puts.size());
    m_engine.m_nextRead = ReadResult::Found;
    m_engine.m_storedValue = m_engine.m_puts.front().second;
    const std::string item = path + "/" + json::parse(m_engine.m_storedValue).at("id").get<std::string>();

    ExpectRefused(m_pm.RouteTyped(m_ctx, "PATCH", item, R"({"status":"open"})"), message);
    EXPECT_EQ(1u, m_engine.m_puts.size());
    const auto updated = m_pm.RouteTyped(m_ctx, "PATCH", item, R"({"status":"inactive"})");
    EXPECT_EQ(boost::beast::http::status::ok, genius::os::HttpStatusForResult(updated));
    ASSERT_EQ(2u, m_engine.m_puts.size());
    EXPECT_EQ("inactive", json::parse(m_engine.m_puts.back().second).value("status", ""));
}

TEST_F(GeneratedRequestSchemaTest, Create_RefusesEnumValueOutsideTheSpec)
{
    const HandlerResult result = Post(R"({"title":"t","status":"archived","priority":"low"})");

    ExpectRefused(result, R"(status must be one of ["todo", "in_progress", "blocked", "done", "cancelled"]; got "archived")");
    EXPECT_TRUE(m_engine.m_puts.empty()) << "A refused body must store nothing";
}

TEST_F(GeneratedRequestSchemaTest, Create_RefusesMissingRequiredField)
{
    const HandlerResult result = Post(R"({"status":"todo","priority":"low"})");

    ExpectRefused(result, "title is required");
    EXPECT_TRUE(m_engine.m_puts.empty()) << "A refused body must store nothing";
}

TEST_F(GeneratedRequestSchemaTest, Create_RefusesBodyThatIsNotAnObject)
{
    ASSERT_NO_THROW(ExpectRefused(Post("[1,2]"), "body must be a JSON object; got [1,2]"));
    EXPECT_TRUE(m_engine.m_puts.empty()) << "A refused body must store nothing";
}

TEST_F(GeneratedRequestSchemaTest, Create_StoresAValidBody)
{
    const HandlerResult result =
        Post(R"({"title":"t","status":"done","priority":"low","due_at":"2026-12-24T10:00:00Z","assignee_user_id":"11111111111111111111111111111111"})");

    EXPECT_EQ(ResultCategory::Success, result.GetCategory()) << result.GetBody();
    EXPECT_EQ(boost::beast::http::status::created, genius::os::HttpStatusForResult(result));
    ASSERT_EQ(1u, m_engine.m_puts.size());
    const json stored = json::parse(m_engine.m_puts.front().second, nullptr, false);
    EXPECT_EQ("done", stored.value("status", ""));
    EXPECT_EQ(std::string(kTaskId).size(), stored.value("id", "").size());
}

TEST_F(GeneratedRequestSchemaTest, Update_RefusesBadDateTimeAndWritesNothing)
{
    StoredTask();

    const HandlerResult result = Patch(R"({"due_at":"soon"})");

    ExpectRefused(result, R"(due_at must be a date-time string; got "soon")");
    EXPECT_TRUE(m_engine.m_puts.empty()) << "A refused body must store nothing";
}

TEST_F(GeneratedRequestSchemaTest, Update_RefusesBodyThatIsNotAnObject)
{
    StoredTask();

    ASSERT_NO_THROW(ExpectRefused(Patch("[1,2]"), "body must be a JSON object; got [1,2]"));
    EXPECT_TRUE(m_engine.m_puts.empty()) << "A refused body must store nothing";
}

TEST_F(GeneratedRequestSchemaTest, Update_EmptyBodyMergesAndStores)
{
    StoredTask();

    const HandlerResult result = Patch("{}");

    EXPECT_EQ(ResultCategory::Success, result.GetCategory()) << result.GetBody();
    EXPECT_EQ(boost::beast::http::status::ok, genius::os::HttpStatusForResult(result));
    ASSERT_EQ(1u, m_engine.m_puts.size());
    const json stored = json::parse(m_engine.m_puts.front().second, nullptr, false);
    EXPECT_EQ("todo", stored.value("status", ""));
}

TEST_F(GeneratedRequestSchemaTest, Update_MissingRowStaysNotFound)
{
    const HandlerResult result = Patch(R"({"status":"archived"})");

    EXPECT_EQ(ResultCategory::NotFound, result.GetCategory()) << result.GetBody();
    EXPECT_EQ(boost::beast::http::status::not_found, genius::os::HttpStatusForResult(result));
    EXPECT_TRUE(m_engine.m_puts.empty());
}

}  // namespace
