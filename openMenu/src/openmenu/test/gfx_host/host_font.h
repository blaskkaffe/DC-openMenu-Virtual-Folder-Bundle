/* gfx_host_test: stands in for the BIOS font ROM and the region byte (see gfx_host_test.c). */
extern unsigned char host_font[0x100000];
extern unsigned char host_region;
/* No serial SD card, unless the picture tool has one of its own. */
#ifndef HOST_HAS_SD
__attribute__((weak)) _Bool savefile_sd_available(void) { return 0; }
#endif
__attribute__((weak)) char* msd_list(const char* root, const char* head, __SIZE_TYPE__* len) { (void)root, (void)head, (void)len; return 0; }
