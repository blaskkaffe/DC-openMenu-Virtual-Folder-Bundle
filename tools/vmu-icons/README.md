# VMU LCD art (`vmu_art`)

Animated art for the VMU LCD while the menu runs:

- **Idle / default** — a dithered, animated loop of the BIOS cloud/water
  background ("the waves").
- **A menu icon is focused** — a gently spinning, dithered render of that
  icon's BIOS 3D model, on the **main menu**, the **Settings page** and the
  **File screen** (the card the cursor rests on). Whenever nothing is focused
  (the game list, a popup, the CD player, the Internet screen) it shows the
  the base screen. The base screen (nothing focused, and at boot) is the
  **Dreamcast swirl logo** by default — the BIOS header swirl drawn flat and
  solid (a spiral turns into a tangle in 3D at 48x32), large, on the plain
  gradient, with a gentle in-plane rock. `--idle gradient` makes it the plain
  gradient alone; `--idle waves` restores the animated water. Icons render in
  the **lit** style by default — lit from the front,
  slightly from the top (clean lit face, shadowed underside) over a crisp
  silhouette with light interior crease lines — and do the subtle back-and-forth
  **wag** the BIOS icons do when selected (centred on front, equal each way),
  over a dithered **background gradient** derived from the BIOS backdrop (the
  icon stays opaque on top). `--style` offers `toon` / `fill` / `outline` /
  `outfill`; `--bg-ink 0` drops the gradient.

Updating the LCD is **display only** — it never writes VMU flash, so there is
no wear. It is a little battery (the panel stays lit) and some Maple-bus time.
When a VMU is unplugged it returns to its normal standalone screen on its own.

The runtime player is `openMenu/src/openmenu/src/vmu_art.c`. It pauses while a
save uses the LCD (`savefile_lcd_busy`) and hands the LCD back before a game
launches. The pictures are drawn and sent by a thread below the menu, and card
reads wait for a picture that is on its way (see the comments there).

## The art is baked, not shipped as BIOS data

The frames are **rendered from the Dreamcast BIOS**, exactly like the 3D models
openMenu already draws from your ROM dump:

- the waves from `dc_boot_decomp/background/preview_20s.mp4` (the reference
  render of the BIOS background), and
- the icons from `dc_boot_decomp/models/model*.obj` (the BIOS icon models as
  OBJ).

That decompilation is BIOS-derived material belonging to whoever dumped their
own console — the same status as the `dc_boot.bin` this project already needs.
**Keep it out of the repo** and point the generator at your local copy.

The generator writes two headers:

- `openMenu/src/openmenu_settings/include/openmenu_vmu_waves.h`
- `openMenu/src/openmenu_settings/include/openmenu_vmu_icons.h`

These are tiny, heavily-transformed 1bpp bitmaps (48×32, dithered). Whether to
commit them or regenerate them at build time is **your call** — they are
BIOS-derived. To regenerate instead of committing, add to `.gitignore`:

```
openMenu/src/openmenu_settings/include/openmenu_vmu_waves.h
openMenu/src/openmenu_settings/include/openmenu_vmu_icons.h
```

and run the generator as a build step (it needs only Python + ffmpeg, no ROM
beyond your decomp).

## Running it

```
pip install -r requirements.txt      # numpy, pillow  (ffmpeg must be on PATH)

python3 gen_vmu_icons.py \
    --decomp /path/to/dc_boot_decomp \
    --out ../../openMenu/src/openmenu_settings/include \
    --preview out_preview            # optional PNG/GIF previews to eyeball
```

Useful switches:

| switch | default | meaning |
|---|---|---|
| `--style S` | lit | icon look: `lit` (front-top shaded body + silhouette + light creases), `fill` (dithered solid), `outline` (silhouette), `toon` (silhouette + crease lines), `outfill` (solid fill + outline) |
| `--shadow-gain G` | 0.72 | lit: how dark the shadowed underside gets (0..1) |
| `--lit-floor F` | 0.35 | lit: larger = bigger clean lit area before shadow starts |
| `--bg-ink I` | 0.30 | peak dither density of the background gradient behind icons, 0..1 (0 = none) |
| `--bg-invert` | off | flip the gradient (dense at top instead of bottom) |
| `--idle S` | swirl | base screen when nothing is focused / at boot: `swirl`, `gradient`, or `waves` |
| `--swirl-fill F` | 0.95 | swirl size (fraction of panel) |
| `--swirl-thin N` | 0 | erosion steps to lighten the stroke (0 = full solid black) |
| `--swirl-rock D` | 14 | gentle in-plane rock each way, degrees (0 = static) |
| `--crease-cos C` | 0.55 | toon: adjacent-normal dot below this draws a crease line (lower = fewer lines) |
| `--crease-z Z` | 0.06 | toon: relative depth jump that draws a crease line |
| `--wag-deg D` | 14 | amplitude of the back-and-forth wag, degrees |
| `--yaw0 D` | 20 | base 3/4-view yaw, degrees |
| `--wave-frames N` | 24 | frames in the waves loop |
| `--spin-frames N` | 12 | frames in each icon's wag loop |
| `--wave-top F` | 0.50 | top of the water-pool crop (fraction of frame height); lower = more sky |
| `--wave-lo/-hi P` | 8 / 92 | contrast-stretch percentiles for the waves |
| `--tilt R` | 0.22 | icon down-tilt, radians |
| `--fill F` | 0.80 | icon size as a fraction of the 48×32 panel |
| `--only 1,2,4,17,...` | the ones used | bake these ROM model numbers instead, or `all` |
| `--builtin DIR` | none | openMenu's own models as OBJ |

By default it bakes the ROM models the three screens can show (`USED` in the
script). `--only all` bakes every one, which adds about 80 KB to the program.
Frames of the same angle are stored once (the wag passes most angles twice).

openMenu's own models (globe, phone, podium, CD case) come from OBJ files too:

```
cd openMenu/src
gcc -Ibios_engine/include -Ibios_rom/include bios_engine/tools/bmodel_obj.c \
    bios_engine/src/*.c bios_rom/src/*.c -lm -o bmodel_obj && ./bmodel_obj outdir
```

then add `--builtin outdir`.

## Format and orientation

Frames are emitted in the console's **native VMU LCD packing** — the same
192-byte layout `dcnow_vmu.c`'s `pack()` hands to
`crayon_peripheral_vmu_display_icon`: 6 bytes per row, MSB is the leftmost
pixel, the panel is stored rotated 180°, and a set bit is a **lit (dark)**
pixel. This was verified by unpacking the existing `openmenu_lcd` logo with the
inverse transform (it comes out upright). If a future build shows the art
upside-down, the 180° rotation in `pack_lcd()` is the one knob to flip.

## Cadence

`VMU_ART_STEP` in `vmu_art.c` sets the animation rate: `60 / STEP` fps. Default
`10` ≈ 6 fps (calm, in line with the DCNow VMU screen). Lower it for smoother
motion, raise it for less Maple traffic / battery.

## Known limitations

- On the game list, in popups, the radio and the Internet sheet the swirl shows.
