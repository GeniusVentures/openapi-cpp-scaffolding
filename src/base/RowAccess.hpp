/**
 * @file       RowAccess.hpp
 * @brief      Tenant scoping and schema-field filtering for generated CRUD stubs
 * @date       2026-12-10
 * @author     GeniusVentures
 */

#ifndef GNUS_BASE_ROWACCESS_HPP
#define GNUS_BASE_ROWACCESS_HPP

#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

namespace gnus::base
{

///
/// Fail-closed field list: the copy/projection result when the spec
/// declares no object schema for that direction, so an unmodelled body or
/// row contributes nothing instead of passing through.
///
inline constexpr std::array<std::string_view, 0> kNoFields {};

///
/// Tenant that rows written before tenant stamping read as. Single owner
/// of the legacy-row convention: RowTenant and BackfillTenantDefaults
/// both answer this constant, and nothing else may spell it.
///
inline constexpr std::string_view kDefaultTenant {"default"};

///
/// Row fields the server owns: identity, tenancy and bookkeeping. The
/// stubs stamp them; a request body never sets them, even when a spec's
/// request schema declares them.
///
inline constexpr std::array<std::string_view, 6> kReservedServerFields {
    "id", "tenant_id", "organization_id", "created_at", "updated_at",
    "deleted_at"};

///
/// Error envelope for a caller whose token carries no tenant claim.
/// Same code and message the jobs adapter maps its missing-tenant service
/// error to; an envelope rides HTTP 200 with its body. The generator's
/// tenant guard and the jobs adapter return this one envelope.
/// @return The envelope as a JSON string
///
std::string EmptyTenantError();

///
/// Parse a stored row. Corrupt values read as absent so every caller
/// fails closed; only allocation can throw.
/// @param  value  The raw stored value
/// @return The parsed document, or std::nullopt when it is not JSON
///
std::optional<nlohmann::json> ParseRow(const std::string& value);

///
/// Tenant of a stored row. A missing or non-string tenant_id reads as
/// "default" — the backfill convention for rows written before tenant
/// stamping.
/// @param  row  The stored row
/// @return The row's tenant id
///
std::string RowTenant(const nlohmann::json& row);

///
/// Backfill the multi-tenant display defaults on a row written before
/// tenant/organization stamping: a missing tenant_id or organization_id
/// reads as the default tenant. The same convention RowTenant applies on
/// read, applied to the stored copy.
/// @param  row  The stored row to backfill in place
///
void BackfillTenantDefaults(nlohmann::json& row);

///
/// Whether a field name is server-owned (see kReservedServerFields), so
/// no request body may ever set it.
/// @param  field  Field name
/// @return true when the field is reserved to the server
///
inline bool IsServerReservedField(std::string_view field)
{
    for (const std::string_view reserved : kReservedServerFields)
    {
        if (field == reserved)
        {
            return true;
        }
    }
    return false;
}

///
/// Whether a stored row belongs to the caller's tenant. A caller with no
/// tenant never matches, so callers that already rejected an empty
/// ctx.tenantId keep their behavior.
/// @param  row       The stored row
/// @param  tenantId  The caller's tenant claim
/// @return true when the row is the caller's
///
bool RowBelongsToTenant(const nlohmann::json& row, const std::string& tenantId);

///
/// Copy the declared fields present in src into dst, overwriting. A
/// non-object src copies nothing, so a body of any other JSON shape can
/// never inject fields. Server-owned fields (kReservedServerFields) are
/// never copied even when the field list declares them: the caller stamps
/// them, so a spec that declares them cannot make a client set them. The
/// field lists come from the spec through the generated model constants.
/// @param  dst     Row to update (must be an object)
/// @param  src     Source document (a request body)
/// @param  fields  Declared field names
///
template <std::size_t N>
void MergeDeclaredFields(nlohmann::json& dst, const nlohmann::json& src,
                         const std::array<std::string_view, N>& fields)
{
    if (!src.is_object())
    {
        return;
    }
    for (const std::string_view field : fields)
    {
        if (IsServerReservedField(field))
        {
            continue;
        }
        const std::string name(field);
        const auto it = src.find(name);
        if (it != src.end())
        {
            dst[name] = *it;
        }
    }
}

///
/// Keep only the declared fields present in row. Everything else the
/// storage layer may carry (credentials included) stays server-side.
/// @param  row     The document to project (a stored row or a page)
/// @param  fields  Declared field names
/// @return A fresh object with only the declared, present fields
///
template <std::size_t N>
nlohmann::json ProjectDeclaredFields(const nlohmann::json& row,
                                     const std::array<std::string_view, N>& fields)
{
    nlohmann::json projected = nlohmann::json::object();
    if (!row.is_object())
    {
        return projected;
    }
    for (const std::string_view field : fields)
    {
        const std::string name(field);
        const auto it = row.find(name);
        if (it != row.end())
        {
            projected[name] = *it;
        }
    }
    return projected;
}

} // namespace gnus::base

#endif // GNUS_BASE_ROWACCESS_HPP
