/* KOS for gfx.c, as it costs: pvr_prim() copies into the DMA buffer */
#include <string.h>
#include <arch/timer.h>
#include <dc/biosfont.h>
#include <dc/pvr.h>
#include <kos/fs.h>
#include <kos/sem.h>
#include <kos/thread.h>
#include <backend/dat_format.h>
#include <texture/serial_sanitize.h>
unsigned char host_font[0x100000]; unsigned char host_region = 1;
unsigned long prim_bytes, prim_calls;
uint64_t timer_us_gettime64(void) { static uint32_t t; return t += 7; }
uint8_t* syscall_font_address(void) { return host_font; }
file_t fs_open(const char* p, int m) { return FILEHND_INVALID; }
int fs_close(file_t f) { return 0; }
ssize_t fs_read(file_t f, void* b, size_t n) { return -1; }
size_t fs_total(file_t f) { return 0; }
int sem_init(semaphore_t* s, int v) { return 0; } int sem_wait(semaphore_t* s) { return 0; } int sem_signal(semaphore_t* s) { return 0; }
kthread_t* thd_create(int d, void* (*fn)(void*), void* a) { return NULL; }
int thd_set_prio(kthread_t* t, int p) { return 0; }
int DAT_init(dat_file* b) { memset(b, 0, sizeof *b); return 0; } int DAT_load_parse(dat_file* b, const char* p) { return 0; }
uint32_t DAT_get_offset_by_ID(const dat_file* b, const char* i) { return 0; } int DAT_read_file_by_ID(const dat_file* b, const char* i, void* p) { return 0; }
const char* serial_santize_art(const char* i) { return i; }
int pvr_init(pvr_init_params_t* p) { return 0; } int pvr_shutdown(void) { return 0; }
static unsigned char* vb[8]; static size_t vl[8], vp[8]; static int half, cur;
void* pvr_set_vertbuf(pvr_list_t l, void* b, size_t n) { vb[l] = b; vl[l] = n / 2; return NULL; }
void* pvr_vertbuf_tail(pvr_list_t l) { return vb[l] + half * vl[l] + vp[l]; }
void pvr_vertbuf_written(pvr_list_t l, size_t n) { vp[l] += n; prim_bytes += n; }
pvr_ptr_t pvr_mem_malloc(size_t n) { static uintptr_t next = 0x04000000u; uintptr_t p = next; next += (n + 31u) & ~31u; return (pvr_ptr_t)p; }
void pvr_mem_free(pvr_ptr_t p) {}
void pvr_txr_load(const void* s, pvr_ptr_t d, size_t n) { static unsigned sq[16]; const unsigned* p = s; for (n /= 32; n; n--, p += 8) memcpy(sq, p, 32); }
void pvr_poly_cxt_col(pvr_poly_cxt_t* d, pvr_list_t l) { memset(d, 0, sizeof *d); d->list_type = l; }
void pvr_poly_cxt_txr(pvr_poly_cxt_t* d, pvr_list_t l, int f, int w, int h, pvr_ptr_t a, int fi) { pvr_poly_cxt_col(d, l); d->txr.enable = 1; d->txr.filter = fi; d->txr.width = w; d->txr.height = h; d->txr.format = f; d->txr.base = a; }
void pvr_poly_compile(pvr_poly_hdr_t* d, const pvr_poly_cxt_t* c) {
    d->w[0] = 0x80000000u | c->list_type << 24 | c->txr.enable << 3 | c->gen.specular << 2; d->w[1] = c->gen.culling << 27 | c->depth.write << 26 | c->depth.comparison << 29;
    int w = 0, h = 0; for (int i = c->txr.width; i > 8; i >>= 1) w++; for (int i = c->txr.height; i > 8; i >>= 1) h++;
    d->w[2] = c->blend.src << 29 | c->blend.dst << 26 | c->txr.uv_flip << 17 | c->txr.uv_clamp << 15 | c->txr.filter << 13 | w << 3 | h; d->w[3] = c->txr.format ^ (uint32_t)(uintptr_t)c->txr.base; d->w[4] = d->w[5] = d->w[6] = d->w[7] = 0xFFFFFFFF; }
int pvr_prim(const void* d, size_t n) { memcpy(vb[cur] + half * vl[cur] + vp[cur], d, n); vp[cur] += n; prim_bytes += n; prim_calls++; return 0; }
int pvr_wait_ready(void) { return 0; } int pvr_get_stats(pvr_stats_t* s) { memset(s, 0, sizeof *s); return 0; }
void pvr_set_bg_color(float r, float g, float b) {} void pvr_scene_begin(void) {} int pvr_list_begin(pvr_list_t l) { cur = l; vp[l] = 0; return 0; } int pvr_list_finish(void) { return 0; }
int pvr_scene_finish(void) { half ^= 1; return 0; } int pvr_set_presort_mode(int p) { return 0; }
