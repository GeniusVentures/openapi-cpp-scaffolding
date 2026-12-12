#
# archive/CMakeLists.txt
# Build configuration for the archive plugin shared library.
# This plugin streams RocksDB changes to S3-compatible storage.
#

set(ARCHIVE_SOURCES
    archive_plugin.cpp
    S3Client.cpp
    StreamingWorker.cpp
)

add_library(archive_api SHARED ${ARCHIVE_SOURCES})

target_include_directories(archive_api PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(archive_api PRIVATE
    component_factory
    # The handlers call the public HasPermission check owned by the
    # identity module's auth_utils library (the one grant test).
    auth_utils
    storage
    Boost::headers
    nlohmann_json::nlohmann_json
    OpenSSL::Crypto
    OpenSSL::SSL
    spdlog::spdlog
)

set_target_properties(archive_api PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
    PREFIX ""
)
foreach(_CONFIG ${CMAKE_CONFIGURATION_TYPES})
    string(TOUPPER "${_CONFIG}" _CONFIG_UPPER)
    set_target_properties(archive_api PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_${_CONFIG_UPPER} "${CMAKE_BINARY_DIR}/plugins"
        LIBRARY_OUTPUT_DIRECTORY_${_CONFIG_UPPER} "${CMAKE_BINARY_DIR}/plugins")
endforeach()

install(TARGETS archive_api
    LIBRARY DESTINATION plugins
    RUNTIME DESTINATION plugins
)
