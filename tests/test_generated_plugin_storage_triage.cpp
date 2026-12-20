/**
 * @file       test_generated_plugin_storage_triage.cpp
 * @brief      Generated stub GET/UPDATE read triage — absence vs read failure
 * @date       2026-12-19
 *
 * Drives a regenerated generated plugin twin through RouteTyped and
 * HttpStatusForResult: TryGet NotFound stays 404 NOT_FOUND while a read
 * failure answers 500 STORAGE_ERROR instead of claiming the entity is absent.
 */

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <boost/beast/http/status.hpp>

#include "base/http_status_for_result.hpp"
#include "locations/generated/locations_plugin.hpp"
#include "singleton/CServiceLocator.hpp"
#include "singleton/HandlerResult.hpp"
#include "singleton/PluginManager.hpp"
#include "storage/IStorageEngine.hpp"

namespace
{

///
/// Scripted storage engine: TryGet answers the configured ReadResult so one
/// generated stub can be exercised against absence and read failure. Get
/// reports false so a regression back to the boolean contract surfaces as a
/// 404 during the read-failure cases.
///
class ScriptedReadEngine final : public IStorageEngine
{
public:
    ReadResult m_nextRead = ReadResult::NotFound;  ///< Result of every TryGet
    std::string m_storedValue;                     ///< Value returned on Found

    bool Put(const std::string& /*key*/, const std::string& /*value*/) noexcept override
    {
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

class GeneratedStorageTriageTest : public ::testing::Test
{
protected:
    ScriptedReadEngine m_engine;
    PluginManager m_pm;
    CServiceLocator m_locator;
    std::shared_ptr<LocationsPlugin> m_plugin;
    RequestContext m_ctx;

    void SetUp() override
    {
        m_locator.RegisterService(Fnv1a("PluginManager"), &m_pm);
        m_locator.RegisterService(Fnv1a("StorageEngine"), &m_engine);

        m_plugin = std::make_shared<LocationsPlugin>();
        ASSERT_TRUE(m_plugin->Initialize(m_locator));

        m_ctx.tenantId = "default";
        m_ctx.organizationId = "default";
        m_ctx.userId = "11111111111111111111111111111111";
    }

    static std::string EntityPath()
    {
        return "/api/v1/locations/11111111111111111111111111111111";
    }
};

TEST_F(GeneratedStorageTriageTest, StubGet_ReadFailureIsInternalError)
{
    m_engine.m_nextRead = ReadResult::Error;

    const HandlerResult result = m_pm.RouteTyped(m_ctx, "GET", EntityPath(), "");

    EXPECT_EQ(result.GetCategory(), ResultCategory::InternalError);
    EXPECT_EQ(genius::os::HttpStatusForResult(result), boost::beast::http::status::internal_server_error);
    EXPECT_NE(result.GetBody().find("STORAGE_ERROR"), std::string::npos) << result.GetBody();
}

TEST_F(GeneratedStorageTriageTest, StubGet_AbsenceIsNotFound)
{
    m_engine.m_nextRead = ReadResult::NotFound;

    const HandlerResult result = m_pm.RouteTyped(m_ctx, "GET", EntityPath(), "");

    EXPECT_EQ(result.GetCategory(), ResultCategory::NotFound);
    EXPECT_EQ(genius::os::HttpStatusForResult(result), boost::beast::http::status::not_found);
    EXPECT_NE(result.GetBody().find("NOT_FOUND"), std::string::npos) << result.GetBody();
}

TEST_F(GeneratedStorageTriageTest, StubGet_FoundReturnsStoredEntity)
{
    m_engine.m_nextRead = ReadResult::Found;
    m_engine.m_storedValue =
        R"({"id":"11111111111111111111111111111111","name":"store","organization_id":"default","tenant_id":"default"})";

    const HandlerResult result = m_pm.RouteTyped(m_ctx, "GET", EntityPath(), "");

    EXPECT_EQ(result.GetCategory(), ResultCategory::Success);
    EXPECT_EQ(genius::os::HttpStatusForResult(result), boost::beast::http::status::ok);
    EXPECT_EQ(result.GetBody(), m_engine.m_storedValue);
}

TEST_F(GeneratedStorageTriageTest, StubUpdate_ReadFailureIsInternalError)
{
    m_engine.m_nextRead = ReadResult::Error;

    const HandlerResult result = m_pm.RouteTyped(m_ctx, "PATCH", EntityPath(), "{}");

    EXPECT_EQ(result.GetCategory(), ResultCategory::InternalError);
    EXPECT_EQ(genius::os::HttpStatusForResult(result), boost::beast::http::status::internal_server_error);
    EXPECT_NE(result.GetBody().find("STORAGE_ERROR"), std::string::npos) << result.GetBody();
}

TEST_F(GeneratedStorageTriageTest, StubUpdate_AbsenceIsNotFound)
{
    m_engine.m_nextRead = ReadResult::NotFound;

    const HandlerResult result = m_pm.RouteTyped(m_ctx, "PATCH", EntityPath(), "{}");

    EXPECT_EQ(result.GetCategory(), ResultCategory::NotFound);
    EXPECT_EQ(genius::os::HttpStatusForResult(result), boost::beast::http::status::not_found);
    EXPECT_NE(result.GetBody().find("NOT_FOUND"), std::string::npos) << result.GetBody();
}

}  // namespace
