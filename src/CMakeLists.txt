find_program(OPENAPI_GENERATOR_CLI openapi-generator-cli)

if(NOT OPENAPI_GENERATOR_CLI)
    message(FATAL_ERROR "openapi-generator-cli not found. "
                        "Install with: pnpm install -g @openapitools/openapi-generator-cli")
endif()

# find_package, not find_program(python3): native Windows exposes the
# interpreter as python.exe / py.exe, and the program-name lookup fails
# there even when Python is installed. Kept as PYTHON3_EXECUTABLE so the
# ExternalProject step definitions below stay unchanged.
find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(PYTHON3_EXECUTABLE "${Python3_EXECUTABLE}")

include(ExternalProject)

# Scan submodule-internal specs (e.g., identity_openapi.json — ships with scaffolding)
file(GLOB SPEC_FILES "${CMAKE_CURRENT_SOURCE_DIR}/../json/*_openapi.json")

# Scan parent-project specs (e.g., gsm_openapi.json in api-specs/ — project-specific,
# outside the submodule so the parent repo owns them). Standalone builds own only
# the scaffold's json/ specs, so the parent-layout glob is skipped when top-level.
if(NOT PROJECT_IS_TOP_LEVEL)
    file(GLOB EXTERNAL_SPEC_FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../../api-specs/*_openapi.json")
    list(APPEND SPEC_FILES ${EXTERNAL_SPEC_FILES})
else()
    set(EXTERNAL_SPEC_FILES "")
endif()

set(BACKEND_API_TARGETS "")
set(BACKEND_PLUGIN_TARGETS "")

# Parent-supplied schema mappings (declare-before-consume): when the parent
# sets API_SCHEMA_MAPPINGS before adding this scaffold, every parent-owned
# (redirected) domain passes it to openapi-generator as --schema-mappings —
# mapped schemas are treated as externally supplied models and are NOT
# generated into the domain tree (the parent compiles them once from a
# shared spec). Scaffold-internal specs are never mapped: the standalone
# scaffold owns and generates all of its models.
set(API_SCHEMA_MAPPINGS "" CACHE STRING
    "Comma-separated schema=name mappings for parent-owned domains (externally supplied models)")

foreach(SPEC_FILE ${SPEC_FILES})
    get_filename_component(SPEC_BASENAME ${SPEC_FILE} NAME_WE)
    string(REPLACE "_openapi" "" PREFIX ${SPEC_BASENAME})

    set(SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/${PREFIX}")
    set(GEN_DIR "${SRC_DIR}/generated")

    # Parent-owned domains (specs from the consuming parent's api-specs/)
    # redirect generation into the parent's tree when the parent declares
    # BACKEND_GENERATED_ROOT, and the PARENT builds their plugin dylibs —
    # the frontend-scaffold pattern: this repo is the generator + framework
    # and builds only its own modules (in-repo specs like identity).
    # Standalone builds redirect every domain's generation into the binary
    # tree (BACKEND_GENERATED_ROOT, default <bindir>/generated) so tracked
    # sources are never mutated.
    set(_PARENT_REDIRECT FALSE)
    if(PROJECT_IS_TOP_LEVEL)
        set(GEN_DIR "${BACKEND_GENERATED_ROOT}/${PREFIX}/generated")
    elseif(NOT PROJECT_IS_TOP_LEVEL AND "${SPEC_FILE}" IN_LIST EXTERNAL_SPEC_FILES AND BACKEND_GENERATED_ROOT)
        set(_PARENT_REDIRECT TRUE)
        set(GEN_DIR "${BACKEND_GENERATED_ROOT}/${PREFIX}/generated")
    endif()

    set(_SCHEMA_MAPPING_ARGS "")
    if(_PARENT_REDIRECT AND API_SCHEMA_MAPPINGS)
        set(_SCHEMA_MAPPING_ARGS --schema-mappings ${API_SCHEMA_MAPPINGS})
    endif()

    # ExternalProject steps must chdir into a directory that exists at build
    # time. In-tree domains run from their source dir (picking up the
    # per-domain openapitools.json generator pin). A redirected domain whose
    # prefix has no scaffold src/ entry falls back to the generation dir —
    # the cmake-time plugin-placeholder write guarantees it exists.
    set(_EP_WORK_DIR "${SRC_DIR}")
    if(NOT EXISTS "${_EP_WORK_DIR}")
        set(_EP_WORK_DIR "${GEN_DIR}")
    endif()

    # Standalone configure-time pre-generation: generate models, fix them and
    # produce the plugin wrapper into the build tree BEFORE the domain
    # subdirectory globs ${GEN_DIR}/model/*.cpp, so a clean single-pass build
    # sees every generated source. The configure-time stamp is independent of
    # the ExternalProject step stamps, so the first build may still re-run the
    # ExternalProject generation steps.
    if(PROJECT_IS_TOP_LEVEL)
        file(MAKE_DIRECTORY "${GEN_DIR}")
        set(_PREGEN_STAMP "${GEN_DIR}/.pregen_model_stamp")
        set(_SCAFFOLD_GENERATOR_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/generate_plugin.py")
        set(_SCAFFOLD_FIX_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/fix_generated_destructors.py")
        set(_SCAFFOLD_OPENAPITOOLS_JSON "${SRC_DIR}/openapitools.json")
        set(_EXPECTED_STAMP "${SPEC_FILE}")
        file(SHA256 "${_SCAFFOLD_GENERATOR_SCRIPT}" _SCAFFOLD_GENERATOR_HASH)
        file(SHA256 "${_SCAFFOLD_FIX_SCRIPT}" _SCAFFOLD_FIX_HASH)
        string(APPEND _EXPECTED_STAMP "|generate_plugin=${_SCAFFOLD_GENERATOR_HASH}")
        string(APPEND _EXPECTED_STAMP "|fix_destructors=${_SCAFFOLD_FIX_HASH}")
        if(EXISTS "${_SCAFFOLD_OPENAPITOOLS_JSON}")
            file(SHA256 "${_SCAFFOLD_OPENAPITOOLS_JSON}" _SCAFFOLD_OPENAPITOOLS_HASH)
            string(APPEND _EXPECTED_STAMP "|openapitools=${_SCAFFOLD_OPENAPITOOLS_HASH}")
        endif()
        if(EXISTS "${_PREGEN_STAMP}")
            file(READ "${_PREGEN_STAMP}" _ACTUAL_STAMP)
        else()
            set(_ACTUAL_STAMP "")
        endif()
        set(_PREGEN_OPENAPITOOLS_NEWER FALSE)
        if(EXISTS "${_SCAFFOLD_OPENAPITOOLS_JSON}")
            if("${_SCAFFOLD_OPENAPITOOLS_JSON}" IS_NEWER_THAN "${_PREGEN_STAMP}")
                set(_PREGEN_OPENAPITOOLS_NEWER TRUE)
            endif()
        endif()
        if(NOT EXISTS "${GEN_DIR}/model"
           OR "${SPEC_FILE}" IS_NEWER_THAN "${_PREGEN_STAMP}"
           OR "${_SCAFFOLD_GENERATOR_SCRIPT}" IS_NEWER_THAN "${_PREGEN_STAMP}"
           OR "${_SCAFFOLD_FIX_SCRIPT}" IS_NEWER_THAN "${_PREGEN_STAMP}"
           OR _PREGEN_OPENAPITOOLS_NEWER
           OR NOT _ACTUAL_STAMP STREQUAL _EXPECTED_STAMP)
            execute_process(
                COMMAND ${OPENAPI_GENERATOR_CLI} generate
                    -i ${SPEC_FILE} -g cpp-pistache-server -o ${GEN_DIR}
                    ${_SCHEMA_MAPPING_ARGS}
                WORKING_DIRECTORY "${_EP_WORK_DIR}"
                RESULT_VARIABLE _PREGEN_RESULT)
            if(NOT _PREGEN_RESULT EQUAL 0)
                message(FATAL_ERROR
                    "Configure-time model pre-generation failed for ${PREFIX} (${SPEC_FILE})")
            endif()
            execute_process(
                COMMAND ${PYTHON3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/fix_generated_destructors.py
                    --spec ${SPEC_FILE} ${GEN_DIR}/model
                WORKING_DIRECTORY "${_EP_WORK_DIR}"
                RESULT_VARIABLE _PREGEN_FIX_RESULT)
            if(NOT _PREGEN_FIX_RESULT EQUAL 0)
                message(FATAL_ERROR
                    "Configure-time destructor fix failed for ${PREFIX} (${SPEC_FILE})")
            endif()
            # Independent of ExternalProject step stamps; the first build may
            # still run the EP generation steps.
            file(WRITE "${_PREGEN_STAMP}" "${_EXPECTED_STAMP}")
        endif()
        if(NOT EXISTS "${GEN_DIR}/${PREFIX}_plugin.hpp")
            execute_process(
                COMMAND ${PYTHON3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/generate_plugin.py
                    ${SPEC_FILE} "${GEN_DIR}/${PREFIX}_plugin.cpp"
                WORKING_DIRECTORY "${_EP_WORK_DIR}"
                RESULT_VARIABLE _PREGEN_PLUGIN_RESULT)
            if(NOT _PREGEN_PLUGIN_RESULT EQUAL 0)
                message(FATAL_ERROR
                    "Configure-time plugin wrapper generation failed for ${PREFIX} (${SPEC_FILE})")
            endif()
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${GEN_DIR}/model" "${SPEC_FILE}")
        # Publish locally for this directory's add_subdirectory(${SRC_DIR})
        # and to the parent (scaffold root) scope so the sibling tests dir
        # resolves the same generated tree.
        set(${PREFIX}_GENERATED_DIR "${GEN_DIR}")
        set(${PREFIX}_GENERATED_DIR "${GEN_DIR}" PARENT_SCOPE)
    endif()

    set(PLUGIN_CPP "${GEN_DIR}/${PREFIX}_plugin.cpp")

    # Create cmake-time placeholder — overwritten by generate_plugin.py during build
    if(NOT EXISTS "${PLUGIN_CPP}")
        file(WRITE "${PLUGIN_CPP}" "// Placeholder — overwritten by generate_plugin.py during build\n")
    endif()

    # ExternalProject keeps its own step stamps, independent of the
    # configure-time pregen stamp above: the first build may re-run generation
    # even after pre-generation.
    # Step 1: OpenAPI code generation (existing)
    # ExternalProject target uses _ep suffix to avoid conflict with add_library target
    ExternalProject_Add(${PREFIX}_api_ep
        PREFIX ${PREFIX}_api_ep
        SOURCE_DIR "${GEN_DIR}"
        DOWNLOAD_COMMAND ""
        UPDATE_COMMAND ""
        PATCH_COMMAND ""
        CONFIGURE_COMMAND ""
        BUILD_COMMAND ""
        INSTALL_COMMAND ""
        CMAKE_CACHE_ARGS
            -DCMAKE_BUILD_TYPE:STRING=${CMAKE_BUILD_TYPE}
            -DCMAKE_INSTALL_PREFIX:PATH=<INSTALL_DIR>
    )

    ExternalProject_Add_Step(${PREFIX}_api_ep generate_code
        COMMAND ${OPENAPI_GENERATOR_CLI} generate
            -i ${SPEC_FILE}
            -g cpp-pistache-server
            -o ${GEN_DIR}
            ${_SCHEMA_MAPPING_ARGS}
        DEPENDS ${SPEC_FILE}
        DEPENDEES configure
        WORKING_DIRECTORY "${_EP_WORK_DIR}"
        COMMENT "Generating C++ API code for ${PREFIX} from ${SPEC_BASENAME}"
        ALWAYS OFF
        LOG ON
    )

    # Step 2: Fix generated code issues (destructor syntax, null guards)
    # Direct invocation with the model DIRECTORY and --spec: no POSIX shell
    # (native Windows builds have none), and the script reads nullability
    # from the spec — only schema-nullable optionals get null guards.
    if(PYTHON3_EXECUTABLE)
        ExternalProject_Add_Step(${PREFIX}_api_ep fix_generated
            COMMAND ${PYTHON3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/fix_generated_destructors.py
                --spec ${SPEC_FILE}
                ${GEN_DIR}/model
            DEPENDEES generate_code
            WORKING_DIRECTORY "${_EP_WORK_DIR}"
            COMMENT "Fixing generated code for ${PREFIX}"
            ALWAYS OFF
            LOG ON
        )

        # Step 3: Generate plugin wrapper from OpenAPI spec. The generator is a
        # dependency too: a changed script changes the wrapper, whatever the
        # spec says.
        ExternalProject_Add_Step(${PREFIX}_api_ep generate_plugin
            COMMAND ${PYTHON3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/generate_plugin.py
                ${SPEC_FILE}
                ${PLUGIN_CPP}
            DEPENDS ${SPEC_FILE} ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/generate_plugin.py
            DEPENDEES fix_generated
            WORKING_DIRECTORY "${_EP_WORK_DIR}"
            COMMENT "Generating plugin wrapper for ${PREFIX}"
            ALWAYS OFF
            LOG ON
        )
    endif()

    list(APPEND BACKEND_API_TARGETS ${PREFIX}_api_ep)

    # Step 3: Add domain subdirectory for building the plugin .dylib.
    # Skipped for redirected parent-owned domains — the parent's build owns
    # their dylibs (see BACKEND_GENERATED_ROOT above).
    if(NOT _PARENT_REDIRECT AND EXISTS "${SRC_DIR}/CMakeLists.txt")
        add_subdirectory(${SRC_DIR} ${CMAKE_CURRENT_BINARY_DIR}/${PREFIX})
        list(APPEND BACKEND_PLUGIN_TARGETS ${PREFIX}_api_plugin)
    endif()
endforeach()

add_custom_target(backend_apis DEPENDS ${BACKEND_API_TARGETS})

add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/outcome)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/singleton)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/storage)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/base)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/archive)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/tunnel)
