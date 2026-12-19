# Copy OpenAPI specs next to the server binary at configure time.
# The server reads g_exeDir + "/json"; derive the destination from this
# directory's binary dir so both layouts resolve: parent (<bin>/scaffold/json
# -> <bin>/scaffold/src/base/json) and standalone (<bin>/json ->
# <bin>/src/base/json, next to genius_ai_server).
cmake_path(SET _SCAFFOLD_JSON_DEST NORMALIZE "${CMAKE_CURRENT_BINARY_DIR}/../src/base/json")
file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/" DESTINATION "${_SCAFFOLD_JSON_DEST}"
     FILES_MATCHING PATTERN "*.json")

# Install specs next to the binary (<prefix>/bin/json/).
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/"
    DESTINATION "${CMAKE_INSTALL_BINDIR}/json"
    FILES_MATCHING PATTERN "*.json"
)
