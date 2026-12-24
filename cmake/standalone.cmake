# standalone.cmake — standalone-only bootstrap for the scaffold root entry.
#
# Included from the scaffold's top-level CMakeLists.txt only when
# PROJECT_IS_TOP_LEVEL is true (the scaffold's own project() has re-scoped the
# variable). Parent-integrated add_subdirectory() builds skip this file and
# keep dependency, compiler-setting and test control with the consuming
# project; shared target definitions live in src/ + cmake/DomainPlugin.cmake.

# CTest defines BUILD_TESTING before the root gate and honors -DBUILD_TESTING=OFF.
include(CTest)

# The thirdparty build directory embeds the build type in its path. For
# multi-config generators CMAKE_BUILD_TYPE is normally empty; default it to
# Debug for dependency-directory derivation only (the generator still selects
# the per-config build variant; single-config semantics are not forced
# elsewhere).
if(NOT CMAKE_BUILD_TYPE)
    if(CMAKE_CONFIGURATION_TYPES)
        message(STATUS
            "CMAKE_BUILD_TYPE is unset for a multi-config generator; using Debug "
            "for the thirdparty dependency directory")
    endif()
    set(CMAKE_BUILD_TYPE Debug)
endif()

# C++17 / PIC / global definitions mirroring the parent build parameters.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON CACHE BOOL "")

add_compile_definitions(
    _WIN32_WINNT=0x0601
    BOOST_BIND_GLOBAL_PLACEHOLDERS
    _USE_INSTALLED_BOOST_JSON_=TRUE
    CRYPTO3_CODEC_BASE58
    SPDLOG_FMT_EXTERNAL
)

# Install directories: pin libdir (GNUInstallDirs resolves lib64 on
# RedHat-family Linux) and the project export name used by project_install().
set(CMAKE_INSTALL_LIBDIR lib)
include(GNUInstallDirs)
set(PROJECT_ROOT_NAME "${PROJECT_NAME}")

# project_install() lives in the parent's cmaketemplate (build/cmake/install.cmake)
# in parent mode; standalone defines the same seven destinations here.
if(NOT COMMAND project_install)
    function(project_install target)
        install(TARGETS ${target} EXPORT ${PROJECT_ROOT_NAME}Targets
            LIBRARY       DESTINATION ${CMAKE_INSTALL_LIBDIR}
            ARCHIVE       DESTINATION ${CMAKE_INSTALL_LIBDIR}
            RUNTIME       DESTINATION ${CMAKE_INSTALL_BINDIR}
            INCLUDES      DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
            PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
            FRAMEWORK     DESTINATION ${CMAKE_INSTALL_PREFIX}
            BUNDLE        DESTINATION ${CMAKE_INSTALL_BINDIR}
        )
    endfunction()
endif()

# Platform shims mirroring cmake/CommonBuildParameters.cmake (parent mode).
if(UNIX AND NOT APPLE)
    add_definitions(-D_DEFAULT_SOURCE)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -include limits.h")
    link_libraries(${CMAKE_DL_LIBS})
endif()
if(MSVC)
    # Match the parent's static MSVC runtime selection
    # (build/Windows/CMakeLists.txt): MultiThreadedDebug for Debug,
    # MultiThreaded otherwise, so scaffold targets link the /MT-built
    # thirdparty libraries.
    if(NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING
            "MSVC runtime library selection (static, matching the parent build)")
    endif()
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /FI${CMAKE_CURRENT_LIST_DIR}/msvc_gcc_compat.h")
    set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON CACHE BOOL
        "Export all symbols from shared libraries (plugin CreatePlugin entry points)" FORCE)
endif()

# --- POS capability constants --------------------------------------------------
# Identity compiles in standalone mode too and needs the POS capability wire
# names; the Restaurant spec (three levels up in a parent checkout) owns the
# vocabulary. A bare clone has no such spec: configure then only reports it,
# the header is not generated and the POS role seeding compiles out. Only an
# empty POS_CAPABILITIES_SPEC selects that default; any value a caller passes,
# even the default path itself, must exist.
set(_pos_default_spec "${CMAKE_CURRENT_LIST_DIR}/../../../api-specs/restaurant_openapi.json")
set(POS_CAPABILITIES_SPEC ""
    CACHE FILEPATH "Restaurant OpenAPI spec owning the POS capability vocabulary (empty: the parent checkout's)")
if(POS_CAPABILITIES_SPEC STREQUAL "")
    set(_pos_spec "${_pos_default_spec}")
    set(_pos_spec_required FALSE)
else()
    set(_pos_spec "${POS_CAPABILITIES_SPEC}")
    set(_pos_spec_required TRUE)
endif()
include(${CMAKE_CURRENT_LIST_DIR}/PosCapabilities.cmake)
if(EXISTS "${_pos_spec}")
    scaffold_generate_pos_capabilities("${_pos_spec}" "${CMAKE_BINARY_DIR}/pos")
    # Standalone has no parent wiring that already depends on the spec, so a
    # spec edit must reconfigure this tree for the constants header to
    # regenerate.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_pos_spec}")
elseif(_pos_spec_required)
    message(FATAL_ERROR "POS capability spec not found: ${_pos_spec}")
else()
    message(STATUS
        "POS capability spec not found at '${_pos_spec}': the header is not "
        "generated and POS role seeding is compiled out. Pass "
        "-DPOS_CAPABILITIES_SPEC=<repo>/api-specs/restaurant_openapi.json to enable it.")
endif()

# --- thirdparty resolution ----------------------------------------------------
# Honors THIRDPARTY_DIR / _THIRDPARTY_DIR (and the _BUILD_DIR equivalents)
# overrides first; otherwise walks up from the scaffold source root to the
# nearest ancestor owning a canonical GeniusVentures/thirdparty clone (same
# remote check as the parent's get_project_super_root). No automatic download:
# a missing tree is an actionable configure error.
function(_scaffold_resolve_thirdparty)
    set(_override_dir "")
    if(THIRDPARTY_DIR)
        set(_override_dir "${THIRDPARTY_DIR}")
    elseif(_THIRDPARTY_DIR)
        set(_override_dir "${_THIRDPARTY_DIR}")
    endif()

    if(_override_dir)
        if(NOT EXISTS "${_override_dir}" OR NOT IS_DIRECTORY "${_override_dir}")
            message(FATAL_ERROR
                "THIRDPARTY_DIR '${_override_dir}' does not exist. "
                "Supply a valid prebuilt thirdparty tree with -DTHIRDPARTY_DIR=<path>.")
        endif()
        file(REAL_PATH "${_override_dir}" _resolved_dir)
    else()
        find_package(Git REQUIRED)
        cmake_path(SET _current NORMALIZE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/..")
        set(_resolved_dir "")
        while(TRUE)
            cmake_path(SET _candidate "${_current}/../thirdparty" NORMALIZE)
            if(EXISTS "${_candidate}" AND IS_DIRECTORY "${_candidate}")
                execute_process(
                    COMMAND "${GIT_EXECUTABLE}" -C "${_candidate}" remote get-url origin
                    OUTPUT_VARIABLE _remote
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    RESULT_VARIABLE _result
                    ERROR_QUIET
                )
                if(_result EQUAL 0 AND _remote MATCHES "GeniusVentures/thirdparty")
                    file(REAL_PATH "${_candidate}" _resolved_dir)
                    break()
                endif()
            endif()

            cmake_path(SET _prev "${_current}")
            cmake_path(SET _current "${_current}/../" NORMALIZE)
            if("${_current}" STREQUAL "${_prev}")
                break()
            endif()
        endwhile()
        if(NOT _resolved_dir)
            message(FATAL_ERROR
                "Could not locate a prebuilt GeniusVentures/thirdparty tree by walking up from the scaffold source. "
                "Supply one explicitly with -DTHIRDPARTY_DIR=<path>.")
        endif()
    endif()

    # Build dir: override, else <thirdparty>/build/<Platform>/<BuildType>[/<arch>].
    set(_build_override "")
    if(THIRDPARTY_BUILD_DIR)
        set(_build_override "${THIRDPARTY_BUILD_DIR}")
    elseif(_THIRDPARTY_BUILD_DIR)
        set(_build_override "${_THIRDPARTY_BUILD_DIR}")
    endif()
    if(_build_override)
        set(_resolved_build_dir "${_build_override}")
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set(_linux_arch "${CMAKE_SYSTEM_PROCESSOR}")
        if(_linux_arch MATCHES "(x86_64|amd64|AMD64)")
            set(_linux_arch "x86_64")
        elseif(_linux_arch MATCHES "(aarch64|arm64|ARM64)")
            set(_linux_arch "aarch64")
        endif()
        set(_resolved_build_dir "${_resolved_dir}/build/${TARGET_PLATFORM}/${CMAKE_BUILD_TYPE}/${_linux_arch}")
    else()
        set(_resolved_build_dir "${_resolved_dir}/build/${TARGET_PLATFORM}/${CMAKE_BUILD_TYPE}")
    endif()

    if(NOT EXISTS "${_resolved_build_dir}" OR NOT IS_DIRECTORY "${_resolved_build_dir}")
        message(FATAL_ERROR
            "Thirdparty build directory '${_resolved_build_dir}' does not exist for ${TARGET_PLATFORM}/${CMAKE_BUILD_TYPE}. "
            "Provide the prebuilt thirdparty tree or supply -DTHIRDPARTY_BUILD_DIR=<path>.")
    endif()

    set(THIRDPARTY_DIR "${_resolved_dir}" CACHE PATH
        "Prebuilt GeniusVentures/thirdparty source tree root" FORCE)
    set(_THIRDPARTY_DIR "${_resolved_dir}" CACHE PATH
        "Local ThirdParty Directory" FORCE)
    set(THIRDPARTY_BUILD_DIR "${_resolved_build_dir}" CACHE PATH
        "Prebuilt thirdparty build directory" FORCE)
    set(_THIRDPARTY_BUILD_DIR "${_resolved_build_dir}" CACHE PATH
        "Local ThirdParty Build Directory" FORCE)
    message(STATUS "Standalone thirdparty: ${_resolved_dir} (build: ${_resolved_build_dir})")
endfunction()

_scaffold_resolve_thirdparty()

# nlohmann headers: the scaffold's DomainPlugin.cmake includes
# ${_THIRDPARTY_DIR}/json/single_include — bridge from the install-tree layout
# when that source-tree path is absent (mirrors cmake/CommonBuildParameters.cmake).
if(NOT EXISTS "${_THIRDPARTY_DIR}/json/single_include/nlohmann/json.hpp"
   AND EXISTS "${_THIRDPARTY_BUILD_DIR}/json/include/nlohmann/json.hpp")
    file(COPY "${_THIRDPARTY_BUILD_DIR}/json/include/nlohmann"
         DESTINATION "${_THIRDPARTY_DIR}/json/single_include")
    message(STATUS "Bridged nlohmann headers into ${_THIRDPARTY_DIR}/json/single_include (from the install tree)")
endif()

# --- find_package set (mirrors cmake/CommonBuildParameters.cmake hints) -------

# Fail fast when a hinted package directory is absent: a missing *_DIR hint
# would otherwise let find_package CONFIG fall back to system prefixes.
function(_scaffold_require_hint_dir package hint_path)
    if(NOT EXISTS "${hint_path}" OR NOT IS_DIRECTORY "${hint_path}")
        message(FATAL_ERROR
            "Standalone ${package} hint directory '${hint_path}' does not exist. "
            "Supply the prebuilt GeniusVentures/thirdparty tree with -DTHIRDPARTY_DIR=<path> "
            "(and -DTHIRDPARTY_BUILD_DIR=<path> if the build layout is non-standard).")
    endif()
endfunction()

# Post-condition after each find_package: the package must have resolved
# INSIDE the prebuilt thirdparty tree. A CONFIG search can accept an existing
# hint directory whose package config is missing by wandering to
# CMAKE_PREFIX_PATH or a system prefix — that would mix dependencies from
# different builds (never use system-installed libraries), so refuse it.
function(_scaffold_require_thirdparty_result package result_path)
    # Compare RESOLVED paths: a raw text prefix cannot establish physical
    # containment through a symlinked thirdparty or result path.
    file(REAL_PATH "${_THIRDPARTY_BUILD_DIR}" _scaffold_tp_real)
    file(REAL_PATH "${result_path}" _scaffold_result_real BASE_DIRECTORY "${_THIRDPARTY_BUILD_DIR}")
    string(FIND "${_scaffold_result_real}" "${_scaffold_tp_real}/" _scaffold_result_index)
    if(NOT _scaffold_result_index EQUAL 0
       AND NOT "${_scaffold_result_real}" STREQUAL "${_scaffold_tp_real}")
        message(FATAL_ERROR
            "Standalone ${package} resolved to '${result_path}' (real: "
            "'${_scaffold_result_real}'), outside the prebuilt thirdparty tree "
            "'${_THIRDPARTY_BUILD_DIR}'. Refusing a mixed-dependency build: "
            "supply -DTHIRDPARTY_DIR=<path> (and -DTHIRDPARTY_BUILD_DIR=<path>) pointing "
            "at the GeniusVentures prebuilt tree.")
    endif()
endfunction()

# GTest (only when tests are enabled; production-only thirdparty trees may omit it)
if(BUILD_TESTING)
    set(GTest_DIR "${_THIRDPARTY_BUILD_DIR}/GTest/lib/cmake/GTest")
    set(GTest_INCLUDE_DIR "${_THIRDPARTY_BUILD_DIR}/GTest/include")
    _scaffold_require_hint_dir(GTest "${GTest_DIR}")
    _scaffold_require_hint_dir(GTest "${GTest_INCLUDE_DIR}")
    find_package(GTest CONFIG REQUIRED)
    _scaffold_require_thirdparty_result(GTest "${GTest_DIR}")
    include_directories(${GTest_INCLUDE_DIR})
endif()

# OpenSSL (CONFIG resolves via mixed-case OpenSSL_DIR / OPENSSL_ROOT_DIR;
# uppercase-only hints silently fall back to system OpenSSL).
set(OpenSSL_DIR "${_THIRDPARTY_BUILD_DIR}/openssl/build/lib/cmake/OpenSSL" CACHE PATH "Path to OpenSSL install folder")
set(OPENSSL_ROOT_DIR "${_THIRDPARTY_BUILD_DIR}/openssl/build" CACHE PATH "Path to OpenSSL install root folder")
set(OPENSSL_USE_STATIC_LIBS ON CACHE BOOL "OpenSSL use static libs")
set(OPENSSL_MSVC_STATIC_RT ON CACHE BOOL "OpenSSL use static RT")
set(OPENSSL_INCLUDE_DIR "${_THIRDPARTY_BUILD_DIR}/openssl/build/include" CACHE PATH "Path to OpenSSL include folder")
_scaffold_require_hint_dir(OpenSSL "${OpenSSL_DIR}")
_scaffold_require_hint_dir(OpenSSL "${OPENSSL_ROOT_DIR}")
_scaffold_require_hint_dir(OpenSSL "${OPENSSL_INCLUDE_DIR}")
find_package(OpenSSL REQUIRED CONFIG)
_scaffold_require_thirdparty_result(OpenSSL "${OpenSSL_DIR}")

# Boost 1.85
set(BOOST_MAJOR_VERSION "1" CACHE STRING "Boost Major Version")
set(BOOST_MINOR_VERSION "85" CACHE STRING "Boost Minor Version")
set(BOOST_PATCH_VERSION "0" CACHE STRING "Boost Patch Version")
set(BOOST_VERSION "${BOOST_MAJOR_VERSION}.${BOOST_MINOR_VERSION}.${BOOST_PATCH_VERSION}")
set(BOOST_VERSION_2U "${BOOST_MAJOR_VERSION}_${BOOST_MINOR_VERSION}")

set(_BOOST_ROOT "${_THIRDPARTY_BUILD_DIR}/boost/build")
set(Boost_LIB_DIR "${_BOOST_ROOT}/lib")
set(Boost_INCLUDE_DIR "${_BOOST_ROOT}/include/boost-${BOOST_VERSION_2U}")
set(Boost_DIR "${Boost_LIB_DIR}/cmake/Boost-${BOOST_VERSION}")
set(boost_atomic_DIR "${Boost_LIB_DIR}/cmake/boost_atomic-${BOOST_VERSION}")
set(boost_chrono_DIR "${Boost_LIB_DIR}/cmake/boost_chrono-${BOOST_VERSION}")
set(boost_container_DIR "${Boost_LIB_DIR}/cmake/boost_container-${BOOST_VERSION}")
set(boost_date_time_DIR "${Boost_LIB_DIR}/cmake/boost_date_time-${BOOST_VERSION}")
set(boost_filesystem_DIR "${Boost_LIB_DIR}/cmake/boost_filesystem-${BOOST_VERSION}")
set(boost_headers_DIR "${Boost_LIB_DIR}/cmake/boost_headers-${BOOST_VERSION}")
set(boost_json_DIR "${Boost_LIB_DIR}/cmake/boost_json-${BOOST_VERSION}")
set(boost_log_DIR "${Boost_LIB_DIR}/cmake/boost_log-${BOOST_VERSION}")
set(boost_log_setup_DIR "${Boost_LIB_DIR}/cmake/boost_log_setup-${BOOST_VERSION}")
set(boost_program_options_DIR "${Boost_LIB_DIR}/cmake/boost_program_options-${BOOST_VERSION}")
set(boost_random_DIR "${Boost_LIB_DIR}/cmake/boost_random-${BOOST_VERSION}")
set(boost_regex_DIR "${Boost_LIB_DIR}/cmake/boost_regex-${BOOST_VERSION}")
set(boost_system_DIR "${Boost_LIB_DIR}/cmake/boost_system-${BOOST_VERSION}")
set(boost_thread_DIR "${Boost_LIB_DIR}/cmake/boost_thread-${BOOST_VERSION}")
set(boost_context_DIR "${Boost_LIB_DIR}/cmake/boost_context-${BOOST_VERSION}")
set(boost_coroutine_DIR "${Boost_LIB_DIR}/cmake/boost_coroutine-${BOOST_VERSION}")
set(boost_unit_test_framework_DIR "${Boost_LIB_DIR}/cmake/boost_unit_test_framework-${BOOST_VERSION}")
set(Boost_USE_MULTITHREADED ON)
set(Boost_USE_STATIC_LIBS ON)
set(Boost_NO_SYSTEM_PATHS ON)
option(Boost_USE_STATIC_RUNTIME "Use static runtimes" ON)

if(POLICY CMP0167)
    cmake_policy(SET CMP0167 OLD)
endif()

_scaffold_require_hint_dir(Boost "${Boost_DIR}")
foreach(_boost_hint
    atomic chrono container date_time filesystem headers json log log_setup
    program_options random regex system thread context coroutine)
    _scaffold_require_hint_dir("Boost.${_boost_hint}" "${boost_${_boost_hint}_DIR}")
endforeach()
# Boost.Test feeds only the test targets; a production-only thirdparty tree
# may omit it, so require its hint only when tests are enabled.
if(BUILD_TESTING)
    _scaffold_require_hint_dir("Boost.unit_test_framework" "${boost_unit_test_framework_DIR}")
endif()
find_package(Boost REQUIRED COMPONENTS
    date_time filesystem random regex system thread log log_setup
    program_options json context coroutine)
# Boost 1.85's config resolves each component through its own config search;
# the per-component boost_<comp>_DIR variables are what actually got used —
# an in-tree headers hint can coexist with a component config bound elsewhere
# when a hinted component directory exists but lacks its config, so pin every
# resolved component (plus the header dir) to the prebuilt tree.
foreach(_scaffold_boost_comp
    atomic chrono container date_time filesystem headers json log log_setup
    program_options random regex system thread context coroutine)
    _scaffold_require_thirdparty_result("Boost.${_scaffold_boost_comp}" "${boost_${_scaffold_boost_comp}_DIR}")
endforeach()
_scaffold_require_thirdparty_result(Boost "${Boost_INCLUDE_DIR}")
include_directories(${Boost_INCLUDE_DIRS})

# zlib
set(ZLIB_ROOT "${_THIRDPARTY_BUILD_DIR}/zlib")
set(ZLIB_DIR "${_THIRDPARTY_BUILD_DIR}/zlib/lib/cmake/zlib")
_scaffold_require_hint_dir(ZLIB "${ZLIB_DIR}")
_scaffold_require_hint_dir(ZLIB "${ZLIB_ROOT}")
find_package(ZLIB CONFIG REQUIRED)
_scaffold_require_thirdparty_result(ZLIB "${ZLIB_DIR}")

# fmt, then spdlog (spdlog's find_dependency(fmt) resolves the located target)
set(fmt_DIR "${_THIRDPARTY_BUILD_DIR}/fmt/lib/cmake/fmt")
_scaffold_require_hint_dir(fmt "${fmt_DIR}")
find_package(fmt CONFIG REQUIRED)
_scaffold_require_thirdparty_result(fmt "${fmt_DIR}")
set(spdlog_DIR "${_THIRDPARTY_BUILD_DIR}/spdlog/lib/cmake/spdlog")
_scaffold_require_hint_dir(spdlog "${spdlog_DIR}")
find_package(spdlog CONFIG REQUIRED)
_scaffold_require_thirdparty_result(spdlog "${spdlog_DIR}")

# snappy
set(Snappy_DIR "${_THIRDPARTY_BUILD_DIR}/snappy/lib/cmake/Snappy")
_scaffold_require_hint_dir(Snappy "${Snappy_DIR}")
find_package(Snappy CONFIG REQUIRED)
_scaffold_require_thirdparty_result(Snappy "${Snappy_DIR}")

# rocksdb
set(RocksDB_DIR "${_THIRDPARTY_BUILD_DIR}/rocksdb/lib/cmake/rocksdb")
_scaffold_require_hint_dir(RocksDB "${RocksDB_DIR}")
find_package(RocksDB CONFIG REQUIRED)
_scaffold_require_thirdparty_result(RocksDB "${RocksDB_DIR}")

# nlohmann_json
set(nlohmann_json_DIR "${_THIRDPARTY_BUILD_DIR}/json/share/cmake/nlohmann_json")
_scaffold_require_hint_dir(nlohmann_json "${nlohmann_json_DIR}")
find_package(nlohmann_json CONFIG REQUIRED)
_scaffold_require_thirdparty_result(nlohmann_json "${nlohmann_json_DIR}")

# Pre-seed OPENAPI_GENERATOR_CLI before src/CMakeLists.txt runs its own
# find_program: on Windows npm installs both an extensionless sh shim and a
# .cmd entry point — bare name matching the sh shim breaks exec.
if(WIN32)
    find_program(OPENAPI_GENERATOR_CLI
        NAMES openapi-generator-cli.cmd openapi-generator-cli)
else()
    find_program(OPENAPI_GENERATOR_CLI openapi-generator-cli)
endif()
if(NOT OPENAPI_GENERATOR_CLI)
    message(FATAL_ERROR "openapi-generator-cli not found. "
                        "Install with: pnpm install -g @openapitools/openapi-generator-cli")
endif()

# Standalone codegen output root (build tree, never the tracked source tree).
set(BACKEND_GENERATED_ROOT "${CMAKE_BINARY_DIR}/generated" CACHE PATH
    "Standalone build-tree root for generated domain code")

# Standalone code generation must never write into tracked sources: reject
# any resolved BACKEND_GENERATED_ROOT inside the scaffold source tree unless
# it lies inside the build tree (the default <bindir>/generated does when the
# build directory is under the source root). Resolved real paths handle
# symlinked/relative lexical forms.
#
# CMake < 3.28 file(REAL_PATH) collapses '..' BEFORE resolving symlinks
# (CMP0152 fixes this only on 3.28+): '<link>/..' through a symlink aimed at
# tracked source could evade the containment check below. Reject '..' path
# segments outright — the override documents an absolute generation root.
# The boundary regex tests the raw path STRING (no CMake list splitting: an
# unmatched '[' suppresses list splitting and a literal ';' would act as a
# separator, both of which corrupted the earlier segment loop) and matches
# '..' only as a whole path segment.
string(REPLACE "\\" "/" _scaffold_bgr_normalized "${BACKEND_GENERATED_ROOT}")
if(_scaffold_bgr_normalized MATCHES "(^|/)\\.\\.(/|$)")
    message(FATAL_ERROR
        "BACKEND_GENERATED_ROOT '${BACKEND_GENERATED_ROOT}' contains '..' path "
        "segments. CMake < 3.28 resolves symlinks after collapsing them, which can "
        "evade the tracked-source containment check. Supply an absolute path with "
        "no '..' segments (inside the build tree).")
endif()
if(POLICY CMP0152)
    cmake_policy(SET CMP0152 NEW)
endif()
file(REAL_PATH "${BACKEND_GENERATED_ROOT}" _SCAFFOLD_GENERATED_ROOT_REAL
     BASE_DIRECTORY "${CMAKE_BINARY_DIR}")
file(REAL_PATH "${CMAKE_BINARY_DIR}" _SCAFFOLD_BINARY_DIR_REAL)
set(_scaffold_binary_dir_prefix "${_SCAFFOLD_BINARY_DIR_REAL}/")
string(FIND "${_SCAFFOLD_GENERATED_ROOT_REAL}" "${_scaffold_binary_dir_prefix}" _scaffold_in_binary_index)
set(_scaffold_generated_in_binary FALSE)
if("${_SCAFFOLD_GENERATED_ROOT_REAL}" STREQUAL "${_SCAFFOLD_BINARY_DIR_REAL}"
   OR _scaffold_in_binary_index EQUAL 0)
    set(_scaffold_generated_in_binary TRUE)
endif()
foreach(_scaffold_source_root IN ITEMS "${CMAKE_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
    file(REAL_PATH "${_scaffold_source_root}" _scaffold_source_root_real)
    set(_scaffold_source_prefix "${_scaffold_source_root_real}/")
    string(FIND "${_SCAFFOLD_GENERATED_ROOT_REAL}" "${_scaffold_source_prefix}" _scaffold_inside_index)
    if(("${_SCAFFOLD_GENERATED_ROOT_REAL}" STREQUAL "${_scaffold_source_root_real}"
        OR _scaffold_inside_index EQUAL 0)
       AND NOT _scaffold_generated_in_binary)
        message(FATAL_ERROR
            "BACKEND_GENERATED_ROOT '${BACKEND_GENERATED_ROOT}' resolves to "
            "'${_SCAFFOLD_GENERATED_ROOT_REAL}', inside the scaffold source tree "
            "'${_scaffold_source_root}' and outside the build tree. Standalone builds "
            "never generate into tracked sources; leave the default "
            "('${CMAKE_BINARY_DIR}/generated') or use the build tree/outside the source tree.")
    endif()
endforeach()
