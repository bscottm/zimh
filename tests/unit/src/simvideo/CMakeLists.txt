add_unit_test(unit-video-geometry
    LABEL unit
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/test_video_geometry.c
    LIBS
        simvideo
    INCLUDES
        ${PROJECT_SOURCE_DIR}/tests/unit/support
)

add_unit_test(unit-video-pixels
    LABEL unit
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/test_video_pixels.c
    LIBS
        simvideo
    INCLUDES
        ${PROJECT_SOURCE_DIR}/tests/unit/support
)

add_unit_test(unit-video-frame
    LABEL unit
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/test_video_frame.c
    LIBS
        simvideo
    INCLUDES
        ${PROJECT_SOURCE_DIR}/tests/unit/support
)

add_unit_test(unit-video-beep
    LABEL unit
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/test_video_beep.c
    LIBS
        simvideo
    INCLUDES
        ${PROJECT_SOURCE_DIR}/tests/unit/support
)