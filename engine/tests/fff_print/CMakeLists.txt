add_executable(nonplanar_slice_tool nonplanar_slice_tool.cpp)
target_compile_definitions(nonplanar_slice_tool PRIVATE CEREAL_RAPIDJSON_NAMESPACE=pancake_catalog_json)
target_link_libraries(nonplanar_slice_tool test_common libslic3r)
set_property(TARGET nonplanar_slice_tool PROPERTY FOLDER "tests")
if (PANCAKE_JEMALLOC)
    target_sources(nonplanar_slice_tool PRIVATE jemalloc.c)
    target_link_libraries(nonplanar_slice_tool jemalloc)
endif ()

if (NOT BUILD_TESTS)
    orcaslicer_copy_test_dlls()
    return()
endif()

get_filename_component(_TEST_NAME ${CMAKE_CURRENT_LIST_DIR} NAME)
add_executable(${_TEST_NAME}_tests 
	${_TEST_NAME}_tests.cpp
	test_helpers.cpp
	test_helpers.hpp
	test_cooling.cpp
	test_extrusion_entity.cpp
	test_extrusion_processor.cpp
	test_fill.cpp
	test_flow.cpp
	test_gcode_processor.cpp
	test_gcode_timing.cpp
	test_gcode.cpp
	test_gcodeprocessor.cpp
	test_gcodewriter.cpp
	test_imex_mode_gcode.cpp
	test_imex_slice_offset.cpp
	test_multifilament.cpp
	test_perimeters.cpp
	test_precise_seam.cpp
	test_print.cpp
	test_printobject.cpp
	test_mixed_filament.cpp
	test_nonplanar_bottom.cpp
	test_nonplanar_defaults.cpp
	test_nonplanar_emit.cpp
	test_nonplanar_ironing.cpp
	test_nonplanar_shells.cpp
	test_nonplanar_zaa.cpp
	test_nonplanar_clearance.cpp
	test_seam_placer.cpp
	test_skirt_brim.cpp
	test_support_material.cpp
	test_tree_support.cpp
	test_trianglemesh.cpp
	test_wipe.cpp
	test_wipe_tower.cpp
	)
target_link_libraries(${_TEST_NAME}_tests test_common libslic3r Catch2::Catch2WithMain)
set_property(TARGET ${_TEST_NAME}_tests PROPERTY FOLDER "tests")

orcaslicer_copy_test_dlls()

orcaslicer_discover_tests(${_TEST_NAME}_tests)

if (PANCAKE_ENABLE_RESEARCH_OPTIMIZERS)
    add_executable(ns2_teacher ns2_teacher.cpp)
    target_link_libraries(ns2_teacher libslic3r)
    set_property(TARGET ns2_teacher PROPERTY FOLDER "tests")
endif ()
add_executable(parity_slice_tool parity_slice_tool.cpp)
target_link_libraries(parity_slice_tool test_common libslic3r)
set_property(TARGET parity_slice_tool PROPERTY FOLDER "tests")
add_executable(nonplanar_layer_field_tool nonplanar_layer_field_tool.cpp)
target_link_libraries(nonplanar_layer_field_tool libslic3r)
set_property(TARGET nonplanar_layer_field_tool PROPERTY FOLDER "tests")
