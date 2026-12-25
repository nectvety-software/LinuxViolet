/* libc.c - freestanding string/memory routines for the NetProbe module.
 *
 * qenlink rejects undefined symbols, so a native module has no libc. The
 * compiler may still emit calls to these routines for struct copies and string
 * helpers, so the module defines them itself.
 */
#include <stddef.h>

void *memset(void *dst, int value, size_t count)
{
    volatile unsigned char *p = (volatile unsigned char *)dst;
    while(count-- > 0) *p++ = (unsigned char)value;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t count)
{
    volatile unsigned char *d = (volatile unsigned char *)dst;
    const volatile unsigned char *s = (const volatile unsigned char *)src;
    while(count-- > 0) *d++ = *s++;
    return dst;
}

int memcmp(const void *a, const void *b, size_t count)
{
    const volatile unsigned char *x = (const volatile unsigned char *)a;
    const volatile unsigned char *y = (const volatile unsigned char *)b;
    while(count-- > 0) {
        if(*x != *y) return (int)*x - (int)*y;
        x++;
        y++;
    }
    return 0;
}

size_t strlen(const char *text)
{
    const volatile char *p = (const volatile char *)text;
    size_t n = 0;
    while(p[n] != '\0') n++;
    return n;
}

int strcmp(const char *left, const char *right)
{
    const volatile unsigned char *a = (const volatile unsigned char *)left;
    const volatile unsigned char *b = (const volatile unsigned char *)right;
    while(*a != '\0' && *a == *b) {
        a++;
        b++;
    }
    return (int)*a - (int)*b;
}
