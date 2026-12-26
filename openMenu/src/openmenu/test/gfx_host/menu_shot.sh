#!/bin/sh
# Builds and runs menu_shot.c: menu_shot.sh <dc_boot.bin> <folder for the pictures>, from openMenu/src
OUT=$(mktemp -d)
python3 openmenu/test/gfx_host/menu_extract.py openmenu/src/ui_bios.c openmenu/src/ui_settings.c > "$OUT/menu_extract.inc" || exit 1
gcc -O2 -w -Werror=implicit-function-declaration -DBIOS_FONT_ROM=host_font -DGFX_REGION_BYTE=host_region -include openmenu/test/gfx_host/host_font.h -I"$OUT" -o "$OUT/menu_shot" \
    openmenu/test/gfx_host/menu_shot.c openmenu/src/gfx.c openmenu/src/ui_radio.c openmenu/src/ui_buttons.c openmenu/src/ui_popup.c openmenu/src/radio_vis.c openmenu/src/visuals.c \
    openmenu/src/bg_palette.c openmenu/src/netprefs.c openmenu/src/backend/serial_speed.c openmenu/src/backend/radio_list.c bios_engine/src/[a-z]*.c bios_rom/src/[a-z]*.c \
    -Iopenmenu/test/gfx_host/kos -I../external/uthash/include -I../external/crayon_savefile/include -Ibios_engine/include -Ibios_rom/include \
    -Iopenmenu_shared/include -Iopenmenu_settings/include -Iopenmenu/src -Iopenmenu/src/backend -lm && "$OUT/menu_shot" "$@"
