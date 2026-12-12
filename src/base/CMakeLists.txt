# Shared id / UTC-time helper: pure C++17, no OS call, usable from any
# plugin, service or generated header.
add_library(idtime STATIC IdTime.cpp)
target_include_directories(idtime PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
project_install(idtime)

# Wire-status resolution for routed plugin results, extracted from the
# server dispatch so the error-envelope rule is unit-testable.
add_library(response_status STATIC ResponseStatus.cpp)
target_include_directories(response_status PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(response_status PRIVATE nlohmann_json::nlohmann_json)
project_install(response_status)

# Tenant scoping and schema-field filtering for the generated CRUD stubs,
# one copy for every generated domain.
add_library(row_access STATIC RowAccess.cpp)
target_include_directories(row_access PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
target_link_libraries(row_access PUBLIC nlohmann_json::nlohmann_json)
project_install(row_access)

# Plugins link these archives into SHARED libraries; PIC keeps the
# relocations linkable on toolchains that do not default to PIE.
set_target_properties(idtime response_status row_access PROPERTIES
    POSITION_INDEPENDENT_CODE ON)

add_executable(genius_ai_server
    main.cpp
)

target_link_libraries(genius_ai_server PRIVATE idtime response_status)

target_include_directories(genius_ai_server PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../os/${TARGET_PLATFORM}"
)

target_link_libraries(genius_ai_server
    PRIVATE
    gsm_backend
    component_factory
    storage
    auth_utils
    Boost::system
    OpenSSL::Crypto
    nlohmann_json::nlohmann_json
)

if(TARGET backend_apis)
    add_dependencies(genius_ai_server backend_apis)
endif()

# Copy swagger UI next to the binary — re-copies when the source changes.
add_custom_command(
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/swagger/index.html"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/swagger"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/swagger/index.html"
        "${CMAKE_CURRENT_BINARY_DIR}/swagger/index.html"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/swagger/index.html"
)
add_custom_target(swagger_ui DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/swagger/index.html")
add_dependencies(genius_ai_server swagger_ui)

# Install swagger next to the binary so it finds it at g_exeDir + "/swagger/".
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/swagger/index.html"
    DESTINATION "${CMAKE_INSTALL_BINDIR}/swagger")

project_install(genius_ai_server)
