if(NOT DEFINED ENV{RENDERLAB_RELOAD_DIR} OR "$ENV{RENDERLAB_RELOAD_DIR}" STREQUAL "")
    message(FATAL_ERROR "RENDERLAB_RELOAD_DIR must name the editor candidate directory")
endif()
file(COPY_FILE "${RELOAD_MODULE}" "$ENV{RENDERLAB_RELOAD_DIR}/experiment.dll")
