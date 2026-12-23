# Portable engine pieces (no KOS dependency): built for the Dreamcast and for the host tests.
add_library(bios_engine STATIC src/nj_model.c src/bios_models.c src/case_models/dc_model_cd_case_white.c src/case_models/dc_model_cd_case_darkgray.c src/case_models/dc_model_dreamcast_pal_case_blue.c src/bios_vm.c src/dcbg.c src/bios_scene.c src/bios_menu.c src/bios_page.c src/bios_list.c src/bios_datetime.c src/bios_files.c src/bios_case.c src/bios_text.c src/bios_surface.c src/bios_filescr.c src/bios_audio.c src/bios_cdplayer.c src/bios_prewarm.c src/tex_decode.c src/pad_kind.c src/sd_icon.c)
target_include_directories(bios_engine PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(bios_engine PUBLIC bios_rom)
if (CMAKE_CROSSCOMPILING)
    # KOS compiles with -fno-builtin: sqrtf, fabsf and small memcpy are library calls then instead of one or a few instructions.
    # (Not -ffast-math: with it GCC 13 made code that traps, see NEWMENU.md "Frame time".)
    target_compile_options(bios_engine PRIVATE -fbuiltin -fno-math-errno)
endif ()
if (NOT CMAKE_CROSSCOMPILING)
    target_link_libraries(bios_engine PUBLIC m)
endif ()

if (BUILD_PC)
    add_executable(bios_engine_test test/bios_engine_test.c)
    target_link_libraries(bios_engine_test PRIVATE bios_engine)
    add_test(NAME bios_engine COMMAND bios_engine_test)
endif ()
