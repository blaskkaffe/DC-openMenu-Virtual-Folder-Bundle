/* ui_buttons: see ui_buttons.h. */
#include <stdio.h>
#include <string.h>

#include "gfx.h"
#include "ui_buttons.h"

#define GAP 22.0f    /* from a part to the next one */
#define OVAL_N 16    /* corners */
#define WORD 40      /* the longest part */

static struct {
    char which;
    float x0, x1;
} spot[6];
static int nspot;
static float spot_y;

static uint32_t
colour(char which) {
    return which == 'A' ? 0xFFE03C3Cu : which == 'B' ? 0xFF2F6FE0u : which == 'X' ? 0xFFE0C030u : 0xFF2FB050u;
}

void
ub_oval(char which, float cx, float cy, float z) {
    /* an ellipse 22 x 16, leaning to the right, in the order of a strip */
    static const signed char at[OVAL_N][2] = {
        /* fifths of a pixel */
        {103, -36}, {88, -64}, {102, -3}, {61, -82}, {85, 31}, {23, -87}, {55, 60}, {-17, -80},
        {17, 80}, {-55, -60}, {-23, 87}, {-85, -31}, {-61, 82}, {-102, 3}, {-88, 64}, {-103, 36}};
    const uint32_t c = colour(which);
    bscene_vtx v[OVAL_N];
    const bscene_texref none = {BSCENE_TEX_NONE, 0, 0, 0};
    memset(v, 0, sizeof(v));
    for (int i = 0; i < OVAL_N; i++) {
        v[i].x = cx + (float)at[i][0] * 0.2f;
        v[i].y = cy + (float)at[i][1] * 0.2f;
        v[i].invw = z;
        v[i].argb = c;
    }
    gfx_sink()->strip(gfx_sink()->user, v, OVAL_N, none);
}

void
ub_button(char which, const char* word, float x, float y, float z) {
    ub_oval(which, x - 7.0f, y + 13.0f, z - 0.01f);
    gfx_text(word, x, y, z, 0xFFFFFFFFu, 1);
}

/* The next part of a line: its letter (0: plain text) and its words, without the letter. Returns where to go on, NULL at the end. */
static const char*
part(const char* p, char* which, char word[WORD]) {
    while (*p == ' ') {
        p++;
    }
    if (!*p) {
        return NULL;
    }
    const char* e = strstr(p, "  ");
    const int n = e ? (int)(e - p) : (int)strlen(p);
    *which = 0;
    int from = 0;
    if (n > 3 && p[1] == ':' && p[2] == ' ' && strchr("ABXY", p[0])) {
        *which = p[0];
        from = 3;
    }
    snprintf(word, WORD, "%.*s", n - from < WORD - 1 ? n - from : WORD - 1, p + from);
    if (*which && word[0] >= 'a' && word[0] <= 'z') {
        word[0] = (char)(word[0] - 'a' + 'A');
    }
    return p + n;
}

float
ub_line_width(const char* text) {
    char which, word[WORD];
    float w = -GAP;
    for (const char* p = text; (p = part(p, &which, word)) != NULL;) {
        w += (which ? UB_LEFT : 0) + (float)gfx_text_width(word) + GAP;
    }
    return w > 0 ? w : 0;
}

void
ub_line(const char* text, float x, float y, float z, uint32_t ink) {
    char which, word[WORD];
    nspot = 0;
    spot_y = y;
    for (const char* p = text; (p = part(p, &which, word)) != NULL;) {
        const float w = (float)gfx_text_width(word), x0 = x;
        if (which) {
            x += UB_LEFT;
            ub_button(which, word, x, y, z);
        } else {
            gfx_text(word, x, y, z, ink, 0);
        }
        x += w;
        if (which && nspot < 6) {
            spot[nspot].which = which;
            spot[nspot].x0 = x0;
            spot[nspot++].x1 = x + GAP / 2.0f;
        }
        x += GAP;
    }
}

char
ub_line_at(float px, float py) {
    for (int i = 0; i < nspot; i++) {
        if (px >= spot[i].x0 && px < spot[i].x1 && py >= spot_y - 5.0f && py < spot_y + 31.0f) {
            return spot[i].which;
        }
    }
    return 0;
}

void
ub_line_forget(void) {
    nspot = 0;
}
