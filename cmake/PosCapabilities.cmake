# PosCapabilities.cmake — generate the POS capability wire-name constants.
#
# The Restaurant OpenAPI spec is the single source of the POS capability
# vocabulary. Identity (this scaffold) and the parent's Commerce handlers
# need the wire values without linking the Restaurant plugin or compiling
# its models, so this helper emits a plain constants header. The scaffold
# owns the helper: it compiles the identity consumer in standalone mode
# too, where no parent CMake exists to generate the header for it.

function(scaffold_generate_pos_capabilities spec output_dir)
    if(NOT EXISTS "${spec}")
        message(FATAL_ERROR
            "POS capability spec not found: ${spec}\n"
            "The Restaurant OpenAPI spec owns the POS capability vocabulary.\n"
            "In a bare standalone checkout pass it explicitly:\n"
            "  cmake -DPOS_CAPABILITIES_SPEC=<repo>/api-specs/restaurant_openapi.json ...")
    endif()
    # The caller owns CMAKE_CONFIGURE_DEPENDS on the spec: the parent tree
    # already lists it (ParentDomainPlugin), and a second spelling of the
    # same path lands twice in ninja's missing-input phony rule, which ninja
    # rejects as a duplicate output.
    file(READ "${spec}" _pos_spec)
    string(JSON _capabilities GET "${_pos_spec}" components schemas PosCapability enum)
    string(JSON _count LENGTH "${_capabilities}")
    math(EXPR _last "${_count} - 1")
    set(_pos_header "#pragma once\nnamespace pos {\n")
    foreach(_index RANGE ${_last})
        string(JSON _wire GET "${_capabilities}" ${_index})
        string(MAKE_C_IDENTIFIER "${_wire}" _symbol)
        string(TOUPPER "${_symbol}" _symbol)
        string(APPEND _pos_header "inline constexpr char ${_symbol}[] = \"${_wire}\";\n")
    endforeach()
    file(CONFIGURE OUTPUT "${output_dir}/pos_capabilities.hpp"
         CONTENT "${_pos_header}}\n" @ONLY)
    include_directories("${output_dir}")
endfunction()
