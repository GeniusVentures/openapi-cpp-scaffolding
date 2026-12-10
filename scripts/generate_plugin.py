#!/usr/bin/env python3
"""
Generate a PluginManager-compatible OOP plugin from an OpenAPI 3.1 JSON spec.

Usage:
    python3 generate_plugin.py <spec.json> <output.cpp>

Emits TWO files per domain:
  1. <output>.hpp  — inline class definition (instance members, virtual
                     handler methods, overridable RegisterStubHandlers).
  2. <output>.cpp  — 3-line export shim: #include of the .hpp + EXPORT_PLUGIN.

The generated plugin class derives from IPlugin. Handler stubs are protected
virtual instance methods. Storage is a protected instance member set during
Initialize(). Initialize() delegates handler registration to a protected
virtual RegisterStubHandlers(PluginManager*) so derived classes can override
individual handlers or the registration order without text-mangling the
generated file.

Plugins register via IServiceLocator — no singletons, no void* context.
Generated handlers perform real CRUD operations against IStorageEngine.
"""

import json
import os
import re
import sys


class SpecError(Exception):
    """A schema the stub templates need is missing or unresolvable."""


def slugify(name: str) -> str:
    """Convert a name to a valid C++ identifier."""
    s = re.sub(r'[^a-zA-Z0-9_]', '_', name)
    if s and s[0].isdigit():
        s = '_' + s
    return s


def pascal_case(slug: str) -> str:
    """Return the slug with the first character uppercased.

    'hrm'      -> 'Hrm'
    'identity' -> 'Identity'
    Used to build the plugin class name (e.g. 'HrmPlugin').
    """
    if not slug:
        return slug
    return slug[0].upper() + slug[1:]


def _cap_first(name: str) -> str:
    """Uppercase the first character of an identifier."""
    return name[0].upper() + name[1:] if name else name


def _resolve_component_ref(node: dict, components: dict) -> dict:
    """Follow one #/components/... $ref; the node itself when it is not one."""
    ref = node.get('$ref', '')
    if not ref.startswith('#/components/'):
        return node
    target = components
    for part in ref.split('/')[2:]:
        if not isinstance(target, dict) or part not in target:
            return {}
        target = target[part]
    return target if isinstance(target, dict) else {}


def _has_field_list(schema) -> bool:
    """Whether the model constants emit a k...Fields list for a schema.

    One predicate backs both copies of the rule: the constants emitter in
    _generate_spec_constants and the $ref cross-check in
    _schema_field_const, so the two cannot drift apart.
    """
    return isinstance(schema, dict) and schema.get('type') == 'object' \
        and isinstance(schema.get('properties'), dict) \
        and bool(schema['properties'])


def _schema_field_const(schema_node, components: dict, spec_ns: str):
    """Field-list constant expression naming a schema, or None.

    Returns '{spec_ns}::k{Slug}Fields' when the node is a $ref to an
    object schema with properties — exactly the schemas _has_field_list
    accepts. Returns None when the node is not a $ref (an inline schema
    has no constant to name). Raises SpecError when the node is a $ref
    the model constants cannot back (missing target, or a target without
    object properties).
    """
    ref = schema_node.get('$ref', '') if isinstance(schema_node, dict) else ''
    if not ref.startswith('#/components/schemas/'):
        return None
    name = ref.split('/')[-1]
    schema = components.get('schemas', {}).get(name)
    if not _has_field_list(schema):
        raise SpecError(
            f'schema {name} is referenced as a field source but the model '
            f'constants carry no field list for it')
    return f'{spec_ns}::k{slugify(name)}Fields'


def _first_json_response(op: dict):
    """(code, schema) of the lowest 2xx response declaring JSON content.

    (None, None) when every 2xx response is contentless (e.g. 204-only).
    """
    responses = op.get('responses', {})
    for code in sorted(responses):
        if not code.isdigit() or not 200 <= int(code) < 300:
            continue
        node = responses[code]
        if not isinstance(node, dict):
            continue
        content = node.get('content', {})
        schema = content.get('application/json', {}).get('schema') \
            if isinstance(content, dict) else None
        if isinstance(schema, dict):
            return int(code), schema
    return None, None


def _request_body_schema(op: dict):
    """(declares_body, schema) for an operation's application/json body.

    declares_body is False when the operation has no requestBody at all;
    schema is the raw body schema node (often a $ref) or None when a body
    is declared without an application/json schema.
    """
    body = op.get('requestBody')
    if not isinstance(body, dict):
        return False, None
    content = body.get('content', {})
    schema = content.get('application/json', {}).get('schema') \
        if isinstance(content, dict) else None
    return True, schema if isinstance(schema, dict) else None


def _declares_password_field(op: dict, components: dict) -> bool:
    """Whether the request body schema declares a password* field.

    Credentials are domain-owned: the auth handlers hash them, and a
    create stub that copied one would store it as plaintext. No template
    may do that, so such operations fail closed (INVALID_PATH) instead of
    generating a storing stub.
    """
    _, schema = _request_body_schema(op)
    resolved = _resolve_component_ref(schema or {}, components)
    properties = resolved.get('properties', {}) \
        if isinstance(resolved, dict) else {}
    return any(isinstance(name, str) and name.startswith('password')
               for name in properties)


def _request_fields(op: dict, op_id: str, components: dict, spec_ns: str) -> str:
    """Field-list expression for an operation's request body.

    kNoFields (copy nothing, fail closed) when the operation declares no
    request body. Raises SpecError when a declared body schema cannot be
    named — the stub must never fall back to passing the body through.
    """
    declares_body, schema = _request_body_schema(op)
    if not declares_body:
        return 'gnus::base::kNoFields'
    if schema is None:
        raise SpecError(
            f'{op_id}: declares a requestBody without an application/json '
            f'schema')
    const = _schema_field_const(schema, components, spec_ns)
    if const is None:
        raise SpecError(
            f'{op_id}: requestBody schema must be a components/schemas '
            f'$ref (inline request bodies have no generated field list)')
    return const


def _response_fields(op: dict, op_id: str, components: dict, spec_ns: str):
    """(field-list expression or None, is_array) for the 2xx JSON response.

    None expression + False when every 2xx response is contentless — the
    stub answers with the fail-closed kNoFields projection. None + True
    when the response is an array (a by-id or by-body stub cannot serve
    it; the caller emits a fail-closed handler). Raises SpecError when a
    declared object response schema cannot be named.
    """
    _, schema = _first_json_response(op)
    if schema is None:
        return 'gnus::base::kNoFields', False
    if schema.get('type') == 'array':
        return None, True
    const = _schema_field_const(schema, components, spec_ns)
    if const is None:
        raise SpecError(
            f'{op_id}: 2xx response schema must be a components/schemas '
            f'$ref (inline response objects have no generated field list)')
    return const, False


def _is_rows_collection(entity: str, prop: dict) -> bool:
    """Whether an array property holds the listed entity's rows.

    The rows of a list operation are instances of the entity its path
    names, so the property counts only when its items $ref names that
    entity. An embedded child collection (e.g. a user's roles) does not.
    # ponytail: naive singularization (strip one trailing 's'); an
    # irregular collection name misfires to the fail-closed fallback,
    # never to a wrong projection.
    """
    items = prop.get('items', {}) if isinstance(prop, dict) else {}
    ref = items.get('$ref', '') if isinstance(items, dict) else ''
    if not ref.startswith('#/components/schemas/'):
        return False
    item_name = slugify(ref.split('/')[-1]).lower()
    collection = slugify(entity).lower()
    singular = collection[:-1] if collection.endswith('s') else collection
    return singular == item_name


def _list_projection(op: dict, op_id: str, entity: str, components: dict,
                     spec_ns: str):
    """(item fields, item property name, page fields) for a list operation.

    The item property is the response object's array-of-rows property
    ('data' for a page schema, None for a bare-array response, whose
    items are the whole body). Page fields are None when the response is
    inline (no constant to project the top level onto; the stub keeps the
    envelope it built). Returns (None, None, None) when the response
    object has no array-of-rows property — the stub cannot serve the
    operation and fails closed. Raises SpecError when no list response is
    declared at all.
    """
    _, schema = _first_json_response(op)
    if schema is None:
        raise SpecError(f'{op_id}: list operation declares no JSON 2xx response')
    if schema.get('type') == 'array':
        item_const = _schema_field_const(schema.get('items', {}), components,
                                         spec_ns)
        if item_const is None:
            raise SpecError(
                f'{op_id}: array response items must be a '
                f'components/schemas $ref')
        return item_const, None, None
    page_const = _schema_field_const(schema, components, spec_ns)
    resolved = _resolve_component_ref(schema, components)
    properties = resolved.get('properties', {}) \
        if isinstance(resolved, dict) else {}
    for name, prop in properties.items():
        if not isinstance(prop, dict) or prop.get('type') != 'array':
            continue
        if not _is_rows_collection(entity, prop):
            continue
        item_const = _schema_field_const(prop.get('items', {}), components,
                                         spec_ns)
        if item_const is not None:
            return item_const, name, page_const
    return None, None, None


def _resolve_operation_schemas(op_id: str, method: str, path: str, op: dict,
                               components: dict, spec_ns: str) -> dict:
    """Per-operation schema inputs for the CRUD handler templates.

    Ops whose declared shape the matching template cannot serve safely
    (a by-id/get-classified op whose response is a bare array, a
    list-classified op whose response object has no array-of-rows
    property, a create-classified op whose request schema declares a
    password* field) are reclassified to 'fallback' so the stub fails
    closed with INVALID_PATH instead of passing data through. Raises
    SpecError when a schema the template needs exists but cannot be
    named.
    """
    op_type = classify_operation(method, path)
    if op_type in ('create', 'update'):
        request_fields = _request_fields(op, op_id, components, spec_ns)
        response_fields, is_array = _response_fields(
            op, op_id, components, spec_ns)
        if is_array or (op_type == 'create'
                        and _declares_password_field(op, components)):
            op_type = 'fallback'
        return {'op_type': op_type, 'request_fields': request_fields,
                'response_fields': response_fields}
    if op_type == 'get':
        response_fields, is_array = _response_fields(
            op, op_id, components, spec_ns)
        if is_array:
            op_type = 'fallback'
        return {'op_type': op_type, 'response_fields': response_fields}
    if op_type == 'list':
        item_fields, item_property, page_fields = _list_projection(
            op, op_id, extract_entity(path), components, spec_ns)
        if item_fields is None:
            op_type = 'fallback'
        return {'op_type': op_type, 'item_fields': item_fields,
                'item_property': item_property, 'page_fields': page_fields}
    return {'op_type': op_type}


def _generate_spec_constants(spec: dict, spec_ns: str):
    """Collect spec-derived constant blocks and per-op limit defaults.

    Returns (blocks, limit_defaults): blocks is the body of the generated
    model constants header; limit_defaults maps an operationId to the
    namespaced constant naming its 'limit' default. Everything is read
    from the spec — string enum vocabularies, object field and
    required-field lists, and integer query parameter bounds — so a spec
    edit regenerates instead of going stale in a second copy.
    """
    components = spec.get('components', {})
    schemas = components.get('schemas', {})

    blocks = []
    for name in sorted(schemas):
        schema = schemas[name]
        if not isinstance(schema, dict):
            continue
        slug = slugify(name)
        if schema.get('type') == 'string' and isinstance(schema.get('enum'), list) \
                and schema['enum'] and all(isinstance(v, str) for v in schema['enum']):
            values = ', '.join(f'"{v}"' for v in schema['enum'])
            blocks.append(
                f'/// {name} vocabulary (components.schemas.{name}.enum)\n'
                f'inline constexpr std::array<std::string_view, '
                f'{len(schema["enum"])}> k{slug}Values = {{ {values} }};\n')
        elif _has_field_list(schema):
            fields = ', '.join(f'"{p}"' for p in schema['properties'])
            blocks.append(
                f'/// {name} fields (components.schemas.{name}.properties)\n'
                f'inline constexpr std::array<std::string_view, '
                f'{len(schema["properties"])}> k{slug}Fields = {{ {fields} }};\n')
            required = schema.get('required')
            if isinstance(required, list) and required \
                    and all(isinstance(v, str) for v in required):
                values = ', '.join(f'"{v}"' for v in required)
                blocks.append(
                    f'/// {name} required fields (components.schemas.{name}.required)\n'
                    f'inline constexpr std::array<std::string_view, '
                    f'{len(required)}> k{slug}Required = {{ {values} }};\n')

    limit_defaults = {}
    for path in sorted(spec.get('paths', {})):
        for method in ['get', 'post', 'put', 'patch', 'delete']:
            op = spec['paths'][path].get(method)
            if not isinstance(op, dict):
                continue
            op_id = op.get('operationId', '')
            if not op_id:
                continue
            op_prefix = f'k{_cap_first(slugify(op_id))}'
            for param in op.get('parameters', []):
                if not isinstance(param, dict) or param.get('in') != 'query':
                    continue
                schema = _resolve_component_ref(param.get('schema', {}), components)
                if schema.get('type') != 'integer':
                    continue
                entries = []
                for suffix, key in (('Default', 'default'), ('Min', 'minimum'),
                                    ('Max', 'maximum')):
                    value = schema.get(key)
                    if isinstance(value, int) and not isinstance(value, bool):
                        entries.append(
                            (f'{op_prefix}{_cap_first(slugify(param["name"]))}{suffix}',
                             value))
                if not entries:
                    continue
                signed = any(value < 0 for _, value in entries)
                ctype = 'std::int64_t' if signed else 'std::uint64_t'
                decls = ' '.join(f'inline constexpr {ctype} {n} = {v};'
                                 for n, v in entries)
                blocks.append(
                    f'/// {op_id} {param["name"]} bounds '
                    f'(paths.{path}.{method}.parameters)\n{decls}\n')
                if param.get('name') == 'limit':
                    for const_name, _ in entries:
                        if const_name.endswith('Default'):
                            limit_defaults[op_id] = f'{spec_ns}::{const_name}'
    return blocks, limit_defaults


def extract_entity(path: str) -> str:
    """Extract the entity name from a URL path.

    For /api/v1/employees          -> 'employees'
    For /api/v1/employees/{id}     -> 'employees'
    For /api/v1/time-entries       -> 'time-entries'
    For /api/v1/time-entries/{id}  -> 'time-entries'
    """
    segments = [s for s in path.split('/') if s]
    # Find the last non-parameter segment
    for seg in reversed(segments):
        if not seg.startswith('{'):
            return seg
    return segments[-1] if segments else 'unknown'


def classify_operation(method: str, path: str) -> str:
    """Classify an HTTP method + path into a CRUD operation type.

    Returns: 'list', 'create', 'get', 'update', or 'delete'
    """
    has_param = '{' in path
    if method == 'GET' and not has_param:
        return 'list'
    if method == 'POST' and not has_param:
        return 'create'
    if method == 'GET' and has_param:
        return 'get'
    if method == 'PATCH' and has_param:
        return 'update'
    if method == 'DELETE' and has_param:
        return 'delete'
    # Fallback for PUT
    if method == 'PUT' and has_param:
        return 'update'
    return 'unknown'


def generate_handler_method(operation_id: str, method: str, path: str,
                            domain: str, entity: str, schemas: dict,
                            limit_expr: str = 'kDefaultPaginationLimit') -> str:
    """Generate a CRUD handler instance method for an endpoint.

    Returns the body of a protected virtual instance method (no leading
    'static'). Storage access is via the m_storage instance member. Every
    CRUD shape consults ctx for tenant scoping and projects its response
    onto the spec-declared field lists in `schemas` (see
    _resolve_operation_schemas).
    """
    op_type = schemas.get('op_type', classify_operation(method, path))

    if op_type == 'create':
        return _generate_create_handler(operation_id, domain, entity,
                                        schemas['request_fields'],
                                        schemas['response_fields'])
    elif op_type == 'list':
        return _generate_list_handler(operation_id, domain, entity, limit_expr,
                                      schemas['item_fields'],
                                      schemas['item_property'],
                                      schemas['page_fields'])
    elif op_type == 'get':
        return _generate_get_handler(operation_id, domain, entity,
                                     schemas['response_fields'])
    elif op_type == 'update':
        return _generate_update_handler(operation_id, domain, entity,
                                        schemas['request_fields'],
                                        schemas['response_fields'])
    elif op_type == 'delete':
        return _generate_delete_handler(operation_id, domain, entity)
    else:
        return _generate_fallback_handler(operation_id)


# Handler method signature templates. Non-static, virtual, full parameter
# names. Every CRUD shape uses `ctx` for tenant scoping; parameters a shape
# does not use stay commented so no unused-parameter warning fires.
_HANDLER_SIGNATURE = '''    virtual std::string {op}(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& /*body*/)'''

_HANDLER_SIGNATURE_CREATE = '''    virtual std::string {op}(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)'''

_HANDLER_SIGNATURE_UPDATE = '''    virtual std::string {op}(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)'''

# The empty-tenant guard every CRUD stub opens with: reject the request
# before any storage access. Substituted as a variable (never formatted),
# so it carries literal single braces.
_TENANT_GUARD = '''        if (ctx.tenantId.empty())
        {
            return gnus::base::EmptyTenantError();
        }'''


def _handler_decl(operation_id: str) -> str:
    """Return the method declaration line (no body)."""
    return _HANDLER_SIGNATURE.format(op=operation_id)


def _handler_decl_create(operation_id: str) -> str:
    """Return the method declaration line for create handlers (uses ctx)."""
    return _HANDLER_SIGNATURE_CREATE.format(op=operation_id)


def _handler_decl_update(operation_id: str) -> str:
    """Return the method declaration line for update handlers (uses body)."""
    return _HANDLER_SIGNATURE_UPDATE.format(op=operation_id)


def _generate_create_handler(operation_id: str, domain: str, entity: str,
                             request_fields: str, response_fields: str) -> str:
    decl = _handler_decl_create(operation_id)
    return f'''///
/// CRUD handler for {operation_id} — create a new {entity} entity
///
{decl}
    {{
{_TENANT_GUARD}
        try
        {{
            json bodyJson = json::parse(body);
            if (!bodyJson.is_object())
            {{
                return R"({{"error":{{"code":"PARSE_ERROR","message":"Request body must be a JSON object"}}}})";
            }}
            json requestData = json::object();
            gnus::base::MergeDeclaredFields(requestData, bodyJson, {request_fields});
            std::string id = gnus::base::GenerateUuid();
            requestData["id"] = id;
            requestData["tenant_id"] = ctx.tenantId;
            requestData["organization_id"] = ctx.organizationId;
            requestData["created_at"] = gnus::base::UtcNow();
            requestData["updated_at"] = requestData["created_at"];

            auto keyResult = KeyBuilder::Build("{domain}", "{entity}", id);
            if (!keyResult.has_value())
            {{
                return R"({{"error":{{"code":"INVALID_KEY","message":"Failed to build storage key"}}}})";
            }}
            const std::string& key = keyResult.value();

            if (!m_storage->Put(key, requestData.dump()))
            {{
                return R"({{"error":{{"code":"STORAGE_ERROR","message":"Failed to store entity"}}}})";
            }}
            return gnus::base::ProjectDeclaredFields(requestData, {response_fields}).dump();
        }}
        catch (const json::parse_error&)
        {{
            return R"({{"error":{{"code":"PARSE_ERROR","message":"Invalid JSON body"}}}})";
        }}
    }}'''


def _generate_list_handler(operation_id: str, domain: str, entity: str,
                           limit_expr: str, item_fields: str,
                           item_property, page_fields) -> str:
    decl = _handler_decl(operation_id)
    if item_property is not None:
        tail = f'''        json response;
        response["{item_property}"] = items;
        json pagination;
        pagination["limit"] = {limit_expr};
        pagination["has_more"] = false;
        response["pagination"] = pagination;
'''
        if page_fields is not None:
            tail += f'        return gnus::base::ProjectDeclaredFields(response, {page_fields}).dump();'
        else:
            tail += '        return response.dump();'
    else:
        tail = '        return items.dump();'
    return f'''///
/// CRUD handler for {operation_id} — list {entity} entities of the caller's tenant
///
{decl}
    {{
{_TENANT_GUARD}
        std::string prefix = KeyBuilder::MakePrefix("{domain}", "{entity}");
        auto scanResult = m_storage->Scan(prefix);

        json items = json::array();
        for (const auto& [k, v] : scanResult)
        {{
            auto item = gnus::base::ParseRow(v);
            if (!item || !gnus::base::RowBelongsToTenant(*item, ctx.tenantId))
            {{
                continue;
            }}
            // Backfill multi-tenant fields for records created before
            // tenant stamping was added to create handlers.
            gnus::base::BackfillTenantDefaults(*item);
            items.push_back(gnus::base::ProjectDeclaredFields(*item, {item_fields}));
        }}
{tail}
    }}'''


def _generate_get_handler(operation_id: str, domain: str, entity: str,
                          response_fields: str) -> str:
    decl = _handler_decl(operation_id)
    return f'''///
/// CRUD handler for {operation_id} — get a single {entity} entity of the caller's tenant
///
{decl}
    {{
{_TENANT_GUARD}
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("{domain}", "{entity}", id);
        if (!keyResult.has_value())
        {{
            return R"({{"error":{{"code":"INVALID_KEY","message":"Invalid entity ID"}}}})";
        }}
        const std::string& key = keyResult.value();

        std::string value;
        if (!m_storage->Get(key, value))
        {{
            return R"({{"error":{{"code":"NOT_FOUND","message":"Entity not found"}}}})";
        }}
        auto item = gnus::base::ParseRow(value);
        // A foreign-tenant or corrupt row answers exactly like a missing one.
        if (!item || !gnus::base::RowBelongsToTenant(*item, ctx.tenantId))
        {{
            return R"({{"error":{{"code":"NOT_FOUND","message":"Entity not found"}}}})";
        }}
        gnus::base::BackfillTenantDefaults(*item);
        return gnus::base::ProjectDeclaredFields(*item, {response_fields}).dump();
    }}'''


def _generate_update_handler(operation_id: str, domain: str, entity: str,
                             request_fields: str, response_fields: str) -> str:
    decl = _handler_decl_update(operation_id)
    return f'''///
/// CRUD handler for {operation_id} — update an existing {entity} entity of the caller's tenant
///
{decl}
    {{
{_TENANT_GUARD}
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("{domain}", "{entity}", id);
        if (!keyResult.has_value())
        {{
            return R"({{"error":{{"code":"INVALID_KEY","message":"Invalid entity ID"}}}})";
        }}
        const std::string& key = keyResult.value();

        std::string existing;
        if (!m_storage->Get(key, existing))
        {{
            return R"({{"error":{{"code":"NOT_FOUND","message":"Entity not found"}}}})";
        }}
        auto item = gnus::base::ParseRow(existing);
        // A foreign-tenant or corrupt row answers exactly like a missing one.
        if (!item || !gnus::base::RowBelongsToTenant(*item, ctx.tenantId))
        {{
            return R"({{"error":{{"code":"NOT_FOUND","message":"Entity not found"}}}})";
        }}

        try
        {{
            json patch = json::parse(body);
            if (!patch.is_object())
            {{
                return R"({{"error":{{"code":"PARSE_ERROR","message":"Request body must be a JSON object"}}}})";
            }}
            gnus::base::MergeDeclaredFields(*item, patch, {request_fields});
            (*item)["updated_at"] = gnus::base::UtcNow();

            if (!m_storage->Put(key, item->dump()))
            {{
                return R"({{"error":{{"code":"STORAGE_ERROR","message":"Failed to update entity"}}}})";
            }}
            return gnus::base::ProjectDeclaredFields(*item, {response_fields}).dump();
        }}
        catch (const json::parse_error&)
        {{
            return R"({{"error":{{"code":"PARSE_ERROR","message":"Invalid JSON body"}}}})";
        }}
    }}'''


def _generate_delete_handler(operation_id: str, domain: str, entity: str) -> str:
    decl = _handler_decl(operation_id)
    return f'''///
/// CRUD handler for {operation_id} — delete a {entity} entity of the caller's tenant
///
{decl}
    {{
{_TENANT_GUARD}
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("{domain}", "{entity}", id);
        if (!keyResult.has_value())
        {{
            return R"({{"error":{{"code":"INVALID_KEY","message":"Invalid entity ID"}}}})";
        }}
        const std::string& key = keyResult.value();

        std::string existing;
        if (!m_storage->Get(key, existing))
        {{
            return R"({{"error":{{"code":"NOT_FOUND","message":"Entity not found"}}}})";
        }}
        auto item = gnus::base::ParseRow(existing);
        // A foreign-tenant or corrupt row answers exactly like a missing one;
        // another tenant's row is never removed.
        if (!item || !gnus::base::RowBelongsToTenant(*item, ctx.tenantId))
        {{
            return R"({{"error":{{"code":"NOT_FOUND","message":"Entity not found"}}}})";
        }}

        if (!m_storage->Delete(key))
        {{
            return R"({{"error":{{"code":"STORAGE_ERROR","message":"Failed to delete entity"}}}})";
        }}
        return R"({{"deleted":true}})";
    }}'''


def _generate_fallback_handler(operation_id: str) -> str:
    decl = _handler_decl_fallback(operation_id)
    return f'''///
/// Fallback handler for {operation_id} — operation not supported; fails closed
///
{decl}
    {{
        return R"({{"error":{{"code":"INVALID_PATH","message":"Operation not supported"}}}})";
    }}'''


def _handler_decl_fallback(operation_id: str) -> str:
    """Return the declaration for handlers that use no parameters."""
    return f'''    virtual std::string {operation_id}(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& /*body*/)'''



def _generate_register_stub_handlers(operations):
    """Emit the protected virtual RegisterStubHandlers(PluginManager*) body.

    One lambda-wrapped pm->RegisterHandler(...) call per handler, in sorted
    operation order. Uses kStubHandlerPriority (direct constexpr from
    PluginManager.hpp — no macro). The spec-declared 2xx success status is
    passed as the trailing RegisterHandler argument, but only when it
    differs from the default 200.
    """
    lines = []
    lines.append('    virtual void RegisterStubHandlers(PluginManager* pm)')
    lines.append('    {')
    for op in operations:
        op_id = op['operationId']
        lines.append(
            f'        pm->RegisterHandler("{op["method"]}", "{op["path"]}", '
            f'"{op_id}",')
        lines.append(
            f'            [this](const RequestContext& ctx, const std::string& m, '
            f'const std::string& p, const std::string& b) {{')
        lines.append(f'                return {op_id}(ctx, m, p, b);')
        registration_tail = 'GetName(), kStubHandlerPriority'
        if op['success_status'] != 200:
            registration_tail += f', {op["success_status"]}u'
        lines.append(f'            }}, {registration_tail});')
    lines.append('    }')
    return '\n'.join(lines)


def generate(spec_path: str, output_path: str):
    with open(spec_path, 'r') as f:
        spec = json.load(f)

    # Extract domain info
    info = spec.get('info', {})
    title = info.get('title', 'Unknown')
    tags = spec.get('tags', [])
    tag_name = tags[0]['name'] if tags else 'Unknown'
    tag_slug = slugify(tag_name)
    domain = tag_slug.lower()

    # Extract all paths and their methods
    paths = spec.get('paths', {})
    url_paths = sorted(paths.keys())

    # Collect all operations: path -> method -> operationId
    operations = []
    for path in url_paths:
        methods = paths[path]
        for method in ['get', 'post', 'put', 'patch', 'delete']:
            if method in methods:
                op = methods[method]
                op_id = op.get('operationId', '')
                if op_id:
                    entity = extract_entity(path)
                    responses = op.get('responses', {})
                    success_codes = sorted(
                        int(code) for code in responses
                        if code.isdigit() and 200 <= int(code) < 300
                    )
                    operations.append({
                        'path': path,
                        'method': method.upper(),
                        'operationId': op_id,
                        'entity': entity,
                        'node': op,
                        'success_status': success_codes[0] if success_codes else 200,
                    })

    # Build URL path strings for REGISTER_PLUGIN
    url_path_set = set()
    for op in operations:
        url_path_set.add(op['path'])
    url_path_list = sorted(url_path_set)

    # Class name: PascalCase the slug + 'Plugin'
    class_name = f'{pascal_case(tag_slug)}Plugin'

    # Spec-derived constants land in the generated model layer so domain
    # services can consume them without the transport plugin header.
    spec_ns = f'{pascal_case(tag_slug)}Spec'
    constants_blocks, limit_defaults = _generate_spec_constants(spec, spec_ns)
    constants_guard = f'{tag_slug.upper()}_SPEC_CONSTANTS_HPP'

    # Derive .hpp path from the .cpp output path
    if output_path.endswith('.cpp'):
        hpp_path = output_path[:-4] + '.hpp'
    else:
        hpp_path = output_path + '.hpp'

    hpp_basename = os.path.basename(hpp_path)
    upper_prefix = tag_slug.upper()
    header_guard = f'{upper_prefix}_PLUGIN_HPP'

    paths_init = ', '.join(f'"{p}"' for p in url_path_list)

    # ------------------------------------------------------------------
    # Build the .hpp (inline class definition)
    # ------------------------------------------------------------------
    lines = []
    lines.append('/**')
    lines.append(f' * @file       {hpp_basename}')
    lines.append(f' * @brief      Auto-generated OOP plugin wrapper for {title}')
    lines.append(f' * @date       auto-generated')
    lines.append(f' *')
    lines.append(f' * DO NOT EDIT — regenerated from {os.path.basename(spec_path)}')
    lines.append(f' *')
    lines.append(f' * Handler stubs are protected virtual instance methods. Storage is')
    lines.append(f' * a protected instance member (m_storage). Initialize() delegates')
    lines.append(f' * handler registration to the overridable RegisterStubHandlers().')
    lines.append(f' */')
    lines.append(f'')
    lines.append(f'#ifndef {header_guard}')
    lines.append(f'#define {header_guard}')
    lines.append(f'')
    lines.append(f'#include "base/IdTime.hpp"')
    lines.append(f'#include "base/RowAccess.hpp"')
    lines.append(f'#include "model/SpecConstants.hpp"')
    lines.append(f'#include "singleton/IPlugin.hpp"')
    lines.append(f'#include "singleton/PluginRegistration.hpp"')
    lines.append(f'#include "singleton/PluginManager.hpp"')
    lines.append(f'#include "storage/IStorageEngine.hpp"')
    lines.append(f'#include "storage/KeyBuilder.hpp"')
    lines.append(f'#include "nlohmann/json.hpp"')
    lines.append(f'')
    lines.append(f'#include <string>')
    lines.append(f'')
    lines.append(f'using json = nlohmann::json;')
    lines.append(f'using namespace gnus::hash;')
    lines.append(f'')

    # Class declaration
    lines.append(f'///')
    lines.append(f'/// Auto-generated plugin class for {tag_name}.')
    lines.append(f'/// Derive from this class to override individual handlers without')
    lines.append(f'/// editing this generated file.')
    lines.append(f'///')
    lines.append(f'class {class_name} : public IPlugin')
    lines.append(f'{{')

    # Constants must be declared before REGISTER_PLUGIN expands — the macro
    # references kDefaultPluginPriority inline. Place them in a protected
    # block at the top of the class so the macro expansion sees them.
    lines.append(f'protected:')
    lines.append(f'    static constexpr unsigned int kDefaultPluginPriority  = 100;')
    lines.append(f'    static constexpr unsigned int kDefaultPaginationLimit = 50;')
    lines.append(f'    static constexpr char         kPathSeparator         = \'/\';')
    lines.append(f'')
    lines.append(f'    IStorageEngine* m_storage = nullptr;')
    lines.append(f'')

    # REGISTER_PLUGIN references kDefaultPluginPriority (declared above) and
    # expands to public + private members. Place it after the constants.
    lines.append(f'    REGISTER_PLUGIN(kDefaultPluginPriority, ({{{paths_init}}}))')
    lines.append(f'')

    # Handler stub methods — protected virtual instance methods. Ids and
    # timestamps come from the shared scaffold helper (base/IdTime.hpp),
    # not from methods on the generated class.
    lines.append(f'protected:')

    # Handler stub methods — protected virtual instance methods. Tenant
    # scoping and spec-field filtering come from the shared scaffold unit
    # (base/RowAccess.hpp), never from methods on the generated class.
    components = spec.get('components', {})
    for op in operations:
        try:
            schemas = _resolve_operation_schemas(
                op['operationId'], op['method'], op['path'], op['node'],
                components, spec_ns)
        except SpecError as e:
            sys.exit(f'generate_plugin.py: error: {spec_path}: {e}')
        fn_body = generate_handler_method(
            op['operationId'], op['method'], op['path'], domain, op['entity'],
            schemas,
            limit_defaults.get(op['operationId'], 'kDefaultPaginationLimit'))
        lines.append(fn_body)
        lines.append(f'')

    # Overridable handler registration
    lines.append(_generate_register_stub_handlers(operations))
    lines.append(f'')

    # Public lifecycle
    lines.append(f'public:')
    lines.append(f'    ~{class_name}() override = default;')
    lines.append(f'')
    lines.append(f'    std::string GetName() override {{ return "{tag_slug}"; }}')
    lines.append(f'')
    lines.append(f'    bool Initialize(IServiceLocator& manager) noexcept override')
    lines.append(f'    {{')
    lines.append(f'        auto* pm = manager.GetService<PluginManager>(Fnv1a("PluginManager"));')
    lines.append(f'        if (pm == nullptr) {{ return false; }}')
    lines.append(f'        m_storage = manager.GetService<IStorageEngine>(Fnv1a("StorageEngine"));')
    lines.append(f'        if (m_storage == nullptr) {{ return false; }}')
    lines.append(f'        RegisterStubHandlers(pm);')
    lines.append(f'        return true;')
    lines.append(f'    }}')
    lines.append(f'')
    lines.append(f'    bool Shutdown() noexcept override')
    lines.append(f'    {{')
    lines.append(f'        return true;')
    lines.append(f'    }}')
    lines.append(f'')
    lines.append(f'    bool DeInit() noexcept override')
    lines.append(f'    {{')
    lines.append(f'        return true;')
    lines.append(f'    }}')
    lines.append(f'}};')
    lines.append(f'')
    lines.append(f'#endif // {header_guard}')
    lines.append(f'')

    # Write the .hpp
    hpp_dir = os.path.dirname(hpp_path)
    if hpp_dir:
        os.makedirs(hpp_dir, exist_ok=True)
    with open(hpp_path, 'w') as f:
        f.write('\n'.join(lines))

    print(f'Generated {hpp_path} ({len(operations)} handlers, {len(url_path_list)} paths)')

    # Write the model-layer spec constants header next to the plugin.
    constants_path = os.path.join(hpp_dir, 'model', 'SpecConstants.hpp')
    os.makedirs(os.path.dirname(constants_path), exist_ok=True)
    with open(constants_path, 'w') as f:
        f.write(
            '/**\n'
            ' * @file       SpecConstants.hpp\n'
            f' * @brief      Auto-generated spec-derived constants for {title}\n'
            ' * @date       auto-generated\n'
            ' *\n'
            f' * DO NOT EDIT — regenerated from {os.path.basename(spec_path)}\n'
            ' *\n'
            ' * One source of truth for values the plugin stubs and the domain\n'
            ' * services share: schema vocabularies, schema field and\n'
            ' * required-field lists, and list query bounds, all read from the\n'
            ' * spec at generation time.\n'
            ' */\n'
            '\n'
            f'#ifndef {constants_guard}\n'
            f'#define {constants_guard}\n'
            '\n'
            '#include <array>\n'
            '#include <cstdint>\n'
            '#include <string_view>\n'
            '\n'
            f'namespace {spec_ns}\n'
            '{\n'
            '\n'
            + '\n'.join(constants_blocks)
            + '\n'
            f'}} // namespace {spec_ns}\n'
            '\n'
            f'#endif // {constants_guard}\n'
        )

    print(f'Generated {constants_path} ({len(constants_blocks)} constant blocks)')

    # ------------------------------------------------------------------
    # Build the .cpp export shim (3 lines of content)
    # ------------------------------------------------------------------
    shim = (
        f'#include "{hpp_basename}"\n'
        f'EXPORT_PLUGIN({class_name})\n'
    )
    out_dir = os.path.dirname(output_path)
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
    with open(output_path, 'w') as f:
        f.write(shim)

    print(f'Generated {output_path} (export shim)')

    # Write parent CMakeLists.txt if it doesn't exist (checked into repo).
    parent_dir = os.path.dirname(out_dir)
    parent_cmake = os.path.join(parent_dir, 'CMakeLists.txt') if parent_dir else ''
    if parent_cmake and parent_dir not in ('', '/', os.sep) and not os.path.exists(parent_cmake):
        cmake_content = (
            f'list(APPEND CMAKE_MODULE_PATH "${{CMAKE_CURRENT_SOURCE_DIR}}/../../cmake")\n'
            f'include(DomainPlugin)\n'
            f'build_domain_plugin({tag_slug} generated)\n'
        )
        with open(parent_cmake, 'w') as f:
            f.write(cmake_content)
        print(f'Created {parent_cmake} (checked into repo)')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        print(f'Usage: {sys.argv[0]} <spec.json> <output.cpp>')
        sys.exit(1)
    generate(sys.argv[1], sys.argv[2])
