#ifndef STB_COMPAT_STDLIB_H
#define STB_COMPAT_STDLIB_H
#include <stddef.h>
void* malloc(size_t n);
void* realloc(void* p, size_t n);
void free(void* p);
int abs(int v);
#endif
