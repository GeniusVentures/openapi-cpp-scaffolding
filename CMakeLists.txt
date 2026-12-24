# Snapshot the consuming project's policy baseline before raising our own
# floor. Do not rely on CMAKE_MINIMUM_REQUIRED_VERSION: a platform toolchain
# (e.g. build/apple.toolchain.cmake) calls cmake_minimum_required(3.10.0)
# during the parent's project() and overwrites that variable, which would
# restore the wrong baseline.
cmake_policy(PUSH)

cmake_minimum_required(VERSION 3.24)
project(openapi-cpp-scaffolding LANGUAGES C CXX)

cmake_policy(POP)
if(PROJECT_IS_TOP_LEVEL)
    # Standalone: keep our own 3.24 policy floor.
    cmake_policy(VERSION 3.24)
else()
    # Parent-integrated build: keep the consuming project's policy baseline
    # (restored by POP) and its CMP0167 OLD pin.
    if(POLICY CMP0167)
        cmake_policy(SET CMP0167 OLD)
    endif()
    # The parent generates pos_capabilities.hpp before this subtree compiles,
    # so the identity tests fail when the POS role seeding is compiled out here.
    add_compile_definitions(SCAFFOLD_PARENT_BUILD)
endif()

include(${CMAKE_CURRENT_LIST_DIR}/cmake/platform.cmake)

if(PROJECT_IS_TOP_LEVEL)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/standalone.cmake)
endif()

add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/src)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/json)

if(BUILD_TESTING)
    add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/tests)
endif()
