#!/bin/sh
# Builds and runs case_shot.c: case_shot.sh <dc_boot.bin> <folder for the pictures>, from openMenu/src
OUT=$(mktemp -d)
gcc -O2 -w -Werror=implicit-function-declaration -DBIOS_FONT_ROM=host_font -DGFX_REGION_BYTE=host_region -include openmenu/test/gfx_host/host_font.h -o "$OUT/case_shot" \
    openmenu/test/gfx_host/case_shot.c openmenu/src/gfx.c openmenu/src/ui_radio.c openmenu/src/ui_buttons.c openmenu/src/ui_popup.c openmenu/src/radio_vis.c openmenu/src/visuals.c \
    openmenu/src/bg_palette.c openmenu/src/netprefs.c openmenu/src/backend/radio_list.c bios_engine/src/[a-z]*.c bios_rom/src/[a-z]*.c \
    -Iopenmenu/test/gfx_host/kos -I../external/uthash/include -Ibios_engine/include -Ibios_rom/include -Iopenmenu_shared/include -Iopenmenu/src -Iopenmenu_settings/include -I../external/crayon_savefile/include -Iopenmenu/src/backend -lm && "$OUT/case_shot" "$@"
