cmake_minimum_required(VERSION 3.21)

project(sys-mate LANGUAGES CXX VERSION 2.0.0)

if(WIN32 AND NOT MSVC)
    message(FATAL_ERROR "sys-mate builds with MSVC on Windows; no other Windows toolchain is supported.")
endif()
if(NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT APPLE)
    message(FATAL_ERROR "sys-mate builds on Windows, Linux, and macOS.")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "sys-mate is 64-bit only; configure with an x64 toolchain.")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Keep the application and libdesktop on the same CRT.  This must be set
# before FetchContent_MakeAvailable so the platform layer is built alike.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:DebugDLL>")

# Release and RelWithDebInfo are compiled for speed with full inlining. CMake's MSVC RelWithDebInfo downgrades
# /O2's implied /Ob2 to /Ob1, which limits inlining to functions marked inline; replace /Ob1 with /Ob2 rather than
# appending (which triggers D9025) for C and C++ before any library is added.
if(MSVC)
    foreach(_sys_mate_lang IN ITEMS C CXX)
        if(DEFINED CMAKE_${_sys_mate_lang}_FLAGS_RELWITHDEBINFO)
            string(REGEX REPLACE "(^| )/Ob1( |$)" "\\1/Ob2\\2"
                CMAKE_${_sys_mate_lang}_FLAGS_RELWITHDEBINFO "${CMAKE_${_sys_mate_lang}_FLAGS_RELWITHDEBINFO}")
        endif()
    endforeach()
endif()

# GCC's Release is CMake's -O3. Its Debug build checks what MSVC's Debug library checks - an index
# past the end - with libstdc++'s assertions, in libdesktop too.
if(NOT MSVC)
    add_compile_definitions($<$<CONFIG:Debug>:_GLIBCXX_ASSERTIONS>)
endif()

# libdesktop's pin is in cmake/dd-dependencies.json. A sibling ../libdesktop checkout is built in its place when there
# is one, so a local edit there reaches this build at once; CI and a fresh clone build the pin.
option(DD_SIBLINGS "Build a dependency from the sibling checkout its declaration names, where one exists" ON)
include(FetchContent)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/dependencies.cmake")
dd_load_dependencies("${CMAKE_CURRENT_SOURCE_DIR}/cmake/dd-dependencies.json")

# Warnings are /W4 with MSVC and -Wall -Wextra with GCC, and every target builds without one.
function(sys_mate_options target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /EHsc ${ARGN})
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

# Monitoring is each system's own: Win32's counters, snapshots and tables, or what Linux's /proc and
# /sys report, beside the platform-neutral half both share; what either opens goes through libdesktop's platform layer.
# Linux also takes the window's icon from a bitmap the icon generator writes beside the ICO.
set(sys_mate_monitoring src/native_monitoring_common.cpp)
if(WIN32)
    list(APPEND sys_mate_monitoring src/native_monitoring.cpp)
    set(sys_mate_monitoring_libraries pdh iphlpapi psapi ws2_32 advapi32 libdesktop::platform)
elseif(APPLE)
    list(APPEND sys_mate_monitoring src/native_monitoring_macos.cpp)
    set(sys_mate_monitoring_libraries
        libdesktop::platform
        "-framework CoreFoundation"
        "-framework CoreGraphics"
        "-framework IOKit"
    )
else()
    list(APPEND sys_mate_monitoring src/native_monitoring_linux.cpp)
    set(sys_mate_monitoring_libraries libdesktop::platform)
endif()

libdesktop_add_app(sys-mate
    SOURCES
        src/main.cpp
        ${sys_mate_monitoring}
    ICON        src/res/sys-mate.ico
    DESCRIPTION "SysMate system information utility"
    OUTPUT_NAME sys-mate-64
    EMBED       src/res/sys-mate.png
)

target_include_directories(sys-mate PRIVATE src)
target_compile_features(sys-mate PRIVATE cxx_std_23)
if(MSVC)
    target_compile_definitions(sys-mate PRIVATE WIN32 _WINDOWS UNICODE _UNICODE)
endif()
sys_mate_options(sys-mate /MP /permissive- /sdl)
target_link_libraries(sys-mate PRIVATE
    libdesktop::ui
    ${sys_mate_monitoring_libraries}
)

if(MSVC)
    target_link_options(sys-mate PRIVATE
        /DEBUG
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
    )
endif()

set_property(TARGET sys-mate PROPERTY
    INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)

set_target_properties(sys-mate PROPERTIES DEBUG_POSTFIX d)
# Windows binaries land in exe\. Linux ones stay in the build tree, so neither they nor the log each
# writes beside itself meet the Windows ones.
if(WIN32)
    set_target_properties(sys-mate PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/exe"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_SOURCE_DIR}/exe"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/exe"
    )
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(sys_mate_tests tests/smoke.cpp)
    target_compile_features(sys_mate_tests PRIVATE cxx_std_23)
    sys_mate_options(sys_mate_tests)
    add_test(NAME sys_mate_unit COMMAND sys_mate_tests)
    set_tests_properties(sys_mate_unit PROPERTIES TIMEOUT 30 LABELS "sys-mate;headless")

    add_executable(sys_mate_sort_tests tests/sort.cpp)
    target_compile_features(sys_mate_sort_tests PRIVATE cxx_std_23)
    sys_mate_options(sys_mate_sort_tests)
    target_include_directories(sys_mate_sort_tests PRIVATE src)
    add_test(NAME sys_mate_sort COMMAND sys_mate_sort_tests)
    set_tests_properties(sys_mate_sort PROPERTIES TIMEOUT 30 LABELS "sys-mate;headless")

    add_executable(sys_mate_ui_model_tests tests/ui_model.cpp)
    target_compile_features(sys_mate_ui_model_tests PRIVATE cxx_std_23)
    sys_mate_options(sys_mate_ui_model_tests)
    target_include_directories(sys_mate_ui_model_tests PRIVATE src)
    add_test(NAME sys_mate_ui_model COMMAND sys_mate_ui_model_tests)
    set_tests_properties(sys_mate_ui_model PROPERTIES TIMEOUT 30 LABELS "sys-mate;headless")

    add_executable(sys_mate_monitoring_tests tests/monitoring.cpp ${sys_mate_monitoring})
    target_compile_features(sys_mate_monitoring_tests PRIVATE cxx_std_23)
    sys_mate_options(sys_mate_monitoring_tests)
    target_include_directories(sys_mate_monitoring_tests PRIVATE src)
    target_link_libraries(sys_mate_monitoring_tests PRIVATE ${sys_mate_monitoring_libraries})
    add_test(NAME sys_mate_monitoring COMMAND sys_mate_monitoring_tests)
    set_tests_properties(sys_mate_monitoring PROPERTIES TIMEOUT 30 LABELS "sys-mate;headless")

    add_executable(sys_mate_filter_input_tests tests/filter_input.cpp)
    target_compile_features(sys_mate_filter_input_tests PRIVATE cxx_std_23)
    sys_mate_options(sys_mate_filter_input_tests)
    target_link_libraries(sys_mate_filter_input_tests PRIVATE libdesktop::ui)
    add_test(NAME sys_mate_filter_input COMMAND sys_mate_filter_input_tests)
    set_tests_properties(sys_mate_filter_input PROPERTIES TIMEOUT 30 LABELS "sys-mate;headless")

    add_test(NAME sys_mate_offscreen COMMAND sys-mate --test-offscreen)
    set_tests_properties(sys_mate_offscreen PROPERTIES
        TIMEOUT 30 LABELS "sys-mate;headless" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        PASS_REGULAR_EXPRESSION "offscreen: lifecycle passed"
        FAIL_REGULAR_EXPRESSION "offscreen: lifecycle FAILED")

    add_test(NAME sys_mate_ui COMMAND sys-mate --test-ui)
    set_tests_properties(sys_mate_ui PROPERTIES
        TIMEOUT 30 LABELS "sys-mate;headless" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        PASS_REGULAR_EXPRESSION "ui-test: lifecycle passed"
        FAIL_REGULAR_EXPRESSION "ui-test: .*FAILED")

    # The app's agent session (docs/mcp.md and libdesktop's docs/mcp.md), driven as an agent drives it with its window out of sight.
    libdesktop_add_agent_test(sys-mate NAME sys_mate_agent LABELS "sys-mate;headless")
    find_package(Python3 3.9 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME sys_mate_mcp
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_mcp_session.py"
                    "${libdesktop_SOURCE_DIR}/tools" "$<TARGET_FILE:sys-mate>")
        set_tests_properties(sys_mate_mcp PROPERTIES LABELS "sys-mate;headless" TIMEOUT 120)
    endif()

    if(NOT WIN32)
        # An offscreen window still needs a video driver, and SDL's offscreen one needs no display. Folders
        # of their own keep the settings the runs save from the user's.
        set(home "${CMAKE_CURRENT_BINARY_DIR}/offscreen-home")
        file(MAKE_DIRECTORY "${home}/config" "${home}/data" "${home}/cache")
        set_tests_properties(sys_mate_offscreen sys_mate_ui PROPERTIES ENVIRONMENT
            "SDL_VIDEODRIVER=offscreen;XDG_CONFIG_HOME=${home}/config;XDG_DATA_HOME=${home}/data;XDG_CACHE_HOME=${home}/cache")
        if(TEST sys_mate_agent)
            set_property(TEST sys_mate_agent APPEND PROPERTY ENVIRONMENT
                "XDG_CONFIG_HOME=${home}/config;XDG_DATA_HOME=${home}/data;XDG_CACHE_HOME=${home}/cache")
        endif()
        if(TEST sys_mate_mcp)
            set_tests_properties(sys_mate_mcp PROPERTIES ENVIRONMENT
                "SDL_VIDEODRIVER=offscreen;XDG_CONFIG_HOME=${home}/config;XDG_DATA_HOME=${home}/data;XDG_CACHE_HOME=${home}/cache")
        endif()
    endif()
endif()
