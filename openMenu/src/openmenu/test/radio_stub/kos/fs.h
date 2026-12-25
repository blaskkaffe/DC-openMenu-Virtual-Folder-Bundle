#pragma once
#include <stdint.h>
#include <sys/types.h>
typedef int file_t;
#define FILEHND_INVALID (-1)
file_t fs_open(const char* path, int mode);
ssize_t fs_read(file_t f, void* buf, size_t n);
int fs_close(file_t f);
off_t fs_seek(file_t f, off_t at, int whence);
