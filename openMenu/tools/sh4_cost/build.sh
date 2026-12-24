#!/bin/bash
# build.sh <out folder> [extra flags]: see README.md
H=$(cd "$(dirname "$0")" && pwd); S=$H/../../src; O=${1:?out folder}; shift
F="-m4-single -ml"
B="$F -mfsrra -mfsca -fno-builtin -fomit-frame-pointer -ffunction-sections -fdata-sections -matomic-model=soft-imask -std=gnu17 -O2 -w -D_arch_dreamcast"
X="-O3 -fbuiltin -fno-math-errno $*" # as the CMake files
I="-I$S/openmenu/test/gfx_host/kos -I$S/../external/uthash/include -I$S/bios_engine/include -I$S/bios_rom/include -I$S/openmenu_shared/include -I$S/openmenu/src"
mkdir -p "$O"
for f in crt env t; do sh-elf-gcc $B $I -c "$H/$f.c" -o "$O/$f.o" || exit 1; done
for f in "$S"/bios_engine/src/*.c "$S"/bios_engine/src/case_models/*.c "$S"/bios_rom/src/*.c; do sh-elf-gcc $B $I $X -c "$f" -o "$O/$(basename "$f" .c).o" || exit 1; done
sh-elf-gcc $B $I $X -DBIOS_FONT_ROM=host_font -DGFX_REGION_BYTE=host_region -include "$S/openmenu/test/gfx_host/host_font.h" -c "$S/openmenu/src/gfx.c" -o "$O/gfx.o" || exit 1
for f in radio_vis visuals globe; do sh-elf-gcc $B $I $X -c "$S/openmenu/src/$f.c" -o "$O/$f.o" || exit 1; done
sh-elf-gcc $F -nostartfiles -static -Wl,--gc-sections -Wl,-e,start -Wl,-z,max-page-size=4096,-z,common-page-size=4096 -Wl,-Ttext=0x101000 "$O"/*.o -lm -o "$O/t" || exit 1
gcc -shared -fPIC -O2 -w -o "$O/cost.so" "$H/cost.c" -I"${QEMU_SRC:?}/include/qemu" $(pkg-config --cflags glib-2.0)
