#pragma once

#include <stdint.h>

typedef __SIZE_TYPE__ size_t;
typedef __PTRDIFF_TYPE__ ssize_t;

#define NX_EXPORT extern "C" __attribute__((used))

#define NX_IMPORT(ret, fn, ...) \
  NX_EXPORT __attribute__((section(".nx_import"))) ret (*fn)(__VA_ARGS__) = nullptr

#define NX_HOOK(ret, fn, address, ...)                                                        \
  NX_EXPORT ret (*fn##_og)(__VA_ARGS__) = (ret (*)(__VA_ARGS__))(uintptr_t)(address); \
  NX_EXPORT ret fn##_hk(__VA_ARGS__)

#define NX_START NX_EXPORT int _start(void)
#define NX_STOP NX_EXPORT int _stop(void)

extern "C"
{
  __attribute__((used)) inline void *memcpy(void *dst, const void *src, size_t n)
  {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--)
      *d++ = *s++;
    return dst;
  }

  __attribute__((used)) inline void *memmove(void *dst, const void *src, size_t n)
  {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s)
      while (n--)
        *d++ = *s++;
    else
      while (n--)
        d[n] = s[n];
    return dst;
  }

  __attribute__((used)) inline void *memset(void *dst, int c, size_t n)
  {
    uint8_t *d = (uint8_t *)dst;
    while (n--)
      *d++ = (uint8_t)c;
    return dst;
  }

  __attribute__((used)) inline int memcmp(const void *a, const void *b, size_t n)
  {
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    for (; n; n--, x++, y++)
      if (*x != *y)
        return *x - *y;
    return 0;
  }
}
