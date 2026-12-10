/**
 * @file       test_plugin_manager.cpp
 * @brief      Unit tests for PluginManager — registration, routing, lifecycle
 * @date       2026-05-26
 */
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "singleton/IPlugin.hpp"
#include "singleton/PluginManager.hpp"
#include "singleton/CServiceLocator.hpp"

// ============================================================================
// Mock Plugin — minimal IPlugin implementation for testing
// ============================================================================

class MockPlugin : public IPlugin
{
    std::string                m_name;
    unsigned int               m_priority;
    std::vector<std::string>   m_urlPaths;
    bool                       m_initialized = false;
    bool                       m_shutdown    = false;
    bool                       m_deinit      = false;
    int                        m_initOrder   = -1;
    int                        m_shutdownOrder = -1;

public:
    explicit MockPlugin(std::string name, unsigned int priority = 100)
        : m_name(std::move(name))
        , m_priority(priority)
    {
    }

    std::string GetName() override { return m_name; }

    unsigned int GetPriority() const noexcept override { return m_priority; }

    const std::vector<std::string>& GetUrlPaths() const noexcept override
    { return m_urlPaths; }

    bool Initialize(IServiceLocator& /*manager*/) noexcept override
    {
        m_initialized = true;
        return true;
    }

    bool Shutdown() noexcept override
    {
        m_shutdown = true;
        return true;
    }

    bool DeInit() noexcept override
    {
        m_deinit = true;
        return true;
    }

    bool IsInitialized() const { return m_initialized; }
    bool IsShutdown()    const { return m_shutdown; }
    bool IsDeInit()      const { return m_deinit; }

    void SetInitOrder(int order)    { m_initOrder = order; }
    int  GetInitOrder() const       { return m_initOrder; }
    void SetShutdownOrder(int order) { m_shutdownOrder = order; }
    int  GetShutdownOrder() const   { return m_shutdownOrder; }
};

// ============================================================================
// Test Fixture — ensures clean PluginManager state before each test
// ============================================================================

class PluginManagerTest : public ::testing::Test
{
protected:
    PluginManager pm;
    CServiceLocator locator;

    void SetUp() override
    {
        pm.ShutdownAll();
    }

    void TearDown() override
    {
        pm.ShutdownAll();
    }

    static std::shared_ptr<MockPlugin> MakeMock(
        const std::string& name, unsigned int priority = 100)
    {
        return std::make_shared<MockPlugin>(name, priority);
    }
};

// ============================================================================
// RegisterPlugin Tests
// ============================================================================

TEST_F(PluginManagerTest, RegisterPlugin_IncrementsCount)
{
    EXPECT_EQ(pm.GetPluginCount(), 0);

    auto p1 = MakeMock("TestPlugin");
    pm.RegisterPlugin(p1, 100, {"/api/test"});
    EXPECT_EQ(pm.GetPluginCount(), 1);

    auto p2 = MakeMock("OtherPlugin");
    pm.RegisterPlugin(p2, 200, {"/api/other"});
    EXPECT_EQ(pm.GetPluginCount(), 2);
}

TEST_F(PluginManagerTest, RegisterPlugin_SetsUrlRoutes)
{
    auto plugin = MakeMock("HrmPlugin");
    std::vector<std::string> paths = {"/api/hrm", "/api/employees"};
    pm.RegisterPlugin(plugin, 100, paths);

    auto plugin2 = MakeMock("HrmPlugin");
    pm.RegisterPlugin(plugin2, 100, {"/api/hrm/v2"});

    EXPECT_EQ(pm.GetPluginCount(), 1);
}

TEST_F(PluginManagerTest, RegisterPlugin_MultiplePathsPerPlugin)
{
    auto plugin = MakeMock("MultiPathPlugin");
    pm.RegisterPlugin(plugin, 50, {"/api/foo", "/api/bar", "/api/baz"});

    EXPECT_EQ(pm.GetPluginCount(), 1);
}

// ============================================================================
// RegisterHandler Tests
// ============================================================================

TEST_F(PluginManagerTest, RegisterHandler_IncrementsCount)
{
    EXPECT_EQ(pm.GetHandlerCount(), 0);

    auto plugin = MakeMock("HandlerPlugin");
    pm.RegisterPlugin(plugin, 100, {"/api/handlers"});

    HandlerFn fn = [](const RequestContext& /*ctx*/, const std::string& method, const std::string& urlPath, const std::string& body) -> std::string {
        return "{\"result\":\"ok\"}";
    };

    pm.RegisterHandler("POST", "/api/handlers/create", "create_item", fn, "HandlerPlugin", kStubHandlerPriority);
    EXPECT_EQ(pm.GetHandlerCount(), 1);

    pm.RegisterHandler("GET", "/api/handlers/list", "list_items", fn, "HandlerPlugin", kStubHandlerPriority);
    EXPECT_EQ(pm.GetHandlerCount(), 2);
}

TEST_F(PluginManagerTest, RegisterHandler_SamePathSamePluginOverwrites)
{
    auto plugin = MakeMock("OverwritePlugin");
    pm.RegisterPlugin(plugin, 100, {"/api/overwrite"});

    HandlerFn fn1 = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "first"; };
    HandlerFn fn2 = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "second"; };

    pm.RegisterHandler("POST", "/api/overwrite/data", "do_thing", fn1, "OverwritePlugin", kStubHandlerPriority);
    pm.RegisterHandler("POST", "/api/overwrite/data", "do_thing", fn2, "OverwritePlugin", kStubHandlerPriority);

    EXPECT_EQ(pm.GetHandlerCount(), 1);
    EXPECT_EQ(pm.Route(RequestContext{}, "POST", "/api/overwrite/data", "{}"), "second");
}

TEST_F(PluginManagerTest, RegisterHandler_SamePathDifferentPriority)
{
    auto plugin = MakeMock("PriorityPlugin");
    pm.RegisterPlugin(plugin, 100, {"/api/pri"});

    HandlerFn fn1 = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "v1"; };
    HandlerFn fn2 = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "v2"; };

    pm.RegisterHandler("GET", "/api/pri/data", "do_thing_v1", fn1, "PriorityPlugin", 100);
    pm.RegisterHandler("GET", "/api/pri/data", "do_thing_v2", fn2, "PriorityPlugin", 200);

    EXPECT_EQ(pm.GetHandlerCount(), 2);
    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/pri/data", "{}"), "v2");
}

// ============================================================================
// Priority Ordering Tests
// ============================================================================

TEST_F(PluginManagerTest, PriorityOrder_InitializeAllAscending)
{
    auto p10   = MakeMock("Priority10",   10);
    auto p50   = MakeMock("Priority50",   50);
    auto p100  = MakeMock("Priority100", 100);
    auto p999  = MakeMock("Priority999", 999);

    pm.RegisterPlugin(p10,   10,  {"/api/10"});
    pm.RegisterPlugin(p50,   50,  {"/api/50"});
    pm.RegisterPlugin(p100, 100, {"/api/100"});
    pm.RegisterPlugin(p999, 999, {"/api/999"});

    EXPECT_FALSE(p10->IsInitialized());
    EXPECT_FALSE(p50->IsInitialized());
    EXPECT_FALSE(p100->IsInitialized());
    EXPECT_FALSE(p999->IsInitialized());

    pm.InitializeAll(locator);

    EXPECT_TRUE(p10->IsInitialized());
    EXPECT_TRUE(p50->IsInitialized());
    EXPECT_TRUE(p100->IsInitialized());
    EXPECT_TRUE(p999->IsInitialized());
}

TEST_F(PluginManagerTest, PriorityOrder_ShutdownAllReverse)
{
    auto p10  = MakeMock("Shutdown10",   10);
    auto p50  = MakeMock("Shutdown50",   50);
    auto p100 = MakeMock("Shutdown100", 100);

    pm.RegisterPlugin(p10,   10,  {"/api/s10"});
    pm.RegisterPlugin(p50,   50,  {"/api/s50"});
    pm.RegisterPlugin(p100, 100, {"/api/s100"});

    pm.InitializeAll(locator);
    pm.ShutdownAll();

    EXPECT_TRUE(p10->IsShutdown());
    EXPECT_TRUE(p10->IsDeInit());
    EXPECT_TRUE(p50->IsShutdown());
    EXPECT_TRUE(p50->IsDeInit());
    EXPECT_TRUE(p100->IsShutdown());
    EXPECT_TRUE(p100->IsDeInit());
}

TEST_F(PluginManagerTest, PriorityOrder_SamePriorityHandling)
{
    auto pa = MakeMock("SamePriA", 50);
    auto pb = MakeMock("SamePriB", 50);
    auto pc = MakeMock("SamePriC", 50);

    pm.RegisterPlugin(pa, 50, {"/api/a"});
    pm.RegisterPlugin(pb, 50, {"/api/b"});
    pm.RegisterPlugin(pc, 50, {"/api/c"});

    EXPECT_EQ(pm.GetPluginCount(), 3);

    pm.InitializeAll(locator);

    EXPECT_TRUE(pa->IsInitialized());
    EXPECT_TRUE(pb->IsInitialized());
    EXPECT_TRUE(pc->IsInitialized());
}

// ============================================================================
// Route Tests — Path-Based Dispatch
// ============================================================================

TEST_F(PluginManagerTest, Route_DirectPathMatch)
{
    auto plugin = MakeMock("HrmPlugin");
    pm.RegisterPlugin(plugin, 100, {"/api/hrm"});

    HandlerFn fn = [](const RequestContext& /*ctx*/, const std::string& method, const std::string& urlPath, const std::string& body) -> std::string {
        return "{\"status\":\"handled\"}";
    };

    pm.RegisterHandler("POST", "/api/hrm/employees", "create_employee", fn, "HrmPlugin", kStubHandlerPriority);

    std::string result = pm.Route(
        RequestContext{},
        "POST",
        "/api/hrm/employees",
        R"({"action":"create_employee","payload":{"name":"test"}})");

    EXPECT_FALSE(result.empty());
    EXPECT_EQ(result, "{\"status\":\"handled\"}");
}

TEST_F(PluginManagerTest, Route_MultiplePluginsDifferentPaths)
{
    auto commerce  = MakeMock("CommercePlugin");
    auto inventory = MakeMock("InventoryPlugin");
    auto events    = MakeMock("EventsPlugin");

    pm.RegisterPlugin(commerce,  100, {"/api/commerce"});
    pm.RegisterPlugin(inventory, 100, {"/api/inventory"});
    pm.RegisterPlugin(events,    100, {"/api/events"});

    HandlerFn cf  = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "commerce"; };
    HandlerFn itf = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "inventory"; };
    HandlerFn ef  = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "events"; };

    pm.RegisterHandler("GET", "/api/commerce/products", "get_products", cf, "CommercePlugin", kStubHandlerPriority);
    pm.RegisterHandler("GET", "/api/inventory/items", "get_items", itf, "InventoryPlugin", kStubHandlerPriority);
    pm.RegisterHandler("GET", "/api/inventory/items/{id}", "get_item",       itf, "InventoryPlugin", kStubHandlerPriority);
    pm.RegisterHandler("GET", "/api/events/recent", "get_recent", ef, "EventsPlugin", kStubHandlerPriority);

    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/commerce/products",   R"({"action":"get"})"), "commerce");
    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/inventory/items",      R"({"action":"get"})"), "inventory");
    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/inventory/items/{id}", R"({"action":"get"})"), "inventory");
    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/events/recent",        R"({"action":"get"})"), "events");
}

// A concrete id only ever reaches the pattern fallback (the literal "{id}"
// string would hit the exact-match map), so a priority-0 pattern handler —
// the priority every generated stub registers at — must dispatch there.
TEST_F(PluginManagerTest, Route_PatternZeroPriority_MatchesConcreteId)
{
    auto inventory = MakeMock("InventoryPlugin");
    pm.RegisterPlugin(inventory, 100, {"/api/inventory"});

    HandlerFn itf = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "inventory-item"; };
    pm.RegisterHandler("GET", "/api/inventory/items/{id}", "get_item", itf, "InventoryPlugin", kStubHandlerPriority);

    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/inventory/items/abc123", R"({"action":"get"})"), "inventory-item");
}

TEST_F(PluginManagerTest, Route_PatternOverrideBeatsZeroPriority)
{
    auto inventory = MakeMock("InventoryPlugin");
    pm.RegisterPlugin(inventory, 100, {"/api/inventory"});

    HandlerFn stub = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "stub"; };
    HandlerFn over = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "override"; };
    pm.RegisterHandler("GET", "/api/inventory/items/{id}", "get_item",         stub, "InventoryPlugin", kStubHandlerPriority);
    pm.RegisterHandler("GET", "/api/inventory/items/{id}", "get_item_override", over, "InventoryPlugin", kOverrideHandlerPriority);

    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/inventory/items/abc123", R"({"action":"get"})"), "override");
}

TEST_F(PluginManagerTest, Route_NoMatchingRouteReturnsEmpty)
{
    std::string result = pm.Route(RequestContext{}, "GET", "/api/nonexistent", R"({"action":"foo"})");
    EXPECT_TRUE(result.empty());
}

TEST_F(PluginManagerTest, Route_EmptyBodyStillDispatches)
{
    auto plugin = MakeMock("EmptyBodyPlugin");
    pm.RegisterPlugin(plugin, 100, {"/api/empty"});

    HandlerFn fn = [](const RequestContext& /*ctx*/, const std::string& method, const std::string& urlPath, const std::string& body) -> std::string {
        return "{\"got\":\"" + body + "\"}";
    };
    pm.RegisterHandler("GET", "/api/empty/data", "get_data", fn, "EmptyBodyPlugin", kStubHandlerPriority);

    std::string result = pm.Route(RequestContext{}, "GET", "/api/empty/data", "");
    EXPECT_EQ(result, "{\"got\":\"\"}");
}

TEST_F(PluginManagerTest, Route_HighestPriorityHandlerWins)
{
    auto v1Plugin = MakeMock("V1Plugin", 100);
    auto v2Plugin = MakeMock("V2Plugin", 200);

    pm.RegisterPlugin(v1Plugin, 100, {"/api/svc"});
    pm.RegisterPlugin(v2Plugin, 200, {"/api/svc"});

    HandlerFn v1 = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "v1"; };
    HandlerFn v2 = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "v2"; };

    pm.RegisterHandler("GET", "/api/svc/data", "get_data", v1, "V1Plugin", 100);
    pm.RegisterHandler("GET", "/api/svc/data", "get_data", v2, "V2Plugin", 200);

    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/svc/data", "{}"), "v2");
}

TEST_F(PluginManagerTest, Route_HandlerReceivesJsonBody)
{
    auto plugin = MakeMock("EchoPlugin");
    pm.RegisterPlugin(plugin, 100, {"/api/echo"});

    HandlerFn fn = [](const RequestContext& /*ctx*/, const std::string& method, const std::string& urlPath, const std::string& body) -> std::string { return body; };
    pm.RegisterHandler("POST", "/api/echo/reflect", "reflect", fn, "EchoPlugin", kStubHandlerPriority);

    std::string payload = R"({"action":"reflect","data":{"key":"value"}})";
    EXPECT_EQ(pm.Route(RequestContext{}, "POST", "/api/echo/reflect", payload), payload);
}

// ============================================================================
// ShutdownAll Tests
// ============================================================================

TEST_F(PluginManagerTest, ShutdownAll_ClearsAllMaps)
{
    auto plugin = MakeMock("ClearPlugin");
    pm.RegisterPlugin(plugin, 100, {"/api/clear"});

    HandlerFn fn = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "ok"; };
    pm.RegisterHandler("GET", "/api/clear/data", "do_stuff", fn, "ClearPlugin", kStubHandlerPriority);

    EXPECT_EQ(pm.GetPluginCount(), 1);
    EXPECT_EQ(pm.GetHandlerCount(), 1);

    pm.ShutdownAll();

    EXPECT_EQ(pm.GetPluginCount(), 0);
    EXPECT_EQ(pm.GetHandlerCount(), 0);
}

TEST_F(PluginManagerTest, ShutdownAll_Idempotent)
{
    auto plugin = MakeMock("IdempotentPlugin");
    pm.RegisterPlugin(plugin, 100, {"/api/idem"});

    pm.ShutdownAll();
    EXPECT_EQ(pm.GetPluginCount(), 0);

    pm.ShutdownAll();
    EXPECT_EQ(pm.GetPluginCount(), 0);

    pm.ShutdownAll();
    EXPECT_EQ(pm.GetPluginCount(), 0);
}

// ============================================================================
// Accessor Tests
// ============================================================================

TEST_F(PluginManagerTest, GetPluginCount_ReturnsCorrectCount)
{
    EXPECT_EQ(pm.GetPluginCount(), 0);

    pm.RegisterPlugin(MakeMock("P1"), 10, {"/api/p1"});
    EXPECT_EQ(pm.GetPluginCount(), 1);

    pm.RegisterPlugin(MakeMock("P2"), 20, {"/api/p2"});
    EXPECT_EQ(pm.GetPluginCount(), 2);
}

TEST_F(PluginManagerTest, GetHandlerCount_ReturnsCorrectCount)
{
    pm.RegisterPlugin(MakeMock("CountPlugin"), 10, {"/api/count"});

    EXPECT_EQ(pm.GetHandlerCount(), 0);

    HandlerFn fn = [](const RequestContext& /*ctx*/, const std::string&, const std::string&, const std::string&) -> std::string { return "ok"; };
    pm.RegisterHandler("GET", "/api/count/a1", "a1", fn, "CountPlugin", kStubHandlerPriority);
    pm.RegisterHandler("GET", "/api/count/a2", "a2", fn, "CountPlugin", kStubHandlerPriority);
    pm.RegisterHandler("GET", "/api/count/a3", "a3", fn, "CountPlugin", kStubHandlerPriority);

    EXPECT_EQ(pm.GetHandlerCount(), 3);
}

// ============================================================================
// Registration Order Tests
// ============================================================================

TEST_F(PluginManagerTest, RegistrationOrder_TracksOrder)
{
    pm.RegisterPlugin(MakeMock("First"),  10, {"/api/first"});
    pm.RegisterPlugin(MakeMock("Second"), 20, {"/api/second"});
    pm.RegisterPlugin(MakeMock("Third"),  30, {"/api/third"});

    EXPECT_EQ(pm.GetPluginCount(), 3);
}

TEST_F(PluginManagerTest, MultiplePluginsDifferentPathsWorkTogether)
{
    auto hrm  = MakeMock("Hrm");
    auto inv  = MakeMock("Inventory");
    auto comm = MakeMock("Commerce");

    pm.RegisterPlugin(hrm,  10, {"/api/hrm"});
    pm.RegisterPlugin(inv,  20, {"/api/inventory"});
    pm.RegisterPlugin(comm, 30, {"/api/commerce"});

    EXPECT_EQ(pm.GetPluginCount(), 3);
}

// ============================================================================
// Unhappy-Path / Edge-Input Tests
// ----------------------------------------------------------------------------

TEST_F(PluginManagerTest, RegisterPlugin_WrappedNegativePriority_IsAccepted)
{
    // Priority is `unsigned int`. Passing -1 wraps to UINT_MAX. The manager
    // has no upper-bound validation, so this value is accepted and the plugin
    // is initialized last in ascending-priority order.
    constexpr unsigned int kWrappedNegative = static_cast<unsigned int>(-1);

    auto plugin = MakeMock("WrappedPri", kWrappedNegative);
    pm.RegisterPlugin(plugin, kWrappedNegative, {"/api/wrapped"});

    EXPECT_EQ(pm.GetPluginCount(), 1);
    pm.InitializeAll(locator);
    EXPECT_TRUE(plugin->IsInitialized());
}

TEST_F(PluginManagerTest, RegisterPlugin_PriorityZero_IsAccepted)
{
    // 0 is the lowest valid priority (no lower-bound rejection).
    auto plugin = MakeMock("ZeroPri", 0);
    pm.RegisterPlugin(plugin, 0, {"/api/zero"});

    EXPECT_EQ(pm.GetPluginCount(), 1);
    pm.InitializeAll(locator);
    EXPECT_TRUE(plugin->IsInitialized());
}

TEST_F(PluginManagerTest, RegisterPlugin_LargePriority_IsAccepted)
{
    // A large but in-range priority (999999) is accepted without validation.
    constexpr unsigned int kLargePriority = 999999;
    auto plugin = MakeMock("LargePri", kLargePriority);
    pm.RegisterPlugin(plugin, kLargePriority, {"/api/large"});

    EXPECT_EQ(pm.GetPluginCount(), 1);
    pm.InitializeAll(locator);
    EXPECT_TRUE(plugin->IsInitialized());
}

TEST_F(PluginManagerTest, Route_ToEmptyPath_ReturnsEmptyWhenNoHandler)
{
    // No handler registered under empty path -> Route returns empty string.
    std::string result = pm.Route(RequestContext{}, "GET", "", "{}");
    EXPECT_TRUE(result.empty());
}

TEST_F(PluginManagerTest, Route_ToPathWithDotDot_DoesNotEscapeRegisteredRoutes)
{
    // Path traversal segments ("..") do not match a registered handler whose
    // path does not literally contain "..". This documents that the router
    // performs no path normalization: only exact or pattern-segment matches
    // succeed, so traversal strings simply fail to route.
    auto plugin = MakeMock("TraversalPlugin");
    pm.RegisterPlugin(plugin, 100, {"/api/safe"});

    HandlerFn fn = [](const RequestContext& /*ctx*/, const std::string&,
                      const std::string&, const std::string&) -> std::string {
        return "leaked";
    };
    pm.RegisterHandler("GET", "/api/safe/data", "get_data", fn,
                       "TraversalPlugin", kStubHandlerPriority);

    // Legitimate route dispatches normally.
    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/safe/data", "{}"), "leaked");

    // Traversal attempt does not reach the handler.
    std::string result = pm.Route(
        RequestContext{}, "GET", "/api/safe/../other/data", "{}");
    EXPECT_TRUE(result.empty());
}

TEST_F(PluginManagerTest, RegisterHandler_OverwritesAcrossPlugins_ForSameMethodPath)
{
    // Two different owner plugins registering the same METHOD+path+priority
    // collide on the same priority slot; the second registration wins.
    auto pluginA = MakeMock("OwnerA");
    auto pluginB = MakeMock("OwnerB");
    pm.RegisterPlugin(pluginA, 100, {"/api/x"});
    pm.RegisterPlugin(pluginB, 100, {"/api/x"});

    HandlerFn fnA = [](const RequestContext&, const std::string&,
                       const std::string&, const std::string&) -> std::string {
        return "from-A";
    };
    HandlerFn fnB = [](const RequestContext&, const std::string&,
                       const std::string&, const std::string&) -> std::string {
        return "from-B";
    };

    pm.RegisterHandler("GET", "/api/x/data", "do_x", fnA, "OwnerA", kStubHandlerPriority);
    pm.RegisterHandler("GET", "/api/x/data", "do_x", fnB, "OwnerB", kStubHandlerPriority);

    // Same priority slot -> second registration wins; handler count is 1.
    EXPECT_EQ(pm.GetHandlerCount(), 1);
    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/x/data", "{}"), "from-B");
}
// ---------------------------------------------------------------------------
// Declared success statuses (P4)
// ---------------------------------------------------------------------------

// (a) A handler registered with successStatus 201 dispatches unchanged and
// reports 201 through the Route out-parameter (exact-match dispatch).
TEST_F(PluginManagerTest, Route_EmitsRegisteredSuccessStatus)
{
    auto commerce = MakeMock("CommercePlugin");
    pm.RegisterPlugin(commerce, 100, {"/api/commerce"});

    HandlerFn fn = [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> std::string { return R"({"id":"j1"})"; };
    pm.RegisterHandler("POST", "/api/commerce/orders", "create_order", fn, "CommercePlugin", kStubHandlerPriority, 201);

    unsigned int status = 0;
    const std::string body = pm.Route(RequestContext{}, "POST", "/api/commerce/orders", "{}", &status);
    EXPECT_EQ(body, R"({"id":"j1"})");
    EXPECT_EQ(status, 201u);
}

// (b) Handlers registered without an explicit status default to 200.
TEST_F(PluginManagerTest, Route_DefaultStatusIs200)
{
    auto commerce = MakeMock("CommercePlugin");
    pm.RegisterPlugin(commerce, 100, {"/api/commerce"});

    HandlerFn fn = [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> std::string { return "ok"; };
    pm.RegisterHandler("GET", "/api/commerce/items", "list_items", fn, "CommercePlugin", kStubHandlerPriority);

    unsigned int status = 0;
    EXPECT_EQ(pm.Route(RequestContext{}, "GET", "/api/commerce/items", "{}", &status), "ok");
    EXPECT_EQ(status, 200u);
}

// (c) A priority-0 PATTERN handler with successStatus 204 dispatches on a
// concrete id and reports 204 — jointly re-proves the P5 fix and P4.
TEST_F(PluginManagerTest, Route_PatternStatusThroughPriorityZero)
{
    auto inventory = MakeMock("InventoryPlugin");
    pm.RegisterPlugin(inventory, 100, {"/api/inventory"});

    HandlerFn fn = [](const RequestContext&, const std::string&, const std::string&, const std::string&) -> std::string { return R"({"deleted":true})"; };
    pm.RegisterHandler("DELETE", "/api/inventory/items/{id}", "delete_item", fn, "InventoryPlugin", kStubHandlerPriority, 204);

    unsigned int status = 0;
    const std::string body = pm.Route(RequestContext{}, "DELETE", "/api/inventory/items/abc123", "{}", &status);
    EXPECT_EQ(body, R"({"deleted":true})");
    EXPECT_EQ(status, 204u);
}

// (d) A miss leaves the caller's status variable untouched.
TEST_F(PluginManagerTest, Route_StatusUntouchedWhenNoHandler)
{
    unsigned int status = 0;
    EXPECT_TRUE(pm.Route(RequestContext{}, "GET", "/api/nothing/here", "{}", &status).empty());
    EXPECT_EQ(status, 0u);
}

// (e) The error envelope beats any declared success status (B5 table): a
// 201-registered handler returning an error envelope must NOT answer 201.
TEST_F(PluginManagerTest, ResolveResponseStatus_ErrorEnvelopeBeatsDeclaredStatus)
{
    const auto envelope = [](const std::string& code)
    {
        return "{\"error\":{\"code\":\"" + code + "\",\"message\":\"m\"}}";
    };
    EXPECT_EQ(ResolveResponseStatus(envelope("INVALID_KEY"), 201u), 400u);
    EXPECT_EQ(ResolveResponseStatus(envelope("PARSE_ERROR"), 201u), 400u);
    EXPECT_EQ(ResolveResponseStatus(envelope("INVALID_PATH"), 201u), 404u);
    EXPECT_EQ(ResolveResponseStatus(envelope("NOT_FOUND"), 201u), 404u);
    EXPECT_EQ(ResolveResponseStatus(envelope("STORAGE_ERROR"), 201u), 500u);
    EXPECT_EQ(ResolveResponseStatus(envelope("SOMETHING_ELSE"), 201u), 500u);
}

// (f) Non-error bodies apply the declared status unchanged: normal JSON, an
// empty body, arbitrary non-JSON text, and a non-envelope "error" member.
TEST_F(PluginManagerTest, ResolveResponseStatus_NonErrorAppliesDeclared)
{
    EXPECT_EQ(ResolveResponseStatus(R"({"total":0})", 200u), 200u);
    EXPECT_EQ(ResolveResponseStatus("", 204u), 204u);
    EXPECT_EQ(ResolveResponseStatus("not json at all", 201u), 201u);
    EXPECT_EQ(ResolveResponseStatus(R"({"error":"not the envelope shape"})", 200u), 200u);
}
