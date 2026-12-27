# NewOpenMenu

A stripped-down openMenu that will become a 3D GDEMU launcher styled after the
Dreamcast BIOS menu, using the console's own BIOS ROM assets at runtime (no BIOS
data is shipped or committed).

## Phase 0 (this state)

Minimal openMenu: boot, read `OPENMENU.INI`, list games (with virtual folders),
launch the selected one. Nothing else.

- `src/openmenu/src/main.c`: init, placeholder list UI (BIOS font drawn straight
  into the framebuffer, no PVR), controller input.
- `src/openmenu/src/launch.c`: mounts the GDEMU image and starts the game or exits
  through the BIOS for non-game discs.
- `src/openmenu_shared`, `src/openmenu_settings`: game list and settings storage,
  unchanged.

Removed versus full openMenu: themes, artwork/DAT textures, grid/scroll/folder
UIs, DC Now, DreamPi link, online time/games, BGM, VM2/VMU integration, mouse,
keyboard, credits, launch history, cheats/bloom launch paths.

Controls: D-pad move, left/right page, A open/launch, B back out of a folder.

Build: unchanged, see `BUILD_INSTRUCTIONS.md`.

Not yet verified on a real build: this was written without a KOS toolchain
available, only syntax-checked against the KOS API signatures.

## Phase 1 (bios_rom)

`src/bios_rom`: portable C module that reads textures (GBIX/PVRT), the script
bytecode bank, message tables and the sound directory straight from the boot ROM
(`0xA0000000` on the console). Revision is detected from the ROM header; only
1.01d is accepted for now. Host test: `test/bios_rom_test.c` builds a synthetic ROM
(no Sega data), and also checks a real dump when `BIOS_ROM_FILE` is set.
The app shows the result on the bottom line of the screen.

## Phase 2 (BIOS-style visuals)

- `src/bios_engine/`: portable engine. `nj_model` parses the ROM's Ninja chunk models and
  motions, `bios_vm` runs the menu's bytecode scripts and tweens, `dcbg` is the animated cloud
  background, `bios_scene` turns all of it into screen triangles for any backend, `bios_menu`
  creates the four icons and handles the 2x2 cursor, `tex_decode` is for host tools.
- `src/openmenu/src/gfx.c`: PVR backend (ROM textures uploaded on demand, BIOS-font text
  rendered into small textures). `ui_bios.c` is the menu, `ui_list.c` the game list logic.
- `src/bios_engine/tools/bios_preview.c`: renders the menu on a PC from a ROM dump
  (`bios_preview dc_boot.bin out.ppm [frames] [selected] [script]`) with a software
  rasteriser, to check models/scripts/projection without hardware.
- Unknown or unreadable ROM: falls back to the plain text list (`ui_fallback.c`).

## Phase 3 (sound)

`bios_audio` (portable, host tested) parses the sound bank container and builds the data map and
command bytes; `sound.c` loads the ARM7 driver and banks from the ROM into the sound chip and
plays the UI effects (cursor, confirm, back, enter, error). Sound is silently disabled if the
container does not look as expected. The status line at the bottom shows the result.

## Phase 4 (menu wired to the launcher)

Game opens the game browser (with a detail line), Settings edits boot animation and the exit
mode and saves them. File and Music show "Not available yet".

Still open: language settings, Music (online).

## Custom header logo

The "Dreamcast" logo in the header bar comes from the console's ROM. To use your own, put a
`LOGO.PVR` next to `OPENMENU.INI` (root of the openMenu disc image); if it is not there the BIOS
logo is used. `tools/bios-logo/biologo.py` makes the file: `convert logo.png LOGO.PVR`
(any PNG, scaled to 128x32, transparency kept) and `extract dc_boot.bin logo.png` saves the
BIOS logo as a starting point. `BIOS_PREVIEW_LOGO=LOGO.PVR bios_preview ...` shows it on a PC.
A fully transparent picture hides the logo.
Online modes (not with a `LOGO.PVR` of your own): the logo stays plain while connecting (a turning swirl was tried and taken out); once connected it changes to the one for the network. The logo does not wait for the DreamPi add-on: it shows "Now!" at once and changes to "DCNET" only if the add-on reports that network. Connected to Dreamcast Now! the BIOS logo gets "Now!" behind it in the swirl's colour (orange, blue on PAL)
(`gfx_logo_badge`); connected through a DreamPi that has DCNET selected the wordmark is replaced by "DCNET" next to the swirl
(`gfx_set_logo_mode`, a 128x32 picture built from the ROM's logo, so a PAL console keeps its blue swirl). The letters are inside the program (`logo_letters.inc`: the coverage of the pixels of "Now!" and "CNET", 64x32 each; the menu builds the orange and blue "Now!" and the grey "CNET" for the light bar, with soft edges baked in the way the BIOS logo's own edge pixels are (an edge pixel is lighter than the bar), and flat copies for the dark bar), so there are no files on the disc. They hold
nothing of the BIOS logo: "Now!" is simply drawn after the logo, and for DCNET the menu crops the ROM's logo to the swirl and its own D while it runs
and draws "CNET" after the D, so height and weight match the original wordmark. Without the files the logo is left alone in the online modes. They are made by
`openMenu/tools/gen_logo_text.py` (hand-drawn outlines in the style of the Dreamcast logo typeface; capitals y 7.6 to 24.8 of the 128x32 texture, stems 2.87 px as measured on the original D; no font outlines are
used, the typeface is personal-use only) and are kept in the Card Manager's `tools/openMenu/menu_data`, so a card built with it has them.
Without a `LOGO.PVR` a European (PAL) console gets the BIOS logo with the swirl recoloured blue (red and blue exchanged in the ROM's
orange swirl; the BIOS itself shows the plain text logo there); other regions get the orange swirl.

## Tested against real ROMs

The host tests and the preview tool were run against the retail boot ROMs 1.01c, 1.01d, 1.022,
1.032 (region-free build) and the 1.011 dev ROM: all 62 models, 18 motions, 18 textures, 88 scripts
and the sound container load, and every script runs for 120 frames without error. Their menu image
is byte-identical, so `bios_rom_init` accepts a ROM by structure, not version. 1.004 and the early
dev ROMs (0.976, 1.001) have a different layout and fall back to the plain list.

## Not verified on hardware

Phases 0 and 1 build in CI. Everything from Phase 2 on has only been syntax checked against the
KOS API and tested on a PC with a synthetic ROM; texture placement, camera constants, the text
anchor of the icon captions, and the sound driver start-up are the likely places to need tuning.

## Todo (after the essential functions are back)

- Genre filter: the genre list is incomplete and sometimes wrong (the genre data comes from
  the bundled game database). Review and correct it, then bring the filter back.
- Browsing by letter or region: decide between the old category rows (A-Z, region, genre) and
  an L/R jump through the list. Undecided.
- Most played sort (needs a play counter in the save file).

## Game browser settings (phase 5)

All set in Settings: Game order (A-Z, SD card order), Multi-disc games, Disc sets from,
Recently played (Off, 5, 10, 15, 20, 25, 50), Remember place. In the game list, X opens the
recently played popup. Remember place restores folder and cursor the first time the
browser is opened after start-up. Later: genre filter (needs better genre data), most played.

## Popups (one look, 2026-12-25)

Every popup and message window is drawn by `ui_popup.c/.h`: game options, Recently played, Favorites, View, the VMU menu and its save browser,
Quick settings, About, Credits, all warnings, Exit to BIOS, Cheats, Serial VMU, Save/Load, the radio's More, and on the Internet sheet the
games, next event, leaderboards and on-screen keyboard. A new popup uses the same calls and none of its own colours or measures.

- The BIOS's window panel in the middle of the screen, its rim in the colour of the screen, darkened so that what is behind does not
  disturb. Two widths: 420 px (menus, questions) and 520 px (lists of names, rows with long values). At most 416 px tall (24 px free at the top,
  40 at the bottom); lines stand closer when they would not fit.
- Title white at the left, at the right in grey the place in a list that scrolls ("3/11") or a word; a thin line under both.
- Rows 27 px apart, eight at most, then a scroll bar at the right. Grey, the selected one white on a light bar, dark grey what cannot be chosen
  now. Yellow is not used for selection. A value stands in the middle column; small arrows beside it when Left / Right change it.
- Messages 24 px a line, the choices under them as rows.
- The buttons as ovals on the last line, at the left, A first and B last. B is always called "Back".
- Titles are written "Like this", not "Like This" (the Serial VMU's texts are 1.7.3's).

The File screen's windows (`ui_filewin.c`) and the date editor (`draw_datetime`) are popups too; not the radio's station list. Pictures of all of them:
`test/gfx_host/menu_shot.sh`, `net_shot.sh`, `ui_shot.c`.

## Plates and lists of the pages (2026-12-25)

What is not a popup and holds text of ours stands on a plate, `gfx_plate` in `gfx.c`: the look of the message bar of the BIOS's File screen,
measured there (dark blue, 70% opaque, a 5 px lighter edge at the top, a darker one at the foot, small corners). Used by the radio's
lists and the visualizers' bar, by Play's title, feature strip and case viewer, by the controller editor, and by the Internet's window
(there opaque: it lies on the grey sheet).

- Title white, the counter or a word in grey at the right, a thin line (`up_title`), as in popups.
- The selected row is the BIOS's tan with white text (`up_pick`); a value that can be changed stands in a purple field, tan when selected.
- How far a list is: a bar at its right (`up_scroll_at`), no "^" and "v".
- A favourite: a drawn yellow star (`up_star`), in Play and Settings at the right end of the row.
- Yellow text is not used for selection; green is for "now" (playing, Live), red for errors.

## Settings screen (icon tabs, 2026-12-25)

The groups are tabs: six BIOS-style icons in a box of their own at the left (`bpage_open_tabs` in `bios_engine/bios_page`), the open group's
rows beside it without icons. Console (controller), Clock, Display (a television, `BMODEL_TV`, built in), Games (disc), Cards (VMU),
Internet (globe); names, help and icons in `groups[]` of `ui_settings.c`, the rows in `rows[]` by group name (`SETTINGS_LIST.md`).

- Measures: tab box x 40..108, icons 46 px apart at 86% of the original's size; row box x 114..622, five rows 54 px apart, y 48..332; labels
  centred between x 120 and the pill (x 304..615), values at x 314. Below it BACK and the information box (x 187..622, y 340..434): help on
  one or two lines from x 202 and on the last line the buttons (`draw_settings_info`). Green arrows and thumb right of the box as before.
- On the icons: Up/Down open the next tab at once, Right or A go to the rows, Left to BACK (as in the BIOS), B leaves. The tab is remembered
  until the console is switched off.
- On the rows: Up/Down (wrapping), Left or B back to the icons, Y stars the row, X quick settings, A changes the value where it stands: the
  date editor's arrows show in the pill, Up/Down step through the choices, A keeps, B puts the old one back (`uis_edit_*`). Background, Dark
  mode, Aspect ratio and Sound follow every step; everything else is set when it is kept ("Off" on the way past must not hang up). Nothing
  is written to a card while stepping. There are no popups for choices any more.
- Every row has a number for good (`id` in `rows[]`, never reused): the stars are saved by it.

Quick settings: X on the main menu or in Settings opens a popup like the others with the starred rows (six at most, `np_quick*` in
`netprefs.c`; `draw_quick` in `ui_bios.c`). Left/Right or A change, Y takes a row out, X or B close; a value is set when the cursor leaves it
or the popup closes. It starts with Background, Dark mode, Sound and Serial VMU; rows that do not show now are left out. (First it was a sheet
that pulled the header bar down; the owner wants the bar left alone.)

Background colours: the BIOS's own colours with another hue at the same luminance (`bg_palette_recolour`), the gradient and every pixel of the
waves' picture (`gfx_set_wave_recolour`), so text and waves have the contrast they have on the BIOS blue. A multiplied tint cannot do that: the
picture is blue, so it only got darker and the waves became dark spots.

START is the Internet on every screen and goes back to exactly where it was opened (`go_internet`, `sheet_from`), popups included. It does
nothing else any more (it was a second A), except stopping the performance test. It waits while the File screen copies or deletes a save, while Serial VMU works and while a window
asks something. Screens without the header bar get a copy of it from above the picture.

Pictures: `test/gfx_host/menu_shot.sh`.

## Game browser (sketch)

One tall box (the row bar of the BIOS-settings look, `bios_engine/bios_list`) about 60% of the screen
width holds 7 text lines (`UIL_VISIBLE` in `ui_list.h`; the engine takes 1 to `BLIST_MAX_SLOTS` = 13).
The box is a fixed 73.5-350.5 px high (the height of the middle five rows of the old seven-row list), clear
of the BACK marker and the buttons; the line pitch is the box height minus padding divided by the line
count (7 lines: 37 px, 9: 29 px, 11: 23 px). The box is grown along y, not scaled
(`stretch_yc/yd/yx` in `bios_scene`), so its corners keep the radius of a single row and the left edge is
straight. Only the selected line has a lit pill and a 3D BIOS GD-ROM disc with the game's icon on its
label; the disc spins like the CD player's. Box art and info (name, product, region, discs, players) are
shown to the right, lined up with the box. Art comes from `ICON.DAT` / `BOX.DAT` (+ `_EX`) and info from
`META.DAT` on the menu disc, by product code. The disc labels are the games' own `0GDTEX.PVR`: the console
only sees the menu image, so GD MENU Card Manager reads each game's label from its image when it builds
the menu and stores them in `DISC.DAT` (same format as ICON.DAT, 128x128, keyed by serial). A game
without one (compressed images not yet saved to the card, discs without the file) keeps the
ICON.DAT picture, then the BIOS disc of its region.

Starting a game: A starts it straight away (there is no launch animation).
Preview: `bios_preview dc_boot.bin out.ppm 60 <row> -3` (list; `BLIST_SLOTS=n` for n lines, default 7 as the console;
`BLIST_DISC=n` sets the disc number shown). Text is drawn as 32 px outline boxes there, so they overlap at 9+ lines.
Tune on hardware: box constants (`BOX_*`) and row layout at the top of `bios_list.c`, panel layout in `ui_bios.c`.

Game list details: a multi-disc game (Compact mode) shows its disc number as 3D BIOS digit models (model 21 + digit,
tinted light gold) at the bottom right of the spinning CD, up to 99 (`BLIST.disc_number`, set by `ui_bios.c` for the
selected row only; the total is not shown). Left/Right on such a row pick the disc, A starts it (Left/Right page the
list on other rows). Multi-disc titles use the full title width. The BACK marker sits under the info box.

Game list bottom row: the BACK marker and the CD player's five buttons (without their pictures)
sit where they do in the CD player (X or Right from BACK reaches them, B goes on to the main menu). Button 1 is
Recent (the recently played popup), button 2 Favorites (the starred games in a popup like Recent's: A starts, Y removes, B closes;
a game is starred with the Favorite row of its X popup, and a starred title starts with "* " in the list; the list is
`favorites.c`, newest first, up to 100, kept in its own file because OPENMENU.SYS is shared with 1.7.1 and has no
favorites: `/sd/OPENMENU/EXTENDED.SYS` when an SD card is mounted and the VMS file `EXTENDED.SYS` on a memory card, 3 blocks
with a gold icon; at start the SD copy wins, else the first card that has the file; games are found again by their
identity hash, so a different SD order does not matter), button 3 Folders (A goes to the top of the folder
tree and back to the list), button 4 Sort (A cycles A-Z, Release year, SD card order and shows the active one; it is
the Settings > Game order value `sf_sort`, saved at once, and the list is rebuilt in the same folder with the cursor on
the same game), button 5 Group (shows None; A says there are no other groups yet). The text is the long form
("Sort A-Z") when it fits in 80 px, else the short one (`button_text` in `ui_bios.c`). Release year is the IP.BIN build date of the disc (`folder_cmp` in `gd_list.c`).

Disc colour: a game without icon art shows the BIOS disc of its region, chosen from the serial number
(`serial_region.c`): PAL (Sega MK + 7 digits, third party ...D, ...D50, ...N50) gets the blue disc,
everything else the red one - the same pairing the BIOS uses (blue on European consoles).

## Date/time editor, aspect, About, mouse and keyboard (sketch)

- Settings > Date and time opens a popup over Settings with a field for each part and the weekday: left/right pick a
  field, up/down change it, A sets the console clock, B leaves. Values and ranges are the BIOS editor's (`bios_engine/bios_datetime`,
  `bdt_init`; its own scene, `bdt_open`, is only in the preview). Years 1950-2085, field order by console region (Japan
  Y/M/D, America M/D/Y, Europe D/M/Y).
- Settings > Aspect ratio: 16:9 squeezes everything except the background gradient to 3/4 width
  (`gfx_set_aspect`) so a wide TV shows it in proportion.
- Settings > About (last row, question mark icon): version, BIOS revision, sound status.
- Keyboard: arrows, Enter = A, Escape/Backspace = B, Tab = X, Page Up/Down, and typing a letter or
  digit jumps to the next game starting with it. Mouse: the pointer is model 35 turned 225 degrees
  so its tip points to the top left; moving over a row selects it, left click = A, right click = B,
  the wheel scrolls. Both are written against the KOS maple API and untested on hardware.

Window panels: the BIOS draws its windows with model 39 (four corners moved apart to the wanted size,
dark translucent body, rim in the screen's accent colour: Game orange, Settings magenta). The date
editor, the About box and the popups use it now (`bscene_draw_panel`). In the editor the green ovals
are drawn under the names of the buttons, which start over the right half of the oval.

## File screen: the BIOS File screen

Main menu > File is the BIOS's own File screen, ported from the boot ROM (`bios_engine/bios_filescr`,
`file_screen_update` 0x8C017A60 and what it calls). Same objects, scripts, positions, cursor tables, state
machines and messages (read from the ROM's message tables) as the original:

- card grid: each card in its own colour with its picture (ICONDATA_VMS, else the root block's icon shape),
  empty sockets, unformatted cards (orange picture), the VMU busy animation while a card is read,
  controllers only in the ports that have one, the plate with "A-1", free blocks and the used-space gauge,
  the selected card animating, BACK; in destination mode the copy arrow from the source card
- the card flies between the grid and the file window (script 7)
- file window: 24 tiles a page with the files' animated icons, block counts in the tile digits, copy
  protected files red, VMU games green, the selected tiles blinking; the card ("ALL") selects every file,
  X selects all files of the same game (first 9 characters of the name); file information (description,
  name, VMU description, date, blocks, GAME/DATA, eyecatch) or the total of the selected files
- popups and messages: Copy / Delete, Copy all / Delete all (memory reset), Start copying / View contents
  of the destination, overwrite question, "not ready", "full", "one VMU game per card", "card removed"
- copy box with its progress bar (grid mesh, deformer 5), "Deleting all..." box
- memory reset: confirm, icon picker (124 BIOS icons, 4x4 a page), colour picker (the BIOS's 32 colours
  and "Transparent"), "Please confirm your settings", then the card is rebuilt (also never formatted cards)
- screen fly-in / fly-out fades (object flag 17)

The app's own windows (2026-12-25, `bfs.app_windows`): the BIOS's popups and message boxes are not made as objects; `bfs_window_get` says which
one is open and `ui_filewin.c` draws it as the other popups. A save is shown with icon, title, file name and date. Copying does not go to
the card grid any more: a window lists the other cards with the gauge of the BIOS's card plate (`bscene_draw_gauge`: its own model 18, trough and round bar, lit as there; red: used, yellow:
what the files take)
and the free blocks before and after; the copy shows the glowing bar of the BIOS's copy box (`bscene_draw_progress`: script 0x3B's mesh); a card without room says so and cannot be chosen; files of the same name ask first. A copy protected save (the flag in
the card's directory) offers "Copy anyway", where the copy keeps the protection, and "Remove copy protection" (`vf_unprotect`: only the
directory block with the flag is written, then read back). Delete asks with
the blocks it gives back, "No" is the first answer everywhere. Without the flag (the preview) the screen is the BIOS's as before; "View
contents" of the destination only exists there. Pictures: `test/gfx_host/file_shot.sh`.

Text is printed into the BIOS's text surfaces (`bios_surface`: message strings with colour codes and
button symbols, tile digits, the clock font); `gfx.c` uploads only the rows that change. The card data
and the commands are the caller's (`ui_files.c` with `vmu_files.c`, KOS vmufs): one memory card access a
frame (a card, a file header, or one file of a copy / delete), so the screen keeps running.
Preview: `bios_preview dc_boot.bin out.ppm <frames> 0 -14` with `BIOS_PREVIEW_KEYS="40:A,90:R,..."` (keys
UDLRABXY at frame numbers) on a demo set of cards.
Untested on hardware: copying and resetting real cards; back up first.

Mouse and keyboard: the pointer puts the cursor on what is under it (`bfs_point`: cards, BACK, the "ALL" ring, file tiles,
popup choices, the icon and colour pickers, Select / Cancel / Yes / No), a left click is A on it (a click on nothing does
nothing), a right click is B, the wheel moves the cursor, or turns the pages of the file window and the icon picker.
Keyboard: arrows, Enter = A, Esc / Backspace = B, Tab = X and Space = Y (all files of the same game), Page Up / Down = a page of
files or icons. The areas are checked against the real ROM's render: `BIOS_PREVIEW_HITS=1 bios_preview dc_boot.bin out.ppm
200 0 -14` outlines them (the cursor's in green); `BIOS_PREVIEW_KEYS` also takes P / N (page up / down).

The port letters A to D under the controllers take the colours of the borders of the main menu's four caption pills (read from the ROM: model 5, rim of nodes 1, 3, 2, 4; drawn into model 15 nodes 1..4, unshaded).

Serial VMU mark: the card of the VMU slot that Settings > Serial VMU names carries a small SD card (the back of one, three flat
colours: card, read / write switch, yellow contacts; `sd_icon.c`) at the lower right, on the card grid and on the card beside the
file window. `bfs_draw` draws it right after the card object, so it moves with the card (also in the flight to the file window),
fades with the screen transitions and lies under popups and pickers, which show it through their transparency. It stays below the
card's own display. `BIOS_PREVIEW_SD=<slot>` shows it on a PC.

Input: every controller, mouse and keyboard in every port steers the menu, not only the first one (`input.c`).

Controller labels: a pill that would touch the pill of the port before it moves to the top of its own controller (`pad_label_layout_set`);
the others stay at the bottom. On the card grid a pill like the main menu's captions (A as Play, B as File, C as Music, D as Settings; the BIOS font at
its own size) is centred over the lower part of the controller picture for every device that is not a standard controller: Keyboard, Mouse,
Lightgun, Fishing, Arcade, Twin, Racing, Maracas, Train, Panther, Dance, Dreameye,
Mic, Karaoke. The name comes from what the device reports (its product name first, then its Maple function bits; `pad_kind.c`, tested
in `bios_engine_test`); a controller whose name is none of the known ones shows its own name. Pico2Maple and BlueRetro are shown by
what they report in each mode: if a mode reports "Dreamcast Controller" it gets no label. Check the strings of each mode on the
real devices; `BIOS_PREVIEW_PADLABELS="Keyboard,Mouse"` shows the pills' place on a PC.

## Todo: File menu, devices (from the plan, later)

- Serial VMU saves (the per-game images on the SD card): decision needed, see "Serial VMU saves" below. Leaning: keep loading a game's VMU
  from the games picker as in Derek's fork, so both menus behave the same, and not browse them in the File menu.
- Serial VMU on/off moves from Settings to the File menu later; back up now / load backup.
- Integrate with VM2, VMU Pro, USB4Maple and Pico2Maple: sense which of them is plugged in, and control their own features from the
  File menu: switch between VMU slots (and know which is connected), enable/disable GameID and show its status (a small slot number and
  GameID box over the lower right of the VMU graphic), battery level of VM2 and VMU Pro, and more. Depends on each device's firmware.

### Done in the File menu

- X on a VMU of the card grid: a menu in the style of the Play screen's X menu, with "Set as Serial VMU" and "Serial VMU Off" (it writes
  Settings > Serial VMU, "On (B1)" and so on, and saves). The slot carries the SD card mark.
- Card popup (A on the card in the file window): Copy all, Delete all (memory reset), Change Color and Logo, Use full size, Cancel.
  Change Color and Logo runs the BIOS icon and colour pickers, then writes only the root block's icon and colour, the hidden area where the BIOS keeps them
  (`BFS_OP_LOOK`, `vf_set_look_raw`): no file is touched or made (an `ICONDATA_VMS` that an earlier build of this menu wrote is removed). Use full size opens a popup with what it means and Cancel / Extend capacity
  (`BFS_OP_EXTEND`, `vf_extend_capacity`): the block count of the root block goes from 200 to 241 (the blocks 200..240 that the BIOS leaves
  unused become free space). Untested on hardware: do it on a spare card first. A memory reset keeps the extended size (the root block is
  kept), a card that already uses it says so.

## Devices above the cards in File (2026-12-25)
A mouse, keyboard, light gun, fishing controller, maracas, race controller, arcade stick, twin stick, train controller and flight stick (known by "mission" or "flight" in its name) are drawn with their own
model (the owner's, `tools/peripherals/*.obj`, turned into tables by `tools/gen_pads.py`; `BMODEL_PAD_*`, `pad_kind_model`). Their materials are the
BIOS controller's. A device there is no model for is a controller with the pill that names it. The standard controller stays the BIOS's
(model 17); `gamepad.obj` is not used. Colours: one for one thing, the
controller's where it has a close one (`gen_pads.py`, `SAME`; it stops when a name has two colours). The size is built into the models
(`pad_scale`): the BIOS's light counts an object's scale, a model drawn smaller comes out darker. Sizes: no device
is wider or reaches higher than the controller (77 x 71 pixels, the ports are 100 apart), so two keyboards side by side stay apart, also with one
selected; the mouse has its real size beside it. Triangles: the BIOS's controller here has 314, the
main menu's 486, these 207 (mouse) to 620 (keyboard).
A microphone or a rumble pack is drawn in the slot it is in (`BMODEL_ACC_*`, `bfs_set_slot_model`, told by its Maple functions in `poll_cards`),
as wide as a memory card and on its lower edge, without its contacts, and with the BIOS's proportions: its card is 1.47 times as high as wide, a
real one (80 x 47 mm) 1.70, so these are 0.865 of their height (`SQUAT`; the rumble pack is then exactly as high as the card). A unit that is a
memory card as well is the card. Selected, a card, what else is in a slot and a controller have the same motion, the BIOS's own (motion 13: 1.2 wide,
1.1 high, no deeper, 30 frames at half speed, from frame 15): `one_node_motion` in `bios_scene.c`. 

Motions (2026-12-26, read from the BIOS): the ones marked as splines (all but 8 to 12) go through their keys on a Catmull-Rom spline (0x8C0A2022), rotations
and the others straight (0x8C0A1F54, 0x8C0A1EA0); after the last key they go on to the first within a frame. Until then `nj_model.c` was straight
everywhere. The main menu steps whole frames, always on a key: no difference there; the selected card and the Settings icons are softer.

`accessory.c`:
- The rumble pack has the name Sega gave it in the console's region (`bfs.region`): Jump Pack, Vibration Pack (Europe), Puru Puru Pack (Japan).
- The ports are looked at every frame (`controllers()` in `ui_files.c`): a device keeps its model until it has been gone for 8 frames, then it and its cards
  leave together; an empty port's plate says Empty.
- Unplugging: KallistiOS kept a controller with something in it for ever once both were gone (`docker/kos_patch/maple_unplug.patch`), and
  `maple_dev_status()` waited for ever, the whole menu with it, for the first answer of a device that was pulled out before it came (same patch); a card whose
  first read after plugging in fails is read again, up to four times (`read_tries` in `ui_files.c`).
- A on a rumble pack: two jolts, 0.4 s apart, and the model shivers for 0.9 s.
- A held on a microphone records (11025 Hz, 16 bit, 5 s at most; a keyboard's Enter: 3 s), the green top growing with the level; let go, it is
  made as loud as it can be (`clip.c`, host test) and played on channel 61 of the sound chip, the whole model growing with it. The music is silent
  meanwhile. Nothing waits for a device: `acc_tick` runs every frame on every screen, so nothing stays on when the File screen is left.

## The serial SD card in File (2026-12-25)
Y on the card grid opens the list of the serial SD card (an SD adapter or the DC-PicoLink / Project Atlantis cable; `ui_sdcard.c`, a popup;
the second line of the grid's message says so while there is a card). It shows the folders, the images of memory cards (131072 bytes, `.VMU` /
`.BIN`) and "Saves in this folder"; at the top "Copied saves" (`OPENMENU/VMU`) and "Serial VMU backups" (`OPENMENU/SAVES`, with the games'
names). Other files are listed grey with their size. B goes a folder up, Y closes.

An image or a folder of saves opens in the BIOS's own file browser, as a ninth card (`BFS_SD`; `bfs_open_sd`): icons, eyecatch, X / Y for the
files of a game, ALL. From there saves are copied to a memory card with the same windows as between two cards. In every "Copy to" list of a
memory card the SD card is the last row.

- What is read and written is in `sd_saves.c` (portable, `test/sd_saves_test.c`): images (their FAT and directory), `.DCI`, `.VMI` + `.VMS`.
- A save copied to the SD card becomes `/sd/OPENMENU/VMU/<name>.DCI`: one file, with the date and flags of the original, which the cable's web
  page takes as well. Nothing is written over: the same save again is left alone (its date does not count), another version is `<name>~2.DCI`.
  A write that fails leaves no half file.
- An image is read only: a save can be taken out of it, not put in or deleted. (The Serial VMU writes its images; a whole image goes to a card
  with X on the card, "Load a Serial VMU save".) Single saves can be deleted.
- `vmu_files.c` takes `VF_SD` where it takes a card's slot, so the File screen's reader thread, commands and checks are the same.

KallistiOS 2.2.2's FAT driver could not be trusted with this (`docker/kos_patch/libkosfat_longnames.patch`, found with `tools/kosfat_test`): in a
folder larger than one cluster, files with long names were not found any more, listing went round in the first cluster, a new cluster could be
hung in the place of another one (its files gone), and a deleted long name was copied outside of its buffer. `tools/kosfat_test/run.sh` makes
12000 random files on four kinds of cards and lets `fsck` look at them.

## Serial VMU saves (decision needed)

Leaning (not decided): loading a game's VMU stays in the games picker, as in Derek's fork (compatible, easy to use); the File menu does not
browse the per-game images.

How 1.7.1 / Derek's fork keeps them (`serial_vmu.c`, README "Serial VMU Feature"): on the serial SD card, `OPENMENU/SAVES/<serial>/` has one
folder per game with `SLOT1.VMU` (Multi-Slot: up to `SLOT5.VMU`), `TITLE.TXT` and optional `SLOTn.TXT` labels; each file is a whole 128 KB VMU
image. The menu only copies a whole image to the VMU of the Serial VMU slot before a game starts and back at the next start. There is no
browsing of single saves inside the menu: to move a single save one uses the BIOS File screen to copy files between VMUs, or a PC tool
(VMU Explorer) on the `.VMU` files.

## Internet screen layout (ui_internet.c)

The screen is a sheet behind the main menu's grey bar. START on any screen (or a click on the bar) lets the bar slide down to the bottom of the screen in 26 frames, and the sheet comes down with it over the menu; START or B (or a
click on the bar) pushes it up again (`sheet_open`, `sheet_step`, `draw_sheet` in `ui_bios.c`; `gfx_set_shift_y`). Its objects are in a menu of
their own (`net_menu`), the main menu stays as it is under it. With Online features off START only says so. A text half typed on the on-screen keyboard is still there when START brings the sheet back; OK on the keyboard ends it.

On the sheet, from the top: five tabs (Online, Play, Events, Chat, Settings: Left/Right), a dark window with a title, a line with the connection
lamp (green online, amber connecting, red failed, grey off) and one word on the left and the buttons as ovals on the right (a longer story takes
the whole line for a while), then the bar with the logo and the clock. All of it is at least 24 px from the top, 40 from the bottom and 52 from
the sides (the logo and the clock keep the BIOS's own places). X switches between the two lists of a tab (events / news, IRC / KosNet).

The Online tab is the globe (`globe.c`) with four rows beside it. Every player is a light: strong at the city of the time zone (DCNET sends one,
`geoloc.timeZone`) or else in the middle of the country, pale and somewhere on land (from the name, so always the same place) when neither is
known; players at one place share a light. Row Games shows only those who play. Players opens the names beside a smaller globe that turns to the
chosen one; starred ones blink. The globe is 320 flat faces (an icosahedron) with one 512x512 VQ picture of 66 KB, painted for exactly those
faces so that nothing is bent at the poles; coasts, countries and time zones are made by `openMenu/tools/gen_globe.py` into `globe_data.inc`.
Cost: 1.4 ms with 60 players (`sh4_cost` screen g).

Button hints are flat ovals in the buttons' colours with the word beside them, everywhere (`ui_buttons.c`: `ub_line("A: Open  B: Back", ...)`). Pictures without a console: `test/gfx_host/net_shot.sh`. The pages:

- **Players**: only the players online (name, the game they are in, network). A refreshes the list.
- **Games**: the games on the card that have online play (META.DAT `network`) or are being played online now, one row per game
  (not per disc), then the browser discs. Games being played come first, tinted, with the player count in front of the title.
  A starts the game or browser through the same start as the game list.
- **Events**: four events to a page, two lines each (title; time and source). A opens one: the whole title wrapped, time, source;
  B closes it.
- **News**: four items to a page (heading and the start of its text). A opens one (Up/Down scroll the text). Read by `news_fetch.c`
  from dc.dreamcastlive.net/news.html and dc.segaonline.net (plain HTTP), cut into items by `news_parse.c`: every h1-h4 heading
  starts an item, the text after it is its body. The DreamcastLive page (pasted by the owner) is h1 title, then h3 + p per item ending "- Posted by NAME on DATE", which becomes the date line; the Sega Online page has not been seen (the cloud
  session has no network), so it may need tuning.
- **Settings**: six rows, the name and its value in a field, the help of the row under them, and what A does on it with the ovals
  (`setting_help`). ISP settings look the same; Gateway Wi-Fi and Network test are lists.
- **Chat**: title with the state and who you are, eight lines with the sender's name in colour in front, long messages wrapped at the words and
  shown whole (IRC up to its limit, 12 lines), the following lines indented, the field you write in. A (Sign in,
  Join, Say) is with the other ovals under the window (`chat_verb`), X goes to the other chat.

Settings > Connection connects or hangs up. The empty player list shows what the fetch is doing or why it failed.

## Todo: Online menu item (blue, takes the place of Music)

- Online players: from DreamcastLive (as openMenu 1.7 does) and from dc99.net. Favourite players.
- Games being played online, matched with the games on the SD card, so a game somebody is playing
  now can be launched from the list. Favourite online games.
- Games and applications (browsers) on the card with known, currently working online support, with
  which network to use for each (lists from DreamcastLive and the Flycast DCNet list). Show each
  game's own settings, such as DNS, where there are any.
- The online event schedule of dc99.net.
- Switch between DCNET and DCNow! (the default) through the DreamPi companion script.
- Show which networks a game is patched for (serial PPP, WIZnet), and group several patched
  versions of a game so that, for example, the regular and the WIZnet one sit together.
- Change the console's ISP network settings without starting a browser, if that is possible, with 2-3
  presets to switch between (with a clear warning, as this writes to the flash memory).
- In-menu notifications when a favourite player or game comes online.

## Extra models in the BIOS style (sketch2)

`src/bios_engine/src/bios_models.c` builds its models in code (no ROM data), ids from `BMODEL_BASE` (0x100):
`BMODEL_PHONE` (classic telephone in the music note colour, plain white dial disc), `BMODEL_GLOBE` (low poly
earth, green land raised over blue sea, small stand), and the CD cases: white, dark, clear with a white or a black tray (`build_jewel`), the blue PAL one
(`build_pal`) and the double ones (`build_double_case`). Each case is one closed box with a single skin: cover, back, spine labels and hinge are parts of
its faces, beside each other in a frame (`cface`), nothing on top of another and nothing inside. Do not stack layers a fraction of a millimetre apart again:
the cases were made like that until 2026-12-24 (tray, label, clear shell), and sorted per triangle (`case_shot.sh`) the double cases lost their covers and the
PAL and clear ones had frayed edges. The old build in Flycast showed the frayed edges, not the lost covers. The engine test checks that every edge belongs to two triangles and that nothing overlaps. The larger half transparent copy
(`draw_both` in `bios_case.c`) lies 10 mm behind: only a rim of it shows. `test/gfx_host/case_shot.sh` draws all nine from twelve sides, sorted per pixel (the
console) and per triangle (Flycast's default): both must look the same.
The Play screen shows the PAL case for a game with a PAL serial, the white one for any other game and the dark one for an
entry with no serial. Use the id as `bvm_obj.model` and also as its `texlist`; the scene draws them like ROM models.

The jewel cases have two texture slots: slot 0 (`BMODEL_TEX_FRONT`) is the front picture (box art, UV 0..1,
top-left origin), slot 1 (`BMODEL_TEX_BACK`) the back. In the app `gfx_model_bind_front(product)` puts the box
art of a game on the front; slot 1 has the back (BACK.DAT, or a plain one), slot 3 the
spine label, slot 4 the PAL hinge bar or the clear cases' inner label, slot 2 the ribs (8 of 2.3 mm in a repeat; finer ones flickered on the list).
Triangle counts (budget about 330, the ROM icons have 208 to 486): phone 228, globe 320 (icosphere, 1280 with -DGLOBE_SUBDIV=3), cases 40 (white), 48 (clear), 68 (PAL), 76 (double), with 40 to 80 corners to turn.
`models/*.obj` are the same models exported with `tools/bmodel_obj` (materials `front_art`, `back_art`).
Preview: `BIOS_PREVIEW_ROT="22,-25,0" bios_preview dc_boot.bin out.ppm 5 <0..3> -10`.

## CD case in the game browser (sketch2)

The flat box art of the right panel is replaced by the 3D jewel case of the selected game (blue PAL case for
PAL serials, white-spine case otherwise; the box art is the front picture). `bios_case.c`: when the selection
moves down the new case flies in from the top while the old one leaves at the bottom (up: the other way round);
motion is an ease-out of 26% of the remaining way per frame (about 15 frames), the case leans into the motion.
At rest it tilts slowly about all axes (periods roughly 9, 12 and 15 s), each game with its own phase and
direction. Folders show no case. Preview: `bios_preview dc_boot.bin out.ppm 5 <frames> -11`.

## Lighting of the models

Taken from the reference in `menu3d.zip` (traced through the ROM, checked against a Flycast capture of the real BIOS):
one directional light (0, 0, -1) in view space, intensities spc 1.4, dif 0.3, amb 0, global ambient 0.5; `njControl3D(0x20)` (offset
material): diffuse += the object's constant colour (script colour op) and the ambient colour := that diffuse, so the files'
ambient chunks are never used. Per vertex: `M = diffuse + const`, `d = max(0, nz)` of the transformed, unnormalised normal,
`rgb = clamp(0.5 M + 0.3 d M)` (no 0.5 term with strip flag 0x04), `alpha = clamp(M.a)`; flag 0x01 = unlit, material as is.
Specular `1.4 * spec.rgb * (d*d)^P[n]` (n = specular alpha byte, P = 0, .5, 1, 1.5, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128) only
reaches textured strips, as the PVR offset colour (`bscene_vtx.oargb`, `cxt.gen.specular`); untextured strips never show it. Nodes with
eval flag 0x08 are hidden. Code: `bios_lit()`, `bios_offset()` in `bios_scene.c`. Main screen: every icon is drawn twice (0x200.. and 0x300..,
alpha -90/256 each), pills alpha -50/256, header rgb -30/256.
Colours picked by scripts that are not a constant material (panel accent, BACK overrides) are shown unlit.

Sorting: the BIOS lets the PVR sort translucent polygons per pixel (autosort). Where an icon's parts and its two
copies overlap (d-pad on the body, the copy 0.04 behind), any per-triangle CPU order leaves artefacts, so the main
screen switches the PVR to autosort for its frames (`gfx_set_autosort`, CMake `GFX_MAIN_AUTOSORT`, default 1) and
sends the objects unsorted (`bmenu.hw_autosort`). The switch rewrites the presort bit of the tile control words of the
buffer the TA fills next (`set_tile_presort` in `gfx.c`, the fix later KOS versions have); KOS 2.1.1's own
`pvr_set_presort_mode()` must not be called per frame: it moves the tile matrix 0x48 bytes on each call, which broke
the lower right of the picture into stripes and hung the PVR on the first frame. It needs KOS's `pvr_internal.h`,
which CMake takes from `$KOS_BASE`; without it the build keeps one mode and the CPU sorter. Other screens keep the build default (`GFX_PRESORT`). The PC
preview composites the main menu per pixel the same way (`BIOS_PREVIEW_PRESORT=1` for submission order). Checked:
`BIOS_PREVIEW_FLAT=1 bios_preview dc_boot.bin out.ppm 120 -1` matches the reference render of `menu3d_ref.py`
within one level on every icon and pill pixel.
BACK marker: selectable on the game list, Settings (BIOS cursor table 0x8C037D70) and the File card grid (0x8C03884C).

## Changes after the first hardware test of the rendering clean-up (reversible)

- Main menu, caption pills behind the icons: the pills (object 0x204, model 5) lie only 0.6 to 4 units behind the icons, and on a
  console the controller, VMU and clock were seen behind their pills. The pills' 1/w is multiplied by `BMENU_PILL_DEPTH` (0.95,
  `bios_menu.c`, through the object's `depth_mul`): lower in depth only, same place and size on the screen. To go back to the
  BIOS's own depth set `BMENU_PILL_DEPTH` to 1.0f. The PC preview (per-pixel sorting) cannot show the difference well; judge it on
  the console. The globe (once the Internet icon) is no longer on the main menu.
- Game list, the orange pill of the selected row: it was squeezed along y (non-uniform scale), so its chamfered corners (0.4 units)
  were flatter than on the Settings page. It now keeps the Settings page's pill at full scale and only its middle band is made lower
  (`stretch_yc/yd/yx` for the pill in `blist_draw`, constants `PILL_HALF_H`, `PILL_STRAIGHT_Y`, `PILL_LEFT_X` in `bios_list.c`), the same
  method as the big box. Same height as before. To go back: restore the old `set_scale(pill, ...)` line in `blist_sync` and remove the
  `stretch_y*` lines of the pill branch in `blist_draw`.

## Leaving Settings, opening Play (hitches reported on the console)

- Leaving the Settings page rewrote the whole save file (memory card or SD, plus the VMU icon and beep) every time, even when nothing
  was changed. Each VMU block write waits for a vblank, so the menu stood still for a good part of a second and the fps counter
  showed 30-40 for a while. `uis_snapshot()` (when Settings opens) and `savefile_content_hash()` now let `uis_commit()` skip the
  write when no setting was changed. A changed setting is saved as before. The list is still rebuilt on leaving (back to the root
  folder, as before); if that is also slow on the console it is the next thing to look at.
- Pressing A on Play for the first time loaded the list's models and textures in that frame. `bmenu_prewarm_screens` does it at start-up
  (BOOT_TIMELINE.md, 13b). To undo: remove the call in `ui_bios.c` (the `warm2` mark).

## Frame time

Measured as SH-4 instructions per frame of the engine (scene building only, `qemu-sh4` with one instruction per
block; the console runs about 3.3 million cycles per 60 Hz frame):

| Screen | 4be3853 (60 fps) | before this change | now |
|---|---|---|---|
| Main menu, an icon animating | 1.29 M | 3.34 M | 1.04 M |
| Settings | 0.85 M | 1.18 M | 0.45 M |
| Game list | | 3.41 M | 0.71 M |
| File card grid | | 3.83 M | 0.39 M |

What changed: the lit colour of a vertex is worked out once per strip instead of once per triangle corner; the
sphere-map u, v only for meshes that use it; the round disc faces use a sin/cos table; and objects whose drawing
state (model, motion frame, position, rotation, scale, constant material, scene settings) is the same as in an
earlier frame send their kept triangles again instead of being transformed, lit and projected
(`bscene_cache_*`, checked against uncached drawing frame by frame in `bios_engine_test`). Doubling the icons and
the per-vertex lighting had tripled the main menu's cost; that is what dropped it to 20 fps.

### Cost per screen after the second speed round (2026-12-24)
Computed with `tools/sh4_cost` (the SH4's work only; the PVR's filling is not in it; not measured on a console), ms per frame, before -> after:
main menu 5.2 -> 4.8, game list 4.6 -> 3.9, settings 2.9 -> 2.5, File 3.9 -> 3.5, CD player 5.4 -> 4.6; visualizers 6 (falling things) 9.4 -> 7.1, 8 (landscape)
5.9 -> 4.8, 10 (objects) 4.6 -> 3.3, 31 (ripples and tunnel) 3.4 -> 2.2, 33-35 (the water ones) 6.4 -> 4.4. What did it: `sink_strip` keeps the frame's shifts in
registers, `project` is inline, a ring of the tunnel divides once instead of once a corner and leaves out what is not seen, colours are mixed two channels at
a time, the spectrum every other frame. With the spectrum in every frame the pictures of all visualizers are the same as before.

### Cache misses (2026-12)

Counting instructions missed the larger half of the cost. `tools/sh4_cost/` counts both: it runs the engine and `gfx.c` as compiled by the
console's compiler in an emulator that models the SH-4's two caches (8 KB code, 16 KB data, direct mapped). Milliseconds of a 200 MHz
SH-4 by a simple cost model; for comparing builds, not a promise of a frame time. Worst = the slowest of 120 frames.

| Screen | before | worst | now | worst |
|---|---|---|---|---|
| Main menu, at rest | 11.7 | 28.4 | 5.8 | 5.9 |
| Main menu, changing icon | 8.8 | 13.1 | 4.9 | 7.8 |
| Game list | 7.0 | 7.2 | 4.2 | 4.4 |
| Game list, new page of titles | 7.5 | 15.8 | 4.6 | 8.8 |
| Case with a new title | 3.6 | 13.7 | 2.4 | 8.7 |
| Settings | 4.6 | 10.5 | 2.8 | 2.8 |
| File card grid | 6.5 | 6.6 | 4.0 | 4.1 |
| CD player | 9.6 | 20.7 | 5.0 | 5.3 |

- The scene's scratch values per vertex were arrays of 4096 floats: 16 KB each, the size of the data cache, so all values of one vertex
  fell on the same cache line and pushed each other out. They are one record of 32 bytes now.
- The kept triangles (`bscene_cache_*`): only what looked the same in the frame before is kept. The selected icon's looping motion filled
  the pool, and about three times a second the frame that emptied it drew everything anew (the "worst" column): a dropped frame.
- Vertices go straight into KOS's DMA buffer (`pvr_vertbuf_tail`), not into a buffer of ours that pvr_prim() copies.
- The second layer of an icon that moves is sent as strips, each vertex projected once.
- Letters are drawn a line at a time with bit masks, and only the columns a text uses are uploaded; a case's spine label only redraws what
  the last title covered.
All of it draws the same picture, bit for bit (`scene_dump`, `gfx_host_test`, `bios_preview`).

Game list: the box art of the games next to the cursor is read ahead, and a new case waits up to 10 frames for
its picture before flying in, so the front no longer pops in.

Why the main menu stayed under 60 fps (hardware numbers, `Y` isolation modes): the scene build takes about 6 ms, but sending
the vertices to the TA with the store queues took about 9 ms of CPU (about 4000 vertices, 2 us each: the CPU waits for the TA).
The BIOS builds each list in RAM and sends it by DMA (`km_ta_list_init`, 0x8C0DA614: DMA channel 2 to 0x10000000), so the CPU is
free meanwhile. The build now uses KOS's vertex DMA mode (`GFX_VERTEX_DMA`, `pvr_set_vertbuf`, 1 MB for the translucent list, 128 KB
for the opaque one; a full buffer drops the rest of the frame instead of overrunning it). The CPU sorter costs 15 ms more (30 fps).

## The BIOS CD player (engine)

Not a screen of its own any more (the menu is made for GDEMU and such, there is no audio CD to play): the music screen below is built from it.

`bios_engine/bios_cdplayer`: the Music screen as `music_screen_update` (0x8C018BC8) builds it: BACK (0x1110 at
-19.53, -14.84), the five buttons 0x1301..0x1305 (scripts 0x17..0x1B), the disc 0x1200 (script 0x1C, shown and
spinning as after the drive's "disc ready" event), the repeat indicator 0x1340 (script 0x47) and the readout
0x1310..0x1319 (scripts 0x2A..0x33: TRACK, two digits, TIME, colon, (h)mm:ss as digit models 21..30, the hundreds
of minutes hidden at 0). Cursor: the BIOS table 0x8C038610 (left / right wrap, start on Play / Pause); the selected
button gets var0 = 1 (its script lights it and plays its motion), BACK var0 = 1 while selected. A on a button makes
it jump (var1 = 1) with the confirm sound, as the BIOS buttons do; nothing is played. B or A on BACK leaves.
Preview: `bios_preview dc_boot.bin out.ppm 120 <cursor> -13` (`BIOS_PREVIEW_NODISC=1`: empty drive).

## Music: songs and web radio

The main menu's Music icon opens it. It lists the songs of the menu disc first and, with Online features on, the web radio's stations.

Songs: the console sees only the disc image that is mounted, not the files on the GDEMU's SD card, so the Card Manager puts the MP3 files of
the card's `MUSIC` folder into the menu disc when it saves (`Core/Audio/MusicFolder.cs`, tested in `GDMENUCardManager.ScraperTests`):
`MUSIC/xxxxxxxx.MP3`, named by the CRC32 of the sound (a star stays with its song), without tags and pictures, and `MUSIC/MUSIC.LST` with a
line for each: file, seconds, folder, artist, title, tabs between, ASCII. 999 songs, 48 folders, 1 GB with everything else on the menu disc.
`radio_list.c` makes a genre of each folder ("My music": the ones in none), `radio.c` plays them (`serve_song`: the file into the same ring;
at its end silence follows until the last sample was heard, then RADIO_ENDED), `urd_tick` goes on to the next one on every screen. Shuffle is
in More (not saved). No network is needed. Test: `test/radio_play_test.sh` compares what would be heard with the file.

The songs are a track of the menu disc of their own (2026-12-25), so that a save does not write up to a gigabyte again: 3 data (the directory),
4 sound, 5 songs, 6 sound, 7 the menu's files; without a MUSIC folder the disc is as before (3 data, 4 sound, 5 files). The file does not depend on
its place on the disc. Its first sectors (`MUSIC.IDX`, written last) hold its contents and a key of the MUSIC folder (names, sizes, times of the
MP3s). When the key is still the same, `Manager.GenerateMenuImageAsync` only makes the other tracks and `CardSaveTransaction` (`Menu.Keep`) moves
the file from the old menu's folder into the new one, between the two renames of the folders; an interrupted save is finished at the next start
(`SaveTests.cs` stops it at every step; the journal is version 2 meanwhile, so an older program leaves it alone). `MusicTests.cs` reads such a disc
back as the console does, and it runs in Flycast. **Not tried on a GDEMU**: three data tracks are in no Dreamcast game.

Songs also come from the `MUSIC` folder of the serial SD card (`music_sd.c`): plain MP3s, no Card Manager; its folders, one level deep, follow the
disc's in the list, loose files are under "SD card". Artist and title are from the file name ("03 - Artist - Title.mp3"), the length is not known.
At most 600. The port is shared with the W5500, so the file is read half a ring at a time (4 s of 128 kbit/s), and a tag with a picture is jumped
over. The list is made again when the card came or went and nothing plays.

The screen (`ui_radio.c`) is the BIOS's CD player without its digits (removed 2026-12-26 with the number of the station, the bit rate and the
four button hints beside the disc: the owner wants it calm). The buttons are list, Previous, Play / stop, Next and More (three dots, the
owner likes them). The list: genres, then stations, L/R a page, Left/Right the next letter, Y a star (16, kept in EXTENDED.SYS, `netprefs.c`).
The star's button (Y) is right of the disc. Over the buttons: the File screen's
gauge (`up_gauge`) for how far a song is, from the list's button to Next (the middle of the screen), and over More the time.
The top is a dial in the glass of the player's buttons (`bscene_draw_glass`: the dome of model 9 with its mirrored picture, its quarters moved
apart; green as a selected button while the dial has the cursor), with black text as the buttons' pictures (the dark display in it is gone since
2026-12-26). Its pointer is the date editor's green triangle (`bscene_draw_pointer`, model 35, solid here), standing out above the glass.
Up goes to the dial, Left/Right turn it, the station it rests on plays.
Y stars the station, X opens More as the fifth button does (favorite, shuffle, full screen visualizer, which one, volume), START the Internet, B leaves. It plays on in the other screens until a game starts (`launch.c`, `leave_disc`).

- Stations: `backend/radio_stations.inc`, about 3200 plain http MP3 streams collected by enfilade for his dcplaya
  (https://github.com/enfilade99/dcplaya, `tools/gen_radio_stations.py` makes the file). Own ones: `RADIO.M3U` in `OPENMENU` on the serial SD card
  or on the menu disc (M3U, dcplaya's `/http/` lines too).
- `backend/radio.c`: one thread receives into a 128 KB ring, one decodes (minimp3, CC0; 2.8 ms for 26 ms of 128 kbit/s stereo in
  `tools/sh4_cost`'s model) and writes 16 bit sound into the last two channels' ring of 0.7 s (`backend/aica_pair.c`, which bgm.c uses as well: one
  of the two plays). It starts with 2.5 s received, connects again by itself, and stops cleanly instead of repeating when the network is late.
- `backend/radio_proto.c`: redirects, M3U and PLS answers, chunked bodies, the song titles (`Icy-MetaData`).
- The CD in the middle goes while music plays and the visualizer has its blob there (`draw_disc`; `DISC_NEVER` 1: never a CD).
- The rings the sound makes on the water can be switched off (`np_rings`, off on a new install): More > Sound rings on water, or Settings > Display > Sound rings.
- Visualizers: `radio_vis.c` (portable, drawn through a `bscene_sink`), 7 of them, all on the BIOS's water. (Until 2026-12-26 there were 28 more
  after dcplaya's, tunnel to blocks; the owner had them removed. A kept choice still counts them: `FIRST` in `visuals.c`.)
  Left/Right the next one, X lets them change every 40 s, A play/stop, Up/Down volume, B back; the choice is kept (`np_visualizer`). The texts
  go away after 4 s and come back with a button or a new song.
  Their surface is the BIOS's own picture of the waves (GBIX 7, read from the ROM at run time, `gfx_wave_picture`), mirrored at the edges and drifting slowly.
  Behind the menu (`visuals.c`, `draw_background` in `ui_bios.c`): while the radio or BGM.ADP plays, the chosen one takes the place of the waves
  on every screen, on the background's own colours and at 60 %; the waves come back 3 s after the sound ends (0.6 s of changing over). It is
  put farther away than every menu object (1/w 0.000015 to 0.0022, the menu starts at 0.0025), so the gradient and KOS's background plane move
  back for it (`gfx_set_ground_far`). Not with an audio CD: its sound goes from the drive to the sound chip, the CPU never sees it.
  `backend/heard.c` (filled by `radio.c`, and by `bgm.c` through `adpcm.h`) gives the sound at the chip's place in the ring, not at the decoder's (0.7 s ahead). 1024 samples, one FFT a frame, bands of equal
  width in octaves; the scale follows the loudest of the last seconds. CPU a frame with everything, in `tools/sh4_cost` (`run.sh ... "v0 v1"`):
  see below.
- Ripples (1, the default: with the rings off it is the BIOS's own water) are rings on the BIOS's own waves. Ripples and tunnel (2, in the water's colours; 3 in colours) are the same rings:
  after 20 s, on a beat, the camera goes up and over the water until it looks straight down (`rv_over_water`; `vs_draw_waves` puts the corners of
  the BIOS's water back into space by their 1/w and turns them the same way, the clouds go), then the middle sinks and the water is the wall of
  the tunnel; and back again, 8 s each way. The wall of 2 is the BIOS's picture over the ground's colour in the BIOS's own mixture, the ground
  as the PVR's offset colour. The far end of the tunnel is closed and has the deep's colour (`deep`, `tube_end`): the ground's in 2, a dark one
  in 3. About 4 ms. Water pulse (4), Water helix (5) and Water objects (6),
  `blob_draw`: a dome of water comes up through the surface (what is below the waterline is laid flat on it), pulls the water up at its foot, tears
  off and floats as a drop one can see through (its far side is drawn first). It is one skin of 20 x 32, and every form is a place for each of
  its points, so all of them flow into each other: Pulse's spikes (they are the music's: soft music or silence and it is round, and it is round
  for 5 of every 16 s), a helix of two ridges, and star, ring, cube and knot. Water, all of them (7): the tunnel, then the blob
  with all its forms, and so on. Changing the visualizer fades one out and the next in (`vs_choose`, 0.5 + 0.7 s). More > Controllers on blob (off at first,
  `np_around`): the controllers and memory cards that are plugged in, four and eight at most, go round the blob on a leaning ring, each port's cards
  beside its controller (`around_draw`; `plugged_tick` in ui_bios.c looks twice a second, `vs_plugged`). They come when the drop has torn off and go
  when it falls back; plugged in or out they grow or shrink. With one controller and card about 7 ms with the blob, with all twelve 11. At 60 frames a second the spectrum is taken every other frame (`listen`).
- The screensaver with music (`rv_lights`, `ss_draw`): the BIOS's is six balls of light (300 / distance - 20, at most 160) added up on the corners
  of a coarse net over a nearly black screen. While music plays there are other pictures done the same way on a net of 30 x 22: the BIOS's balls as
  bright as their part of the sound, bars, wave, beat rings, orbit, mirrored bars, dots; 28 s each, one turning into the next. It comes after the
  time in Settings > Display > Screensaver (Off, 1 to 30 minutes; the BIOS's 10 is the default; `np_saver_minutes`), without the second wait on a
  dimmed screen that there is without music; the radio's More has a row that starts it.
- Not possible: https stations, AAC, Ogg. The screen says which.
- Tests: `test/radio_test.c` and `test/radio_vis_test.c` (CI), `test/radio_play_test.sh` (the real player with real sockets against `test/radio_server.py`, a simulated sound
  chip, compared with the MP3 sample by sample), `test/gfx_host/ui_shot.c` (pictures of the screen).
Not run on a console yet; the sound output is the way bgm.c plays, which has not been heard either.

## Performance test

Settings > Other > Performance test runs a fixed script (`bench.c`) through every screen twice: the same keys at the same
frames each time, so runs on different builds compare. Each step settles for 45 frames (not measured; the serial lines of
the previous step are written then) and then measures every frame: frame time (fps, dropped frames = longer than 1.5
refreshes, worst, 50/95/99th percentile), CPU busy share (frame time minus the wait for the PVR and the display), logic,
build, wait, GPU and TA time, vertices, triangles, headers, picture loads and text uploads, and heap / video RAM before
and after. `OM bench begin` is written before each step so a crash dump or a hang can be placed. START stops it. The
debug overlay is switched off for the test. `tools/serial_capture.py --bench <log>` makes a markdown report from a
capture or a DreamPi log (leak check across the two runs, slow frames, crash location). Host test: `test/bench_test.c`.

## Debug overlay (removed from the main menu)

The fps overlay and its log page (X, then B on the main menu) are no longer reachable: the frame rate holds 60 fps and
the buttons are free again. The code is kept (`show_debug` in ui_bios.c is always 0, `dbglog.c` still records every
frame longer than 1.5 refreshes); numbers now come from the performance test above.

## Frame rate work (2026-11)

Measured frame by frame in flycast with the performance test (TEST builds that write the results to the A2 card).
Result: no dropped frame in the main menu, game list, information screen (Y), file grid or Internet screen. Left: one
frame when returning to the main menu from Settings or File (the scene build, about 13 ms) and one when opening a
card's file page (logic about 7 ms plus its text).

- Draw cache: a state is kept only after 3 frames in a row (`seen_before`, `SEEN_RUN`); the cache no longer empties
  itself every 17 to 25 frames (the main menu's hitch). The CPU depth sort is a radix sort instead of `qsort`.
- Case and disc pictures (`gfx.c`): hinge, spine base, spine text, generic cover and pill are made from tables, with
  output byte-identical to before (host-compared). A spine uploads only the rows under its text. All of them, and the
  feature icons, are made at start-up (`gfx_prewarm_case_pictures`, `fi_prewarm`).
- Game list case: `BMODEL_LCASE_*` is the full case less its back triangles, with the spine drawn as a flat colour of
  the case's spine label (PAL blue, black, white). Only the front picture is needed. The full case (spine and back
  pictures) is made step by step while the list rests on a game (`gfx_case_prepare`), so Y opens without a hitch.
- Internet screen: the expansion port is probed at start-up (after `gfx_init`, at most 1.5 s, boot mark `probe`) when
  the Internet icon is on, so its first half second no longer stutters.
- Twin replay (main menu fly-in) keeps strips instead of single triangles.

## Popups in front of the game list

`draw_popup` and `draw_window` (ui_bios.c) are drawn over everything by `gfx_set_on_top(GFX_TOP_POPUP)`, whatever the depth
of the list, its case or the memory cards. Their button hints are the flat ovals of `ui_buttons.c`.

## Popup frame colours (rule)

Every popup, keyboard and window panel takes the colour of the main-screen icon label of the screen it belongs to,
as the BIOS does: Play orange, File green, Music and Internet blue, Settings magenta/red. Never reuse another
screen's colour. In code: `screen_accent()` in ui_bios.c, `BMENU_ACCENT_*` in bios_menu.h, and
`scene.object_panel_accent` for popups built from the BIOS popup panel (script 5), as ui_internet.c does.
