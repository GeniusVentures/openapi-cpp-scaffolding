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
Generated handlers perform real CRUD operations against IStorageEngine. A
create or update handler refuses a body its request schema does not allow
(k<Operation>RequestSchema, checked by CheckRequestSchema) before anything is
stored.
"""

import json
import os
import re
import sys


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


def _success_variant(operation: dict) -> str:
    """Select the success variant from the operation's declared responses.

    204 -> NoContent (empty body), 202 -> Accepted, 201 -> Created,
    otherwise Ok. Read per operation from the spec — never assume delete
    implies 204 (commerce removeOrderLine declares 200).
    """
    responses = operation.get('responses') or {}
    keys = {str(k) for k in responses.keys()}
    if '204' in keys:
        return 'NoContent'
    if '202' in keys:
        return 'Accepted'
    if '201' in keys:
        return 'Created'
    return 'Ok'


def _success_return(variant: str, body_expr: str) -> str:
    """Render the success return statement for a declared success variant."""
    if variant == 'NoContent':
        return 'return HandlerResult::NoContent();'
    return f'return HandlerResult::{variant}({body_expr});'


def _resolve_ref(spec: dict, node, where: str, seen: frozenset):
    """Follow a local $ref chain to the schema it names. `seen` holds the
    schema names on the current path, so a cycle fails instead of looping.
    Siblings of a $ref are descriptions in these specs and are ignored."""
    while isinstance(node, dict) and '$ref' in node:
        ref = node['$ref']
        target = spec
        for segment in ref[2:].split('/'):
            target = target.get(segment) if isinstance(target, dict) else None
        name = ref.rsplit('/', 1)[-1]
        if not ref.startswith('#/') or not isinstance(target, dict) or name in seen:
            raise ValueError(f'{where}: request schema $ref {ref!r} cannot be resolved')
        seen = seen | {name}
        node = target
    return node, seen


def _request_schema_node(spec: dict, node, where: str, seen: frozenset) -> dict:
    """Reduce a schema node to the keywords the request check enforces."""
    schema, seen = _resolve_ref(spec, node, where, seen)
    if any(k in schema for k in ('allOf', 'oneOf', 'anyOf', 'not')) or isinstance(schema.get('type'), list):
        raise ValueError(f'{where}: request schema uses a combinator or a type list, which the check does not support')
    reduced = {key: schema[key] for key in ('type', 'enum') if key in schema}
    if schema.get('nullable'):
        reduced['nullable'] = True
    if schema.get('required'):
        reduced['required'] = schema['required']
    if schema.get('format') == 'date-time':
        reduced['format'] = 'date-time'
    if 'properties' in schema:
        reduced['properties'] = {
            name: _request_schema_node(spec, sub, f'{where}.{name}', seen)
            for name, sub in schema['properties'].items()}
    if schema.get('type') == 'array' and isinstance(schema.get('items'), dict):
        reduced['items'] = _request_schema_node(spec, schema['items'], f'{where}[]', seen)
    return reduced


def _response_schema(spec, node, where, seen=frozenset()):
    node, seen = _resolve_ref(spec, node, where, seen)
    merged = {}
    properties = {}
    for part in node.get('allOf', []):
        base = _response_schema(spec, part, where, seen)
        merged.update(base)
        properties.update(base.get('properties', {}))
    merged.update(node)
    properties.update(node.get('properties', {}))
    if properties:
        merged['properties'] = properties
    return merged


def _request_schema(spec: dict, operation: dict):
    """The operation's application/json request schema, reduced to what the
    check enforces; None when the operation takes no body."""
    body = operation.get('requestBody')
    if body is None:
        return None
    op_id = operation['operationId']
    body, _ = _resolve_ref(spec, body, op_id, frozenset())
    schema = (body.get('content') or {}).get('application/json', {}).get('schema')
    if schema is None:
        raise ValueError(f'{op_id}: requestBody has no application/json schema')
    reduced = _request_schema_node(spec, schema, op_id, frozenset())
    match = re.fullmatch(r'(#/components/schemas/[^/]+)(?:Create|Update)', schema.get('$ref', ''))
    if not match:
        return reduced
    responses = operation.get('responses') or {}
    response, _ = _resolve_ref(spec, responses.get('201', responses.get('200', {})), op_id, frozenset())
    record = response.get('content', {}).get('application/json', {}).get('schema', {})
    if record.get('$ref') != match[1]:
        record = _response_schema(spec, record, op_id).get('properties', {}).get('data', {})
        if record.get('$ref') != match[1]:
            return reduced
    fields = _response_schema(spec, record, op_id).get('properties', {})
    for name, field in fields.items():
        field = _response_schema(spec, field, f'{op_id}.{name}')
        if 'enum' in field:
            properties = reduced.setdefault('properties', {})
            if name in properties:
                properties[name].setdefault('enum', field['enum'])
            else:
                properties[name] = {k: field[k] for k in ('type', 'enum', 'nullable') if k in field}
    return reduced


def _schema_const_name(operation_id: str) -> str:
    """Name of the constant holding an operation's request schema.

    'createTask'          -> 'kCreateTaskRequestSchema'
    'menu_items_create'   -> 'kMenuItemsCreateRequestSchema'
    """
    parts = re.split(r'[_\-]+', slugify(operation_id))
    return 'k' + ''.join(p[:1].upper() + p[1:] for p in parts if p) + 'RequestSchema'


def _request_check(const: str, body_var: str, require_required: str) -> str:
    """Statements that refuse a body the request schema does not allow, before
    anything is stored. Empty when the operation has no request schema."""
    if not const:
        return ''
    return (
        '            const std::optional<std::string> refusal = '
        f'genius::os::CheckRequestSchema({const}, {body_var}, {require_required});\n'
        '            if (refusal)\n'
        '            {\n'
        '                return HandlerResult::Failure(ResultCategory::InvalidArgument,\n'
        '                    json{{"error", {{"code", "INVALID_REQUEST"}, {"message", *refusal}}}}.dump());\n'
        '            }\n')


def generate_handler_method(operation_id: str, method: str, path: str,
                            domain: str, entity: str,
                            success_variant: str = 'Ok',
                            request_schema_const: str = '') -> str:
    """Generate a CRUD handler instance method for an endpoint.

    Returns the body of a protected virtual instance method (no leading
    'static'). Storage access is via the m_storage instance member.
    request_schema_const names the operation's request schema constant; the
    create and update handlers refuse a body it does not allow before storing.
    """
    op_type = classify_operation(method, path)

    if op_type == 'create':
        return _generate_create_handler(operation_id, domain, entity, success_variant, request_schema_const)
    elif op_type == 'list':
        return _generate_list_handler(operation_id, domain, entity, success_variant)
    elif op_type == 'get':
        return _generate_get_handler(operation_id, domain, entity, success_variant)
    elif op_type == 'update':
        return _generate_update_handler(operation_id, domain, entity, success_variant, request_schema_const)
    elif op_type == 'delete':
        return _generate_delete_handler(operation_id, domain, entity, success_variant)
    else:
        return _generate_fallback_handler(operation_id)


# Handler method signature templates. Non-static, virtual, full parameter names.
# Create handlers use `ctx` to stamp tenant_id / organization_id from the JWT;
# all others mark ctx as unused.
_HANDLER_SIGNATURE = '''    virtual HandlerResult {op}(
        const RequestContext& /*ctx*/,
        const std::string& /*method*/,
        const std::string& urlPath,
        const std::string& body)'''

_HANDLER_SIGNATURE_CREATE = '''    virtual HandlerResult {op}(
        const RequestContext& ctx,
        const std::string& /*method*/,
        const std::string& /*urlPath*/,
        const std::string& body)'''


def _handler_decl(operation_id: str) -> str:
    """Return the method declaration line (no body)."""
    return _HANDLER_SIGNATURE.format(op=operation_id)


def _handler_decl_create(operation_id: str) -> str:
    """Return the method declaration line for create handlers (uses ctx)."""
    return _HANDLER_SIGNATURE_CREATE.format(op=operation_id)


def _generate_create_handler(operation_id: str, domain: str, entity: str,
                             success_variant: str = 'Ok',
                             request_schema_const: str = '') -> str:
    decl = _handler_decl_create(operation_id)
    success_return = _success_return(success_variant, 'requestData.dump()')
    request_check = _request_check(request_schema_const, 'requestData', 'true')
    return f'''///
/// CRUD handler for {operation_id} — create a new {entity} entity
///
{decl}
    {{
        try
        {{
            json requestData = json::parse(body);
{request_check}            std::string id = GenerateUuid();
            requestData["id"] = id;
            requestData["tenant_id"] = ctx.tenantId;
            requestData["organization_id"] = ctx.organizationId;
            requestData["created_at"] = GetCurrentTimestamp();
            requestData["updated_at"] = requestData["created_at"];

            auto keyResult = KeyBuilder::Build("{domain}", "{entity}", id);
            if (!keyResult.has_value())
            {{
                return HandlerResult::Failure(ResultCategory::InternalError,
                    R"({{"error":{{"code":"INVALID_KEY","message":"Failed to build storage key"}}}})");
            }}
            std::string key = keyResult.value();

            if (!m_storage->Put(key, requestData.dump()))
            {{
                return HandlerResult::Failure(ResultCategory::InternalError,
                    R"({{"error":{{"code":"STORAGE_ERROR","message":"Failed to store entity"}}}})");
            }}
            {success_return}
        }}
        catch (const json::parse_error&)
        {{
            return HandlerResult::Failure(ResultCategory::InvalidArgument,
                R"({{"error":{{"code":"PARSE_ERROR","message":"Invalid JSON body"}}}})");
        }}
    }}'''


def _generate_list_handler(operation_id: str, domain: str, entity: str,
                           success_variant: str = 'Ok') -> str:
    decl = _handler_decl(operation_id)
    success_return = _success_return(success_variant, 'response.dump()')
    return f'''///
/// CRUD handler for {operation_id} — list {entity} entities
///
{decl}
    {{
        std::string prefix = KeyBuilder::MakePrefix("{domain}", "{entity}");
        auto scanResult = m_storage->Scan(prefix);

        json result = json::array();
        for (const auto& [k, v] : scanResult)
        {{
            json item = json::parse(v);
            // Backfill multi-tenant fields for records created before
            // tenant stamping was added to create handlers.
            if (!item.contains("tenant_id"))
            {{
                item["tenant_id"] = "default";
            }}
            if (!item.contains("organization_id"))
            {{
                item["organization_id"] = "default";
            }}
            result.push_back(item);
        }}
        json response;
        response["data"] = result;
        json pagination;
        pagination["limit"] = kDefaultPaginationLimit;
        pagination["has_more"] = false;
        response["pagination"] = pagination;
        {success_return}
    }}'''


def _generate_get_handler(operation_id: str, domain: str, entity: str,
                          success_variant: str = 'Ok') -> str:
    decl = _handler_decl(operation_id)
    success_return = _success_return(success_variant, 'item.dump()')
    return f'''///
/// CRUD handler for {operation_id} — get a single {entity} entity
///
{decl}
    {{
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("{domain}", "{entity}", id);
        if (!keyResult.has_value())
        {{
            return HandlerResult::Failure(ResultCategory::NotFound,
                R"({{"error":{{"code":"INVALID_KEY","message":"Invalid entity ID"}}}})");
        }}
        std::string key = keyResult.value();

        std::string value;
        switch (m_storage->TryGet(key, value))
        {{
        case ReadResult::Found:
            break;
        case ReadResult::NotFound:
            return HandlerResult::Failure(ResultCategory::NotFound,
                R"({{"error":{{"code":"NOT_FOUND","message":"Entity not found"}}}})");
        case ReadResult::Error:
            return HandlerResult::Failure(ResultCategory::InternalError,
                R"({{"error":{{"code":"STORAGE_ERROR","message":"Failed to read entity"}}}})");
        }}
        json item = json::parse(value);
        if (!item.contains("tenant_id")) {{ item["tenant_id"] = "default"; }}
        if (!item.contains("organization_id")) {{ item["organization_id"] = "default"; }}
        {success_return}
    }}'''


def _generate_update_handler(operation_id: str, domain: str, entity: str,
                             success_variant: str = 'Ok',
                             request_schema_const: str = '') -> str:
    decl = _handler_decl(operation_id)
    success_return = _success_return(success_variant, 'updated.dump()')
    request_check = _request_check(request_schema_const, 'requestBody', 'false')
    return f'''///
/// CRUD handler for {operation_id} — update an existing {entity} entity
///
{decl}
    {{
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("{domain}", "{entity}", id);
        if (!keyResult.has_value())
        {{
            return HandlerResult::Failure(ResultCategory::NotFound,
                R"({{"error":{{"code":"INVALID_KEY","message":"Invalid entity ID"}}}})");
        }}
        std::string key = keyResult.value();

        std::string existing;
        switch (m_storage->TryGet(key, existing))
        {{
        case ReadResult::Found:
            break;
        case ReadResult::NotFound:
            return HandlerResult::Failure(ResultCategory::NotFound,
                R"({{"error":{{"code":"NOT_FOUND","message":"Entity not found"}}}})");
        case ReadResult::Error:
            return HandlerResult::Failure(ResultCategory::InternalError,
                R"({{"error":{{"code":"STORAGE_ERROR","message":"Failed to read entity"}}}})");
        }}

        try
        {{
            json updated = json::parse(existing);
            json requestBody = json::parse(body);
{request_check}            updated.update(requestBody);
            updated["updated_at"] = GetCurrentTimestamp();

            if (!m_storage->Put(key, updated.dump()))
            {{
                return HandlerResult::Failure(ResultCategory::InternalError,
                    R"({{"error":{{"code":"STORAGE_ERROR","message":"Failed to update entity"}}}})");
            }}
            {success_return}
        }}
        catch (const json::parse_error&)
        {{
            return HandlerResult::Failure(ResultCategory::InvalidArgument,
                R"({{"error":{{"code":"PARSE_ERROR","message":"Invalid JSON body"}}}})");
        }}
    }}'''


def _generate_delete_handler(operation_id: str, domain: str, entity: str,
                             success_variant: str = 'Ok') -> str:
    decl = _handler_decl(operation_id)
    success_return = _success_return(success_variant, 'R"({"deleted":true})"')
    return f'''///
/// CRUD handler for {operation_id} — delete a {entity} entity
///
{decl}
    {{
        std::string id = urlPath.substr(urlPath.rfind(kPathSeparator) + 1);

        auto keyResult = KeyBuilder::Build("{domain}", "{entity}", id);
        if (!keyResult.has_value())
        {{
            return HandlerResult::Failure(ResultCategory::NotFound,
                R"({{"error":{{"code":"INVALID_KEY","message":"Invalid entity ID"}}}})");
        }}
        std::string key = keyResult.value();

        if (!m_storage->Delete(key))
        {{
            return HandlerResult::Failure(ResultCategory::InternalError,
                R"({{"error":{{"code":"STORAGE_ERROR","message":"Failed to delete entity"}}}})");
        }}
        {success_return}
    }}'''


def _generate_fallback_handler(operation_id: str) -> str:
    decl = _handler_decl(operation_id)
    return f'''///
/// Fallback handler for {operation_id} — operation type not recognized
///
{decl}
    {{
        return HandlerResult::Failure(ResultCategory::NotFound,
            R"({{"error":{{"code":"INVALID_PATH","message":"Operation not supported"}}}})");
    }}'''


def _generate_register_stub_handlers(operations):
    """Emit the protected virtual RegisterStubHandlers(PluginManager*) body.

    One lambda-wrapped pm->RegisterTypedHandler(...) call per handler, in sorted
    operation order. Uses kStubHandlerPriority (direct constexpr from
    PluginManager.hpp — no macro).
    """
    lines = []
    lines.append('    virtual void RegisterStubHandlers(PluginManager* pm)')
    lines.append('    {')
    for op in operations:
        op_id = op['operationId']
        lines.append(
            f'        pm->RegisterTypedHandler("{op["method"]}", "{op["path"]}", '
            f'"{op_id}",')
        lines.append(
            f'            [this](const RequestContext& ctx, const std::string& m, '
            f'const std::string& p, const std::string& b) {{')
        lines.append(f'                return {op_id}(ctx, m, p, b);')
        lines.append(f'            }}, GetName(), kStubHandlerPriority);')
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
                    operations.append({
                        'path': path,
                        'method': method.upper(),
                        'operationId': op_id,
                        'entity': entity,
                        'responses': op.get('responses', {}),
                        'requestBody': op.get('requestBody'),
                    })

    # Build URL path strings for REGISTER_PLUGIN
    url_path_set = set()
    for op in operations:
        url_path_set.add(op['path'])
    url_path_list = sorted(url_path_set)

    # The request schema of every create and update operation, reduced to the
    # keywords the check enforces, keyed by operationId.
    request_schemas = {}
    for op in operations:
        if classify_operation(op['method'], op['path']) in ('create', 'update'):
            schema = _request_schema(spec, op)
            if schema is not None:
                request_schemas[op['operationId']] = schema

    # Class name: PascalCase the slug + 'Plugin'
    class_name = f'{pascal_case(tag_slug)}Plugin'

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
    lines.append(f'#include "singleton/IPlugin.hpp"')
    lines.append(f'#include "singleton/PluginRegistration.hpp"')
    lines.append(f'#include "singleton/PluginManager.hpp"')
    lines.append(f'#include "storage/IStorageEngine.hpp"')
    lines.append(f'#include "storage/KeyBuilder.hpp"')
    if request_schemas:
        lines.append(f'#include "base/request_schema_check.hpp"')
    lines.append(f'#include "nlohmann/json.hpp"')
    lines.append(f'')
    lines.append(f'#include <chrono>')
    lines.append(f'#include <cstdint>')
    lines.append(f'#include <iomanip>')
    lines.append(f'#include <random>')
    lines.append(f'#include <sstream>')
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
    lines.append(f'    static constexpr unsigned int kUuidHexLength         = 32;')
    lines.append(f'    static constexpr uint8_t      kHexDigitMax           = 15;')
    lines.append(f'    static constexpr char         kPathSeparator         = \'/\';')
    lines.append(f'')
    lines.append(f'    IStorageEngine* m_storage = nullptr;')
    lines.append(f'')

    # REGISTER_PLUGIN references kDefaultPluginPriority (declared above) and
    # expands to public + private members. Place it after the constants, then
    # reopen the protected section it ends: the helpers, the handler stubs and
    # the stub registration below are what a derived class overrides and calls.
    lines.append(f'    REGISTER_PLUGIN(kDefaultPluginPriority, ({{{paths_init}}}))')
    lines.append(f'')
    lines.append(f'protected:')
    lines.append(f'')

    # Helper static methods
    lines.append(f'    /// Generate a random UUID (32 hex characters, no hyphens)')
    lines.append(f'    static std::string GenerateUuid()')
    lines.append(f'    {{')
    lines.append(f'        static thread_local std::mt19937 rng(std::random_device{{}}());')
    lines.append(f'        static thread_local std::uniform_int_distribution<uint8_t> dist(0, kHexDigitMax);')
    lines.append(f'        static constexpr const char* kHexChars = "0123456789abcdef";')
    lines.append(f'')
    lines.append(f'        std::string result;')
    lines.append(f'        result.reserve(kUuidHexLength);')
    lines.append(f'        for (unsigned int i = 0; i < kUuidHexLength; ++i)')
    lines.append(f'        {{')
    lines.append(f'            result += kHexChars[dist(rng)];')
    lines.append(f'        }}')
    lines.append(f'        return result;')
    lines.append(f'    }}')
    lines.append(f'')
    lines.append(f'    /// Get current UTC timestamp in ISO 8601 format')
    lines.append(f'    static std::string GetCurrentTimestamp()')
    lines.append(f'    {{')
    lines.append(f'        auto now = std::chrono::system_clock::now();')
    lines.append(f'        auto time = std::chrono::system_clock::to_time_t(now);')
    lines.append(f'        std::ostringstream oss;')
    lines.append(f'        oss << std::put_time(std::gmtime(&time), "%Y-%m-%dT%H:%M:%SZ");')
    lines.append(f'        return oss.str();')
    lines.append(f'    }}')
    lines.append(f'')

    # Handler stub methods — protected virtual instance methods
    for op in operations:
        fn_body = generate_handler_method(
            op['operationId'], op['method'], op['path'], domain, op['entity'],
            _success_variant(op),
            _schema_const_name(op['operationId']) if op['operationId'] in request_schemas else '')
        lines.append(fn_body)
        lines.append(f'')

    # Overridable handler registration
    lines.append(_generate_register_stub_handlers(operations))
    lines.append(f'')

    # Request schemas — public so a derived plugin's overridden handlers
    # refuse the same bodies as the generated one.
    lines.append(f'public:')
    for op in operations:
        schema = request_schemas.get(op['operationId'])
        if schema is None:
            continue
        text = json.dumps(schema, separators=(',', ':'))
        if ')json"' in text:
            raise ValueError(f'{op["operationId"]}: request schema contains the raw string delimiter')
        lines.append(f'    /// Request schema of {op["operationId"]} from the spec, checked before anything is stored')
        lines.append(f'    static constexpr const char* {_schema_const_name(op["operationId"])} = R"json({text})json";')
        lines.append(f'')

    # Public lifecycle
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
