/**
 * @file       RowAccess.cpp
 * @brief      Tenant scoping and schema-field filtering for generated CRUD stubs
 * @date       2026-12-10
 * @author     GeniusVentures
 */

#include "base/RowAccess.hpp"

namespace gnus::base
{

std::string EmptyTenantError()
{
    return R"({"error":{"code":"UNAUTHORIZED","message":"Tenant context is required"}})";
}

std::optional<nlohmann::json> ParseRow(const std::string& value)
{
    try
    {
        nlohmann::json row = nlohmann::json::parse(value);
        if (!row.is_object())
        {
            return std::nullopt;
        }
        return row;
    }
    catch (const nlohmann::json::parse_error&)
    {
        return std::nullopt;
    }
}

std::string RowTenant(const nlohmann::json& row)
{
    const auto it = row.find("tenant_id");
    if (it != row.end() && it->is_string())
    {
        return it->get<std::string>();
    }
    return std::string(kDefaultTenant);
}

void BackfillTenantDefaults(nlohmann::json& row)
{
    if (!row.contains("tenant_id"))
    {
        row["tenant_id"] = std::string(kDefaultTenant);
    }
    if (!row.contains("organization_id"))
    {
        row["organization_id"] = std::string(kDefaultTenant);
    }
}

bool RowBelongsToTenant(const nlohmann::json& row, const std::string& tenantId)
{
    return !tenantId.empty() && RowTenant(row) == tenantId;
}

} // namespace gnus::base
