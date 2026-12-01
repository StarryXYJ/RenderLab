add_library(restirgi_project_render SHARED restirgi.cpp direct.cpp)
target_link_libraries(restirgi_project_render PRIVATE renderlab_options renderlab_renderer renderlab_rendergraph renderlab_shader)

add_custom_target(restirgi_project
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_SOURCE_DIR}/../Library/Modules"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:restirgi_project_render>
        "${CMAKE_CURRENT_SOURCE_DIR}/../Library/Modules/restirgi.dll"
    DEPENDS restirgi_project_render VERBATIM)

# Reload candidates are written outside the active module path.
add_custom_target(restirgi_project_reload
    COMMAND ${CMAKE_COMMAND} "-DRELOAD_MODULE=$<TARGET_FILE:restirgi_project_render>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/build-reload.cmake"
    DEPENDS restirgi_project_render VERBATIM)

if(BUILD_TESTING)
    add_executable(restirgi_reservoir_tests reservoir_tests.cpp)
    target_link_libraries(restirgi_reservoir_tests PRIVATE renderlab_options renderlab_rendergraph
        renderlab_rhi renderlab_shader renderlab_core renderlab_platform)
    add_custom_command(TARGET restirgi_reservoir_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:renderlab_dxc>
            $<TARGET_FILE_DIR:restirgi_reservoir_tests>
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:renderlab_pix>
            $<TARGET_FILE_DIR:restirgi_reservoir_tests> VERBATIM)
    add_executable(restirgi_history_tests history_tests.cpp)
    target_link_libraries(restirgi_history_tests PRIVATE renderlab_options renderlab_renderer
        renderlab_rendergraph renderlab_rhi renderlab_shader renderlab_core renderlab_platform)
    add_dependencies(restirgi_history_tests restirgi_project renderlab_scene_shaders)
    add_custom_command(TARGET restirgi_history_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:renderlab_dxc>
            $<TARGET_FILE_DIR:restirgi_history_tests>
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:renderlab_pix>
            $<TARGET_FILE_DIR:restirgi_history_tests> VERBATIM)

    add_executable(restirgi_reference_tests reference_tests.cpp)
    target_link_libraries(restirgi_reference_tests PRIVATE renderlab_options renderlab_samples renderlab_renderer
        renderlab_rendergraph renderlab_rhi renderlab_shader renderlab_core renderlab_platform)
    add_dependencies(restirgi_reference_tests restirgi_project renderlab_scene_shaders)
    add_custom_command(TARGET restirgi_reference_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:renderlab_dxc>
            $<TARGET_FILE_DIR:restirgi_reference_tests>
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:renderlab_pix>
            $<TARGET_FILE_DIR:restirgi_reference_tests> VERBATIM)
    if(RENDERLAB_GPU_TESTS)
        foreach(backend IN ITEMS dx12 vulkan)
            add_test(NAME gpu.${backend}.restirgi_reservoir COMMAND restirgi_reservoir_tests
                ${backend} "${CMAKE_CURRENT_SOURCE_DIR}/reservoir_test.hlsl"
                "${CMAKE_BINARY_DIR}/restirgi-reservoir-${backend}.log")
            set_tests_properties(gpu.${backend}.restirgi_reservoir PROPERTIES LABELS gpu RUN_SERIAL TRUE TIMEOUT 120)
            add_test(NAME gpu.${backend}.restirgi_history COMMAND restirgi_history_tests
                ${backend} "${CMAKE_CURRENT_SOURCE_DIR}/../ReSTIRGI.rlproject"
                "${CMAKE_SOURCE_DIR}/shaders" "${CMAKE_BINARY_DIR}/restirgi-history-${backend}.log")
            set_tests_properties(gpu.${backend}.restirgi_history PROPERTIES LABELS gpu RUN_SERIAL TRUE TIMEOUT 120)
            add_test(NAME gpu.${backend}.restirgi_reference COMMAND restirgi_reference_tests
                ${backend} "${CMAKE_CURRENT_SOURCE_DIR}/../ReSTIRGI.rlproject"
                "${CMAKE_SOURCE_DIR}/shaders" "${CMAKE_BINARY_DIR}/restirgi-reference-${backend}")
            set_tests_properties(gpu.${backend}.restirgi_reference PROPERTIES LABELS gpu RUN_SERIAL TRUE TIMEOUT 240)
            add_test(NAME gpu.${backend}.restirgi_reuse COMMAND restirgi_reference_tests
                ${backend} "${CMAKE_CURRENT_SOURCE_DIR}/../ReSTIRGI.rlproject"
                "${CMAKE_SOURCE_DIR}/shaders" "${CMAKE_BINARY_DIR}/restirgi-reuse-${backend}" reuse)
            set_tests_properties(gpu.${backend}.restirgi_reuse PROPERTIES LABELS gpu RUN_SERIAL TRUE TIMEOUT 240)
            add_test(NAME gpu.${backend}.restirdi_initial COMMAND restirgi_reference_tests
                ${backend} "${CMAKE_CURRENT_SOURCE_DIR}/../ReSTIRGI.rlproject"
                "${CMAKE_SOURCE_DIR}/shaders" "${CMAKE_BINARY_DIR}/restirdi-initial-${backend}" direct)
            add_test(NAME gpu.${backend}.restirdi_reuse COMMAND restirgi_reference_tests
                ${backend} "${CMAKE_CURRENT_SOURCE_DIR}/../ReSTIRGI.rlproject"
                "${CMAKE_SOURCE_DIR}/shaders" "${CMAKE_BINARY_DIR}/restirdi-reuse-${backend}" di-reuse)
            add_test(NAME gpu.${backend}.restir_reflection COMMAND restirgi_reference_tests
                ${backend} "${CMAKE_CURRENT_SOURCE_DIR}/../ReSTIRGI.rlproject"
                "${CMAKE_SOURCE_DIR}/shaders" "${CMAKE_BINARY_DIR}/restir-reflection-${backend}" reflection)
            set_tests_properties(gpu.${backend}.restir_reflection PROPERTIES LABELS gpu RUN_SERIAL TRUE TIMEOUT 180)
            add_test(NAME gpu.${backend}.restir_composition COMMAND restirgi_reference_tests
                ${backend} "${CMAKE_CURRENT_SOURCE_DIR}/../ReSTIRGI.rlproject"
                "${CMAKE_SOURCE_DIR}/shaders" "${CMAKE_BINARY_DIR}/restir-composition-${backend}" compose)
            set_tests_properties(gpu.${backend}.restir_composition PROPERTIES LABELS gpu RUN_SERIAL TRUE TIMEOUT 300)
            set_tests_properties(gpu.${backend}.restirdi_reuse PROPERTIES LABELS gpu RUN_SERIAL TRUE TIMEOUT 240)
            set_tests_properties(gpu.${backend}.restirdi_initial PROPERTIES LABELS gpu RUN_SERIAL TRUE TIMEOUT 240)
        endforeach()
    endif()
endif()
