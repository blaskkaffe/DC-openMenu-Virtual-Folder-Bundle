# CLAUDE.md

Notes for working on this repo (openMenu virtual-folder bundle, "NewOpenMenu" BIOS-style menu). Work happens on
the `dev` branch; `main` is the release line. Commit and push to `dev` when a change is finished.

## Layout
- `openMenu/src/bios_engine/` portable engine (Ninja models, script VM, scene, game list `bios_list.c`, pages, CD player).
- `openMenu/src/bios_rom/` reads the BIOS ROM dump. `openMenu/src/openmenu/src/` the app (`ui_bios.c` screens, `gfx.c` PVR backend).
- Vision: `openMenu/PROJECT_BRIEF.md` (the owner's consolidated brief: ideas and roadmap, not a statement of what exists). `ROADMAP.md` checks it against the code.
- Docs: `openMenu/NEWMENU.md` (design, per screen), `ROADMAP.md` (project brief vs code), `TEST_CHECKLIST.md` (hardware results, the user's notes: do not overwrite their measurements).

## Preview without hardware
`bios_preview` is not in CMake; build by hand (needs `dc_boot.bin`, MD5 e10c53c2f8b90bab96ead2d368858623, from the user):
```
cd openMenu/src
gcc -O2 -o <out>/bios_preview bios_engine/tools/bios_preview.c bios_engine/src/*.c bios_rom/src/*.c -Ibios_engine/include -Ibios_rom/include -lm
<out>/bios_preview dc_boot.bin list.ppm 60 <selected row> -3     # game list; BLIST_SLOTS=n, BLIST_DISC=n
```
Engine test: same gcc line with `bios_engine/test/bios_engine_test.c`, run `./t dc_boot.bin`. Changes that must not alter the
output (clean-ups, speed): `bios_engine/tools/scene_dump.c` prints every triangle the scene code sends and
`openmenu/test/gfx_host/gfx_host_test.c` everything `gfx.c` would send to the PVR (stand-in KOS headers in `gfx_host/kos`; this
also compiles `gfx.c` on the host). Both need no ROM: run before and after, `cmp` the two outputs (build lines in the files). The preview draws text as outline boxes and
has no right panel; real text/art only on the PVR path (hardware).

## Game list (current state, see NEWMENU.md "Game browser")
- One box, fixed height 73.5-350.5 px, 7 lines (`UIL_VISIBLE`, engine max 13). Corners keep the single-row radius (y-growth in `bios_scene`).
- Disc and lit pill only on the selected row. Multi-disc number = 3D digit models at the CD's bottom right (`disc_number`).
- Favorites: `favorites.c/.h` (1.7.1 has none; own file, not OPENMENU.SYS: SD `EXTENDED.SYS` + memory card `EXTENDED.SYS`). Host-tested logic (pack/unpack, VMS wrap, crc); the card/SD I/O and UI are not compiled or run.
- Bottom row: Recent, Favorites (popup), Folders (top of tree), Sort (cycles A-Z / Year / SD order, `sf_sort`), Group (placeholder). Code in `ui_bios.c` (`button_text`, `cycle_sort`), order in `gd_list.c` `folder_cmp`. The app side cannot be compiled in the cloud session (no KOS; gnu.org is blocked); the owner compiles and tests on their side. Code for it is checked only with stub harnesses, so expect compile fixes after changes there.
- Serial VMU: `serial_vmu.c/.h` is Derek's 1.7.3 flow and wording (his `ui_menu_credits.c`, region Serial_VMU), with the front end's window lines built in it. Host test: `test/serial_vmu_test.c` (command in the file, also in CI). Deliberate differences: the copy runs on a thread, "Retry detection" really looks for the card again, and the save browser (File screen) is ours. As in 1.7.3 a skipped backup is overwritten by the next game start without a question.
- 1.7.3 features (KOS222): `launch.c` (CodeBreaker, `launch_exit_to_bios`, VM2 "openmenu"/"DCBIOS" IDs), windows in `ui_bios.c` (`draw_window`, `win_*`: warnings, Exit to BIOS, cheats, Save/Load), rows that come and go in `ui_settings.c` (`ROW()`, `uis_row_key`), clock storage in `openmenu_savefile.c` (1.7.3's checks plus the BIOS's language/sound/autostart bytes), saves go to where the settings came from (`savefile_save_home`).
- Background music: `backend/bgm.c` plays BGM.ADP on AICA channels 62/63 programmed from the SH4, because the BIOS's sound driver is running and KOS's cannot be loaded next to it. Never heard yet: not run on hardware.
- Web radio: `ui_radio.c`, `radio_vis.c` (visualizers; `visuals.c` puts them behind every screen while music plays, `backend/heard.c` is their sound), `backend/radio*.c`, `backend/aica_pair.c` (NEWMENU.md "Web radio"). Pictures of a screen without a console: `test/gfx_host/ui_shot.c`.
- Frame cost: `openMenu/tools/sh4_cost/` (instructions and cache misses per function with the console's compiler; NEWMENU.md "Cache misses"). The data cache is
  16 KB and direct mapped: never keep per-item values in parallel arrays of 16 KB.
- The console's compiler is in Ubuntu: `apt install gcc-sh-elf libnewlib-sh-elf-dev` (GCC 13.2, `-m4-single -ml -matomic-model=soft-imask`); with a KOS 2.2.2 clone's
  headers every app file compiles here, only linking needs CI.
- Syntax check without the KOS toolchain: `apt install gcc-sh4-linux-gnu libnewlib-dev`, a KOS 2.2.2 clone, then `sh4-linux-gnu-gcc -fsyntax-only -ml -nostdinc -Uunix -U__linux__ -Ulinux` with KOS's include folders, gcc's own and `/usr/include/newlib`. Finds nearly everything CI's compile finds.
- Online ("never connects", modem/serial/W5500 all tried): not diagnosed. Compared with main (`git diff origin/main HEAD -- openMenu/src/openmenu/src/backend/dcnow_net.c`): the engine is main's plus a serial-cable path that probes the serial port before the modem dial. Changes so far (untested): Auto-Connect starts after gfx/sound init, adapters connect on opening Internet, failure reason/advice shown. W5500 is in no engine. Needs the failure text from the owner.
- Player list sources (`backend/dcnow_fetch.c`): direct. DCNow! from `dreamcast.online/now/api/users.json`, DCNET from `dcnet.flyca.st/status/api/users` (connected) and `/players` (in a game), parsed by `backend/dcnet_parse.c` (host test `test/dcnet_parse_test.c`; `/games` is parsed too but not shown yet). Plain HTTP only (no TLS on the console): if the DCNET host answers with a redirect to HTTPS the list shows DCNow! only and a status line says so. The DreamPi add-on integration is removed (see ROADMAP.md, last section); the serial cable / modem dial to a DreamPi is still a connection way. Tip from enfilade (dc99): dc99.net/online/dcnet_status.php merges the same endpoints. The `/players` entry fields were never seen (the list was empty), the parser reads userName/username/name/player and gameId/game/gameName/title tolerantly.
- Internet screen (`ui_internet.c`): four pages (Online, Play, Events, Settings) on the CD buttons; A acts, Y stars, START switches the page's list (Play: the game's network), X connects. Settings > ISP settings (editor in the screen), Network test (`backend/net_test.c`). Saved Internet settings and stars: `netprefs.c` (tail of the EXTENDED.SYS payload, host-tested `test/netprefs_test.c`; favorites file is 4 card blocks now). Events: `event_phase.c`. Way to the network: `backend/netsel.c` (Auto = BBA, LAN, W5500, serial cable, modem; `dcnow_net.c` `run_chosen` probes in that order), W5500: `backend/w5500.c` (host test against a chip model) and `w5500_net.c` (KOS netif on the `scif_spi_*` pins). SD card and W5500 on the same pins (a DC-PicoLink serves both): `w5500_net_share_with_sd` hooks every SD block access (`sd_savefile_set_bus_hooks`): the W5500 socket is closed and the bus is the SD driver's meanwhile, the receive thread reopens it 300 ms after the last access (the cable only takes SD commands while the socket is closed). The ISP editor does not write the flash. News from `news_fetch.c`/`news_parse.c` (parser host-tested, page markup never seen). `ui_internet.c` is syntax-checked on the host (`gcc -fsyntax-only` with a stub `arch/timer.h`, include paths of openmenu_shared/settings/bios_engine/bios_rom and external/crayon_savefile), the rest of the app side is not compiled here; a KOS clone for header reading is possible (`git clone --depth 1 https://github.com/KallistiOS/KallistiOS`) but its headers do not compile against the host's libc.
- Main menu top bar: `update_clock` in `ui_bios.c` draws the clock (`clock_header_text` in `clock_math.c`, host-tested with `test/clock_test.c`) and, in the row above it in the same font, a connection lamp and "DCNow! n DCNet n" (`online_header_get`, `online.c`). Letters/AM/PM glyphs are generated by `tools/gen_clock_letters.py` into `bios_engine/src/bios_clock_letters.inc` (the ROM font has digits only). The clock is written as the real BIOS does (format_datetime_string 0x8C01BAE0): 24 hour, the date by the BIOS language (Japanese YYYY/MM/DD, English MM/DD/YYYY or DD/MM/YYYY on a PAL console, German DD.MM.YYYY, French/Spanish/Italian DD/MM/YYYY). Derek's shared Clock setting (sf_clock: On (12-Hour), On (24-Hour) the default, Off) is kept for compatibility: 12 hour shows AM/PM with a two digit year, Off hides the clock (the counts stay). The other addition: the .beat setting (FORK_FLAG_BEAT, Settings > Clock and date > .beat time; drops the year and appends .NNN, needs the Online time sync zone) and the player counts. Rendered on the host with the real engine code; the app side is not compiled.
- Header logo follows the online mode: `gfx_set_logo_mode` / `gfx_logo_badge` in `gfx.c` (not with a custom LOGO.PVR), "CNET" (grey, drawn after the BIOS logo's own D) and "Now!" (orange / blue, chosen by the swirl's hue) are inside the program, no files on the disc: `logo_letters.inc` holds the coverage masks, `gfx_load_logo_texts` builds the pictures (soft edges baked in for the light bar, flat for the dark bar, drawn untinted); the masks are made by `openMenu/tools/gen_logo_text.py` (hand-drawn outlines in the style of the Dreamcast typeface, no font data; that typeface is personal-use only and must not be copied, it was only a visual guide). DCNET mode crops the ROM logo to swirl + D (texture columns < 46) at run time (nothing of it is stored in the repo). PVR textures must have power-of-two sizes (64x32 and 128x32 here), mode chosen every frame by `update_logo_mode` from `online_header_get` (0 normal and while connecting, 1 Now!, 2 DCNET; the turning swirl was removed) (`network` from `dreampi_link_network()`). Composition checked on the host with the real ROM logo; the gfx code is not compiled. Header logo screen rectangle (measured on the preview): x 27..165, y 28..61.
- Dark mode (Settings > Display): the background palette dims (`bg_palette.c`), the header bar turns dark grey (`bscene.header_bar_argb`: the untextured polygons of header model 7), the clock text is white (`bsurf_clock_light`), the waves of the background take the hue of the chosen background colour and the dimming (`bscene_set_background_tint`, `bg_palette_wave_tint`: the ROM's clouds picture 7 is blue), and the BIOS logo's wordmark is drawn light (`gfx_set_dark`, built at run time). Host-rendered with `bios_preview` (`BIOS_PREVIEW_BG=n`, `BIOS_PREVIEW_DARK=1`, build with `openmenu/src/bg_palette.c -Iopenmenu/src`); the gfx and app side are not compiled.
- Worker threads (connection, fetches, time sync, DreamPi link) run at `PRIO_DEFAULT + 4`, below the menu, so Auto-Connect does not take frame time at start-up.
- Settings page icons (`bios_page.c`): only the selected row's icon animates (`icon_age`; BIOS icons by their motion from frame 0.5 with step 0.5, the others shrink to 70% and back in 60 frames by `icon_shrink`, like the BIOS ones); the VMU icon is ROM model 1 (the main menu's VMU, with LCD, motion 1) moved down by `icon_dy`. Host-rendered with `BIOS_PREVIEW_ICONS=20,21,22,23,24 bios_preview ... <row> -2`.
- Main menu icon models: `bmenu_set_icon_model` (the Music icon is the BIOS-style globe while Online is on; `bvm_obj.model_scale`, offset dx/dy and dz (40 back: behind the caption's pill), turns while selected, the caption text is anchored without the turn; preview with `BIOS_PREVIEW_GLOBE=<scale> GX= GY= GZ=`).
- Start-up order: `openMenu/BOOT_TIMELINE.md` (the first ten seconds, against the BIOS and KOS). Before the first frame: `bmenu_prewarm` (models/motions/textures via `gfx_warm_sink`), `gfx_preload_art_index`, the Clock extender write; Auto-Connect starts after the fade; the Serial VMU copy runs on a thread (VMU block I/O blocks for a vblank each in KOS); worker threads must sleep or yield, never spin (a woken menu thread only gets the CPU at the next tick or yield).
- `BVM_MAX_OBJECTS` is 128 (13 rows need it).

## Card Manager
- `GD MENU Card Manager/` is Derek's C# app (WPF + Avalonia, shared Core). Scraper: `Core/Scraper/` (ScreenScraper,
  libretro thumbnails, `TitleMatcher`, `ScrapeText`, `ArtScraper`), `InfoDatManager.cs`, `ScrapeWindow` in both UIs;
  doc `GD MENU Card Manager/SCRAPER.md`. Writes BOX/ICON, BACK.DAT, DISCART.DAT (fills DISC.DAT), META.DAT, INFO.DAT.
- No NuGet in the cloud session: build and test through `.github/workflows/build-card-manager.yml` (Windows: offline
  tests in `src/GDMENUCardManager.ScraperTests`, Avalonia build, WPF publish artifact). NuGet-free files (everything in
  Scraper/ but ArtScraper, plus InfoDat/MetaDat) compile locally with `apt install dotnet-sdk-8.0` and a project whose
  nuget.config clears the sources.
- ScreenScraper developer credentials are never committed (secrets SS_DEVID / SS_DEVPASSWORD, or the user's own).
- The Card Manager ships this repo's openMenu: `build-card-manager.yml` first runs `build-newopenmenu.yml`
  (`workflow_call`) and puts its 1ST_READ.BIN into `Core/tools/openMenu/menu_data` before packaging (the committed file
  there is Derek's 1.7.1; `build.bat` on a PC packs that one). The updater (`UpdateManager.DefaultRepo`) looks at
  this repo's releases, not Derek's.
- The Card Manager is Derek's 1.7.1 with this repo's changes on top (merged by three-way patch, not git merge: his
  openMenu sources must not come over). BOX.DAT/ICON.DAT in its menu_data are Git LFS files and still 1.7.0's: the
  cloud session cannot fetch or push LFS objects.

## Open items
- Hardware checks: title legibility at 7/9 rows, digits on a CRT, panel alignment with the box, fps, memory.
- Disc total ("2:4") is no longer shown anywhere; ask the user if it should come back.
- Brief says: favourite star and genre on the list rows, separate sort/group controls, X popup (cheats, disc, version, per-game network), Y screen text. Follow its button mappings and B hierarchy; mark hardware-dependent features as not working until firmware exists.
- See ROADMAP.md for the rest (favourites, genre, X popup, Y screen text, 60 fps).
