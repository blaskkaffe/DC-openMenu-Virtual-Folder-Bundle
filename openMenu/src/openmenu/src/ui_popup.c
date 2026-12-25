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

void
up_text(const char* text, float x, float y, uint32_t ink, float most) {
    char cut[100];
    snprintf(cut, sizeof(cut), "%s", text);
    size_t n = strlen(cut);
    while ((float)gfx_text_width(cut) > most && n > 2) {
        n--;
        memcpy(cut + n - 2, "..", 3);
    }
    gfx_text(cut, x, y, UP_Z, ink, 1);
}

void
up_head(const up_box* b, const char* title, const char* right, const char* keys) {
    float room = b->tw;
    if (right && right[0]) {
        const float w = (float)gfx_text_width(right);
        gfx_text(right, b->tx + b->tw - w, b->y + 11.0f, UP_Z, UP_FAINT, 1);
        room -= w + 16.0f;
    }
    up_text(title, b->tx, b->y + 11.0f, UP_INK, room);
    gfx_rect(b->tx, b->y + 40.0f, b->tw, 1.0f, BAR_Z, 0x60FFFFFFu);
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
up_scroll(const up_box* b, int first, int shown, int total, float h) {
    if (total <= shown) {
        return;
    }
    const float x = b->x + b->w - 12.0f, part = (float)shown / (float)total, t = h * part < 12.0f ? 12.0f : h * part;
    gfx_rect(x, b->rows_y, 4.0f, h, BAR_Z, 0x30FFFFFFu);
    gfx_rect(x, b->rows_y + (h - t) * (float)first / (float)(total - shown), 4.0f, t, BAR_Z + 0.01f, 0xC0FFFFFFu);
}

int
up_first(int sel, int shown) {
    return sel >= shown ? sel - shown + 1 : 0;
}
