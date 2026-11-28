#ifndef SHIM_STDLIB_H
#define SHIM_STDLIB_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
int abs(int);
void* malloc(size_t);
void free(void*);
#ifdef __cplusplus
}
#endif
#endif
