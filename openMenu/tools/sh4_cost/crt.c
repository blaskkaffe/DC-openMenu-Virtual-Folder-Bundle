#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
int main(int, char**);
__asm__(".text\n.globl start\nstart:\n mov r15,r1\n mov.l 1f,r0\n lds r0,fpscr\n mov.l @r1,r4\n mov r1,r5\n add #4,r5\n mov.l 2f,r0\n mov #-16,r2\n and r2,r15\n jsr @r0\n nop\n mov r0,r4\n mov #1,r3\n trapa #17\n nop\n.align 2\n1: .long 0x00040001\n2: .long _main\n");
static long sys3(int n, long a, long b, long c) { register long r3 __asm__("r3") = n, r4 __asm__("r4") = a, r5 __asm__("r5") = b, r6 __asm__("r6") = c, r0 __asm__("r0"); __asm__ volatile("trapa #19" : "=r"(r0) : "r"(r3), "r"(r4), "r"(r5), "r"(r6) : "memory", "t"); return r0; }
int hx_open(const char* p, int fl) { return sys3(5, (long)p, fl, 0644); }
int hx_read(int f, void* b, int n) { return sys3(3, f, (long)b, n); }
int hx_write(int f, const void* b, int n) { return sys3(4, f, (long)b, n); }
void exit(int c) { sys3(1, c, 0, 0); for (;;); }
void abort(void) { exit(99); }
static char heap[200 << 20] __attribute__((aligned(32))); static size_t hp;
void* memalign(size_t a, size_t n) { if (a < 32) a = 32; hp = (hp + a - 1) & ~(a - 1); if (hp + n + 32 > sizeof heap) abort(); void* p = heap + hp; hp += n + 32; return p; }
void* malloc(size_t n) { size_t* p = memalign(32, n + 32); *p = n; return (char*)p + 32; }
void* calloc(size_t a, size_t b) { return malloc(a * b); }
void* realloc(void* q, size_t n) { void* p = malloc(n); if (q) { size_t o = *(size_t*)((char*)q - 32); memcpy(p, q, o < n ? o : n); } return p; }
void free(void* p) { (void)p; }
#include <stdio.h>
void say(const char* f, ...) { char b[400]; va_list a; va_start(a, f); int n = vsnprintf(b, 400, f, a); va_end(a); hx_write(1, b, n); }
void __assert_func(const char* f, int l, const char* x, const char* e) { say("assert %s:%d %s\n", f, l, e); exit(98); }
void __attribute__((noinline)) cost_mark(void) { __asm__ volatile("" ::: "memory"); }

#include <reent.h>
int _write(int f, const char* b, int n) { return hx_write(f, b, n); } int _read(int f, char* b, int n) { return hx_read(f, b, n); }
int _close(int f) { return 0; } int _fstat(int f, void* s) { return -1; } int _isatty(int f) { return 1; } int _lseek(int f, int o, int w) { return -1; }
void* _sbrk(int n) { return (void*)-1; } int _kill(int a, int b) { return 0; } int _getpid(void) { return 1; } void _exit(int c) { sys3(1, c, 0, 0); for (;;); }
void* _malloc_r(struct _reent* r, size_t n) { return malloc(n); } void _free_r(struct _reent* r, void* p) {} void* _calloc_r(struct _reent* r, size_t a, size_t b) { return calloc(a, b); } void* _realloc_r(struct _reent* r, void* p, size_t n) { return realloc(p, n); }
