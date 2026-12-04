list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../../cmake")
include(DomainPlugin)

# Provide a derived class with real auth handlers instead of CRUD stubs
set(USE_DERIVED_CLASS ON)
build_domain_plugin(identity generated)

add_library(auth_utils STATIC auth_utils.cpp SessionStore.cpp)
target_include_directories(auth_utils PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../jwt-cpp/include")
# nlohmann_json joins for the session-record parse (23.2-03): SessionStore
# reads/writes the {session_id, refresh_digest, updated_at} record — the
# thirdparty nlohmann single-include, never the vendored include/json.hpp
# Boost.JSON facade.
target_link_libraries(auth_utils PUBLIC OpenSSL::Crypto component_factory spdlog::spdlog nlohmann_json::nlohmann_json)

# Derived plugin class (EXPORT_PLUGIN lives here) + auth override handlers
target_sources(identity_api PRIVATE identity_plugin_impl.cpp identity_auth_handlers.cpp)
target_link_libraries(identity_api PRIVATE auth_utils)
