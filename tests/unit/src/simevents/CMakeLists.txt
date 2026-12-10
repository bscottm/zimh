add_unit_test(unit-sim-minheap
    LABEL unit
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/test_minheap.c
    INCLUDES
        ${SIMH_SOURCE_ROOT}
        ${PROJECT_SOURCE_DIR}/tests/unit/support
)

add_unit_test(unit-sim-wallclock
    LABEL unit
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/test_wallclock.c
    INCLUDES
        ${SIMH_SOURCE_ROOT}
        ${PROJECT_SOURCE_DIR}/tests/unit/support
)
