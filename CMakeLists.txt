cmake_minimum_required(VERSION 3.21)

project(sys-mate LANGUAGES C VERSION 2.1.0)

if(WIN32 AND NOT MSVC)
    message(FATAL_ERROR "sys-mate builds with MSVC on Windows; no other Windows toolchain is supported.")
endif()
if(NOT WIN32 AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT APPLE)
    message(FATAL_ERROR "sys-mate builds on Windows, Linux, and macOS.")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "sys-mate is 64-bit only; configure with an x64 toolchain.")
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(DD_SANITIZE "Instrument the application, tests and dependencies with AddressSanitizer" OFF)
if(DD_SANITIZE)
    if(MSVC)
        string(REGEX REPLACE "/RTC[1csu]+" "" CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG}")
        add_compile_options(/fsanitize=address)
        add_link_options(/INCREMENTAL:NO)
    elseif(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
    else()
        add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address)
    endif()
endif()

# Keep the application and libdesktop on the same CRT. This must be set before FetchContent_MakeAvailable.
if(NOT DD_WORKSPACE_BUILD)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:DebugDLL>")
endif()

# Release and RelWithDebInfo are compiled for speed with full inlining. Replace /Ob1 with /Ob2 before any library is
# added so CMake's RelWithDebInfo does not limit inlining.
if(MSVC AND DEFINED CMAKE_C_FLAGS_RELWITHDEBINFO)
    string(REGEX REPLACE "(^| )/Ob1( |$)" "\\1/Ob2\\2"
        CMAKE_C_FLAGS_RELWITHDEBINFO "${CMAKE_C_FLAGS_RELWITHDEBINFO}")
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/dd-c.cmake")

# libdesktop's pin is in cmake/dd-dependencies.json. A sibling ../libdesktop checkout is built in its place when there
# is one, so a local edit there reaches this build at once; CI and a fresh clone build the pin.
option(DD_SIBLINGS "Build a dependency from the sibling checkout its declaration names, where one exists" ON)
include(FetchContent)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/dependencies.cmake")
dd_load_dependencies("${CMAKE_CURRENT_SOURCE_DIR}/cmake/dd-dependencies.json")
if(NOT TARGET libdesktop::sys)
    message(FATAL_ERROR
        "SysMate requires libdesktop's C API. Use a C libdesktop sibling for local development, "
        "or pin a published C libdesktop revision in cmake/dd-dependencies.json for a standalone build.")
endif()

# SysMate's monitoring is each system's own, in fenced files named for it; native_common.c is what they share.
set(sys_mate_native_sources src/native_common.c src/native_dns.c src/native_cleanup.c)
if(WIN32)
    list(APPEND sys_mate_native_sources src/native_win.c src/native_win_finder.c src/native_win_network.c
         src/native_win_lighting.c src/native_win_lamparray.c src/native_win_startup.c
         src/native_win_process.c)
    set(sys_mate_native_libraries pdh iphlpapi psapi ws2_32 advapi32 dwmapi shcore hid setupapi runtimeobject shell32
        ole32 wintrust crypt32 ntdll)
elseif(APPLE)
    list(APPEND sys_mate_native_sources src/native_macos.c src/native_macos_startup.c)
    set(sys_mate_native_libraries "-framework CoreFoundation" "-framework IOKit" SDL3::SDL3-static)
else()
    list(APPEND sys_mate_native_sources src/native_linux.c src/native_linux_startup.c)
    set(sys_mate_native_libraries SDL3::SDL3-static)
endif()

set(sys_mate_app_sources
    src/agent.c
    src/app.c
    src/app.h
    src/compact.c
    src/export.c
    src/model.c
    src/model.h
    src/native.h
    src/native_internal.h
    src/settings.c
    src/tray.c
    src/views.c
    ${sys_mate_native_sources})

libdesktop_add_app(sys-mate
    SOURCES     src/main.c ${sys_mate_app_sources}
    ICON        src/res/sys-mate.ico
    EMBED       src/res/sys-mate.png src/res/processes.png src/res/network.png
                src/res/windows.png src/res/lighting.png src/res/startup.png
                src/res/cleanup.png src/res/about.png
    DESCRIPTION "SysMate system information utility"
    OUTPUT_NAME sys-mate-64
    VERSION     "${PROJECT_VERSION}")
dd_c_target(sys-mate)
target_include_directories(sys-mate PRIVATE src include)
target_link_libraries(sys-mate PRIVATE libdesktop::ui ${sys_mate_native_libraries})
if(MSVC)
    target_compile_definitions(sys-mate PRIVATE WIN32 _WINDOWS UNICODE _UNICODE)
    target_link_options(sys-mate PRIVATE
        /DEBUG
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
    )
endif()

set_property(TARGET sys-mate PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
set_target_properties(sys-mate PROPERTIES DEBUG_POSTFIX d)
if(DD_SANITIZE)
    set_target_properties(sys-mate PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/exe"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_BINARY_DIR}/exe")
elseif(WIN32)
    # Windows binaries land in exe\. Linux and macOS ones stay in the build tree.
    set_target_properties(sys-mate PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${PROJECT_SOURCE_DIR}/exe"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${PROJECT_SOURCE_DIR}/exe"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${PROJECT_SOURCE_DIR}/exe")
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(sys_mate_tests
        "${CMAKE_CURRENT_BINARY_DIR}/generated/sys-mate/embedded_resources.c"
        ${sys_mate_app_sources}
        tests/dd_test.h
        tests/sm_test.h
        tests/sys_mate_tests_main.c
        tests/model_tests.c
        tests/monitoring_tests.c
        tests/lighting_tests.c
        tests/cleanup_tests.c
        tests/ui_tests.c)
    # Both targets consume the same generated artwork; run its custom command only once.
    add_dependencies(sys_mate_tests sys-mate)
    dd_c_target(sys_mate_tests)
    target_include_directories(sys_mate_tests PRIVATE src include tests)
    target_link_libraries(sys_mate_tests PRIVATE libdesktop::platform libdesktop::ui ${sys_mate_native_libraries})
    if(MSVC)
        target_compile_definitions(sys_mate_tests PRIVATE WIN32 _WINDOWS UNICODE _UNICODE)
    endif()
    set_target_properties(sys_mate_tests PROPERTIES DEBUG_POSTFIX d)

    set(sys_mate_suites model monitoring lighting cleanup ui)
    foreach(suite IN LISTS sys_mate_suites)
        add_test(NAME sys-mate-${suite}
            COMMAND sys_mate_tests --data "${PROJECT_SOURCE_DIR}/tests" "${suite}.*")
        set_tests_properties(sys-mate-${suite} PROPERTIES LABELS "sys-mate;headless" TIMEOUT 60)
    endforeach()

    # The vendored dd.h and dd_test.h are dd's own (cmake/dd-h.cmake).
    add_test(NAME dd-h COMMAND "${CMAKE_COMMAND}" -DROOT=${PROJECT_SOURCE_DIR}
        -P "${PROJECT_SOURCE_DIR}/cmake/dd-h.cmake")
    set_tests_properties(dd-h PROPERTIES LABELS "sys-mate;headless")

    # dd's allocation-site test: no source outside tests/dd_test.h calls the C runtime's allocator.
    add_test(NAME sys_mate_alloc_sites COMMAND "${CMAKE_COMMAND}" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DDIRS=src;include;tests" "-DALLOWED=tests/dd_test.h"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/alloc-sites.cmake")
    set_tests_properties(sys_mate_alloc_sites PROPERTIES LABELS "sys-mate;headless" TIMEOUT 60
        PASS_REGULAR_EXPRESSION "alloc-sites: [1-9][0-9]* C files checked, none allocates outside the base")

    # The app's agent session (docs/mcp.md and libdesktop's docs/mcp.md), driven with its window out of sight.
    libdesktop_add_agent_test(sys-mate NAME sys_mate_agent LABELS "sys-mate;headless")
    find_package(Python3 3.9 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME sys_mate_mcp
            COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/test_mcp_session.py"
                    "${LIBDESKTOP_CMAKE_DIR}/../tools" "$<TARGET_FILE:sys-mate>")
        set_tests_properties(sys_mate_mcp PROPERTIES LABELS "sys-mate;headless" TIMEOUT 120)
    endif()

    if(APPLE)
        set_tests_properties(sys-mate-ui PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIO_DRIVER=dummy")
        if(TEST sys_mate_mcp)
            set_tests_properties(sys_mate_mcp PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIO_DRIVER=dummy")
        endif()
    elseif(NOT WIN32)
        set(home "${CMAKE_CURRENT_BINARY_DIR}/offscreen-home")
        file(MAKE_DIRECTORY "${home}/config" "${home}/data" "${home}/cache")
        set_tests_properties(sys-mate-ui PROPERTIES ENVIRONMENT
            "SDL_VIDEODRIVER=offscreen;SDL_AUDIO_DRIVER=dummy;DBUS_SESSION_BUS_ADDRESS=disabled:;XDG_CONFIG_HOME=${home}/config;XDG_DATA_HOME=${home}/data;XDG_CACHE_HOME=${home}/cache")
        if(TEST sys_mate_mcp)
            set_tests_properties(sys_mate_mcp PROPERTIES ENVIRONMENT
                "SDL_VIDEODRIVER=offscreen;SDL_AUDIO_DRIVER=dummy;DBUS_SESSION_BUS_ADDRESS=disabled:;XDG_CONFIG_HOME=${home}/config;XDG_DATA_HOME=${home}/data;XDG_CACHE_HOME=${home}/cache")
        endif()
    endif()
endif()
