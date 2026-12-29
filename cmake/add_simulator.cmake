## Put everything together into one nice function.

include (CTest)

## Simulator sources and library:
set(SIM_SOURCES
    ${SIMH_CORE_ROOT}/scp.c
    ${SIMH_CORE_ROOT}/scp_breakpoint.c
    ${SIMH_CORE_ROOT}/scp_cmdvars.c
    ${SIMH_CORE_ROOT}/scp_context.c
    ${SIMH_CORE_ROOT}/scp_expect.c
    ${SIMH_CORE_ROOT}/scp_expr.c
    ${SIMH_CORE_ROOT}/scp_help_engine.c
    ${SIMH_CORE_ROOT}/scp_parse.c
    ${SIMH_CORE_ROOT}/scp_unit.c
    ${SIMH_EVENTS_ROOT}/coschedule.c
    ${SIMH_EVENTS_ROOT}/event_queue.c
    ${SIMH_EVENTS_ROOT}/minheap.c
    ${SIMH_EVENTS_ROOT}/wallclock.c
    ${SIMH_EVENTS_ROOT}/sim_events.c
    ${SIMH_RUNTIME_ROOT}/sim_aio.c
    ${SIMH_RUNTIME_ROOT}/sim_card.c
    ${SIMH_RUNTIME_ROOT}/sim_console.c
    ${SIMH_RUNTIME_ROOT}/sim_disk.c
    ${SIMH_RUNTIME_ROOT}/sim_disk_ramdisk.c
    ${SIMH_RUNTIME_ROOT}/sim_ether.c
    ${SIMH_RUNTIME_ROOT}/sim_ether_test.c
    ${SIMH_RUNTIME_ROOT}/sim_fio.c
    ${SIMH_RUNTIME_ROOT}/sim_host_path.c
    ${SIMH_RUNTIME_ROOT}/sim_imd.c
    ${SIMH_RUNTIME_ROOT}/sim_rom_patch.c
    ${SIMH_RUNTIME_ROOT}/sim_scsi.c
    ${SIMH_RUNTIME_ROOT}/sim_serial.c
    ${SIMH_RUNTIME_ROOT}/sim_sock.c
    ${SIMH_RUNTIME_ROOT}/sim_tape.c
    ${SIMH_RUNTIME_ROOT}/sim_tape_testlib.c
    ${SIMH_RUNTIME_ROOT}/sim_tempfile.c
    ${SIMH_RUNTIME_ROOT}/sim_time.c
    ${SIMH_RUNTIME_ROOT}/sim_timer.c
    ${SIMH_RUNTIME_ROOT}/sim_tmxr.c
    ${SIMH_RUNTIME_ROOT}/sim_uuid.c
    ${SIMH_RUNTIME_ROOT}/sim_video.c)
    
set(SIM_VIDEO_SOURCES
    ${SIMH_COMPONENTS_ROOT}/display/display.c
    ${SIMH_COMPONENTS_ROOT}/display/sim_ws.c)

## Augment the sim_support library:
target_sources(sim_support PRIVATE
    ${SIMH_CORE_ROOT}/scp_debtab.c
    ${SIMH_LIB_ROOT}/dynstr.c
    ${SIMH_LIB_ROOT}/string_util.c
    ${SIMH_LIB_ROOT}/xalloc.c
)

function(zimh_find_bison command_var job_pool_args_var)
    find_program(ZIMH_BISON_COMMAND
        NAMES bison win_bison
        REQUIRED)

    get_filename_component(_zimh_bison_name "${ZIMH_BISON_COMMAND}" NAME_WE)
    set(_zimh_bison_job_pool_args)

    if (_zimh_bison_name STREQUAL "win_bison")
        # win_bison.exe uses process-global temporary output names, so parallel
        # invocations can collide. Keep those custom commands serialized.
        get_property(_zimh_job_pools GLOBAL PROPERTY JOB_POOLS)
        list(FIND _zimh_job_pools "win_bison=1" _zimh_win_bison_pool)
        if (_zimh_win_bison_pool EQUAL -1)
            set_property(GLOBAL APPEND PROPERTY JOB_POOLS win_bison=1)
        endif ()
        set(_zimh_bison_job_pool_args JOB_POOL win_bison)
    endif ()

    set(${command_var} "${ZIMH_BISON_COMMAND}" PARENT_SCOPE)
    set(${job_pool_args_var} "${_zimh_bison_job_pool_args}" PARENT_SCOPE)
endfunction()

## Build a simulator core library, with and without AIO support. The AIO variant
## has "_aio" appended to its name, e.g., "simhz64_aio" or "simhz64_video_aio".
function(build_simcore _targ)
    cmake_parse_arguments(SIMH "VIDEO;INT64;ADDR64;BESM6_SDL_HACK" "" "" ${ARGN})

    # Additional library targets that depend on simulator I/O:
    add_library(${_targ} STATIC ${SIM_SOURCES})

    set(sim_aio_lib "${_targ}_aio")
    add_library(${sim_aio_lib} STATIC ${SIM_SOURCES})

    # Components that need to be turned on while building the library, but
    # don't export out to the dependencies (hence PRIVATE.)
    foreach (lib IN ITEMS "${_targ}" "${sim_aio_lib}")
        set_target_properties(${lib} PROPERTIES
            EXCLUDE_FROM_ALL True
        )
        target_compile_definitions(${lib} PRIVATE USE_SIM_CARD USE_SIM_IMD)
        target_compile_options(${lib} PRIVATE ${EXTRA_TARGET_CFLAGS})
        target_link_options(${lib} PRIVATE ${EXTRA_TARGET_LFLAGS})

        # Make sure the shared source roots are part of the library include path.
        target_include_directories("${lib}" PUBLIC
            "${SIMH_COMPAT_ROOT}"
            "${SIMH_CORE_ROOT}"
            "${SIMH_INCLUDE_ROOT}"
            "${SIMH_RUNTIME_ROOT}"
            "${SIMH_SOURCE_ROOT}"
            "${SIMH_COMPONENTS_ROOT}"
            "${ZIMH_GENERATED_INCLUDE_DIR}")

        if (DEFINED ZIMH_EXECUTABLE_PREFIX)
            target_compile_definitions("${lib}" PUBLIC "ZIMH_EXECUTABLE_PREFIX=${ZIMH_EXECUTABLE_PREFIX}")
        endif() 

        if (SIMH_INT64)
            target_compile_definitions(${lib} PUBLIC USE_INT64)
        endif (SIMH_INT64)

        if (SIMH_ADDR64)
            target_compile_definitions(${lib} PUBLIC USE_ADDR64)
        endif (SIMH_ADDR64)

        if (SIMH_VIDEO AND WITH_VIDEO)
            # It's the video library
            target_sources(${lib} PRIVATE ${SIM_VIDEO_SOURCES})
            target_link_libraries(${lib} PUBLIC simh_video)
            if (WIN32 OR NOT SIMH_BESM6_SDL_HACK)
                ## SIM_VIDEO_MAIN_LOOP: the SDL event loop owns the process main
                ## thread and SCP runs in its own thread (see vid_main()), on
                ## every platform. The exception is the temporary BESM6 SDL
                ## hack: the BESM6 panel drives SDL directly from SCP's thread,
                ## so outside Windows (where SDL windows belong to the thread
                ## that made them) BESM6 keeps SCP on the main thread and has
                ## no vid_* windows.
                target_compile_definitions("${lib}" PUBLIC SIM_VIDEO_MAIN_LOOP)
            endif ()
        endif ()

        # Define SIM_BUILD_TOOL for the simulator'
        target_compile_definitions("${lib}" PRIVATE
             "SIM_BUILD_TOOL=CMake (${CMAKE_GENERATOR})"
        )

        target_link_libraries(${lib} PUBLIC
            simh_regexp
            sim_support
            sanitizer_options
        )
    endforeach ()

    ## Add extras to the AIO variant (which includes the Ethernet and network
    ## backends):

    target_link_libraries(${sim_aio_lib} PUBLIC
        simh_network
        aio_support
    )

    # Create target cppcheck rule, if detected.
    if (ENABLE_CPPCHECK AND cppcheck_cmd)
        get_property(cppcheck_includes TARGET ${_targ} PROPERTY INCLUDE_DIRECTORIES)
        get_property(cppcheck_defines  TARGET ${_targ} PROPERTY COMPILE_DEFINITIONS)
        list(TRANSFORM cppcheck_includes PREPEND "-I")
        list(TRANSFORM cppcheck_defines  PREPEND "-D")

        add_custom_target("${_targ}_cppcheck"
            COMMAND ${cppcheck_cmd} ${cppcheck_defines} ${cppcheck_includes} ${SIM_SOURCES}
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            VERBATIM
        )


        add_dependencies(cppcheck "${_targ}_cppcheck")
    endif (ENABLE_CPPCHECK AND cppcheck_cmd)
endfunction(build_simcore _targ)


##+
## Basic template for simh executables and unit tests.
##-
## FEATURE_INT64: Use the simhi64 library (defines USE_INT64)
## FEATURE_FULL64: Use the simhz64 library (defines USE_INT64, USE_ADDR64)
## BUILDROMS: Build the hardcoded boot rooms
## FEATURE_VIDEO: Add video support
## FEATURE_DISPLAY: Add display support
##
## BESM6_SDL_HACK: A TEMPORARY feature to work around issues with BESM6 and
##   SDL and SIMH video. Because it's a day ending in "y", there's going to
##   be another Makefile quirk.
list(APPEND ADD_SIMULATOR_OPTIONS
    "FEATURE_INT64"
    "FEATURE_FULL64"
    "BUILDROMS"
    "FEATURE_VIDEO"
    "FEATURE_DISPLAY"
    "BESM6_SDL_HACK"
    "REAL_SIMH_PERSONALITY"
    "USES_AIO"
)

## TEST: The test script name that will be executed by the simulator within CTest.
## LABEL: The test name label, used to group tests, e.g., "VAX" for all of the
##   VAX simulator tests. If you want to run a subset of tests, add the "-L <regexp>"
##   argument to the ctest command line.
## PKG_FAMILY: The simulator family to which a simulator belongs. If not specificed,
##   defaults to "default_family".
list(APPEND ADD_SIMULATOR_1ARG
    "TEST"
    "LABEL"
    "PKG_FAMILY"
)

## DEFINES: List of extra command line manifest constants ("-D" items)
## INCLUDES: List of extra include directories
## SOURCES: List of source files
## TEST_ARGS: Additional arguments to append to the command line after
##   "RegisterSanityCheck"
list(APPEND ADD_SIMULATOR_NARG
    "DEFINES"
    "INCLUDES"
    "LIBS"
    "SOURCES"
    "TEST_ARGS"
)

## -----------------------------------------------------------------------------
## .. cmake:command:: simh_executable_template
##
##   Creates a standardized build target for a SIMH simulator or unit test, handling cross-platform compiler
##   flags, output directory management, and library linking policy.
##
##    .. code-block:: cmake
##
##       simh_executable_template(target_name
##           [SOURCES source_files...]
##           [INCLUDES include_dirs...]
##           [DEFINES defines...]
##           [LIBS libraries...]
##           [FEATURE_INT64]
##           [FEATURE_FULL64]
##           [FEATURE_VIDEO]
##           [FEATURE_DISPLAY]
##           [USES_AIO]
##           [BESM6_SDL_HACK]
##       )
##
##   :param target_name: The name of the executable target to create.
##
##   :option SOURCES: List of C source files to compile.
##   :option INCLUDES: List of include directories. Paths are automatically normalized to absolute paths.
##   :option DEFINES: List of preprocessor definitions to inject into the target.
##
##   :feature FEATURE_INT64: Links against the ``simhi64`` core library instead of ``simhcore``.
##   :feature FEATURE_FULL64: Links against the ``simhz64`` core library.
##   :feature FEATURE_VIDEO: Enables video/display support logic.
##   :feature USES_AIO: Adds asynchronous I/O compile definitions and links the AIO-variant of the core library.
##
##   .. note::
##
##   This function abstracts the platform-specific linking requirements (e.g., ``-mconsole`` on MinGW,
##   ``/SUBSYSTEM:CONSOLE`` on MSVC).
##   -----------------------------------------------------------------------------
function (simh_executable_template _targ)
    cmake_parse_arguments(SIMH "${ADD_SIMULATOR_OPTIONS}" "${ADD_SIMULATOR_1ARG}" "${ADD_SIMULATOR_NARG}" ${ARGN})

    if (NOT DEFINED SIMH_SOURCES)
        message(FATAL_ERROR "${_targ}: No source files?")
    endif (NOT DEFINED SIMH_SOURCES)

    if (SIMH_USES_AIO AND NOT WITH_ASYNC)
        message(WARNING
          "!!! ${_targ}: Asynchronous I/O not enabled, but this simulator specifies USES_AIO\n"
          "!!!           Some features will be crippled, notably networking.")
    endif ()

    add_executable("${_targ}" "${SIMH_SOURCES}")
    set_target_properties(${_targ} PROPERTIES
        C_STANDARD ${CMAKE_C_STANDARD}
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
    )
    # Ensure each simulator target uses the correct output directory.
    # For multi-config generators, we set per-config properties.
    # For single-config generators, the base RUNTIME_OUTPUT_DIRECTORY is sufficient.
    #
    # The SIMH_OUTPUT_SUBDIR variable can be set by callers (e.g., add_unit_test)
    # to add an additional subdirectory after the config (e.g., "tests").
    if(CMAKE_CONFIGURATION_TYPES)
        foreach (_cfg IN ITEMS Debug Release RelWithDebInfo MinSizeRel)
            string(TOUPPER "${_cfg}" _cfg_uc)
            if(DEFINED SIMH_OUTPUT_SUBDIR)
                set_property(TARGET ${_targ}
                    PROPERTY "RUNTIME_OUTPUT_DIRECTORY_${_cfg_uc}"
                    "${CMAKE_BINARY_DIR}/bin/${_cfg}/${SIMH_OUTPUT_SUBDIR}")
            else()
                set_property(TARGET ${_targ}
                    PROPERTY "RUNTIME_OUTPUT_DIRECTORY_${_cfg_uc}"
                    "${CMAKE_BINARY_DIR}/bin/${_cfg}")
            endif()
        endforeach ()
    else()
        if(DEFINED SIMH_OUTPUT_SUBDIR)
            set_target_properties(${_targ} PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${SIMH_OUTPUT_SUBDIR}")
        else()
            set_target_properties(${_targ} PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
        endif()
    endif()
    target_compile_options(${_targ} PRIVATE ${EXTRA_TARGET_CFLAGS})
    target_link_options(${_targ} PRIVATE ${EXTRA_TARGET_LFLAGS})

    # Serialize linking on Windows with Ninja to avoid "executable busy" errors
    # (Note: The job pool is set up in platform-quirks.cmake.)
    if (WIN32 AND CMAKE_GENERATOR MATCHES "Ninja")
        set_target_properties(${_targ} PROPERTIES JOB_POOL_LINK link)
    endif()

    if (MINGW)
        ## target_compile_options(${_targ} PUBLIC "-fms-extensions")
        target_link_options(${_targ} PUBLIC "-mconsole")
    elseif (MSVC)
        target_link_options(${_targ} PUBLIC "/SUBSYSTEM:CONSOLE")
    endif ()

    if (DEFINED SIMH_DEFINES)
        target_compile_definitions("${_targ}" PUBLIC "${SIMH_DEFINES}")
    endif (DEFINED SIMH_DEFINES)

    if (DEFINED ZIMH_EXECUTABLE_PREFIX)
        target_compile_definitions("${_targ}" PUBLIC "ZIMH_EXECUTABLE_PREFIX=${ZIMH_EXECUTABLE_PREFIX}")
    endif() 

    # This is a quick cheat to make sure that all of the include paths are
    # absolute paths.
    if (DEFINED SIMH_INCLUDES)
        set(_normalized_includes)
        foreach (inc IN LISTS SIMH_INCLUDES)
            if (NOT IS_ABSOLUTE "${inc}")
                message(">> Fixing include for ${_targ}: ${inc} -> ${CMAKE_SOURCE_DIR}/${inc}")
                get_filename_component(inc "${CMAKE_SOURCE_DIR}/${inc}" ABSOLUTE)
            endif ()
            list(APPEND _normalized_includes "${inc}")
        endforeach ()

        target_include_directories("${_targ}" PUBLIC "${_normalized_includes}")
    endif ()

    ## Additional libraries, added before the SIMH runtime.
    if (DEFINED SIMH_LIBS)
        target_link_libraries(${_targ} PUBLIC "${SIMH_LIBS}")
    endif ()

    if (WITH_VIDEO)
        if (SIMH_FEATURE_DISPLAY)
            target_compile_definitions(${_targ} PUBLIC USE_DISPLAY)
        endif ()
    endif ()

    set(SIMH_SIMLIB simhcore)
    if (SIMH_FEATURE_INT64)
        set(SIMH_SIMLIB simhi64)
    elseif (SIMH_FEATURE_FULL64)
        set(SIMH_SIMLIB simhz64)
    endif ()

    if (SIMH_FEATURE_VIDEO OR SIMH_FEATURE_DISPLAY)
        if (NOT SIMH_BESM6_SDL_HACK)
            string(APPEND SIMH_SIMLIB "_video")
        else ()
            string(APPEND SIMH_SIMLIB "_besm6")
        endif ()
    endif ()

    # Uses AIO...
    if (SIMH_USES_AIO)
        string(APPEND SIMH_SIMLIB "_aio")
    endif()

    target_link_libraries("${_targ}" PUBLIC "${SIMH_SIMLIB}")
endfunction ()

## -----------------------------------------------------------------------------
## .. cmake:command:: add_simulator
##
##    High-level macro to define a SIMH simulator target. This encapsulates
##    the full build recipe, including source bundling, common SIMH definitions, 
##    dependency resolution (via the Adapter Pattern), and runtime output staging.
##
##    :param target_name: The name of the simulator target.
##    :option SOURCES: List of source files.
##    :option INCLUDES: List of include directories.
##    :option DEFINES: List of target-specific preprocessor definitions.
##    :option FEATURE_INT64: Links against ``simhi64`` core library.
##    :option FEATURE_FULL64: Links against ``simhz64`` core library.
##    :option FEATURE_VIDEO: Enables video/display support logic.
##    :option USES_AIO: Enables asynchronous I/O support.
##    :option BUILDROMS: Triggers a post-build command to generate simulator ROMs.
##    :option LABEL: The simulator family/label (e.g., VAX, PDP11).
##    :option PKG_FAMILY: Grouping identifier for packaging/installation.
##
##    .. note::
##       This function serves as the primary entry point for new simulators. 
##       It calls ``simh_executable_template`` internally to ensure consistency 
##       across the build tree. 
## -----------------------------------------------------------------------------
function (add_simulator _targ)
    simh_executable_template(${_targ} "${ARGN}")
    cmake_parse_arguments(SIMH "${ADD_SIMULATOR_OPTIONS}" "${ADD_SIMULATOR_1ARG}" "${ADD_SIMULATOR_NARG}" ${ARGN})

    target_sources(${_targ} PRIVATE ${SIMH_CORE_ROOT}/main.c)

    if (DEFINED ZIMH_EXECUTABLE_PREFIX)
        set(output_target "${ZIMH_EXECUTABLE_PREFIX}-${_targ}")
    else ()
        set(output_target "${_targ}")
    endif ()

    set_target_properties(${_targ} PROPERTIES OUTPUT_NAME "${output_target}")


    set(pkg_family "default_family")
    if (SIMH_PKG_FAMILY)
        set(pkg_family ${SIMH_PKG_FAMILY})
    endif ()

    set(_install_opts)
    if (SIMH_CMAKE_RUNTIME_DEPENDENCIES_SUPPORTED)
        list(APPEND _install_opts RUNTIME_DEPENDENCY_SET simhRuntime)
    endif ()

    install(TARGETS ${_targ}
        ${_install_opts}
        RUNTIME
        COMPONENT ${pkg_family}
    )

    if (SIMH_CMAKE_RUNTIME_DEPENDENCIES_SUPPORTED)
        ## Collect runtime dependencies. The simhRuntime install() is invoked by cpack-setup.cmake
        install(IMPORTED_RUNTIME_ARTIFACTS ${_targ} COMPONENT ${pkg_family} BUNDLE COMPONENT ${pkg_family})
    endif()

    ## Simulator-specific tests:
    list(APPEND test_cmd "${_targ}" "RegisterSanityCheck")
    if (SIMH_TEST_ARGS)
        list(APPEND test_cmd ${SIMH_TEST_ARGS})
    endif ()

    if (DEFINED SIMH_TEST)
        string(APPEND test_fname ${CMAKE_CURRENT_SOURCE_DIR} "/tests/${SIMH_TEST}_test.ini")
        IF (EXISTS "${test_fname}")
            list(APPEND test_cmd "${test_fname}" "-v")
        ENDIF ()
    endif ()

    set(test_target "${_targ}")
    if (DEFINED ZIMH_EXECUTABLE_PREFIX)
        string(PREPEND test_target "${ZIMH_EXECUTABLE_PREFIX}-")
    endif ()

    add_test(NAME "${test_target}" COMMAND ${test_cmd})

    set(TEST_LABELS "zimh;integration")
    if (SIMH_LABEL)
        set(test_label "${SIMH_LABEL}")
        if (DEFINED ZIMH_EXECUTABLE_PREFIX)
            string(PREPEND test_label "${ZIMH_EXECUTABLE_PREFIX}-")
        endif ()

        list(APPEND TEST_LABELS "${test_label}")
    endif ()

    set_tests_properties("${test_target}" PROPERTIES LABELS "${TEST_LABELS}")

    set(test_output_dir "${CMAKE_CURRENT_BINARY_DIR}/tests/${test_target}")
    file(MAKE_DIRECTORY "${test_output_dir}")
    file(TO_NATIVE_PATH "${test_output_dir}" native_test_output_dir)

    if (BUILD_SHARED_DEPS)
        ## Make sure that the tests can find built DLLs/shared objects.
        ## For multi-config generators, we need to include the configuration subdirectory.
        if(CMAKE_CONFIGURATION_TYPES)
            # Use generator expression for the config-specific directory
            set(runtime_binary_dir "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
        else()
            set(runtime_binary_dir "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
        endif()
        file(TO_NATIVE_PATH "${CMAKE_BINARY_DIR}/bin" native_binary_dir_base)
    endif ()

    ## Build up test environment:
    ## - Simulators that link SDL2 need to use the dummy (null) drivers on tests within
    ##   the CI/CD environment. While not STRICTLY necessary, it's a good idea.
    list(APPEND test_add_env "SDL_VIDEODRIVER=dummy")
    list(APPEND test_add_env "SDL_AUDIODRIVER=dummy")
    list(APPEND test_add_env
         "SIMH_TEST_OUTPUT_DIR=${native_test_output_dir}")

    if (CMAKE_SYSTEM_NAME STREQUAL "Windows")
        if (BUILD_SHARED_DEPS)
            # For multi-config, use generator expression to get the right config directory
            if(CMAKE_CONFIGURATION_TYPES)
                set(test_path "PATH=${native_binary_dir_base}\\$<CONFIG>\\$<SEMICOLON>")
            else()
                file(TO_NATIVE_PATH "${runtime_binary_dir}" native_binary_dir)
                set(test_path "PATH=${native_binary_dir}\\$<SEMICOLON>")
            endif()
            string(REPLACE ";" "\\\$<SEMICOLON>" escaped_path "$ENV{PATH}")
            string(APPEND test_path "${escaped_path}")
            list(APPEND test_add_env "${test_path}")
        endif ()
    else ()
        if (BUILD_SHARED_DEPS)
            # For multi-config, use generator expression to get the right config directory
            if(CMAKE_CONFIGURATION_TYPES)
                list(APPEND test_add_env
                     "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/bin/$<CONFIG>:\$LD_LIBRARY_PATH")
            else()
                list(APPEND test_add_env
                     "LD_LIBRARY_PATH=${runtime_binary_dir}:\$LD_LIBRARY_PATH")
            endif()
        endif ()
    endif ()

    set_property(TEST "${test_target}" PROPERTY ENVIRONMENT "${test_add_env}")

    if (NOT WITH_ROMS)
        target_compile_definitions(${_targ} PRIVATE DONT_USE_INTERNAL_ROM)
    elseif (SIMH_BUILDROMS)
        add_dependencies(${_targ} BuildROMs)
    endif ()

    set_property(GLOBAL APPEND PROPERTY SIMH_INTEGRATION_TARGETS ${_targ})
endfunction ()


## -----------------------------------------------------------------------------
## .. cmake:command:: add_unit_test
##
##    Creates a unit test target, building upon simh_executable_template().
##
##    :param target_name: The name of the test executable.
##    :option LIBRARIES: (Optional) List of additional libraries to link.
##    (Inherits all standard options from simh_executable_template)
## -----------------------------------------------------------------------------
function(add_unit_test _targ)
    set(UNIT_TARGET "${_targ}")
    set(UNIT_TEST "${_targ}")
    if (DEFINED ZIMH_EXECUTABLE_PREFIX)
        string(PREPEND UNIT_TARGET "${ZIMH_EXECUTABLE_PREFIX}-")
        string(PREPEND UNIT_TEST "${ZIMH_EXECUTABLE_PREFIX}-")
    endif ()


    # Set a flag to tell simh_executable_template to add a /tests subdirectory
    set(SIMH_OUTPUT_SUBDIR "tests")

    # Pass all arguments down to the executable template
    simh_executable_template(${UNIT_TARGET} "${ARGN}")

    # No need to restore CMAKE_RUNTIME_OUTPUT_DIRECTORY since we're using SIMH_OUTPUT_SUBDIR

    # Parse arguments locally to extract features.
    cmake_parse_arguments(SIMH 
        "${ADD_SIMULATOR_OPTIONS}"
        "${ADD_SIMULATOR_1ARG}"
        "${ADD_SIMULATOR_NARG}" 
        ${ARGN}
    )

    # Determine the correct unit support/personality libraries based on features
    set(SIMH_UNIT_SUPPORT_LIBRARY simh_unit_support)
    set(SIMH_UNIT_PERSONALITY_LIBRARY simh_unit_personality)
    if (SIMH_FEATURE_FULL64)
        set(SIMH_UNIT_SUPPORT_LIBRARY simh_unit_support_z64)
        set(SIMH_UNIT_PERSONALITY_LIBRARY simh_unit_personality_z64)
    elseif (SIMH_FEATURE_INT64)
        set(SIMH_UNIT_SUPPORT_LIBRARY simh_unit_support_i64)
        set(SIMH_UNIT_PERSONALITY_LIBRARY simh_unit_personality_i64)
    endif ()

    # Link the standard unit test infrastructure
    target_link_libraries(${UNIT_TARGET} PUBLIC
        unittest
        ${SIMH_UNIT_SUPPORT_LIBRARY}
    )
    if (NOT SIMH_REAL_SIMH_PERSONALITY)
        target_link_libraries(${UNIT_TARGET} PUBLIC
            ${SIMH_UNIT_PERSONALITY_LIBRARY}
        )
    endif ()

    # Register the test with CTest
    add_test(NAME ${UNIT_TEST} COMMAND ${UNIT_TARGET})

    # Apply standard and custom Labels
    set(TEST_LABEL "zimh;unit")
    if (SIMH_LABEL)
        if (DEFINED ZIMH_EXECUTABLE_PREFIX)
            string(PREPEND SIMH_LABEL "${ZIMH_EXECUTABLE_PREFIX}-")
        endif ()

        list(APPEND TEST_LABEL "${SIMH_LABEL}")
    endif ()
    set_tests_properties(${UNIT_TEST} PROPERTIES LABELS "${TEST_LABEL}")

    # A video unit test must run its own main(). If SDL renames it to
    # SDL_main, the video library's entry point runs SCP instead, which reads
    # EOF and exits 0 -- a silent pass with no tests run. Fail on SCP's banner.
    if (SIMH_FEATURE_VIDEO)
        set_tests_properties(${UNIT_TEST} PROPERTIES
            FAIL_REGULAR_EXPRESSION "simulator ZIMH [0-9]")
    endif ()

    # Add to the global tracking property
    set_property(GLOBAL APPEND PROPERTY SIMH_UNIT_TEST_TARGETS ${UNIT_TARGET})
endfunction()

##~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=
## Now build things!
##~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=

if (ENABLE_CPPCHECK AND cppcheck_cmd)
    add_custom_target(cppcheck)
endif ()

build_simcore(simhcore)
build_simcore(simhi64        INT64)
build_simcore(simhz64        INT64 ADDR64)
build_simcore(simhcore_video VIDEO)
build_simcore(simhi64_video  VIDEO INT64)
build_simcore(simhz64_video  VIDEO INT64 ADDR64)

## Temporary hack for BESM6's breakage.
build_simcore(simhi64_besm6  VIDEO INT64 BESM6_SDL_HACK)

if (WITH_ROMS)
    add_executable(BuildROMs ${SIMH_RUNTIME_ROOT}/sim_BuildROMs.c)
    target_include_directories(BuildROMs PUBLIC
        "${SIMH_CORE_ROOT}"
        "${SIMH_INCLUDE_ROOT}"
        "${SIMH_RUNTIME_ROOT}")
    target_link_libraries(BuildROMs sim_support)
    add_custom_command(
        OUTPUT
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka655x_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka620_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka630_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka610_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka410_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka411_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka412_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka41a_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka41d_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka42a_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka42b_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka43a_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka46a_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka47a_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka48a_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_is1000_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka410_xs_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka420_rdrz_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka420_rzrz_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka4xx_4pln_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka4xx_8pln_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka4xx_dz_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka4xx_spx_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka750_bin_new.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_ka750_bin_old.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_vcb02_bin.h
            ${SIMH_SIMULATOR_ROOT}/3B2/roms/3b2_400_bin.h
            ${SIMH_SIMULATOR_ROOT}/3B2/roms/3b2_700_bin.h
            ${SIMH_SIMULATOR_ROOT}/VAX/vax_vmb_exe.h
            ${SIMH_SIMULATOR_ROOT}/PDP11/pdp11_vt_lunar_rom.h
            ${SIMH_SIMULATOR_ROOT}/PDP11/pdp11_dazzle_dart_rom.h
            ${SIMH_SIMULATOR_ROOT}/PDP11/pdp11_11logo_rom.h
            ${SIMH_SIMULATOR_ROOT}/swtp6800/swtp6800/swtp_swtbugv10_bin.h
        MAIN_DEPENDENCY BuildROMs
        COMMAND BuildROMS
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
endif ()
