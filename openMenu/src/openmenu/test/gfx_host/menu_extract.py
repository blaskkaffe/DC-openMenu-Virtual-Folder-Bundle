#!/usr/bin/env python3
"""menu_extract.py <ui_bios.c> <ui_settings.c>: the drawing functions of the menu's front end, for menu_shot.c. ui_bios.c itself needs the whole
console (KOS, the drives, the cards); what draws its windows and lists only needs gfx.c, so those pieces are copied out of it here."""
import re, sys

FUNCS = """wrap_text near_triangle near_text near_sink draw_side_card draw_games fb_pow2 fb_get fb_free_all feature_keys
draw_badge_number fi_get fi_prewarm fi_label draw_feature_strip info_add_text info_add_flags info_build game_info_lines draw_viewer
popup_box draw_popup window_measure window_line_h draw_window text_fitted text_two_lines quick_name quick_value draw_quick draw_settings_info draw_settings about_line draw_about draw_credits date_field_x date_box draw_datetime draw_button_text button_text
sort_index viewmenu_long viewmenu_name viewmenu_value win_line win_begin win_add win_text win_choice draw_win page_row settings_sync""".split()
KEEP = r"""#define (?:PANE_Z|NEAR_SCALE|CARD_\w|SBAR_\w|VIEW_\w+|INFO_(?:SCALE|LINE_H|MAX_LINES|LINE_CHARS)|POPUP_\w+|WINDOW_\w+|LBTN_\w+|BUTTON_TEXT_W|WIN_MAX_LINES|CREDITS_\w+|QUICK_\w+|INFO_PITCH|STAR_COLOUR|DATE_FIELD_[YH])\b.*
static (?:char info_lines|int quick_\w+|int info_count|const gd_item\* info_item|int fb_id|unsigned char fb_made|int fi_id|unsigned char fi_made|int viewmenu_choice|int viewmenu_open|const int viewmenu_order|const uint8_t sort_cycle|const char\* const sort_(?:long|short)|float viewer_|int viewer_|float draw_feature_strip).*;
typedef (?:const char\*|int) \(\*(?:popup_name_fn|popup_value_fn|popup_dim_fn|window_line_fn)\).*;""".split("\n")

def pieces(text):
    out = []
    for name in FUNCS:
        m = re.search(r"^static [^\n;=]*\n%s\(" % name, text, re.M)
        assert m, name
        out.append((m.start(), text[m.start():text.index("\n}\n", m.start()) + 3]))
    for k in KEEP:
        out += [(m.start(), m.group(0) + "\n") for m in re.finditer("^" + k, text, re.M)]
    for a, b in (("typedef struct {\n    const bscene_sink* out;\n} near_wrap;", None), ("typedef struct {\n    up_box box;", "} window_box;"),
                 ("enum { WIN_NONE,", "};"), ("static const struct {\n    char head;", "\n};"), ("static struct {\n    int kind, rows", "} win;")):
        i = text.index(a)
        out.append((i, a + "\n" if b is None else text[i:text.index(b, i) + len(b)] + "\n"))
    return "\n".join(t for _, t in sorted(set(out)))

bios, sets = open(sys.argv[1]).read(), open(sys.argv[2]).read()
print(pieces(bios))
print("\n".join(m.group(0) for m in re.finditer(r"^static const char\* const \w+\[\] = \{.*?\};", sets, re.M | re.S)))
table = sets[sets.index("static const row_def rows[]"):]
table = table[:table.index("\n};")]
print("static const struct { int id; const char *group, *label, *help; const char* const* names; int n; } set_rows[] = {")
for m in re.finditer(r'^    \{\w+, (-?\w+), "([^"]*)", "([^"]*)", "([^"]*)",(.*?)\},?$', table, re.M | re.S):
    number, group, label, helps, rest = m.groups()
    names = [w for w in re.findall(r"\b[a-z]\w+", rest) if re.search(r"^static const char\* const %s\[\]" % w, sets, re.M)]
    print('    {%s, "%s", "%s", "%s", %s},' % (number, group, label, helps, "%s, sizeof(%s) / sizeof(%s[0])" % (names[0], names[0], names[0]) if names else "NULL, 0"))
print("};")
i = sets.index("} groups[UIS_GROUPS] = {")
print("static const struct { const char *name, *help; int icon; " + sets[i:sets.index("};", i) + 2])
