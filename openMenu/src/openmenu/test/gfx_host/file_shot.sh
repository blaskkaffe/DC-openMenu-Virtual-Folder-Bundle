#!/bin/sh
# Builds and runs file_shot.c: file_shot.sh <dc_boot.bin> <folder for the pictures>, from openMenu/src
OUT=$(mktemp -d)
sed -n '/^static bfs_card demo_cards/,/^demo_row/p' bios_engine/tools/bios_preview.c | sed '$d' | sed '$d' > "$OUT/demo_cards.inc"
gcc -O2 -w -DHOST_HAS_SD -DUSD_HOST_TEST -DSDS_HOST_TEST -DSDS_ROOT='"/tmp/file_shot_sd"' -Werror=implicit-function-declaration -DBIOS_FONT_ROM=host_font -DGFX_REGION_BYTE=host_region -include openmenu/test/gfx_host/host_font.h -I"$OUT" -o "$OUT/file_shot" \
    openmenu/test/gfx_host/file_shot.c openmenu/src/gfx.c openmenu/src/ui_filewin.c openmenu/src/ui_sdcard.c openmenu/src/sd_saves.c openmenu/src/ui_radio.c openmenu/src/ui_buttons.c openmenu/src/ui_popup.c openmenu/src/radio_vis.c openmenu/src/visuals.c \
    openmenu/src/bg_palette.c openmenu/src/netprefs.c openmenu/src/backend/radio_list.c bios_engine/src/[a-z]*.c bios_rom/src/[a-z]*.c \
    -Iopenmenu/test/gfx_host/kos -I../external/uthash/include -I../external/crayon_savefile/include -Ibios_engine/include -Ibios_rom/include \
    -Iopenmenu_shared/include -Iopenmenu_settings/include -Iopenmenu/src -Iopenmenu/src/backend -lm && "$OUT/file_shot" "$@"
