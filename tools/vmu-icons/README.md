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

The runtime player is `openMenu/src/openmenu/src/vmu_art.c`. It owns the LCD
only when neither a save (`savefile_lcd_busy`) nor the Dreamcast Now! player
screen (`dcnow_vmu_screen_active`) is using it, and hands it back before a game
launches.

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
| `--only 1,2,4,17,...` | all | bake only these ROM model numbers (smaller header) |

By default it bakes **every** ROM icon model present (62 of them, ~95 KB of
binary data) so the runtime can mirror whatever model a screen reports, without
hardcoded numbers. Use `--only` to trim to the models the three screens
actually use if you want a smaller build.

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

- **Built-in (non-ROM) models have no baked icon.** The globe shown on the
  Music icon while the Internet is on (`BMODEL_GLOBE`), the CD cases, the phone
  and the podium are built in code, not in the decomp's OBJ set, so when one is
  focused the VMU falls back to the waves. To cover them, export their geometry
  (they are plain `nj_object`s built in `bios_models.c`) to OBJ and bake them
  too, or add procedural stand-ins to the generator.
- **Serial VMU copy.** While a Serial VMU backup/restore runs, the idle art
  keeps refreshing the LCD, exactly as the DCNow VMU screen already does (both
  pause only on `savefile_lcd_busy`). If hardware testing shows the copy is
  slowed, wrap the serial VMU block I/O in
  `savefile_set_lcd_busy(true/false)`.
