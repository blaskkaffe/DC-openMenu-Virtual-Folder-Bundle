# Read VERSION.TXT from repo root at build time
set(VERSION_FILE "${CMAKE_SOURCE_DIR}/VERSION.TXT")
if(EXISTS "${VERSION_FILE}")
    file(READ "${VERSION_FILE}" OPENMENU_VERSION)
    string(STRIP "${OPENMENU_VERSION}" OPENMENU_VERSION)
    message(STATUS "openMenu version: ${OPENMENU_VERSION}")
else()
    set(OPENMENU_VERSION "Unknown")
    message(WARNING "VERSION.TXT not found, using default version string")
endif()

set(OPENMENU_SOURCES
        src/main.c
        src/rom_access.c
        src/bg_palette.c
        src/clock.c
        src/clock_math.c
        src/gfx.c
        src/history.c
        src/dbglog.c
        src/favorites.c
        src/netprefs.c
        src/event_phase.c
        src/serial_log.c
        src/input.c
        src/launch.c
        src/qr.c
        src/serial_region.c
        src/serial_vmu.c
        src/sound.c
        src/ui_bios.c
        src/ui_fallback.c
        src/ui_files.c
        src/accessory.c
        src/clip.c
        src/ui_internet.c
        src/ui_list.c
        src/radio_vis.c
        src/visuals.c
        src/ui_radio.c
        src/ui_buttons.c
        src/ui_popup.c
        src/ui_filewin.c
        src/globe.c
        src/ui_settings.c
        src/video.c
        src/vmu_art.c
        src/vmu_carousel.c
        src/vmu_files.c
        src/sd_saves.c
        src/ui_sdcard.c
        src/online.c
        src/backend/aica_pair.c
        src/backend/bgm.c
        src/backend/heard.c
        src/backend/radio.c
        src/backend/radio_list.c
        src/backend/music_sd.c
        src/backend/radio_proto.c
        src/backend/gdemu_sdk.c
        src/backend/dcnow_net.c
        src/backend/netsel.c
        src/backend/serial_speed.c
        src/backend/w5500.c
        src/backend/w5500_net.c
        src/backend/net_test.c
        src/backend/dc99_chat.c
        src/backend/dc99_chat_parse.c
        src/backend/kosnet_json.c
        src/backend/osk.c
        src/backend/picolink.c
        src/backend/picolink_parse.c
        src/backend/uicons.c
        src/backend/kosnet_post.c
        src/backend/dcnet_parse.c
        src/backend/dcnow_fetch.c
        src/backend/dcnow_vmu.c
        src/backend/events_fetch.c
        src/backend/news_fetch.c
        src/backend/news_parse.c
        src/backend/lb_fetch.c
        src/backend/lb_parse.c
        src/backend/online_games.c
        src/backend/online_time_sync.c
        src/bench.c
        src/backend/serial_port.c
        src/vm2/vm2_api.c
        src/ctrl_editor.c
        src/ui_ctrl.c
        src/ui_motion.c
        src/pose_man.c
        src/vm2/dcapi.c
        src/vm2/dcapi_text.c
)

add_executable(openmenu ${OPENMENU_SOURCES})
set_source_files_properties(src/radio_vis.c PROPERTIES COMPILE_OPTIONS "-O3;-fbuiltin;-fno-math-errno")
set_source_files_properties(src/gfx.c PROPERTIES COMPILE_OPTIONS "-fbuiltin;-fno-math-errno") # as bios_engine
set_source_files_properties(src/backend/radio.c PROPERTIES COMPILE_OPTIONS "-I${CMAKE_SOURCE_DIR}/external/minimp3;-fbuiltin;-w") # the MP3 decoder is in it

set(GFX_PRESORT 1 CACHE STRING "Draw translucent polygons in submission order instead of PVR autosort")
option(OM_SD_TEST "Emulator only: /cd/SD stands for the serial SD card, what is copied to it goes to /ram" OFF)
if(OM_SD_TEST)
    target_compile_definitions(openmenu PRIVATE SDS_TEST=1 SDS_ROOT="/cd/SD" SDS_SAVES="/ram" MSD_ROOT="/cd/SD/MUSIC")
endif()
target_compile_definitions(openmenu PRIVATE GFX_PRESORT=${GFX_PRESORT})
set(GFX_VERTEX_DMA 1 CACHE STRING "Send the TA lists by DMA as the BIOS does (KOS vertex DMA mode), 0 = store queues")
target_compile_definitions(openmenu PRIVATE GFX_VERTEX_DMA=${GFX_VERTEX_DMA})
set(GFX_MAIN_AUTOSORT 1 CACHE STRING "Main menu: let the PVR sort translucent polygons per pixel, as the BIOS does (exact look of the icons)")
target_compile_definitions(openmenu PRIVATE GFX_MAIN_AUTOSORT=${GFX_MAIN_AUTOSORT})
# Switching the sort mode per frame needs KOS's internal PVR state (see gfx.c, set_tile_presort): KOS 2.1.1's
# pvr_set_presort_mode() moves the tile matrix on every call and hangs the PVR.
set(GFX_PVR_INTERNAL_DIR "$ENV{KOS_BASE}/kernel/arch/dreamcast/hardware/pvr")
if (EXISTS "${GFX_PVR_INTERNAL_DIR}/pvr_internal.h")
    target_include_directories(openmenu PRIVATE ${GFX_PVR_INTERNAL_DIR})
    target_compile_definitions(openmenu PRIVATE GFX_PVR_INTERNAL=1)
else ()
    message(WARNING "pvr_internal.h not found under KOS_BASE: the main menu keeps the default sort mode (GFX_PRESORT)")
endif ()

# Pass version string as compile definition
target_compile_definitions(openmenu PRIVATE OPENMENU_BUILD_VERSION="${OPENMENU_VERSION}")

# The commit goes into the serial boot line, so a crash dump can be matched to its openmenu.elf
if (DEFINED ENV{GITHUB_SHA})
    string(SUBSTRING "$ENV{GITHUB_SHA}" 0 7 OPENMENU_GIT_COMMIT)
else ()
    execute_process(COMMAND git rev-parse --short HEAD WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
            OUTPUT_VARIABLE OPENMENU_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif ()
if (NOT OPENMENU_GIT_COMMIT)
    set(OPENMENU_GIT_COMMIT "unknown")
endif ()
target_compile_definitions(openmenu PRIVATE OPENMENU_GIT_COMMIT="${OPENMENU_GIT_COMMIT}")

target_include_directories(openmenu
        PRIVATE
        src
)

# Every flashrom_*() call goes through rom_access.c, which holds KOS's G1 lock: a disc read by DMA must not run meanwhile.
target_link_options(openmenu PRIVATE
        "-Wl,--wrap=flashrom_info,--wrap=flashrom_read,--wrap=flashrom_write,--wrap=flashrom_delete"
        "-Wl,--wrap=flashrom_get_block,--wrap=flashrom_get_syscfg,--wrap=flashrom_get_region"
        "-Wl,--wrap=flashrom_get_ispcfg,--wrap=flashrom_get_pw_ispcfg"
        # vmu_art.c: the memory cards wait for a picture that is on its way to their screen
        "-Wl,--wrap=vmu_block_read,--wrap=vmu_draw_lcd,--wrap=vmu_beep_raw")
target_link_libraries(openmenu
        PRIVATE
        bios_engine
        bios_rom
        crayon_savefile
        ini
        openmenu_settings
        openmenu_shared
        uthash
        ppp
)

# TLS for posting to KosNet (HTTPS only): mbedTLS from kos-ports, installed by docker/Dockerfile. Without it the build still works and
# the chat page says TLS is not in this build.
find_library(OM_MBEDTLS NAMES mbedtls HINTS ENV KOS_PORTS PATH_SUFFIXES lib)
find_library(OM_MBEDX509 NAMES mbedx509 HINTS ENV KOS_PORTS PATH_SUFFIXES lib)
find_library(OM_MBEDCRYPTO NAMES mbedcrypto HINTS ENV KOS_PORTS PATH_SUFFIXES lib)
if (OM_MBEDTLS AND OM_MBEDX509 AND OM_MBEDCRYPTO)
    message(STATUS "mbedTLS found: ${OM_MBEDTLS}")
    target_compile_definitions(openmenu PRIVATE OM_HAVE_MBEDTLS=1)
    target_include_directories(openmenu SYSTEM PRIVATE $ENV{KOS_PORTS}/include)
    target_link_libraries(openmenu PRIVATE ${OM_MBEDTLS} ${OM_MBEDX509} ${OM_MBEDCRYPTO})
else ()
    message(WARNING "mbedTLS not found: KosNet posting is left out of this build")
endif ()

if (NOT DEFINED KOS_OBJCOPY)
    # Try to find the program using find_program first (more robust than env var)
    # KOS often uses prefixes, check KOS docs for the exact name (e.g., sh-elf-objcopy)
    find_program(KOS_OBJCOPY_PATH NAMES sh-elf-objcopy ${KOS_CC_PREFIX}objcopy HINTS ENV KOS_BIN_DIR ENV KOS_BASE/bin ENV KOS_BASE/toolchains/dc/sh-elf/bin)

    if (KOS_OBJCOPY_PATH)
        set(KOS_OBJCOPY ${KOS_OBJCOPY_PATH} CACHE FILEPATH "Path to KOS objcopy tool")
        message(STATUS "Found KOS objcopy: ${KOS_OBJCOPY}")
        # Fallback to environment variable if find_program fails
    elseif (DEFINED ENV{KOS_OBJCOPY})
        set(KOS_OBJCOPY $ENV{KOS_OBJCOPY} CACHE FILEPATH "Path to KOS objcopy tool from ENV{KOS_OBJCOPY}")
        message(STATUS "Using KOS objcopy from environment variable: ${KOS_OBJCOPY}")
    else ()
        message(FATAL_ERROR "KOS objcopy tool not found. Set KOS_OBJCOPY environment variable or ensure it's in PATH, or adjust find_program HINTS.")
    endif ()
endif ()

if (CMAKE_RUNTIME_OUTPUT_DIRECTORY)
    set(OPENMENU_BIN_OUTPUT ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/1ST_READ.BIN)
else ()
    set(OPENMENU_BIN_OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/1ST_READ.BIN)
endif ()

add_custom_target(openmenu_bin ALL
        COMMAND
        ${KOS_OBJCOPY}
        -R .stack
        -O binary
        $<TARGET_FILE:openmenu>
        ${OPENMENU_BIN_OUTPUT}
        DEPENDS
        openmenu
        BYPRODUCTS
        ${OPENMENU_BIN_OUTPUT}
        COMMENT "Converting openmenu.elf to 1ST_READ.BIN"
        VERBATIM
)