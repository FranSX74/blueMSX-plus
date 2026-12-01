# blueMSX+ for Linux (and other POSIX systems).
#
#   cmake -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build -j
#   ./build/bin/qbluemsx   (or bluemsx-imgui, bluemsx-sdl)
#
# Layout:
#   bluemsx-core      the emulator (Src/* except the Windows UI); its file list
#                     is read from the Visual Studio project, so both builds
#                     stay in step.
#   bluemsx-platform  arch* implementation on SDL3 + POSIX (Src/Platform).
#   frontends         qbluemsx (QblueMSX, Qt6), bluemsx-imgui (blueMSX-ImGui),
#                     bluemsx-sdl (minimal).
#
# Windows keeps building with Make/msvc20xx/blueMSX.sln.

cmake_minimum_required(VERSION 3.21)
if(POLICY CMP0205)
    cmake_policy(SET CMP0205 NEW) # COPY_ON_ERROR copies whole data directories
endif()
project(bluemsx-plus VERSION 3.1.1 LANGUAGES C CXX)

include(GNUInstallDirs)

option(BLUEMSX_FRONTEND_IMGUI "Build the Dear ImGui frontend (bluemsx-imgui)" ON)
option(BLUEMSX_FRONTEND_SDL "Build the minimal SDL3 frontend (bluemsx-sdl)" ON)
option(BLUEMSX_FRONTEND_QT "Build the Qt6 frontend (qbluemsx)" ON)
option(BLUEMSX_SANITIZE "Build with AddressSanitizer and UBSan" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

find_package(SDL3 REQUIRED CONFIG)

if(MSVC)
    # Sources and translations are UTF-8; the CRT's "secure" nags and the
    # min/max macros of windows.h are not wanted anywhere.
    add_compile_options(/utf-8 /MP)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS)
    # Force-include a header: GCC/Clang -include, MSVC /FI.
    set(BMX_FORCE_INCLUDE /FI)
    set(BMX_WARN)
else()
    set(BMX_FORCE_INCLUDE -include)
    set(BMX_WARN -Wall -Wno-unused-parameter)
endif()

set(BMX ${CMAKE_SOURCE_DIR}/blueMSX)
set(BMX_DATADIR ${CMAKE_INSTALL_FULL_DATADIR}/bluemsx)

if(BLUEMSX_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

# ---- Core sources, from the Visual Studio project ----------------------------

set(BMX_VCXPROJ ${BMX}/Make/msvc2026/blueMSX.vcxproj)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${BMX_VCXPROJ})
file(STRINGS ${BMX_VCXPROJ} _lines REGEX "<ClCompile Include=")

set(BMX_CORE_SOURCES)
foreach(_line IN LISTS _lines)
    string(REGEX REPLACE ".*Include=\"([^\"]+)\".*" "\\1" _src "${_line}")
    string(REPLACE "\\" "/" _src "${_src}")
    string(REGEX REPLACE "^\\.\\./\\.\\./" "" _src "${_src}")
    # The Windows user interface, its skin engine and Windows-only devices.
    # Agent Control (Src/Control) is driven only from Win32 and talks over
    # Win32 pipes; the ImGui copy in ThirdParty is the Win32 build's (with
    # its DX11/Win32 backends): the Linux frontends bring their own.
    # On Windows the Game Reader (msxgr.cpp) and minizip's Win32 file I/O stay.
    if(_src MATCHES "^Src/(Win32|Theme|ThirdParty)/" OR
       (NOT WIN32 AND _src MATCHES "(msxgr\\.cpp|iowin32\\.c)$"))
        if(_src MATCHES "^Src/Theme/")
            list(APPEND BMX_THEME_SOURCES ${BMX}/${_src})
        endif()
        continue()
    endif()
    if(NOT EXISTS ${BMX}/${_src})
        # Windows file names are case-insensitive; find the real spelling.
        get_filename_component(_dir ${_src} DIRECTORY)
        get_filename_component(_name ${_src} NAME)
        string(TOLOWER "${_name}" _lname)
        file(GLOB _cands RELATIVE ${BMX}/${_dir} ${BMX}/${_dir}/*)
        set(_found "")
        foreach(_c IN LISTS _cands)
            string(TOLOWER "${_c}" _lc)
            if(_lc STREQUAL _lname)
                set(_found ${_dir}/${_c})
            endif()
        endforeach()
        if(NOT _found)
            message(WARNING "Listed in the VS project but missing: ${_src}")
            continue()
        endif()
        set(_src ${_found})
    endif()
    list(APPEND BMX_CORE_SOURCES ${BMX}/${_src})
endforeach()
# Our own, not in the VS project: MIDI capture and live MIDI of the sound chips.
list(APPEND BMX_CORE_SOURCES ${BMX}/Src/SoundChips/MidiRecorder.cpp
    ${BMX}/Src/SoundChips/MidiTempo.cc
    ${BMX}/Src/SoundChips/MidiConvert/MidiConvert.cc)
# And UnapiNet, openMSX's MSX-UNAPI TCP/IP bridge, as a special cartridge. Its
# openMSX sources are kept unchanged: compat/ stands in for the openMSX
# headers they include, for them alone, and they are C++23 (<expected>).
set(BMX_UNAPINET ${BMX}/Src/IoDevice/UnapiNet)
list(APPEND BMX_CORE_SOURCES ${BMX_UNAPINET}/UnapiNet.cc ${BMX_UNAPINET}/romMapperUnapiNet.cpp)
if(MSVC)
    set(_unapinet_opts /std:c++latest)
    set(_unapinet_defs NOMINMAX)
else()
    set(_unapinet_opts -std=c++23)
    set(_unapinet_defs)
endif()
set_source_files_properties(${BMX_UNAPINET}/UnapiNet.cc ${BMX_UNAPINET}/romMapperUnapiNet.cpp
    PROPERTIES INCLUDE_DIRECTORIES ${BMX_UNAPINET}/compat COMPILE_OPTIONS "${_unapinet_opts}"
    COMPILE_DEFINITIONS "${_unapinet_defs}")
list(REMOVE_DUPLICATES BMX_CORE_SOURCES)
list(LENGTH BMX_CORE_SOURCES _n)
message(STATUS "blueMSX+ core: ${_n} source files")

set(BMX_CORE_INCLUDES)
foreach(_d Arch Bios Board BuildInfo Common Control Debugger Emulator Input IoDevice Language
           Media Memory Resources SoundChips SoundChips/Emu2413 SoundChips/Emu8950
           SoundChips/NukedOPLL SoundChips/OpenMsxY8950Latest Theme TinyXML Unzip Utils
           VideoChips VideoRender Z80 IoDevice/UnapiNet)
    list(APPEND BMX_CORE_INCLUDES ${BMX}/Src/${_d})
endforeach()

set(BMX_COMMON_DEFS LSB_FIRST NO_ASM)
set(BMX_COMPAT_HEADER ${BMX}/Src/Platform/PlatformCompat.h)

add_library(bluemsx-core STATIC ${BMX_CORE_SOURCES})
target_include_directories(bluemsx-core PUBLIC ${BMX_CORE_INCLUDES})
target_compile_definitions(bluemsx-core PUBLIC ${BMX_COMMON_DEFS})
target_compile_options(bluemsx-core PUBLIC "SHELL:${BMX_FORCE_INCLUDE} ${BMX_COMPAT_HEADER}")
# Legacy code: quiet, and GCC 14+ needs -fpermissive for its function pointer
# casts in C.
target_compile_options(bluemsx-core PRIVATE $<IF:$<BOOL:${MSVC}>,/w,-w>
    $<$<COMPILE_LANG_AND_ID:C,GNU>:-fpermissive>
    $<$<COMPILE_LANG_AND_ID:C,Clang>:-Wno-incompatible-pointer-types -Wno-int-conversion -Wno-implicit-function-declaration>
    $<$<COMPILE_LANG_AND_ID:CXX,Clang,AppleClang>:-Wno-c++11-narrowing>
    $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-fpermissive>
    $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/permissive>)
if(WIN32)
    target_link_libraries(bluemsx-core PUBLIC ws2_32 iphlpapi winmm)
else()
    target_link_libraries(bluemsx-core PUBLIC m)
endif()

# The skin engine, for the frontends that draw the classic blueMSX window (the
# bitmap and text primitives it calls are theirs to implement).
list(REMOVE_DUPLICATES BMX_THEME_SOURCES)
add_library(bluemsx-theme STATIC ${BMX_THEME_SOURCES} ${BMX}/Src/Frontend/Common/ThemeClassic.c)
target_include_directories(bluemsx-theme PUBLIC ${BMX}/Src/Frontend/Common ${BMX}/Src/Platform ${BMX}/Src/Platform/compat)
target_link_libraries(bluemsx-theme PUBLIC bluemsx-core)
target_compile_options(bluemsx-theme PRIVATE $<IF:$<BOOL:${MSVC}>,/w,-w>
    $<$<COMPILE_LANG_AND_ID:C,GNU>:-fpermissive>
    $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-fpermissive>
    $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/permissive>)

# ---- Platform layer ----------------------------------------------------------

add_library(bluemsx-platform OBJECT
    ${BMX}/Src/Platform/Platform.c
    ${BMX}/Src/Platform/PlatformInput.c
    ${BMX}/Src/Platform/PlatformCharMap.c
    ${BMX}/Src/Platform/PlatformMidi.c
    ${BMX}/Src/Platform/PlatformPaths.c
    ${BMX}/Src/Platform/PlatformPrinter.c
    ${BMX}/Src/Platform/PlatformEth.c
    ${BMX}/Src/Platform/PlatformUart.c
    ${BMX}/Src/Platform/PlatformVideoIn.c
    ${BMX}/Src/Platform/PlatformTrainer.c
    ${BMX}/Src/Platform/PlatformKeymap.c
    ${BMX}/Src/Platform/PlatformRecorder.cpp
    ${BMX}/Src/Platform/PlatformShortcuts.c
    ${BMX}/Src/Platform/PlatformSound.c
    ${BMX}/Src/Platform/PlatformStubs.c
    ${BMX}/Src/Platform/PlatformControl.c
    ${BMX}/Src/Platform/PlatformScreenShot.c
    ${BMX}/Src/Platform/PlatformSystem.c
    ${BMX}/Src/Platform/PlatformUi.c)
if(WIN32)
    # Network (Npcap) and serial (COM ports, a named pipe) have Windows twins;
    # video-in is POSIX for now. Agent Control's socket, peer and instance file
    # are the Win32 build's own, so the instance file is where its bluemsx-mcp
    # looks.
    get_target_property(_platform_sources bluemsx-platform SOURCES)
    list(REMOVE_ITEM _platform_sources
        ${BMX}/Src/Platform/PlatformEth.c ${BMX}/Src/Platform/PlatformMidi.c
        ${BMX}/Src/Platform/PlatformUart.c ${BMX}/Src/Platform/PlatformVideoIn.c)
    list(APPEND _platform_sources ${BMX}/Src/Platform/PlatformWinStubs.c
        ${BMX}/Src/Platform/PlatformEthWin.c ${BMX}/Src/Platform/PlatformUartWin.c
        ${BMX}/Src/Platform/PlatformMidiWin.c
        ${BMX}/Src/Win32/Win32ControlSocket.c ${BMX}/Src/Win32/Win32ControlPeer.c
        ${BMX}/Src/Win32/Win32ControlInstance.c)
    set_target_properties(bluemsx-platform PROPERTIES SOURCES "${_platform_sources}")
    # <strings.h> and plain mutexes for the shared code.
    target_include_directories(bluemsx-platform PUBLIC ${BMX}/Src/Platform/compat/win)
    target_link_libraries(bluemsx-platform PUBLIC shell32 ole32)
endif()
# posix_openpt and friends; PlatformCompat.h is included before the file's own defines.
set_source_files_properties(${BMX}/Src/Platform/PlatformUart.c PROPERTIES COMPILE_DEFINITIONS _GNU_SOURCE)
target_include_directories(bluemsx-platform PUBLIC ${BMX}/Src/Platform)
target_compile_definitions(bluemsx-platform PRIVATE BLUEMSX_INSTALL_DATADIR="${BMX_DATADIR}")
target_compile_options(bluemsx-platform PRIVATE ${BMX_WARN} $<$<NOT:$<BOOL:${MSVC}>>:-Wno-missing-braces>)
target_link_libraries(bluemsx-platform PUBLIC bluemsx-core SDL3::SDL3 Threads::Threads)
find_package(Threads REQUIRED)

# Video recording (File > Record video) with the FFmpeg libraries; without
# them the build simply has no recording.
option(BLUEMSX_FFMPEG "Record video with the FFmpeg libraries" ON)
if(BLUEMSX_FFMPEG)
    find_package(PkgConfig)
    if(PkgConfig_FOUND)
        pkg_check_modules(FFMPEG IMPORTED_TARGET libavcodec libavformat libavutil libswscale libswresample)
    endif()
endif()
if(FFMPEG_FOUND)
    message(STATUS "Video recording: FFmpeg ${FFMPEG_libavcodec_VERSION}")
    target_compile_definitions(bluemsx-platform PRIVATE BLUEMSX_HAVE_FFMPEG)
    target_link_libraries(bluemsx-platform PUBLIC PkgConfig::FFMPEG)
else()
    message(STATUS "Video recording: off (FFmpeg libraries not found)")
endif()

# MIDI in/out through the ALSA sequencer (Linux; FreeBSD has alsa-lib too).
option(BLUEMSX_ALSA "MIDI with the ALSA sequencer" ON)
if(BLUEMSX_ALSA)
    find_package(PkgConfig)
    if(PkgConfig_FOUND)
        pkg_check_modules(ALSA IMPORTED_TARGET alsa)
    endif()
endif()
if(ALSA_FOUND)
    message(STATUS "MIDI: ALSA ${ALSA_VERSION}")
    target_compile_definitions(bluemsx-platform PRIVATE BLUEMSX_HAVE_ALSA)
    target_link_libraries(bluemsx-platform PUBLIC PkgConfig::ALSA)
else()
    message(STATUS "MIDI: off (ALSA not found)")
endif()

# User-mode networking for the emulated network cards with libslirp; without
# it only TAP interfaces are offered.
option(BLUEMSX_SLIRP "User-mode networking with libslirp" ON)
if(BLUEMSX_SLIRP)
    find_package(PkgConfig)
    if(PkgConfig_FOUND)
        pkg_check_modules(SLIRP IMPORTED_TARGET slirp)
    endif()
endif()
# Windows has no pkg-config: look for vcpkg's libslirp (vcpkg install
# libslirp:x64-windows; put vcpkg's installed/x64-windows in CMAKE_PREFIX_PATH).
if(BLUEMSX_SLIRP AND WIN32 AND NOT SLIRP_FOUND)
    find_path(SLIRP_INCLUDE_DIR slirp/libslirp.h)
    find_library(SLIRP_LIBRARY NAMES slirp libslirp)
    if(SLIRP_INCLUDE_DIR AND SLIRP_LIBRARY)
        set(SLIRP_FOUND TRUE)
        file(STRINGS ${SLIRP_INCLUDE_DIR}/slirp/libslirp-version.h _slirp_version
             REGEX "define SLIRP_VERSION_STRING")
        string(REGEX REPLACE ".*\"(.*)\".*" "\\1" SLIRP_VERSION "${_slirp_version}")
        add_library(bluemsx-slirp UNKNOWN IMPORTED)
        set_target_properties(bluemsx-slirp PROPERTIES
            IMPORTED_LOCATION ${SLIRP_LIBRARY}
            INTERFACE_INCLUDE_DIRECTORIES ${SLIRP_INCLUDE_DIR})
        # libslirp and what it loads come as DLLs (vcpkg's bin holds more):
        # next to the executables, built and installed.
        get_filename_component(_slirp_bin ${SLIRP_LIBRARY} DIRECTORY)
        set(_slirp_bin ${_slirp_bin}/../bin)
        file(GLOB SLIRP_DLLS ${_slirp_bin}/slirp*.dll ${_slirp_bin}/glib-2*.dll
             ${_slirp_bin}/intl*.dll ${_slirp_bin}/iconv*.dll ${_slirp_bin}/pcre2-8*.dll)
        file(COPY ${SLIRP_DLLS} DESTINATION ${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR})
        install(FILES ${SLIRP_DLLS} DESTINATION ${CMAKE_INSTALL_BINDIR})
    endif()
endif()
if(SLIRP_FOUND)
    message(STATUS "Network: libslirp ${SLIRP_VERSION}")
    target_compile_definitions(bluemsx-platform PRIVATE BLUEMSX_HAVE_SLIRP)
    target_sources(bluemsx-platform PRIVATE ${BMX}/Src/Platform/PlatformSlirp.c)
    if(TARGET PkgConfig::SLIRP)
        target_link_libraries(bluemsx-platform PUBLIC PkgConfig::SLIRP)
    else()
        target_link_libraries(bluemsx-platform PUBLIC bluemsx-slirp)
    endif()
else()
    message(STATUS "Network: no user-mode networking (libslirp not found)")
endif()

# A frontend executable: its own sources + the platform objects + the core.
function(bluemsx_frontend target)
    add_executable(${target} ${ARGN} $<TARGET_OBJECTS:bluemsx-platform>)
    target_link_libraries(${target} PRIVATE bluemsx-platform bluemsx-core SDL3::SDL3)
    target_compile_options(${target} PRIVATE ${BMX_WARN})
    target_include_directories(${target} PRIVATE ${BMX}/Src/Frontend/Common)
    if(WIN32)
        # A windowed program (no console behind it), with the blueMSX icon.
        set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE ON)
        target_sources(${target} PRIVATE ${BMX}/Src/Frontend/Desktop/bluemsx-win.rc)
    endif()
    install(TARGETS ${target} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endfunction()

# Toolkit-neutral pieces the full frontends share (menu contents).
set(BMX_FRONTEND_COMMON ${BMX}/Src/Frontend/Common/FrontendMenus.cpp
    ${BMX}/Src/Frontend/Common/FrontendText.cpp
    ${BMX}/Src/Frontend/Common/DebuggerCore.cpp
    ${BMX}/Src/Frontend/Common/TrainerCore.cpp
    ${BMX}/Src/Frontend/Common/TrainerText.cpp
    ${BMX}/Src/Frontend/Common/TraceLog.cpp
    ${BMX}/Src/Frontend/Common/KeyEditorLayout.cpp
    ${BMX}/Src/Frontend/Common/MachineEditor.c
    ${BMX}/Src/Frontend/Common/AgentActivity.c)

# The MCP server (bluemsx-mcp) that lets an AI agent drive a running emulator
# through Agent Control. Its reference, README.md, is compiled in.
option(BLUEMSX_MCP "Build the MCP server for Agent Control (bluemsx-mcp)" ON)
if(BLUEMSX_MCP)
    set(_mcp_readme ${BMX}/McpServer/README.md)
    set(_mcp_readme_c ${CMAKE_CURRENT_BINARY_DIR}/McpReadme.c)
    add_custom_command(OUTPUT ${_mcp_readme_c}
        COMMAND ${CMAKE_COMMAND} -DINPUT=${_mcp_readme} -DOUTPUT=${_mcp_readme_c}
                -DNAME=mcpReadmeText -DSIZE_NAME=mcpReadmeSize
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedText.cmake
        DEPENDS ${_mcp_readme} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedText.cmake
        COMMENT "Embedding the MCP server reference")
    add_executable(bluemsx-mcp
        ${BMX}/McpServer/McpInstance.c
        ${BMX}/McpServer/McpLink.c
        ${BMX}/McpServer/McpMain.c
        ${BMX}/McpServer/McpReference.c
        ${BMX}/McpServer/McpTools.c
        ${BMX}/Src/Control/ControlJson.c
        ${_mcp_readme_c})
    target_include_directories(bluemsx-mcp PRIVATE ${BMX}/McpServer ${BMX}/Src/Control
        ${BMX}/Src/Common ${BMX}/Src/Arch)
    target_compile_options(bluemsx-mcp PRIVATE "SHELL:${BMX_FORCE_INCLUDE} ${BMX_COMPAT_HEADER}" ${BMX_WARN}
        $<$<NOT:$<BOOL:${MSVC}>>:-Wno-format-truncation>)
    if(WIN32)
        # As the Visual Studio project: README.md as a resource, Winsock.
        target_sources(bluemsx-mcp PRIVATE ${BMX}/McpServer/McpServer.rc)
        target_link_libraries(bluemsx-mcp PRIVATE ws2_32 shell32)
    endif()
    install(TARGETS bluemsx-mcp RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(BLUEMSX_FRONTEND_SDL)
    bluemsx_frontend(bluemsx-sdl ${BMX}/Src/Frontend/Sdl/SdlMain.c)
endif()

if(BLUEMSX_FRONTEND_IMGUI OR BLUEMSX_FRONTEND_QT)
    # Dear ImGui (MIT) as upstream ships it in Src/ThirdParty/imgui, v1.93.0-docking,
    # built with the same settings as the Windows build (imconfig_bluemsx.h), plus
    # the SDL3 and SDL_Renderer3 backends of the same tag next to the Win32 ones.
    set(IMGUI_DIR ${BMX}/Src/ThirdParty/imgui)
    add_library(imgui STATIC
        ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp
        ${IMGUI_DIR}/imgui_widgets.cpp
        ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp ${IMGUI_DIR}/backends/imgui_impl_sdlrenderer3.cpp)
    target_include_directories(imgui PUBLIC ${IMGUI_DIR} ${IMGUI_DIR}/backends)
    target_compile_definitions(imgui PUBLIC
        "IMGUI_USER_CONFIG=\"${BMX}/Src/Win32/ImGui/imconfig_bluemsx.h\"")
    target_link_libraries(imgui PUBLIC SDL3::SDL3)


    # Hesoten's ImGui tools (Detailed Mixer...), as Windows has them, in SDL
    # windows of their own (Frontend/Common/ImGuiTools/ToolHost.cpp).
    set(BMX_WIMGUI ${BMX}/Src/Win32/ImGui)
    file(GLOB _vdpviewer_sources ${BMX}/Src/Win32/ImGui/VdpViewer/*.cpp)
    add_library(bluemsx-tools STATIC
        ${BMX}/Src/Frontend/Common/ImGuiTools/ToolHost.cpp
        ${BMX_WIMGUI}/ToolText.cpp ${BMX_WIMGUI}/ImGuiTheme.cpp
        ${BMX}/Src/Frontend/Common/ImGuiTools/DeckPlatform.cpp
        ${BMX}/Src/Frontend/Common/ImGuiTools/LiveMidiMixer.cpp
        ${BMX_WIMGUI}/ImGuiWidgets.cpp
        ${BMX_WIMGUI}/DetailedMixer/DetailedMixer.cpp
        ${BMX_WIMGUI}/ControlDeck/ControlDeck.cpp
        ${BMX}/Src/Frontend/Common/ImGuiTools/ImGuiTextureSdl.cpp
        ${BMX_WIMGUI}/LiveFeed.cpp
        ${_vdpviewer_sources})
    target_include_directories(bluemsx-tools PUBLIC ${BMX}/Src/Frontend/Common/ImGuiTools
        PRIVATE ${BMX_WIMGUI} ${BMX_WIMGUI}/DetailedMixer ${BMX_WIMGUI}/ControlDeck ${BMX_WIMGUI}/VdpViewer ${BMX}/Src/Platform)
    if(NOT WIN32)
        # The few Win32 names the tools use (Windows has the real ones).
        target_include_directories(bluemsx-tools PRIVATE ${BMX}/Src/Frontend/Common/ImGuiTools/compat)
    endif()
    # Their textures are SDL ones on Windows too (Win32/ImGui/ImGuiTexture.h).
    target_compile_definitions(bluemsx-tools PUBLIC BLUEMSX_SDL_TOOLS)
    target_link_libraries(bluemsx-tools PUBLIC imgui PRIVATE bluemsx-core)
    target_compile_options(bluemsx-tools PRIVATE ${BMX_WARN} $<$<NOT:$<BOOL:${MSVC}>>:-Wno-deprecated-enum-float-conversion>)
endif()

if(BLUEMSX_FRONTEND_IMGUI)
    set(BMX_IMGUI ${BMX}/Src/Frontend/ImGui)
    bluemsx_frontend(bluemsx-imgui ${BMX_FRONTEND_COMMON}
        ${BMX_IMGUI}/ImGuiMain.cpp ${BMX_IMGUI}/ImGuiMenus.cpp ${BMX_IMGUI}/ImGuiDialogs.cpp
        ${BMX_IMGUI}/ImGuiFileDialog.cpp ${BMX_IMGUI}/ImGuiProperties.cpp ${BMX_IMGUI}/ImGuiShortcuts.cpp
        ${BMX_IMGUI}/ImGuiDebugger.cpp ${BMX_IMGUI}/ImGuiAgent.cpp
        ${BMX_IMGUI}/ImGuiTrainer.cpp ${BMX_IMGUI}/ImGuiTraceLog.cpp
        ${BMX_IMGUI}/ImGuiKeyEditor.cpp
        ${BMX_IMGUI}/ImGuiMachineEditor.cpp)
    target_link_libraries(bluemsx-imgui PRIVATE imgui bluemsx-tools)
endif()

if(BLUEMSX_FRONTEND_QT)
    find_package(Qt6 REQUIRED COMPONENTS Widgets OpenGLWidgets)
    set(BMX_QT ${BMX}/Src/Frontend/Qt)
    bluemsx_frontend(qbluemsx ${BMX_FRONTEND_COMMON}
        ${BMX_QT}/QtApp.h ${BMX_QT}/QtMain.cpp ${BMX_QT}/QtKeymap.cpp ${BMX_QT}/QtDialogs.cpp
        ${BMX_QT}/QtTest.cpp ${BMX_QT}/QtTheme.cpp
        ${BMX_QT}/QtProperties.cpp ${BMX_QT}/QtShortcuts.cpp ${BMX_QT}/QtScreenGL.cpp ${BMX_QT}/QtDebugger.cpp ${BMX_QT}/QtAgent.cpp
        ${BMX_QT}/QtTrainer.cpp ${BMX_QT}/QtTraceLog.cpp ${BMX_QT}/QtKeyEditor.cpp
        ${BMX_QT}/QtMachineEditor.cpp)
    set_target_properties(qbluemsx PROPERTIES AUTOMOC ON)
    # The core has a field named "slots": keep Qt keywords as Q_SLOTS, Q_EMIT...
    target_compile_definitions(qbluemsx PRIVATE QT_NO_KEYWORDS)
    target_link_libraries(qbluemsx PRIVATE bluemsx-theme bluemsx-tools Qt6::Widgets Qt6::OpenGLWidgets)
endif()

# ---- Data -------------------------------------------------------------------

# The build tree mirrors the install layout (bin/ + share/bluemsx/), so the
# executables find their data without installing.
set(BMX_DATA_DIRS Machines Databases "Keyboard Config" "Shortcut Profiles" Themes)
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/share/bluemsx)
foreach(_d IN LISTS BMX_DATA_DIRS)
    file(CREATE_LINK "${BMX}/ReleaseFiles/${_d}" "${CMAKE_BINARY_DIR}/share/bluemsx/${_d}" SYMBOLIC COPY_ON_ERROR)
    install(DIRECTORY "${BMX}/ReleaseFiles/${_d}" DESTINATION ${CMAKE_INSTALL_DATADIR}/bluemsx)
endforeach()
# Desktop menu entries and their icon (the 256 px image of bluemsx.ico).
set(BMX_DESKTOP ${BMX}/Src/Frontend/Desktop)
if(BLUEMSX_FRONTEND_QT OR BLUEMSX_FRONTEND_IMGUI)
    install(FILES ${BMX_DESKTOP}/bluemsx.png DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps)
endif()
if(BLUEMSX_FRONTEND_QT)
    install(FILES ${BMX_DESKTOP}/org.bluemsx.qbluemsx.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
endif()
if(BLUEMSX_FRONTEND_IMGUI)
    install(FILES ${BMX_DESKTOP}/org.bluemsx.imgui.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
endif()
# Artwork of the built-in Classic themes (Windows resources on Win32).
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/share/bluemsx/Classic)
foreach(_d classic classic_dark)
    file(CREATE_LINK "${BMX}/Src/Resources/${_d}" "${CMAKE_BINARY_DIR}/share/bluemsx/Classic/${_d}" SYMBOLIC COPY_ON_ERROR)
    install(DIRECTORY "${BMX}/Src/Resources/${_d}" DESTINATION ${CMAKE_INSTALL_DATADIR}/bluemsx/Classic)
endforeach()
