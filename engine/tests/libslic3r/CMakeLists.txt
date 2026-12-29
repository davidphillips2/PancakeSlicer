get_filename_component(_TEST_NAME ${CMAKE_CURRENT_LIST_DIR} NAME)

add_executable(${_TEST_NAME}_tests
    ${_TEST_NAME}_tests.cpp
    Zipper.cpp
    test_3mf.cpp
    test_amf.cpp
    test_precise_seam_3mf.cpp
    test_precise_seam.cpp
    test_aabbindirect.cpp
    test_arachne_walls.cpp
    test_arrange.cpp
    test_belt_brim.cpp
    test_buildvolume.cpp
    test_calib.cpp
    test_clipper_offset.cpp
    test_clipper_utils.cpp
    test_config.cpp
    test_config_variant_expansion.cpp
    test_locales_utils.cpp
    test_drc.cpp
    test_gcodereader.cpp
    test_toolordering_nozzle_group.cpp
    test_parallel_resolve.cpp
    test_preset_bundle_loading.cpp
    test_preset_setting_id.cpp
    test_preset_diff.cpp
    test_vendor_cache.cpp
    test_preset_options.cpp
    test_elephant_foot_compensation.cpp
    test_fill_corner_smoothing.cpp
    test_filament_mixer.cpp
    test_fill_plane_path.cpp
    test_fill_tpms_adaptive.cpp
    test_geometry.cpp
    test_imex_helpers.cpp
    test_imex_zones.cpp
    test_multimaterial_segmentation.cpp
    test_placeholder_parser.cpp
    test_png_read_write.cpp
    test_polygon.cpp
    test_mutable_polygon.cpp
    test_mutable_priority_queue.cpp
    test_nonplanar_clearance.cpp
    test_nonplanar_head.cpp
    test_nonplanar_surface.cpp
    test_minimum_spanning_tree.cpp
    test_nozzle_volume_type.cpp
    test_obj.cpp
    test_step.cpp
    test_stl.cpp
    test_triangle_selector.cpp
    test_meshboolean.cpp
    test_trianglemesh_slicer.cpp
    test_marchingsquares.cpp
    test_model.cpp
    test_utils.cpp
    test_miniz_extension.cpp
    test_timeutils.cpp
    test_voronoi.cpp
    test_wipe_tower_estimate.cpp
    test_wipe_tower.cpp
    test_wipe_path.cpp
    test_ordering_strategies.cpp
    test_indexed_triangle_set.cpp
    test_connected_bodies.cpp
    test_instance_lock.cpp
    test_nonplanar_bead.cpp
    test_nonplanar_kinematics.cpp
    ../libnest2d/printer_parts.cpp
    )

find_package(Draco REQUIRED)
target_link_libraries(${_TEST_NAME}_tests test_common libslic3r draco::draco Catch2::Catch2WithMain)
target_include_directories(${_TEST_NAME}_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
set_property(TARGET ${_TEST_NAME}_tests PROPERTY FOLDER "tests")

if (TARGET pancake_assimp)
    set(codec_dir "${CMAKE_CURRENT_BINARY_DIR}")
    if (CMAKE_CONFIGURATION_TYPES)
        string(APPEND codec_dir "/$<CONFIG>")
    endif ()
    add_custom_target(libslic3r_test_codecs
        COMMAND ${CMAKE_COMMAND} -E make_directory "${codec_dir}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:pancake_assimp>" "${codec_dir}/"
        DEPENDS pancake_assimp)
    add_dependencies(${_TEST_NAME}_tests libslic3r_test_codecs)
endif ()

orcaslicer_copy_test_dlls()

orcaslicer_discover_tests(${_TEST_NAME}_tests)
