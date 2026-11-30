add_library(restirgi_project_render SHARED restirgi.cpp)
target_link_libraries(restirgi_project_render PRIVATE renderlab_options renderlab_renderer renderlab_rendergraph renderlab_shader)

add_custom_target(restirgi_project
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_SOURCE_DIR}/../Library/Modules"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:restirgi_project_render>
        "${CMAKE_CURRENT_SOURCE_DIR}/../Library/Modules/restirgi.dll"
    DEPENDS restirgi_project_render VERBATIM)
