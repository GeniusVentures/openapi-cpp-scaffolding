/**
 * @file       ResponseStatus.cpp
 * @brief      HTTP wire-status resolution for routed plugin results
 * @date       2026-12-10
 * @author     GeniusVentures
 */

#include "base/ResponseStatus.hpp"

#include <nlohmann/json.hpp>

namespace gnus::http
{

bool IsErrorEnvelope(const std::string& body)
{
    if (body.empty())
    {
        return false;
    }
    try
    {
        const auto doc = nlohmann::json::parse(body);
        if (!doc.is_object())
        {
            return false;
        }
        const auto errorIt = doc.find("error");
        if (errorIt == doc.end() || !errorIt->is_object())
        {
            return false;
        }
        const auto codeIt = errorIt->find("code");
        return codeIt != errorIt->end() && codeIt->is_string();
    }
    catch (const nlohmann::json::exception&)
    {
        return false;
    }
}

WireResponse ResolveWireResponse(const unsigned int declaredStatus,
                                 const std::string& body)
{
    WireResponse wire;
    wire.status = (declaredStatus != 200 && IsErrorEnvelope(body))
                      ? 200u
                      : declaredStatus;
    wire.clearBody = (wire.status == 204u);
    wire.clearContentType = wire.clearBody;
    return wire;
}

} // namespace gnus::http
