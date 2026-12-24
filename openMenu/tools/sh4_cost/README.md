# What a frame costs on the SH-4

Runs the menu's scene code and `gfx.c`, compiled by the console's compiler (Ubuntu's `gcc-sh-elf`, the same GCC 13.2), under `qemu-sh4`
with a plugin that counts instructions and the misses of the Dreamcast's caches per function. No KOS needed, a BIOS dump is.

1. `apt install gcc-sh-elf libnewlib-sh-elf-dev`
2. QEMU 8.2.2 for `sh4-linux-user` with `--enable-plugins`, and `qemu-fsca.patch` (stock QEMU does not know `fsca`).
3. `QEMU_SRC=... ./build.sh <out>` then `QEMU=.../qemu-sh4 ./run.sh <out> dc_boot.bin [screens] [functions to list]`

Screens: 0 main menu, 1 changing icon, 2 game list, 3 scrolling, 4 settings, 5 card grid, 6 CD player, 7 case with new titles, 8 new pages, v0 v1 ... the visualizers (v31:1:3 with controller A and its two memory cards around the blob),
g the globe, l the screensaver with music.
`COST_FR=1` prints every frame. The milliseconds are 0.8 cycles an instruction, 24 a line fetched and 12 a line written back: good for
comparing two builds. The test's stand-ins for KOS (`env.c`) cost about what KOS does, waiting for the PVR is left out.
