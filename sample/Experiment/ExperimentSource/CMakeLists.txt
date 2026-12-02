add_library(example_project_render SHARED experiment.cpp)
target_link_libraries(example_project_render PRIVATE renderlab_options renderlab_renderer renderlab_rendergraph renderlab_shader)

set(example_module_dir "${CMAKE_CURRENT_SOURCE_DIR}/../Library/Modules")
add_custom_target(example_project
    COMMAND ${CMAKE_COMMAND} -E make_directory "${example_module_dir}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:example_project_render>
        "${example_module_dir}/experiment.dll"
    DEPENDS example_project_render VERBATIM)

# The editor sets RENDERLAB_RELOAD_DIR to an isolated candidate directory.
add_custom_target(example_project_reload
    COMMAND ${CMAKE_COMMAND} "-DRELOAD_MODULE=$<TARGET_FILE:example_project_render>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/build-reload.cmake"
    DEPENDS example_project_render VERBATIM)

# The native-only target remains available to Player-only builds.
find_program(example_dotnet NAMES dotnet)
if(example_dotnet)
    add_custom_target(example_project_settings
        COMMAND "${example_dotnet}" build "${CMAKE_CURRENT_SOURCE_DIR}/settings/ExperimentSettings.csproj"
            --configuration $<IF:$<CONFIG:Debug>,Debug,Release>
            --output "${CMAKE_CURRENT_SOURCE_DIR}/../Library/Managed"
            -p:RestoreLockedMode=true "-p:RenderLabRoot=${CMAKE_SOURCE_DIR}"
        VERBATIM)
    add_custom_target(example_project_all DEPENDS example_project example_project_settings)
endif()
