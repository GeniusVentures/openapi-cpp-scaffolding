add_library(component_factory
    CComponentFactory.cpp
    PluginManager.cpp
)

target_include_directories(component_factory
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
    "${CMAKE_CURRENT_SOURCE_DIR}/../os/${TARGET_PLATFORM}"
)

# PluginManager.cpp parses handler bodies (error envelopes) with nlohmann;
# the dependency stays PRIVATE because the header exposes no json types.
target_link_libraries(component_factory
    PUBLIC
    outcome
    Boost::headers
    spdlog::spdlog
    PRIVATE
    nlohmann_json::nlohmann_json
)

project_install(component_factory)
