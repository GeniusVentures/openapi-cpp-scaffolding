# DomainPlugin.cmake
# Shared macro for building domain plugin .dylib/.so/.dll files.
#
# Usage:
#   build_domain_plugin(<prefix>)                   — hand-written _plugin.cpp in module root
#   build_domain_plugin(<prefix> <subdir>)          — generated _plugin.cpp in <subdir>/
#
# The generated plugin wrapper ({prefix}_plugin.cpp) is produced by
# generate_plugin.py during the backend_apis ExternalProject step.

macro(build_domain_plugin PREFIX PLUGIN_SUBDIR)
    # Standalone redirects the generated tree into the binary tree and
    # publishes ${PREFIX}_GENERATED_DIR; parent mode leaves it unset and
    # falls back to the tracked in-tree generated directory.
    set(_GEN_DIR "${${PREFIX}_GENERATED_DIR}")
    if(NOT _GEN_DIR)
        set(_GEN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/generated")
    endif()

    if(${ARGC} EQUAL 1)
        set(_SUBDIR "")
        set(PLUGIN_CPP "${CMAKE_CURRENT_SOURCE_DIR}/${PREFIX}_plugin.cpp")
    else()
        set(_SUBDIR "${PLUGIN_SUBDIR}/")
        set(PLUGIN_CPP "${_GEN_DIR}/${PREFIX}_plugin.cpp")
    endif()

    # Mark as generated — overwritten by generate_plugin.py during build
    set_source_files_properties(${PLUGIN_CPP} PROPERTIES GENERATED TRUE)

    # Model sources from OpenAPI-generated code (cpp-pistache-server template)
    file(GLOB MODEL_SOURCES CONFIGURE_DEPENDS "${_GEN_DIR}/model/*.cpp")

    option(USE_DERIVED_CLASS "Provide a hand-written derived plugin class with its own EXPORT_PLUGIN" OFF)

    # When ON, skip the generated export shim — the module adds its own .cpp with
    # EXPORT_PLUGIN for the derived class.
    if(NOT USE_DERIVED_CLASS)
        set(_PLUGIN_SOURCES ${PLUGIN_CPP} ${MODEL_SOURCES})
    else()
        set(_PLUGIN_SOURCES ${MODEL_SOURCES})
    endif()

    add_library(${PREFIX}_api SHARED ${_PLUGIN_SOURCES})

    target_include_directories(${PREFIX}_api PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
        "${_GEN_DIR}"
        "${_GEN_DIR}/model"
        "${_THIRDPARTY_DIR}/json/single_include"
    )

    target_link_libraries(${PREFIX}_api PRIVATE
        component_factory
        storage
    )

    # Depend on the ExternalProject that generates code + plugin wrapper
    if(TARGET ${PREFIX}_api_ep)
        add_dependencies(${PREFIX}_api ${PREFIX}_api_ep)
    endif()

    # Output to plugins/ directory for easy server loading. RUNTIME too: on
    # Windows the plugin DLL is the runtime artifact — LIBRARY_OUTPUT_DIRECTORY
    # only steers the import library. Multi-config generators append $<CONFIG>
    # to the plain directories; the per-config entries pin BOTH the DLL and
    # the dylib/.so (a shared plugin is the LIBRARY artifact on macOS/Linux)
    # into plugins/.
    set_target_properties(${PREFIX}_api PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
        PREFIX ""
    )
    foreach(_CONFIG ${CMAKE_CONFIGURATION_TYPES})
        string(TOUPPER "${_CONFIG}" _CONFIG_UPPER)
        set_target_properties(${PREFIX}_api PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY_${_CONFIG_UPPER} "${CMAKE_BINARY_DIR}/plugins"
            LIBRARY_OUTPUT_DIRECTORY_${_CONFIG_UPPER} "${CMAKE_BINARY_DIR}/plugins")
    endforeach()

    # Install plugin .dylib/.so/.dll to <prefix>/plugins/
    install(TARGETS ${PREFIX}_api
        LIBRARY DESTINATION plugins
        RUNTIME DESTINATION plugins
    )
endmacro()
