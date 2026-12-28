/**
 * @file       PluginManager.cpp
 * @brief      Plugin lifecycle, URL routing, and handler dispatch implementation
 * @date       2026-05-25
 * @author     Kenneth L. Hurley
 */

#include "PluginManager.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <spdlog/spdlog.h>

#include "Platform.hpp"
#include "singleton/fnv1a.hpp"

using genius::os::DllHandle;
using genius::os::LoadDll;
using genius::os::UnloadDll;
using genius::os::GetSymbol;
using genius::os::IsSharedLibrary;

void PluginManager::RegisterPlugin(std::shared_ptr<IPlugin>       plugin,
                                    unsigned int                    priority,
                                    const std::vector<std::string>& urlPaths)
{
    if (!plugin)
    {
        SPDLOG_ERROR("PluginManager::RegisterPlugin — null plugin rejected");
        return;
    }

    const std::string pluginName = plugin->GetName();

    if (m_plugins.find(pluginName) != m_plugins.end())
    {
        SPDLOG_WARN("PluginManager::RegisterPlugin — duplicate plugin '{}' rejected",
                    pluginName);
        return;
    }

    PluginEntry entry;
    entry.plugin   = std::move(plugin);
    entry.urlPaths = urlPaths;
    entry.dlHandle = nullptr;

    m_plugins[pluginName] = entry;

    m_initQueue.insert({priority, pluginName});
    m_registrationOrder.push_back(pluginName);

    SPDLOG_DEBUG("Registered plugin '{}' with {} path(s), priority {}",
                 pluginName, urlPaths.size(), priority);
}

void PluginManager::StoreHandler(const std::string& method,
                                 const std::string& urlPath,
                                 const std::string& functionName,
                                 HandlerEntry entry,
                                 const std::string& ownerPluginName,
                                 unsigned int priority)
{
    const bool hasHandler = entry.isTyped ? static_cast<bool>(entry.typedFn) : static_cast<bool>(entry.legacyFn);
    if (!hasHandler)
    {
        SPDLOG_ERROR("PluginManager::{} — null handler rejected ({})",
                     entry.isTyped ? "RegisterTypedHandler" : "RegisterHandler",
                     functionName);
        return;
    }

    entry.method          = method;
    entry.ownerPluginName = ownerPluginName;
    entry.functionName    = functionName;
    entry.hash            = gnus::hash::Fnv1a(functionName);

    // Key is "METHOD /path" for exact match lookup
    std::string key = method + " " + urlPath;
    m_handlers[key][priority] = entry;

    // Also store in the pattern list for fallback matching. A re-registration
    // of the same method+pattern+priority replaces the existing entry so a
    // pattern-dispatched request ({param} routes) serves the newest handler,
    // exactly like the exact-match map above.
    auto patternIt = std::find_if(m_patternHandlers.begin(), m_patternHandlers.end(),
                                  [&](const PatternEntry& candidate)
                                  {
                                      return candidate.method == method
                                          && candidate.pattern == urlPath
                                          && candidate.priority == priority;
                                  });
    if (patternIt != m_patternHandlers.end())
    {
        patternIt->handler = std::move(entry);
    }
    else
    {
        m_patternHandlers.push_back({method, urlPath, priority, std::move(entry)});
    }

    SPDLOG_DEBUG("Registered handler {} {} -> {} (priority {}, owner: {})",
                 method, urlPath, functionName, priority, ownerPluginName);
}

void PluginManager::RegisterHandler(const std::string& method,
                                    const std::string& urlPath,
                                    const std::string& functionName,
                                    const HandlerFn& fn,
                                    const std::string& ownerPluginName,
                                    unsigned int priority)
{
    HandlerEntry entry;
    entry.legacyFn = fn;
    entry.isTyped = false;
    StoreHandler(method, urlPath, functionName, std::move(entry), ownerPluginName, priority);
}

void PluginManager::RegisterTypedHandler(const std::string& method,
                                         const std::string& urlPath,
                                         const std::string& functionName,
                                         const TypedHandlerFn& fn,
                                         const std::string& ownerPluginName,
                                         unsigned int priority)
{
    HandlerEntry entry;
    entry.typedFn = fn;
    entry.isTyped = true;
    StoreHandler(method, urlPath, functionName, std::move(entry), ownerPluginName, priority);
}

void PluginManager::LoadAllPlugins(const std::string& pluginDir)
{
    using CreatePluginFn = IPlugin* (*)();

    SPDLOG_INFO("Scanning for plugins in: {}", pluginDir);

    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(pluginDir, ec))
    {
        if (ec)
        {
            break;
        }

        if (!entry.is_regular_file() && !entry.is_symlink())
        {
            continue;
        }

        const auto filename = entry.path().filename().string();
        if (!IsSharedLibrary(filename))
        {
            continue;
        }

        const std::string fullPath = entry.path().string();
        DllHandle handle = LoadDll(fullPath.c_str());
        if (handle == nullptr)
        {
            SPDLOG_ERROR("Failed to load plugin library '{}'", fullPath);
            continue;
        }

        auto createFn = reinterpret_cast<CreatePluginFn>(
            GetSymbol(handle, "CreatePlugin"));
        if (createFn == nullptr)
        {
            SPDLOG_WARN("Plugin library '{}' has no CreatePlugin symbol — skipped",
                        fullPath);
            continue;
        }

        IPlugin* rawPlugin = createFn();
        if (rawPlugin == nullptr)
        {
            SPDLOG_ERROR("CreatePlugin() returned null for plugin library '{}'",
                         fullPath);
            continue;
        }

        auto plugin = std::shared_ptr<IPlugin>(rawPlugin);
        RegisterPlugin(plugin, plugin->GetPriority(), plugin->GetUrlPaths());
        auto it = m_plugins.find(plugin->GetName());
        if (it != m_plugins.end())
        {
            it->second.dlHandle = static_cast<void*>(handle);
        }
    }
}

void PluginManager::InitializeAll(IServiceLocator& manager)
{
    for (const auto& kv : m_initQueue)
    {
        const auto& pluginName = kv.second;
        auto it = m_plugins.find(pluginName);
        if (it != m_plugins.end() && it->second.plugin)
        {
            it->second.plugin->Initialize(manager);
        }
    }
}

void PluginManager::ShutdownAll(std::function<void()> beforeUnload)
{
    SPDLOG_INFO("Shutting down {} plugin(s)...", m_plugins.size());

    for (auto it = m_initQueue.rbegin(); it != m_initQueue.rend(); ++it)
    {
        const auto& pluginName = it->second;
        auto pit = m_plugins.find(pluginName);
        if (pit != m_plugins.end() && pit->second.plugin)
        {
            pit->second.plugin->Shutdown();
            pit->second.plugin->DeInit();
        }
    }

    if (beforeUnload)
    {
        beforeUnload();
        // Drop it before the plugins go: its code may live in one of them.
        beforeUnload = nullptr;
    }

    for (auto& kv : m_handlers)
    {
        auto& priorityMap = kv.second;
        auto it = priorityMap.begin();
        while (it != priorityMap.end())
        {
            if (m_plugins.find(it->second.ownerPluginName) == m_plugins.end())
            {
                it = priorityMap.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }

    // Destroy plugin shared_ptrs while .dylib code is still loaded,
    // then dlclose the handles.
    std::vector<DllHandle> handles;
    for (auto& kv : m_plugins)
    {
        if (kv.second.dlHandle != nullptr)
        {
            handles.push_back(static_cast<DllHandle>(kv.second.dlHandle));
        }
    }

    m_plugins.clear();
    m_handlers.clear();
    m_patternHandlers.clear();
    m_initQueue.clear();
    m_registrationOrder.clear();

    for (auto handle : handles)
    {
        UnloadDll(handle);
    }
}

bool PluginManager::MatchesPattern(const std::string& pattern,
                                    const std::string& requestPath)
{
    // Split both by '/' and compare segment by segment
    size_t pi = 0;
    size_t ri = 0;
    while (pi < pattern.size() && ri < requestPath.size())
    {
        // Find next segment in pattern
        size_t pNext = pattern.find('/', pi);
        if (pNext == std::string::npos)
        {
            pNext = pattern.size();
        }
        std::string pSeg = pattern.substr(pi, pNext - pi);

        // Find next segment in request
        size_t rNext = requestPath.find('/', ri);
        if (rNext == std::string::npos)
        {
            rNext = requestPath.size();
        }
        std::string rSeg = requestPath.substr(ri, rNext - ri);

        // If pattern segment is not a param, must match exactly
        if (!(pSeg.size() >= 2 && pSeg.front() == '{' && pSeg.back() == '}'))
        {
            if (pSeg != rSeg)
            {
                return false;
            }
        }
        else
        {
            // Param segment: must be non-empty
            if (rSeg.empty())
            {
                return false;
            }
        }

        pi = pNext + (pNext < pattern.size() ? 1 : 0);
        ri = rNext + (rNext < requestPath.size() ? 1 : 0);
    }

    // Both must be fully consumed
    return pi >= pattern.size() && ri >= requestPath.size();
}

const PluginManager::HandlerEntry* PluginManager::FindHandler(const std::string& method,
                                                              const std::string& urlPath) const
{
    // Try exact match first: "METHOD /path"
    std::string key = method + " " + urlPath;
    auto handlerIt = m_handlers.find(key);
    if (handlerIt != m_handlers.end() && !handlerIt->second.empty())
    {
        return &handlerIt->second.rbegin()->second;
    }

    // Fallback: pattern matching
    const HandlerEntry* bestMatch = nullptr;
    unsigned int bestPriority = 0;

    for (const auto& pe : m_patternHandlers)
    {
        if (pe.method != method)
        {
            continue;
        }
        if (!MatchesPattern(pe.pattern, urlPath))
        {
            continue;
        }
        // First matching pattern wins among equal priorities; any priority —
        // including stub priority 0 — must be selectable (regression: the
        // strict `>` against an initial bestPriority of 0 made every
        // generated by-id stub route undispatchable).
        if (bestMatch == nullptr || pe.priority > bestPriority)
        {
            bestPriority = pe.priority;
            bestMatch = &pe.handler;
        }
    }

    return bestMatch;
}

HandlerResult PluginManager::RouteTyped(const RequestContext& ctx,
                                        const std::string& method,
                                        const std::string& urlPath,
                                        const std::string& jsonBody)
{
    const HandlerEntry* handler = FindHandler(method, urlPath);
    if (handler == nullptr)
    {
        return HandlerResult::Failure(ResultCategory::NotFound, "");
    }
    if (handler->isTyped)
    {
        return handler->typedFn(ctx, method, urlPath, jsonBody);
    }
    return HandlerResult::LegacyBody(handler->legacyFn(ctx, method, urlPath, jsonBody));
}

std::string PluginManager::Route(const RequestContext& ctx,
                                 const std::string& method,
                                 const std::string& urlPath,
                                 const std::string& jsonBody)
{
    return RouteTyped(ctx, method, urlPath, jsonBody).GetBody();
}

size_t PluginManager::GetPluginCount() const noexcept
{
    return m_plugins.size();
}

size_t PluginManager::GetHandlerCount() const noexcept
{
    size_t count = 0;
    for (const auto& kv : m_handlers)
    {
        count += kv.second.size();
    }
    return count;
}
