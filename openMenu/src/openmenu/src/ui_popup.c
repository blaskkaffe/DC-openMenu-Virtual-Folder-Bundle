/* ui_popup: see ui_popup.h. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "gfx.h"
#include "ui_buttons.h"
#include "ui_popup.h"

#define BAR_Z 0.65f
#define BACK_Z 0.6f

up_box
up_place(float width, float body, int foot, float cy) {
    up_box b;
    b.w = width;
    b.h = UP_HEAD_H + body + (foot ? UP_FOOT_H : UP_END_H);
    b.x = 320.0f - b.w / 2.0f;
    b.y = cy - b.h / 2.0f;
    if (b.y + b.h > 24.0f + UP_MOST_H) { /* the tallest ones keep the bottom of the screen free */
        b.y = 24.0f + UP_MOST_H - b.h;
    }
    b.y = floorf(b.y); /* the line under the title is one pixel */
    b.tx = b.x + UP_PAD;
    b.tw = b.w - 2.0f * UP_PAD;
    b.rows_y = b.y + UP_HEAD_H;
    b.foot_y = b.rows_y + body + 9.0f;
    return b;
}

static void
text_at(const char* text, float x, float y, uint32_t ink, float most, float z) {
    char cut[100];
    snprintf(cut, sizeof(cut), "%s", text);
    size_t n = strlen(cut);
    while ((float)gfx_text_width(cut) > most && n > 2) {
        n--;
        memcpy(cut + n - 2, "..", 3);
    }
    gfx_text(cut, x, y, z, ink, 1);
}

void
up_text(const char* text, float x, float y, uint32_t ink, float most) {
    text_at(text, x, y, ink, most, UP_Z);
}

void
up_title(float x, float y, float w, const char* title, const char* right, float z) {
    float room = w;
    if (right && right[0]) {
        const float rw = (float)gfx_text_width(right);
        gfx_text(right, x + w - rw, y, z, UP_FAINT, 1);
        room -= rw + 16.0f;
    }
    text_at(title, x, y, UP_INK, room, z);
    gfx_rect(x, y + 29.0f, w, 1.0f, z - 0.05f, 0x60FFFFFFu);
}

void
up_pick(float x, float y, float w, float h) {
    gfx_rrect(x, y, w, h, 5.0f, UP_PAGE_Z - 0.05f, UP_PICK);
}

void
up_star(float cx, float cy, float r, float z) {
    static const float at[11][2] = {{0.0f, -1.0f}, {0.235f, -0.324f}, {0.951f, -0.309f}, {0.380f, 0.124f}, {0.588f, 0.809f}, {0.0f, 0.4f},
                                    {-0.588f, 0.809f}, {-0.380f, 0.124f}, {-0.951f, -0.309f}, {-0.235f, -0.324f}, {0.0f, -1.0f}};
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    for (int i = 0; i < 10; i++) {
        bscene_vtx v[3];
        memset(v, 0, sizeof(v));
        for (int k = 0; k < 3; k++) {
            v[k].x = cx + (k ? at[i + k - 1][0] * r : 0.0f);
            v[k].y = cy + (k ? at[i + k - 1][1] * r : 0.0f);
            v[k].invw = z;
            v[k].argb = 0xFFF0D040u;
        }
        gfx_sink()->strip(gfx_sink()->user, v, 3, none);
    }
}

void
up_head(const up_box* b, const char* title, const char* right, const char* keys) {
    up_title(b->tx, b->y + 11.0f, b->tw, title, right, UP_Z);
    if (keys) {
        ub_line(keys, b->tx, b->foot_y, UP_Z, UP_FAINT);
    }
}

void
up_frame(bscene* s, const up_box* b, uint32_t accent, const char* title, const char* right, const char* keys) {
    bscene_draw_panel(s, b->x, b->y, b->w, b->h, accent, gfx_sink());
    gfx_rect(b->x + 5.0f, b->y + 5.0f, b->w - 10.0f, b->h - 10.0f, BACK_Z, 0x90101014u); /* the panel is see-through: less of what is behind it */
    up_head(b, title, right, keys);
}

void
up_bar(const up_box* b, float y, float h) {
    gfx_rect(b->tx - 10.0f, y, b->tw + 20.0f, h, BAR_Z, 0x60FFFFFFu);
}

/* A small arrow with its point at x, pointing left (way -1) or right (1). */
static void
arrow(float x, float cy, float way) {
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    bscene_vtx v[3];
    memset(v, 0, sizeof(v));
    v[0].x = x, v[0].y = cy;
    v[1].x = v[2].x = x - 8.0f * way;
    v[1].y = cy - 6.0f, v[2].y = cy + 6.0f;
    for (int i = 0; i < 3; i++) {
        v[i].invw = UP_Z;
        v[i].argb = UP_INK;
    }
    gfx_sink()->strip(gfx_sink()->user, v, 3, none);
}

/* A tube: dark at its edges, bright in the middle. */
static void
tube(float x, float y, float w, float h, float z, uint32_t edge, uint32_t mid) {
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    for (int half = 0; half < 2; half++) {
        bscene_vtx v[4];
        memset(v, 0, sizeof(v));
        for (int i = 0; i < 4; i++) {
            const int low = i >> 1;
            v[i].x = i & 1 ? x + w : x;
            v[i].y = y + h * 0.5f * (float)(half + low);
            v[i].invw = z;
            v[i].argb = half + low == 1 ? mid : edge;
        }
        gfx_sink()->strip(gfx_sink()->user, v, 4, none);
    }
}

void
up_gauge(float x, float y, float w, int total, int used, int part) {
    if (total <= 0) {
        return;
    }
    used = used < 0 ? 0 : used > total ? total : used;
    part = part < 0 ? 0 : used + part > total ? total - used : part;
    const float a = floorf(w * (float)used / (float)total), b = floorf(w * (float)(used + part) / (float)total);
    gfx_rect(x, y + 1.0f, w, 10.0f, BAR_Z + 0.005f, 0xFF80B0B0u);
    if (used) {
        tube(x, y, a, 12.0f, BAR_Z + 0.01f, 0xFF940537u, 0xFFB00942u);
    }
    if (part) {
        tube(x + a, y, b - a, 12.0f, BAR_Z + 0.01f, 0xFFA89A10u, 0xFFE0D030u);
    }
}

void
up_arrow(float cx, float y, int way) {
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    bscene_vtx v[3];
    memset(v, 0, sizeof(v));
    v[0].x = cx, v[0].y = y;
    v[1].x = cx - 9.0f, v[2].x = cx + 9.0f;
    v[1].y = v[2].y = y - 10.0f * (float)way;
    for (int i = 0; i < 3; i++) {
        v[i].invw = UP_Z;
        v[i].argb = 0xFF3C9C6Cu;
    }
    gfx_sink()->strip(gfx_sink()->user, v, 3, none);
}

void
up_row(const up_box* b, float y, const char* label, const char* value, int flags) {
    const uint32_t ink = flags & UP_DIM ? (flags & UP_ON ? UP_FAINT : UP_OFF) : flags & UP_ON ? UP_INK : UP_SOFT;
    const float vx = b->tx + b->tw * 0.5f;
    if ((flags & (UP_ON | UP_DIM)) == (UP_ON | UP_DIM)) { /* a fainter bar: it can be stood on, not chosen */
        gfx_rect(b->tx - 10.0f, y, b->tw + 20.0f, UP_ROW_H, BAR_Z, 0x30FFFFFFu);
    } else if (flags & UP_ON) {
        up_bar(b, y, UP_ROW_H);
    }
    up_text(label, b->tx, y + 1.0f, ink, value ? b->tw * 0.5f - 8.0f : b->tw);
    if (value) {
        up_text(value, vx, y + 1.0f, ink, b->tw * 0.5f - 14.0f);
        if ((flags & (UP_ON | UP_STEP)) == (UP_ON | UP_STEP)) {
            const float w = (float)gfx_text_width(value), most = b->tw * 0.5f - 14.0f;
            arrow(vx - 15.0f, y + UP_ROW_H * 0.5f, -1.0f);
            arrow(vx + (w < most ? w : most) + 16.0f, y + UP_ROW_H * 0.5f, 1.0f);
        }
    }
}

void
up_scroll_at(float x, float y, float h, int first, int shown, int total, float z) {
    if (total <= shown) {
        return;
    }
    const float part = (float)shown / (float)total, t = h * part < 12.0f ? 12.0f : h * part;
    gfx_rect(x, y, 4.0f, h, z, 0x30FFFFFFu);
    gfx_rect(x, y + (h - t) * (float)first / (float)(total - shown), 4.0f, t, z + 0.01f, 0xC0FFFFFFu);
}

void
up_scroll(const up_box* b, int first, int shown, int total, float h) {
    up_scroll_at(b->x + b->w - 12.0f, b->rows_y, h, first, shown, total, BAR_Z);
}

int
up_first(int sel, int shown) {
    return sel >= shown ? sel - shown + 1 : 0;
}
