/* qemu plugin: instructions, and misses of the Dreamcast's caches (SH7750: 8 KB instruction, 16 KB data, both direct mapped, 32 byte lines),
 * counted per function between two calls of cost_mark(n). */
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <qemu-plugin.h>
QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
typedef struct { const char* name; uint64_t insn, imiss, dmiss, wb; } fn_t;
typedef struct { fn_t* fn; uint64_t pc; int n; } tb_t;
static GHashTable* fns; static int on; static uint32_t itag[256], dtag[512]; static uint8_t dirty[512];
static uint64_t frames; static double f0, fmax_; static double total(void);
static fn_t* fn_of(const char* s) { fn_t* f = g_hash_table_lookup(fns, s); if (!f) { f = g_new0(fn_t, 1); f->name = g_strdup(s); g_hash_table_insert(fns, (void*)f->name, f);} return f; }
static void mark(unsigned c, void* u) { on = !on; if (on) { frames++; f0 = total(); } else { double d = total() - f0; if (d > fmax_) fmax_ = d; if (getenv("COST_FR")) fprintf(stderr, "%.1f ", d / 200e3); } }
static void tb_exec(unsigned c, void* u) {
    tb_t* t = u; 
    for (uint32_t a = t->pc & ~31u; a < t->pc + 2 * t->n; a += 32) { uint32_t l = a >> 5, i = l & 255; if (itag[i] != l + 1) { itag[i] = l + 1; if (on) t->fn->imiss++; } }
    if (on) t->fn->insn += t->n;
}
static void mem(unsigned c, qemu_plugin_meminfo_t info, uint64_t va, void* u) {
    fn_t* f = u; uint32_t l = (uint32_t)va >> 5, i = l & 511;
    if (dtag[i] != l + 1) { if (on) { f->dmiss++; if (dirty[i]) f->wb++; } dtag[i] = l + 1; dirty[i] = 0; }
    if (qemu_plugin_mem_is_store(info)) dirty[i] = 1;
}
static void movca(unsigned c, qemu_plugin_meminfo_t info, uint64_t va, void* u) { fn_t* f = u; uint32_t l = (uint32_t)va >> 5, i = l & 511; if (dtag[i] != l + 1) { if (on && dirty[i]) f->wb++; dtag[i] = l + 1; } dirty[i] = 1; }
static void trans(qemu_plugin_id_t id, struct qemu_plugin_tb* tb) {
    size_t n = qemu_plugin_tb_n_insns(tb); struct qemu_plugin_insn* i0 = qemu_plugin_tb_get_insn(tb, 0);
    const char* s = qemu_plugin_insn_symbol(i0); if (!s) s = "?";
    tb_t* t = g_new0(tb_t, 1); t->fn = fn_of(s); t->pc = qemu_plugin_insn_vaddr(i0); t->n = n;
    if (!strcmp(s, "_cost_mark") ) { qemu_plugin_register_vcpu_tb_exec_cb(tb, mark, QEMU_PLUGIN_CB_NO_REGS, NULL); return; }
    qemu_plugin_register_vcpu_tb_exec_cb(tb, tb_exec, QEMU_PLUGIN_CB_NO_REGS, t);
    for (size_t i = 0; i < n; i++) { const unsigned char* d = qemu_plugin_insn_data(qemu_plugin_tb_get_insn(tb, i)); qemu_plugin_register_vcpu_mem_cb(qemu_plugin_tb_get_insn(tb, i), (d[0] == 0xc3 && (d[1] & 0xf0) == 0) ? movca : mem, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, t->fn); }
}
/* a rough cycle count: 0.8 a instruction (two-way issue, mostly not used), 24 to fetch a line, 12 to write one back */
static double cyc(const fn_t* f) { return 0.8 * f->insn + 24.0 * (f->imiss + f->dmiss) + 12.0 * f->wb; }
static double total(void) { double t = 0; GHashTableIter it; gpointer k, v; g_hash_table_iter_init(&it, fns); while (g_hash_table_iter_next(&it, &k, &v)) t += cyc(v); return t; }
static int cmp(const void* a, const void* b) { double x = cyc(*(fn_t**)a), y = cyc(*(fn_t**)b); return x < y ? 1 : -1; }
static void done(qemu_plugin_id_t id, void* p) {
    guint n = 0; fn_t** v = (fn_t**)g_hash_table_get_values(fns) ? NULL : NULL; GList* l = g_hash_table_get_values(fns); n = g_list_length(l); v = g_new(fn_t*, n); guint k = 0; for (GList* e = l; e; e = e->next) v[k++] = e->data;
    qsort(v, n, sizeof(*v), cmp); fn_t t = {0}; for (k = 0; k < n; k++) { t.insn += v[k]->insn; t.imiss += v[k]->imiss; t.dmiss += v[k]->dmiss; t.wb += v[k]->wb; }
    double F = frames ? frames : 1; FILE* o = fopen(getenv("COST_OUT") ? getenv("COST_OUT") : "/dev/stderr", "a");
    fprintf(o, "== %s: %.0f frames, worst %.2f, per frame %.3f ms (%.0fk insn, %.0f I, %.0f D misses, %.0f wb)\n", getenv("COST_NAME") ? getenv("COST_NAME") : "", F, fmax_ / 200e3, cyc(&t) / F / 200e3, t.insn / F / 1000, t.imiss / F, t.dmiss / F, t.wb / F);
    int top = getenv("COST_TOP") ? atoi(getenv("COST_TOP")) : 12;
    for (k = 0; k < n && (int)k < top; k++) fprintf(o, "   %6.3f ms %7.1fk insn %6.0f I %6.0f D  %s\n", cyc(v[k]) / F / 200e3, v[k]->insn / F / 1000, v[k]->imiss / F, v[k]->dmiss / F, v[k]->name);
    fclose(o);
}
QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t* info, int argc, char** argv) {
    fns = g_hash_table_new(g_str_hash, g_str_equal); qemu_plugin_register_vcpu_tb_trans_cb(id, trans); qemu_plugin_register_atexit_cb(id, done, NULL); return 0; }
