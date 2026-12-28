find_package(GTest CONFIG REQUIRED)
include(CTest)

enable_testing()

function(add_unittest test_name)
    add_executable(${test_name} ${ARGN})
    target_link_libraries(${test_name}
        PRIVATE
        component_factory
        storage
        GTest::gtest_main
    )
    target_include_directories(${test_name}
        PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../src"
    )
    add_test(
        NAME ${test_name}
        COMMAND ${test_name}
    )
endfunction()

add_unittest(test_fnv1a test_fnv1a.cpp)
add_unittest(test_plugin_manager test_plugin_manager.cpp)
add_unittest(test_mock_plugin test_mock_plugin.cpp)
add_unittest(test_storage_engine test_storage_engine.cpp)
add_unittest(test_change_callback test_change_callback.cpp)
# A deadlocked callback test must fail, not hang the whole run
set_tests_properties(test_change_callback PROPERTIES TIMEOUT 60)

# HTTP error-envelope status mapping (auth failures answered 200 — walk B1)
add_executable(test_http_error_status
    test_http_error_status.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/base/http_error_status.cpp"
)
target_link_libraries(test_http_error_status PRIVATE
    component_factory
    storage
    GTest::gtest_main
    Boost::headers
    nlohmann_json::nlohmann_json
)
target_include_directories(test_http_error_status PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
add_test(NAME test_http_error_status COMMAND test_http_error_status)

# Typed handler result contract (categories, success variants, legacy channel)
add_executable(test_handler_result
    test_handler_result.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/base/http_error_status.cpp"
)
target_link_libraries(test_handler_result PRIVATE
    component_factory
    storage
    GTest::gtest_main
    Boost::headers
    nlohmann_json::nlohmann_json
)
target_include_directories(test_handler_result PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
add_test(NAME test_handler_result COMMAND test_handler_result)

# Generated stub GET/UPDATE read triage (TryGet absence vs read failure)
add_executable(test_generated_plugin_storage_triage
    test_generated_plugin_storage_triage.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/base/http_error_status.cpp"
)
target_link_libraries(test_generated_plugin_storage_triage PRIVATE
    component_factory
    storage
    GTest::gtest_main
    Boost::headers
    nlohmann_json::nlohmann_json
)
target_include_directories(test_generated_plugin_storage_triage PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
add_test(NAME test_generated_plugin_storage_triage COMMAND test_generated_plugin_storage_triage)

# Request body checked against the operation's request schema (one helper, every refusal kind)
add_executable(test_request_schema_check
    test_request_schema_check.cpp
)
target_link_libraries(test_request_schema_check PRIVATE
    GTest::gtest_main
    nlohmann_json::nlohmann_json
)
target_include_directories(test_request_schema_check PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
add_test(NAME test_request_schema_check COMMAND test_request_schema_check)

# Generated create/update handlers refuse a body the request schema does not allow
add_executable(test_generated_plugin_request_schema
    test_generated_plugin_request_schema.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/base/http_error_status.cpp"
)
target_link_libraries(test_generated_plugin_request_schema PRIVATE
    component_factory
    storage
    GTest::gtest_main
    Boost::headers
    nlohmann_json::nlohmann_json
)
target_include_directories(test_generated_plugin_request_schema PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
add_test(NAME test_generated_plugin_request_schema COMMAND test_generated_plugin_request_schema)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME test_generate_plugin
    COMMAND "${Python3_EXECUTABLE}" -B -m unittest discover -s tests -p test_generate_plugin.py
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.."
)

# Auth utilities tests (JWT + PBKDF2)
add_executable(test_auth
    test_auth.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/identity/auth_utils.cpp"
)
target_link_libraries(test_auth PRIVATE
    component_factory
    storage
    GTest::gtest_main
    OpenSSL::Crypto
    nlohmann_json::nlohmann_json
)
target_include_directories(test_auth PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/identity/../jwt-cpp/include"
)
add_test(NAME test_auth COMMAND test_auth)

# Auth login handler integration tests (login, logout, me, refresh against real RocksDB)
# P-12c: every target that compiles identity_auth_handlers.cpp also compiles
# SessionStore.cpp — the handlers' session mutations live there.
# 23.2-05 InfraGates: test_auth_login.cpp compiles the archive and tunnel
# plugin .cpp files into unnamed namespaces (their registration entry
# points — Initialize — register the admin routes on the fixture's
# PluginManager), so this target also compiles the plugins' support TUs
# and links their dependencies (Boost.Beast/Asio headers, OpenSSL::SSL
# for the S3/Cloudflare clients, Boost::filesystem/system for
# boost::process in SubprocessManager).
add_executable(test_auth_login
    test_auth_login.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/identity/auth_utils.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/identity/SessionStore.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/identity/identity_auth_handlers.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/base/http_error_status.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/archive/S3Client.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/archive/StreamingWorker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/tunnel/BinaryDiscovery.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/tunnel/CloudflareClient.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/tunnel/SubprocessManager.cpp"
)
target_link_libraries(test_auth_login PRIVATE
    component_factory
    storage
    GTest::gtest_main
    OpenSSL::Crypto
    OpenSSL::SSL
    spdlog::spdlog
    Boost::headers
    Boost::filesystem
    Boost::system
)
target_include_directories(test_auth_login PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/identity/../jwt-cpp/include"
    # os::SetEnvVar/os::ClearEnvVar seam (23.2-02, P-12b): the platform
    # header resolves exactly the way genius_ai_server resolves it.
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/os/${TARGET_PLATFORM}"
)
target_link_libraries(test_auth_login PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME test_auth_login COMMAND test_auth_login)

# S3Client tests
add_executable(test_s3_client
    test_s3_client.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/archive/S3Client.cpp"
)
target_link_libraries(test_s3_client PRIVATE
    component_factory
    storage
    GTest::gtest_main
    Boost::headers
    OpenSSL::Crypto
    OpenSSL::SSL
    spdlog::spdlog
)
target_include_directories(test_s3_client PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
add_test(NAME test_s3_client COMMAND test_s3_client)

# StreamingWorker tests
add_executable(test_streaming_worker
    test_streaming_worker.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/archive/S3Client.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/archive/StreamingWorker.cpp"
)
target_link_libraries(test_streaming_worker PRIVATE
    component_factory
    storage
    GTest::gtest_main
    Boost::headers
    nlohmann_json::nlohmann_json
    OpenSSL::Crypto
    OpenSSL::SSL
    spdlog::spdlog
)
target_include_directories(test_streaming_worker PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
add_test(NAME test_streaming_worker COMMAND test_streaming_worker)

# Archive admin API handler integration tests
add_executable(test_archive_handlers
    test_archive_handlers.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/base/http_error_status.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/archive/S3Client.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/archive/StreamingWorker.cpp"
)
target_link_libraries(test_archive_handlers PRIVATE
    component_factory
    # auth_utils BEFORE storage: auth_utils.o references KeyBuilder from the
    # storage library, and GNU ld is single-pass (DEF-01 class) — the
    # dependency must be named before the library whose members it pulls.
    auth_utils
    storage
    GTest::gtest_main
    Boost::headers
    nlohmann_json::nlohmann_json
    OpenSSL::Crypto
    OpenSSL::SSL
    spdlog::spdlog
)
target_include_directories(test_archive_handlers PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
add_test(NAME test_archive_handlers COMMAND test_archive_handlers)

# The POS/locations/table handler suites and the OrderEntry store suite moved
# to the consuming parent repo (backend/tests) — derivative tests do not live
# in the scaffold.

# Tunnel setup wizard handler integration tests
add_executable(test_tunnel_setup
    test_tunnel_setup.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/base/http_error_status.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/tunnel/SubprocessManager.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/tunnel/BinaryDiscovery.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/tunnel/CloudflareClient.cpp"
)
target_link_libraries(test_tunnel_setup PRIVATE
    component_factory
    # auth_utils BEFORE storage: auth_utils.o references KeyBuilder from the
    # storage library, and GNU ld is single-pass (DEF-01 class) — the
    # dependency must be named before the library whose members it pulls.
    auth_utils
    storage
    GTest::gtest_main
    Boost::headers
    Boost::filesystem
    Boost::system
    nlohmann_json::nlohmann_json
    OpenSSL::Crypto
    OpenSSL::SSL
    spdlog::spdlog
)
target_include_directories(test_tunnel_setup PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
add_test(NAME test_tunnel_setup COMMAND test_tunnel_setup)


# Generated model null-guard regressions (tracked trees — see
# test_generated_models.cpp header; standalone resolves identity through the
# build-tree ${identity_GENERATED_DIR} published by src/CMakeLists.txt).
# Compiles the model TUs directly, whole trees per domain so model
# cross-references resolve. Shared schemas (Helpers/ErrorResponse/...)
# generate identical TUs in every tree — link one copy by skipping any
# locations file whose name already appears in the commerce set (same rule
# as the parent twins).
foreach(_domain IN ITEMS commerce locations identity)
    set(_${_domain}_GEN_DIR "${${_domain}_GENERATED_DIR}")
    if(NOT _${_domain}_GEN_DIR)
        set(_${_domain}_GEN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../src/${_domain}/generated")
    endif()
endforeach()
target_include_directories(test_auth_login PRIVATE "${_identity_GEN_DIR}")
file(GLOB _GENERATED_COMMERCE_MODEL_SRCS
    "${_commerce_GEN_DIR}/model/*.cpp")
file(GLOB _GENERATED_LOCATIONS_MODEL_SRCS
    "${_locations_GEN_DIR}/model/*.cpp")
file(GLOB _GENERATED_IDENTITY_MODEL_SRCS
    "${_identity_GEN_DIR}/model/*.cpp")
set(_COMMERCE_MODEL_FILE_NAMES "")
foreach(_src ${_GENERATED_COMMERCE_MODEL_SRCS})
    get_filename_component(_name "${_src}" NAME)
    list(APPEND _COMMERCE_MODEL_FILE_NAMES "${_name}")
endforeach()
foreach(_src ${_GENERATED_LOCATIONS_MODEL_SRCS})
    get_filename_component(_name "${_src}" NAME)
    if("${_name}" IN_LIST _COMMERCE_MODEL_FILE_NAMES)
        list(REMOVE_ITEM _GENERATED_LOCATIONS_MODEL_SRCS "${_src}")
    endif()
endforeach()
foreach(_src ${_GENERATED_IDENTITY_MODEL_SRCS})
    get_filename_component(_name "${_src}" NAME)
    if("${_name}" IN_LIST _COMMERCE_MODEL_FILE_NAMES)
        list(REMOVE_ITEM _GENERATED_IDENTITY_MODEL_SRCS "${_src}")
    endif()
endforeach()
add_unittest(test_generated_models
    test_generated_models.cpp
    ${_GENERATED_COMMERCE_MODEL_SRCS}
    ${_GENERATED_LOCATIONS_MODEL_SRCS}
    ${_GENERATED_IDENTITY_MODEL_SRCS}
)
target_include_directories(test_generated_models PRIVATE
    "${_commerce_GEN_DIR}/model"
    "${_locations_GEN_DIR}/model"
    "${_identity_GEN_DIR}/model"
)
target_link_libraries(test_generated_models PRIVATE nlohmann_json::nlohmann_json)
# Belt-and-braces race guard: the standalone build-tree identity models are
# also rewritten by the build-time identity_api_ep steps. Configure-time
# pre-generation and the ExternalProject keep independent stamps, so the
# first build may still run the EP generation steps; ordering the EP before
# this target's compilation prevents a parallel `all` build from racing the
# model glob's source files.
if(TARGET identity_api_ep)
    add_dependencies(test_auth_login identity_api_ep)
    add_dependencies(test_generated_models identity_api_ep)
endif()
