# Card Manager in the browser

The Card Manager as a website: plain HTML, CSS and JavaScript modules, no build step and no libraries. Games are never uploaded; the site
only delivers the page, the menu's files and covers.

| Where | What works |
| --- | --- |
| Chrome or Edge on a computer | Opens the SD card and works on it directly |
| Chrome on Android (132 or newer) | The same, if the phone lets Chrome open the card. Renumbering copies the games, which is slow |
| iPhone, iPad, Safari, Firefox | No access to the card: pick the files of folder 01, get a ZIP and a list of steps |

It does: list, search, rename, folders (up to six per game), covers, add, delete, renumber, write openMenu, export a list.
Images it takes: GDI, CDI, CUE/BIN of GD-ROMs (made into a GDI), CCD, MDS, and ZIP files with those.
Only in the desktop app: 7z, RAR and CHD, shrinking GDIs, region and VGA patches, the art scraper, themes.

Both apps work on the same card: this one writes the same `DISCDB.JSON`, text files and menu disc. A card that the desktop app was
interrupted on is sent back to the desktop app.

## Publishing

Run the workflow **Publish web Card Manager** (Actions). It builds this repo's openMenu, splits BOX.DAT and ICON.DAT into one file per game, tests
the page and pushes the site to the branch `gh-pages`. Once, by hand: Settings > Pages > Deploy from a branch > `gh-pages`, `/ (root)`.

## Files

- `js/iso.js` menu disc (GDI with ISO 9660), read and written; the same bytes as the desktop app's
- `js/dat.js` BOX/ICON/DISC.DAT and PVR pictures, `js/zip.js`, `js/disc.js` finds and names games, `js/card.js` reads, plans and saves a card
- `js/app.js` the page, `js/site.js` the menu's files from this site, `build.mjs` puts the site together

Saving can be interrupted at any point: `webcopy.tmp` marks a game that is not whole, `WEBMOVE.JSON` and the folder `WEBMOVE` a renumbering
that goes on when the card is opened again.

## Tests

```
node --test web/test/*.test.mjs                     # formats, plans, and a power cut after every single change to the card
node web/build.mjs /tmp/site && node web/test/ui.mjs /tmp/site /tmp/shots   # the page in Chromium (needs playwright)
```
