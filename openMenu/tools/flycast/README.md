# The menu in Flycast

Runs the real 1ST_READ.BIN on a PC, without a console. It found what the host tests could not: the label table that was too small for the game list
and Settings together (the last two rows of the screen opened second had no text).

1. Build Flycast (github.com/flyinghead/flycast, needs its submodules; freetype is also at github.com/freetype/freetype) with `real_rom.patch`:
   `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DUSE_VULKAN=OFF -DUSE_LUA=ON && ninja -C build`
2. `make_disc.py 1ST_READ.BIN <folder>` makes `<folder>/disc.gdi`.
3. In `emu.cfg`, `[config]`: `UseReios = yes`. The disc image does not start through the real BIOS (it reads the folder and goes to its own menu, which
   looks much like ours: not found out why), so Flycast's own loader starts it. The patch puts the real ROM named by `OMX_BIOS=dc_boot.bin` in its place in
   memory: the menu takes its models and pictures from there. The ROM comes from the user and is not in the repo.
4. Without a screen: `Xvfb :77 -screen 0 640x480x24`, `LIBGL_ALWAYS_SOFTWARE=1 DISPLAY=:77`, pictures with ImageMagick's `import -window root`.
5. `flycast.lua` (next to `emu.cfg`) presses the button whose number is written to `/tmp/flycast-keys/cmd` (make the folder first): A 4, B 2, X 1024, Y 512, START 8, up 16, down 32,
   left 64, right 128.

What it does not show: the console's speed (Flycast is not cycle accurate: 60 fps here says nothing about the console), its graphics chip's limits, GDEMU (starting a game), the serial port,
W5500 and SD card.

The SD card's screens: run "Build NewOpenMenu" with `sd_test` on; that program takes the folder `SD` of the disc for the serial SD card and writes to `/ram`.

With `OMX_LCD=file` the patched Flycast also records every picture the VMUs get, 204 bytes each: the console's time (64 bit, 200 MHz), the VMU ("A1" and two bytes more), the 192 bytes of the picture.
`OMX_MIC=file` (raw 16 bit samples, 11025 Hz, played round and round) is what a microphone hears, `OMX_RUMBLE=file` gets a line for each command to a
rumble pack, `OMX_PCM=file` the sound as it is made (16 bit stereo, 44100 Hz). A key file of two numbers ("4 180") holds the button that many frames.
A file `/tmp/flycast-keys/dev` with a port (1 to 4) and one of Flycast's device numbers (and a slot, 1 or 2, for what is in the device; several lines at once) swaps the device in that port while it runs (10: nothing).
The console only sees another device after some seconds of nothing.
