# Sources are listed explicitly (no globbing).
le_add_extension(rcx
    # The core: no Tcl dependency. include/rcx/ is the public C++ API
    # (#include "rcx/estimate.hpp").
    CORE_SOURCES
        src/capacitance_table.cpp
        src/error_report.cpp
        src/estimate.cpp
        src/global_routes.cpp
        src/model.cpp
        src/nearby_metal.cpp
        src/network.cpp
        src/placed_pins.cpp
        src/read_test_layout.cpp
        src/route_factors.cpp
        src/routed_nets.cpp
        src/source_file.cpp
        src/steiner.cpp
        src/test_layout.cpp
        src/topology.cpp
        src/wires.cpp
    CORE_INCLUDE  include
    LINK          le::tbb
    TESTS
        tests/unit/capacitance_table_test.cpp
        tests/unit/error_report_test.cpp
        tests/unit/estimate_test.cpp
        tests/unit/global_routes_test.cpp
        tests/unit/model_test.cpp
        tests/unit/nearby_metal_test.cpp
        tests/unit/network_test.cpp
        tests/unit/placed_pins_test.cpp
        tests/unit/read_test_layout_test.cpp
        tests/unit/route_factors_test.cpp
        tests/unit/routed_nets_test.cpp
        tests/unit/source_file_test.cpp
        tests/unit/steiner_test.cpp
        tests/unit/test_layout_test.cpp
        tests/unit/topology_test.cpp
        tests/unit/update_test.cpp
        tests/unit/wires_test.cpp
    # Tcl commands: SWIG declarations, and their C++ (linked into le_tcl only).
    TCL_SWIG      tcl/rcx.i
    TCL_SOURCES   tcl/rcx_tcl.cpp
)

# Warning-free under -Wall -Wextra. Layout Engine's headers are included as
# system headers, so their warnings don't drown ours.
get_target_property(rcx_le_includes le::extension_sdk INTERFACE_INCLUDE_DIRECTORIES)
foreach(target rcx_core rcx_tests rcx_tcl)
    if(TARGET ${target})
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
        if(rcx_le_includes)
            target_include_directories(${target} SYSTEM PRIVATE ${rcx_le_includes})
        endif()
    endif()
endforeach()
