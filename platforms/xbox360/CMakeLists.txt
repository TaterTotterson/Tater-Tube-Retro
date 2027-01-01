cmake_minimum_required(VERSION 3.25)
project(tater_tube_retro_xbox360 C)

if(NOT XSDK)
    message(FATAL_ERROR "Configure with xsdk's cmake/xsdk.cmake or run scripts/build-xbox360.sh.")
endif()

find_path(STB_INCLUDE_DIR stb_image.h REQUIRED)
set(XVID_ROOT "" CACHE PATH "Xvid source checkout")
if(NOT EXISTS "${XVID_ROOT}/build/generic/sources.inc")
    message(FATAL_ERROR "Set XVID_ROOT or run scripts/build-xbox360.sh.")
endif()
file(READ "${XVID_ROOT}/build/generic/sources.inc" XVID_SOURCE_LIST)
string(FIND "${XVID_SOURCE_LIST}" "SRC_GENERIC =" XVID_BEGIN)
string(FIND "${XVID_SOURCE_LIST}" "SRC_IA32 =" XVID_END)
if(XVID_BEGIN LESS 0 OR XVID_END LESS 0 OR XVID_END LESS XVID_BEGIN)
    message(FATAL_ERROR "Could not locate Xvid generic source list.")
endif()
math(EXPR XVID_LENGTH "${XVID_END} - ${XVID_BEGIN}")
string(SUBSTRING "${XVID_SOURCE_LIST}" ${XVID_BEGIN} ${XVID_LENGTH} XVID_GENERIC_LIST)
string(REGEX MATCHALL "[A-Za-z0-9_/]+\\.c" XVID_GENERIC_PATHS "${XVID_GENERIC_LIST}")
set(XVID_GENERIC_SOURCES "")
foreach(path IN LISTS XVID_GENERIC_PATHS)
    list(APPEND XVID_GENERIC_SOURCES "${XVID_ROOT}/src/${path}")
endforeach()
if(NOT XVID_GENERIC_SOURCES)
    message(FATAL_ERROR "Could not read Xvid generic source list.")
endif()
add_library(xvidcore STATIC ${XVID_GENERIC_SOURCES})
set_target_properties(xvidcore PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_include_directories(xvidcore PUBLIC "${XVID_ROOT}/src")
target_compile_definitions(xvidcore PRIVATE ARCH_IS_GENERIC ARCH_IS_32BIT ARCH_IS_BIG_ENDIAN)
target_compile_options(xvidcore PRIVATE -O3)
set(BEARSSL_ROOT "" CACHE PATH "BearSSL source checkout")
if(NOT EXISTS "${BEARSSL_ROOT}/src/hash/sha2small.c")
    message(FATAL_ERROR "Set BEARSSL_ROOT or run scripts/build-xbox360.sh.")
endif()

file(GLOB_RECURSE BEARSSL_SOURCES "${BEARSSL_ROOT}/src/*.c")
add_library(transfer_hash STATIC ${BEARSSL_SOURCES})
target_include_directories(transfer_hash SYSTEM PUBLIC "${BEARSSL_ROOT}/inc" PRIVATE "${BEARSSL_ROOT}/src")
target_compile_definitions(transfer_hash PRIVATE BR_SSE2=0 BR_RDRAND=0 BR_USE_WIN32_RAND=0
    BR_USE_WIN32_TIME=0 BR_USE_UNIX_TIME=1)

get_filename_component(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
file(STRINGS "${REPO_ROOT}/CMakeLists.txt" APP_VERSION_LINE
    REGEX "^project\\(TaterTube VERSION [0-9]+\\.[0-9]+\\.[0-9]+" LIMIT_COUNT 1)
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" XBOX360_VERSION "${APP_VERSION_LINE}")
if(NOT XBOX360_VERSION)
    message(FATAL_ERROR "Could not read the Retro version from the main CMake project.")
endif()
set(UI_PYTHON "python3" CACHE STRING "Host Python interpreter with Pillow")
set(UI_ASSETS "${CMAKE_CURRENT_BINARY_DIR}/ui_assets.h")
set(UI_ICONS "${CMAKE_CURRENT_BINARY_DIR}/icons.h")
set(MENU_SOUNDS "${CMAKE_CURRENT_BINARY_DIR}/menu_sounds.h")
set(UI_ART "${REPO_ROOT}/assets/images/sections/picks-sky.png")
foreach(section tube air public tape games pc local)
    list(APPEND UI_ART
        "${REPO_ROOT}/assets/images/sections/${section}.png"
        "${REPO_ROOT}/assets/images/sections/${section}-sky.png")
endforeach()
add_custom_command(OUTPUT "${UI_ASSETS}"
    COMMAND "${UI_PYTHON}" "${REPO_ROOT}/scripts/xbox360-ui-assets.py" "${UI_ASSETS}"
    DEPENDS "${REPO_ROOT}/scripts/xbox360-ui-assets.py"
        "${REPO_ROOT}/assets/fonts/VCR_OSD_MONO_1.001.ttf"
        "${REPO_ROOT}/assets/images/startup/sunset-arcade-tv.png" ${UI_ART}
    VERBATIM)
add_custom_command(OUTPUT "${UI_ICONS}"
    COMMAND python3 "${REPO_ROOT}/scripts/xbox-icons.py" "${UI_ICONS}"
    DEPENDS "${REPO_ROOT}/scripts/xbox-icons.py" "${REPO_ROOT}/views/Components/SectionIcons.js"
    WORKING_DIRECTORY "${REPO_ROOT}"
    VERBATIM)
file(GLOB MENU_WAVS "${REPO_ROOT}/assets/audio/menu/*/*.wav")
add_custom_command(OUTPUT "${MENU_SOUNDS}"
    COMMAND "${UI_PYTHON}" "${REPO_ROOT}/scripts/xbox360-menu-sounds.py"
        "${REPO_ROOT}/assets/audio/menu" "${MENU_SOUNDS}"
    DEPENDS "${REPO_ROOT}/scripts/xbox360-menu-sounds.py" ${MENU_WAVS}
    VERBATIM)

add_executable(default main.c ota.c ui.c client.c god.c god_launch.c xna_launch.c arcade_install.c paused_cache.c managed_space.c activity_probe_load.c app_presence.c content_library.c guide_library.c emulators.c salvia.c avi.c playback.c blit.c image.c
    options.c ftp.c ftp_files.c menu_sound.c file_ops.c "${MENU_SOUNDS}"
    ../xbox/http.c ../xbox/catalog.c ../xbox/offline.c ../xbox/voice.c "${UI_ASSETS}" "${UI_ICONS}")
set_target_properties(default PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_options(default PRIVATE -Wall -Wextra -Werror)
target_compile_definitions(default PRIVATE TATER_MEDIA_ONLY TATER_XBOX360_ROM)
option(XBOX360_DISABLE_APP_PRESENCE "Disable app presence for Guide isolation" OFF)
if(XBOX360_DISABLE_APP_PRESENCE)
    target_compile_definitions(default PRIVATE XBOX360_DISABLE_APP_PRESENCE)
endif()
target_compile_definitions(default PRIVATE XBOX360_VERSION="${XBOX360_VERSION}")
target_include_directories(default PRIVATE ../xbox "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(default SYSTEM PRIVATE "${STB_INCLUDE_DIR}")
target_link_libraries(default PRIVATE transfer_hash xvidcore)
xsdk_add_shaders(default video.vert video.frag)
xsdk_add_xex(default TITLE_ID 0x54545236 NAME "Tater Tube Retro")

option(XBOX360_XSDK_GUIDE_COMPOSITOR "Composite XAM Guide into Retro's 720p front buffer" ON)
if(XBOX360_XSDK_GUIDE_COMPOSITOR)
    target_compile_definitions(default PRIVATE XBOX360_XSDK_GUIDE_COMPOSITOR)
endif()

add_library(retro_presence4 OBJECT activity_probe.c guide_hook.c)
set_target_properties(retro_presence4 PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_options(retro_presence4 PRIVATE -Wall -Wextra -Werror)
target_compile_definitions(retro_presence4 PRIVATE TATER_RETRO_VERSION="${XBOX360_VERSION}")
option(XBOX360_TRACE_TITLE_DISPLAY "Log display state across title transitions" OFF)
if(XBOX360_TRACE_TITLE_DISPLAY)
    target_compile_definitions(retro_presence4 PRIVATE XBOX360_TRACE_TITLE_DISPLAY)
endif()
xsdk_add_plugin(retro_presence4 BASE 0x91480000)

option(XBOX360_GUIDE_480P_TEST "Build the isolated 864x480 Guide test title" OFF)
if(XBOX360_GUIDE_480P_TEST)
    add_executable(guide_480 tests/guide_480.c)
    set_target_properties(guide_480 PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
    target_compile_options(guide_480 PRIVATE -Wall -Wextra -Werror)
    xsdk_add_xex(guide_480 TITLE_ID 0x54544734 NAME "Guide 480 Test")
endif()

option(XBOX360_GUIDE_COMPOSITOR_TEST "Build the isolated 720p Guide compositor test title" OFF)
if(XBOX360_GUIDE_COMPOSITOR_TEST)
    if(NOT XBOX360_XSDK_GUIDE_COMPOSITOR)
        message(FATAL_ERROR "The Guide compositor test requires XBOX360_XSDK_GUIDE_COMPOSITOR")
    endif()
    add_executable(guide_composite tests/guide_composite.c)
    set_target_properties(guide_composite PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
    target_compile_options(guide_composite PRIVATE -Wall -Wextra -Werror)
    xsdk_add_shaders(guide_composite video.vert video.frag)
    xsdk_add_xex(guide_composite TITLE_ID 0x54544743 NAME "Guide Composite Test")
endif()

add_executable(retro_update update.c)
set_target_properties(retro_update PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED ON)
target_compile_options(retro_update PRIVATE -Wall -Wextra -Werror)
xsdk_add_xex(retro_update TITLE_ID 0x54545236 NAME "Tater Tube Retro Updater")
