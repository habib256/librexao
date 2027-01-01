# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
cmake_minimum_required(VERSION 3.16)
project(librexao VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(EXAO_BUILD_APP "Build the graphical application" ON)
option(EXAO_BUILD_TESTS "Build the unit tests" ON)
option(EXAO_GLES "Target OpenGL ES 3.0 instead of desktop GL 3.2 (Raspberry Pi & co)" OFF)
option(EXAO_HID "USB HID sensors (Vernier Go Direct), through the bundled hidapi" ON)
# The program must run on a machine where nothing was installed. On Linux GLFW
# is a package of the distribution, like the rest of the desktop.
if(APPLE OR WIN32)
    option(EXAO_BUNDLED_GLFW "Compile GLFW into the program instead of using the system's" ON)
else()
    option(EXAO_BUNDLED_GLFW "Compile GLFW into the program instead of using the system's" OFF)
endif()
option(EXAO_WERROR "Treat warnings in first-party sources as errors" OFF)

if(EMSCRIPTEN)
    # The core reports errors with C++ exceptions (a wrong expression, an
    # unreadable file); Emscripten aborts on a throw unless they are enabled.
    add_compile_options(-fwasm-exceptions)
    add_link_options(-fwasm-exceptions)
endif()

if(MSVC)
    add_compile_options(/utf-8 /W3)
    set(EXAO_WARNINGS "")
else()
    set(EXAO_WARNINGS -Wall -Wextra)
    if(EXAO_WERROR)
        list(APPEND EXAO_WARNINGS -Werror)
    endif()
endif()

# ── Core: computation, data model, files. No UI, no platform code. ──────────
add_library(exao_core STATIC
    src/core/Analysis.cpp
    src/core/Document.cpp
    src/core/Expr.cpp
    src/core/FileIO.cpp
    src/core/Fit.cpp
)
target_include_directories(exao_core PUBLIC src/core)
target_compile_options(exao_core PRIVATE ${EXAO_WARNINGS})

# ── USB HID (Vernier Go Direct): hidapi, compiled in. Not in the browser. ───
if(EXAO_HID AND NOT EMSCRIPTEN)
    set(HIDAPI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/hidapi)
    if(NOT EXISTS ${HIDAPI_DIR}/hidapi/hidapi.h)
        message(FATAL_ERROR "hidapi missing: run ./setup_deps.sh first "
                            "(or configure with -DEXAO_HID=OFF, without the Vernier sensors).")
    endif()
    if(APPLE)
        add_library(exao_hidapi STATIC ${HIDAPI_DIR}/mac/hid.c)
        target_link_libraries(exao_hidapi PUBLIC "-framework IOKit" "-framework CoreFoundation")
    elseif(WIN32)
        add_library(exao_hidapi STATIC ${HIDAPI_DIR}/windows/hid.c)
        target_compile_definitions(exao_hidapi PUBLIC HID_API_NO_EXPORT_DEFINE)
    else()
        # hidraw backend: needs libudev, part of every desktop distribution
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(EXAO_UDEV REQUIRED IMPORTED_TARGET libudev)
        add_library(exao_hidapi STATIC ${HIDAPI_DIR}/linux/hid.c)
        target_link_libraries(exao_hidapi PUBLIC PkgConfig::EXAO_UDEV)
    endif()
    target_include_directories(exao_hidapi SYSTEM PUBLIC ${HIDAPI_DIR}/hidapi)
    target_compile_definitions(exao_hidapi INTERFACE EXAO_HAVE_HIDAPI)
    if(NOT APPLE)   # GNU extensions of libc; C11 on macOS comes with them
        target_compile_definitions(exao_hidapi PRIVATE _GNU_SOURCE)
    endif()
endif()

# ── Acquisition: line protocol, transports (serial, TCP, simulation, Go
#    Direct) and upload of the embedded firmware to the boards. ─────────────
set(EXAO_ACQ_SOURCES
    src/acq/Acquisition.cpp
    src/acq/Firmware.cpp
    src/acq/FlashAvr.cpp
    src/acq/FlashEsp32.cpp
    src/acq/Flasher.cpp
    src/acq/GoDirect.cpp
    src/acq/Hid.cpp
    src/acq/LineParser.cpp
    src/acq/SerialUtil.cpp
)
if(EMSCRIPTEN)
    list(APPEND EXAO_ACQ_SOURCES src/acq/Transport_web.cpp)
elseif(WIN32)
    list(APPEND EXAO_ACQ_SOURCES src/acq/Transport_win.cpp)
else()
    list(APPEND EXAO_ACQ_SOURCES src/acq/Transport_posix.cpp)
endif()
add_library(exao_acq STATIC ${EXAO_ACQ_SOURCES})
target_include_directories(exao_acq PUBLIC src/acq)
target_link_libraries(exao_acq PUBLIC exao_core)
target_compile_options(exao_acq PRIVATE ${EXAO_WARNINGS})
if(WIN32)
    target_link_libraries(exao_acq PUBLIC ws2_32 setupapi)
elseif(APPLE)
    target_link_libraries(exao_acq PUBLIC "-framework IOKit" "-framework CoreFoundation")
endif()
if(NOT EMSCRIPTEN)
    find_package(Threads REQUIRED)
    target_link_libraries(exao_acq PUBLIC Threads::Threads)
endif()
if(TARGET exao_hidapi)
    target_link_libraries(exao_acq PRIVATE exao_hidapi)
endif()
# The images of firmware/prebuilt/, turned into a generated source file.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFirmware.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedFirmware.cmake)
    exao_embed_firmware(exao_acq)
endif()

# ── Application: Dear ImGui + ImPlot on GLFW/OpenGL (WebGL 2 in the browser).
if(EXAO_BUILD_APP)
    set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)
    set(IMPLOT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/implot)
    if(NOT EXISTS ${IMGUI_DIR}/imgui.h OR NOT EXISTS ${IMPLOT_DIR}/implot.h)
        message(FATAL_ERROR "Dear ImGui / ImPlot missing: run ./setup_deps.sh first "
                            "(or configure with -DEXAO_BUILD_APP=OFF).")
    endif()
    add_library(exao_imgui STATIC
        ${IMGUI_DIR}/imgui.cpp
        ${IMGUI_DIR}/imgui_draw.cpp
        ${IMGUI_DIR}/imgui_tables.cpp
        ${IMGUI_DIR}/imgui_widgets.cpp
        ${IMGUI_DIR}/misc/cpp/imgui_stdlib.cpp
        ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp
        ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
        ${IMPLOT_DIR}/implot.cpp
        ${IMPLOT_DIR}/implot_items.cpp
    )
    target_include_directories(exao_imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends
                                                 ${IMGUI_DIR}/misc/cpp ${IMPLOT_DIR})
    if(NOT EMSCRIPTEN)   # Emscripten has its own GLFW, chosen at link time
        if(EXAO_BUNDLED_GLFW)
            set(GLFW_SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/glfw)
            if(NOT EXISTS ${GLFW_SOURCE}/CMakeLists.txt)
                message(FATAL_ERROR "GLFW missing: run ./setup_deps.sh first (or configure with "
                                    "-DEXAO_BUNDLED_GLFW=OFF to use the one of the system).")
            endif()
            set(BUILD_SHARED_LIBS OFF)
            set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
            set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
            set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
            set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
            add_subdirectory(${GLFW_SOURCE} ${CMAKE_CURRENT_BINARY_DIR}/glfw EXCLUDE_FROM_ALL)
        else()
            find_package(glfw3 3.3 REQUIRED)
        endif()
        target_link_libraries(exao_imgui PUBLIC glfw)
        if(EXAO_GLES)
            target_compile_definitions(exao_imgui PUBLIC IMGUI_IMPL_OPENGL_ES3 EXAO_GL_ES)
            find_library(EXAO_GLES_LIB NAMES GLESv2 REQUIRED)
            target_link_libraries(exao_imgui PUBLIC ${EXAO_GLES_LIB})
        else()
            find_package(OpenGL REQUIRED)
            target_link_libraries(exao_imgui PUBLIC OpenGL::GL)
        endif()
        if(APPLE)
            target_compile_definitions(exao_imgui PUBLIC GL_SILENCE_DEPRECATION)
        endif()
    endif()

    add_executable(librexao
        src/ui/main.cpp
        src/ui/App.cpp
        src/ui/DialogBoard.cpp
        src/ui/PanelAcquisition.cpp
        src/ui/PanelData.cpp
        src/ui/PanelFit.cpp
        src/ui/PanelFourier.cpp
        src/ui/PanelGraph.cpp
        src/ui/PanelStats.cpp
        src/ui/FileDialog.cpp
        src/ui/FontData.cpp
    )
    target_link_libraries(librexao PRIVATE exao_acq exao_imgui)
    target_compile_options(librexao PRIVATE ${EXAO_WARNINGS})
    target_compile_definitions(librexao PRIVATE EXAO_VERSION="${PROJECT_VERSION}")
    if(EMSCRIPTEN)
        set_target_properties(librexao PROPERTIES SUFFIX ".html")
        target_link_options(librexao PRIVATE
            -sUSE_GLFW=3 -sMAX_WEBGL_VERSION=2 -sMIN_WEBGL_VERSION=2
            -sALLOW_MEMORY_GROWTH=1 -sASYNCIFY=0
            -sEXPORTED_RUNTIME_METHODS=ccall,FS
            # library helpers called from the EM_JS blocks (serial port, file picker)
            "-sDEFAULT_LIBRARY_FUNCS_TO_INCLUDE=$stringToNewUTF8,$UTF8ToString"
            -sEXPORTED_FUNCTIONS=_main,_malloc,_free
            --shell-file ${CMAKE_CURRENT_SOURCE_DIR}/web/shell.html)
    elseif(WIN32)
        set_target_properties(librexao PROPERTIES WIN32_EXECUTABLE ON)
        if(MSVC)   # main() rather than WinMain(), without a console window
            target_link_options(librexao PRIVATE /ENTRY:mainCRTStartup)
        elseif(MINGW)   # no DLL of the compiler to ship
            target_link_options(librexao PRIVATE -static)
        endif()
    endif()
endif()

# ── Tests ───────────────────────────────────────────────────────────────────
if(EXAO_BUILD_TESTS AND NOT EMSCRIPTEN)
    enable_testing()
    foreach(t expr analysis document fit fileio lineparser
              transport flash_avr flash_esp32 godirect firmware)
        add_executable(test_${t} tests/test_${t}.cpp)
        target_include_directories(test_${t} PRIVATE tests)
        target_link_libraries(test_${t} PRIVATE exao_acq)
        add_test(NAME ${t} COMMAND test_${t})
    endforeach()
endif()
