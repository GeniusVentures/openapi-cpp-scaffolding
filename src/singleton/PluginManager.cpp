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
#include <nlohmann/json.hpp>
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

    for (const auto& path : urlPaths)
    {
        m_routes[path] = pluginName;
    }

    m_initQueue.insert({priority, pluginName});
    m_registrationOrder.push_back(pluginName);

    SPDLOG_DEBUG("Registered plugin '{}' with {} path(s), priority {}",
                 pluginName, urlPaths.size(), priority);
}

void PluginManager::RegisterHandler(const std::string& method,
                                     const std::string& urlPath,
                                     const std::string& functionName,
                                     const HandlerFn&   fn,
                                     const std::string& ownerPluginName,
                                     unsigned int       priority,
                                     unsigned int       successStatus)
{
    if (!fn)
    {
        SPDLOG_ERROR("PluginManager::RegisterHandler — null handler rejected ({})",
                     functionName);
        return;
    }

    HandlerEntry entry;
    entry.fn              = fn;
    entry.method          = method;
    entry.ownerPluginName = ownerPluginName;
    entry.functionName    = functionName;
    entry.hash            = gnus::hash::Fnv1a(functionName);
    entry.successStatus   = successStatus;

    // Key is "METHOD /path" for exact match lookup
    std::string key = method + " " + urlPath;
    m_handlers[key][priority] = entry;

    // Also store in pattern list for fallback matching
    m_patternHandlers.push_back({method, urlPath, priority, entry});

    SPDLOG_DEBUG("Registered handler {} {} -> {} (priority {}, owner: {})",
                 method, urlPath, functionName, priority, ownerPluginName);
}

void PluginManager::LoadAllPlugins(const std::string& pluginDir)
{
    using CreatePluginFn = IPlugin* (*)();

    SPDLOG_INFO("Scanning for plugins in: {}", pluginDir);

    std::error_code ec;
    auto it = std::filesystem::directory_iterator(pluginDir, ec);
    if (ec)
    {
        SPDLOG_ERROR("Plugin directory '{}' cannot be iterated: {}",
                     pluginDir, ec.message());
        return;
    }
    const auto end = std::filesystem::directory_iterator();
    for (; it != end; it.increment(ec))
    {
        if (ec)
        {
            break;
        }

        const auto& entry = *it;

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
            SPDLOG_WARN("Failed to load plugin '{}': dlopen returned null", fullPath);
            continue;
        }

        auto createFn = reinterpret_cast<CreatePluginFn>(
            GetSymbol(handle, "CreatePlugin"));
        if (createFn == nullptr)
        {
            SPDLOG_WARN("Plugin '{}' missing CreatePlugin symbol - skipping", fullPath);
            UnloadDll(handle);
            continue;
        }

        IPlugin* rawPlugin = createFn();
        if (rawPlugin == nullptr)
        {
            SPDLOG_WARN("Plugin '{}' CreatePlugin() returned null - skipping", fullPath);
            UnloadDll(handle);
            continue;
        }

        auto plugin = std::shared_ptr<IPlugin>(rawPlugin);
        RegisterPlugin(plugin, plugin->GetPriority(), plugin->GetUrlPaths());
        auto pluginIt = m_plugins.find(plugin->GetName());
        if (pluginIt != m_plugins.end())
        {
            pluginIt->second.dlHandle = static_cast<void*>(handle);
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

void PluginManager::ShutdownAll()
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
            // CR-04: refuse to dlclose if the plugin shared_ptr is still
            // referenced elsewhere — unmapping code under a live vtable
            // crashes the process.
            if (kv.second.plugin.use_count() != 1)
            {
                SPDLOG_ERROR("Plugin '{}' still has {} external reference(s) - refusing to unload.",
                             kv.first, kv.second.plugin.use_count() - 1);
                kv.second.dlHandle = nullptr;  // skip dlclose for this one
            }
            else
            {
                handles.push_back(static_cast<DllHandle>(kv.second.dlHandle));
            }
        }
    }

    m_plugins.clear();
    m_routes.clear();
    m_handlers.clear();
    m_patternHandlers.clear();
    m_initQueue.clear();
    m_registrationOrder.clear();

    for (auto handle : handles)
    {
        if (!UnloadDll(handle))
        {
            SPDLOG_WARN("Plugin library failed to unload - likely still referenced; process may crash on exit.");
        }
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

std::string PluginManager::Route(const RequestContext& ctx,
                                  const std::string& method,
                                  const std::string& urlPath,
                                  const std::string& jsonBody,
                                  unsigned int*      statusOut)
{
    // Try exact match first: "METHOD /path"
    std::string key = method + " " + urlPath;
    auto handlerIt = m_handlers.find(key);
    if (handlerIt != m_handlers.end() && !handlerIt->second.empty())
    {
        const auto& topHandler = handlerIt->second.rbegin()->second;
        if (statusOut != nullptr)
        {
            *statusOut = topHandler.successStatus;
        }
        return topHandler.fn(ctx, method, urlPath, jsonBody);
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
        if (bestMatch == nullptr || pe.priority > bestPriority)
        {
            bestPriority = pe.priority;
            bestMatch = &pe.handler;
        }
    }

    if (bestMatch != nullptr)
    {
        if (statusOut != nullptr)
        {
            *statusOut = bestMatch->successStatus;
        }
        return bestMatch->fn(ctx, method, urlPath, jsonBody);
    }

    return std::string();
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

unsigned int ResolveResponseStatus(const std::string& handlerBody,
                                   unsigned int      handlerStatus)
{
    if (handlerBody.empty())
    {
        return handlerStatus;
    }
    try
    {
        const auto doc = nlohmann::json::parse(handlerBody);
        if (!doc.is_object())
        {
            return handlerStatus;
        }
        const auto errorIt = doc.find("error");
        if (errorIt == doc.end() || !errorIt->is_object())
        {
            return handlerStatus;
        }
        const auto codeIt = errorIt->find("code");
        if (codeIt == errorIt->end() || !codeIt->is_string())
        {
            return handlerStatus;
        }
        const std::string code = codeIt->get<std::string>();
        if (code == "INVALID_KEY" || code == "PARSE_ERROR")
        {
            return 400;
        }
        if (code == "INVALID_PATH" || code == "NOT_FOUND")
        {
            return 404;
        }
        return 500;
    }
    catch (const nlohmann::json::exception&)
    {
        return handlerStatus;
    }
}
