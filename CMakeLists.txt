# Capture the consuming project's policy baseline before raising our own floor.
if(DEFINED CMAKE_MINIMUM_REQUIRED_VERSION)
    set(_SCAFFOLD_CONSUMER_POLICY_VERSION "${CMAKE_MINIMUM_REQUIRED_VERSION}")
endif()

cmake_minimum_required(VERSION 3.24)
project(openapi-cpp-scaffolding LANGUAGES C CXX)

if(NOT PROJECT_IS_TOP_LEVEL AND _SCAFFOLD_CONSUMER_POLICY_VERSION)
    # Parent-integrated build: keep the consuming project's policy baseline
    # (build/<Platform>/CMakeLists.txt pins 3.22) and its CMP0167 OLD pin.
    cmake_policy(VERSION "${_SCAFFOLD_CONSUMER_POLICY_VERSION}")
    if(POLICY CMP0167)
        cmake_policy(SET CMP0167 OLD)
    endif()
endif()
unset(_SCAFFOLD_CONSUMER_POLICY_VERSION)

include(${CMAKE_CURRENT_LIST_DIR}/cmake/platform.cmake)

if(PROJECT_IS_TOP_LEVEL)
    include(${CMAKE_CURRENT_LIST_DIR}/cmake/standalone.cmake)
endif()

add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/src)
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/json)

if(BUILD_TESTING)
    add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/tests)
endif()
