add_unit_test(unit-sim-minheap
    LABEL unit
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/test_minheap.c
    INCLUDES
        ${SIMH_SOURCE_ROOT}
        ${PROJECT_SOURCE_DIR}/tests/unit/support
)

# The wallclock queue only exists in the asynchronous-clock core library; the
# same source also checks the stub behavior against the plain library.
add_unit_test(unit-sim-wallclock
    LABEL unit
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/test_wallclock.c
    INCLUDES
        ${SIMH_SOURCE_ROOT}
        ${PROJECT_SOURCE_DIR}/tests/unit/support
    USES_AIO
)

add_unit_test(unit-sim-wallclock-stubs
    LABEL unit
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/test_wallclock.c
    INCLUDES
        ${SIMH_SOURCE_ROOT}
        ${PROJECT_SOURCE_DIR}/tests/unit/support
)
