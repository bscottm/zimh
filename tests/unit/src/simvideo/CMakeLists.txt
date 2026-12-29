add_unit_test(unit-video-geometry
    LABEL unit
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/test_video_geometry.c
    LIBS
        simvideo
    INCLUDES
        ${PROJECT_SOURCE_DIR}/tests/unit/support
)
