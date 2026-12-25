#!/bin/bash
# The SD card's file system as the console has it: KallistiOS's FAT driver with docker/kos_patch/libkosfat_*.patch, on cards in files made with
# mkfs.vfat. sd_saves.c copies saves, then 3000 random files with long and short names are made, read, listed and deleted, and fsck looks at it.
#   openMenu/tools/kosfat_test/run.sh <KallistiOS 2.2.2 source, unpatched>        (needs gcc, git, python3, dosfstools)
# Without the longnames patch a folder of more than one cluster loses files. The idea and the stand-in headers are DC-PicoLink's.
set -eu
cd "$(dirname "$0")"; o=$(mktemp -d); trap 'rm -rf "$o"' EXIT; k=$o/k; mkdir "$k"; cp -r "$1/include" "$1/addons" "$k/"
for p in directory bounds longnames; do (cd "$k" && patch -s -p1) < ../../docker/kos_patch/libkosfat_$p.patch; done
mkdir -p "$o/kos" "$o/fat"; cp kos/*.h "$o/kos/"; cp "$k/include/kos/blockdev.h" "$o/kos/"; cp "$k/addons/include/fat/fs_fat.h" "$o/fat/"
python3 -I - "$k/include/kos/fs.h" "$o/kos/fs.h" <<'P'
import re, sys
s = re.sub(r'#include <(kos|arch)/[^>]*>\n', '', open(sys.argv[1]).read())
pre = '''#pragma once
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <stdint.h>
#include <time.h>
#include <limits.h>
typedef struct nmmgr_handler { char pathname[256]; int pid; uint32_t version, flags, type; struct { void *a, *b; } list_ent; } nmmgr_handler_t;
#define NMMGR_FLAGS_NEEDSFREE 1
#define NMMGR_TYPE_VFS 2
#define NMMGR_LIST_INIT {0, 0}
int nmmgr_handler_add(nmmgr_handler_t *); int nmmgr_handler_remove(nmmgr_handler_t *);
'''
open(sys.argv[2], 'w').write(pre + s)
P
gcc -g -w -fsanitize=address -I"$o" -I../../src/openmenu/src -I"$k/addons/libkosfat" -include sys/cdefs.h '-D__BEGIN_DECLS=' '-D__END_DECLS=' -D_GNU_SOURCE -Duint32=uint32_t -Duint64=uint64_t -Duint16=uint16_t -Duint8=uint8_t -DSDS_HOST_TEST -D_off64_t=off64_t '-D__depr(x)=' '-D__RESTRICT=' '-D__packed=__attribute__((packed))' kosfat_test.c "$k"/addons/libkosfat/*.c -o "$o/t"
n=0; cards=()
for c in "300M 32 8" "1100M 32 32" "60M 16 4" "300M 32 2"; do
    set -- $c; f=$o/card$n.img; truncate -s "$1" "$f"; /usr/sbin/mkfs.vfat -F "$2" -s "$3" "$f" >/dev/null; cards+=("$f"); n=$((n + 1))
done
ASAN_OPTIONS=detect_leaks=0 "$o/t" "${cards[@]}"
for f in "${cards[@]}"; do /usr/sbin/fsck.vfat -n "$f" | grep -E "nvalid|unused|wrong|duplicate" && { echo "fsck: $f"; exit 1; } done
echo "kosfat_test ok"
