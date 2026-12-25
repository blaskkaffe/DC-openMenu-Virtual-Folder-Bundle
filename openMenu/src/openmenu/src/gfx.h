/*
 * gfx: PVR backend for the BIOS-style menu. Uploads ROM textures on demand, draws
 * the triangles produced by bios_scene, and renders text with the BIOS font into
 * small textures.
 */
#pragma once

#include <stdint.h>

#include <bios_rom.h>
#include <bios_scene.h>

/* Initialise the PVR. `rom` may be NULL (then only text and flat colours work). */
int gfx_init(const bios_rom* rom);

/* One frame: gradient first, then everything drawn through gfx_sink()/gfx_text()
 * goes into the translucent list. */
void gfx_begin_frame(uint32_t top_argb, uint32_t bottom_argb);
/* Before gfx_begin_frame(): 1 puts the gradient much farther back, which makes room for 3D things between it and the menu. */
void gfx_set_ground_far(int on);

/* What is drawn from now on goes over what is drawn before it, at a level: GFX_TOP_MARK a flat mark on a 3D model,
 * GFX_TOP_POPUP pop-up windows over a screen's 3D objects and labels, GFX_TOP_SHEET a sheet over those, GFX_TOP_CURSOR the pointer and the screensaver over
 * everything; GFX_TOP_NONE back to normal. In both PVR sort modes (no depth test; lifted in depth). Off at each
 * gfx_begin_frame(). */
enum { GFX_TOP_NONE = 0, GFX_TOP_MARK, GFX_TOP_POPUP, GFX_TOP_SHEET, GFX_TOP_CURSOR };
void gfx_set_on_top(int level);
/* Everything from now on is drawn `dy` pixels lower (the Internet sheet sliding down). Off at each gfx_begin_frame(). */
void gfx_set_shift_y(float dy);
void gfx_end_frame(void);

/* How the PVR orders translucent polygons from the next gfx_begin_frame() on: 1 = autosort (sorted per pixel by
 * depth, as the BIOS draws its menus; needed where the parts of a 3D model overlap), 0 = presort (blended in the
 * order they are sent, cheaper). The default comes from GFX_PRESORT. Returns the mode that will be used: where the
 * build cannot switch (no KOS source tree found), the default. */
int gfx_set_autosort(int on);
int gfx_autosort(void);

const bscene_sink* gfx_sink(void);

/* Replace the "Dreamcast" logo of the header bar by a .PVR file (GBIX optional, 16-bit
 * twiddled / rectangle / VQ, no mipmaps). The picture is stretched over the logo's area,
 * which is 4:1: 128x32 is the natural size. Returns 0 if the file was found and used;
 * otherwise the BIOS logo stays. */
int gfx_load_logo(const char* path);

/* The header logo follows the online mode (the BIOS logo only: a LOGO.PVR of your own is left as it is): 0 the normal logo, 1 "Now!" added
 * behind it (connected to Dreamcast Now!), 2 the logo cropped to swirl + D with "CNET" after the D (mode 3 no longer exists). The extra
 * pictures of modes 1 and 2 are drawn by gfx_logo_badge(), once per frame on the main menu. */
void gfx_set_logo_mode(int mode);
/* Dark mode: the header bar is dark grey, so the BIOS logo's wordmark (and CNET / Now!) are drawn light (a LOGO.PVR of your own is left as it is). */
void gfx_set_dark(int dark);
/* The letters of modes 1 and 2 ("Now!" orange / blue, "CNET", light and dark bar), made from the masks in logo_letters.inc: nothing is read from the disc. */
void gfx_load_logo_texts(void);
/* Which pictures exist: bits 0 "Now!" orange, 1 "Now!" blue, 2 "CNET" (for the debug line). */
int gfx_logo_texts_loaded(void);
void gfx_logo_badge(void);
/* A sink that only loads the textures of what is drawn into it (see bmenu_prewarm). */
const bscene_sink* gfx_warm_sink(void);
/* The case and disc pictures the game list makes from the ROM (the NTSC inner labels, the PAL pill, the generic covers and discs),
 * made at start-up so the first case or disc of each kind does not stall its frame. */
void gfx_prewarm_case_pictures(void);
/* Reads the tables of the art DATs now (before the menu shows) instead of when the game list first opens. */
void gfx_preload_art_index(void);

/* Triangles submitted since gfx_begin_frame(). */
unsigned gfx_triangles(void);

/* Text of the label objects (icon names, header...) by script object id. */
void gfx_set_label(uint16_t obj_id, const char* text);

/* Draw `str` with its top-left corner at (x, y). Strings are cut to 42 characters.
 * `shadow` is ignored: the BIOS glyphs carry their own shade. */
/* While on, only text over everything (gfx_set_on_top) is drawn: a large window keeps the video memory for its own lines. */
void gfx_text_front_only(int on);
void gfx_text(const char* str, float x, float y, float z, uint32_t argb, int shadow);

/* The same, scaled (the debug pages). */
void gfx_text_scaled(const char* str, float x, float y, float z, uint32_t argb, float scale);

/* Flat translucent rectangle, plain or with rounded corners of radius r. */
void gfx_rrect(float x, float y, float w, float h, float r, float z, uint32_t argb);
/* The app's standard panel: the row bars' corners (see gfx.c), colour argb (normally BSCENE_PANE_ARGB). */
void gfx_pane(float x, float y, float w, float h, float z, uint32_t argb);
/* A plate as the bar at the top of the BIOS's File screen (measured there: a 5 px lighter edge at the top, a darker one at the foot, the
 * panel's corners): every box of our own that holds text. argb is the face, GFX_PLATE_ARGB the BIOS's (see-through). */
#define GFX_PLATE_ARGB 0xB22B2A47u
void gfx_plate(float x, float y, float w, float h, float z, uint32_t argb);
void gfx_rect(float x, float y, float w, float h, float z, uint32_t argb);

#define GFX_CHAR_W 11 /* BTEXT_ADVANCE: pixels per character (a space is 8) */

/* Counters for the debug overlay, collected since the previous call (which zeroes them). */
typedef struct gfx_stats {
    unsigned wait_us;      /* time spent waiting for the previous frame to finish rendering */
    unsigned render_us;    /* the PVR's rendering time of the frames (pvr_stats rnd_last_time) */
    unsigned ta_us;        /* time spent handing the vertices to the TA (pvr_prim) */
    unsigned vertices;     /* vertices sent */
    unsigned art_loads;    /* pictures the loader thread finished */
    unsigned art_us;       /* ... and the time it needed for them */
    unsigned text_uploads; /* text pictures made */
    unsigned headers;      /* texture / state changes sent to the PVR */
} gfx_stats;
void gfx_stats_take(gfx_stats* out);

/* Width in pixels of a string as gfx_text() draws it. */
int gfx_text_width(const char* str);
#define GFX_LINE_H 32

/* Game art from ICON.DAT / BOX.DAT. Row discs: bind the product of each visible row (slot as in
 * bios_list) and the renderer puts its icon on the disc label. */
void gfx_art_bind_row(int slot, const char* product, int pal);
/* Box art of a game as a textured rectangle (a blank frame while it loads or if there is none). */
void gfx_art_box(const char* product, float x, float y, float w, float h, float z);

/* The front picture of the built-in models of bios_models.h (the jewel cases): box art of `product`,
 * or plain white when empty or not found. The back picture is white until something is placed there. */
void gfx_model_bind_front(const char* product);
/* The title and product code of the game the CD case shows, for its spine label. */
void gfx_model_bind_title(const char* title, const char* product);
/* While the game list rests on a game: makes, one step per call, what the information screen (Y) needs for its full case (the
 * spine label of the case kind and of the game, the BACK.DAT and SPINE.DAT pictures), so opening Y draws without making
 * anything. `model` is the case (full or list). 1 once all is there. */
int gfx_case_prepare(int model, const char* product, const char* title);

/* Start loading a game picture before it is needed (box = 1: box art, 0: disc icon), so it is there when the
 * row or case shows it. Returns 1 once the picture is in video memory or known to be missing, 0 while it loads. */
int gfx_art_prefetch(const char* product, int box);
/* The box front's band at its left edge (the US covers'): -1 not loaded yet, 0 none to tell, 1 white, 2 black */
int gfx_art_front_band(const char* product);

/* Game list row `slot`: show its title through a window of `window_px` pixels, moved left by
 * `offset_px` (a scrolling title). window_px 0 shows the title as it is. */
void gfx_set_row_scroll(int slot, int window_px, int offset_px);

/* 16:9 mode: everything but the background gradient is squeezed to 3/4 of its width around the
 * centre of the screen, so a wide TV that stretches the picture shows it in proportion. */
void gfx_set_aspect(int wide);

/* Small pictures made at run time, e.g. the icons of files on a memory card. gfx_dyn_create() copies a
 * w x h ARGB4444 picture into video memory and returns its id (-1 if there is no room); free them when
 * the screen that uses them is left. gfx_image() draws one as a rectangle. */
int gfx_dyn_create(const unsigned short* argb4444, int w, int h);
/* The same for a compressed picture without holes: 256 blocks of 2 x 2 RGB565 texels, and which block goes where (twiddled). */
int gfx_dyn_create_vq565(const unsigned short book[1024], const unsigned char* index, int w, int h);
/* The BIOS's picture of the waves in grey, to be coloured by what it is on: a new picture as from gfx_dyn_create(). */
int gfx_wave_picture(void);
/* The background's waves (ROM picture 7) in another colour: every pixel through recolour(index, argb), index 0 the picture as it is. Costs
 * something only when the index changes. */
void gfx_set_wave_recolour(int index, uint32_t (*recolour)(int index, uint32_t argb));
void gfx_dyn_free(int id);
void gfx_dyn_free_all(void);
void gfx_image(int id, float x, float y, float w, float h, float z);
/* A picture of any size, padded to the power of two sizes the PVR needs; *u1, *v1: how much of the padded texture it covers. */
int gfx_dyn_create_pow2(const unsigned short* argb4444, int w, int h, float* u1, float* v1);
/* A picture on any four corners (top left, top right, bottom left, bottom right): turned or skewed by the PVR. */
void gfx_image_quad(int id, const float x[4], const float y[4], float u1, float v1, float z);
/* The same picture multiplied by a colour (a grey picture takes the colour); 1 when `id` is a picture that is in video memory. */
void gfx_image_tint(int id, float x, float y, float w, float h, float z, uint32_t argb);
int gfx_dyn_valid(int id);
/* Shows picture `dyn` on texture 0 of every model that uses texlist `texlist` (the pictures on the CD buttons), so it sits in the model and moves
 * with it. dyn < 0 takes the override away. */
void gfx_decal_override(int texlist, int dyn);
