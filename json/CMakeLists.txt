# Copy OpenAPI specs next to the server binary at configure time.
# The server reads g_exeDir + "/json"; derive the destination from this
# directory's binary dir so both layouts resolve: parent (<bin>/scaffold/json
# -> <bin>/scaffold/src/base/json) and standalone (<bin>/json ->
# <bin>/src/base/json, next to genius_ai_server).
cmake_path(SET _SCAFFOLD_JSON_BASE NORMALIZE "${CMAKE_CURRENT_BINARY_DIR}/../src/base")
cmake_path(SET _SCAFFOLD_JSON_DEST NORMALIZE "${_SCAFFOLD_JSON_BASE}/json")
file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/" DESTINATION "${_SCAFFOLD_JSON_DEST}"
     FILES_MATCHING PATTERN "*.json")
# Multi-config generators (VS/Xcode/Ninja Multi-Config) place the server under
# <base>/<CONFIG>/, so it reads <base>/<CONFIG>/json; copy the specs there too.
if(CMAKE_CONFIGURATION_TYPES)
    foreach(_SCAFFOLD_CONFIG IN LISTS CMAKE_CONFIGURATION_TYPES)
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/"
             DESTINATION "${_SCAFFOLD_JSON_BASE}/${_SCAFFOLD_CONFIG}/json"
             FILES_MATCHING PATTERN "*.json")
    endforeach()
endif()

# Install specs next to the binary (<prefix>/bin/json/).
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/"
    DESTINATION "${CMAKE_INSTALL_BINDIR}/json"
    FILES_MATCHING PATTERN "*.json"
)
