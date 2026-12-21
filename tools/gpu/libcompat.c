/* libcompat.c - tiny compatibility shim for the Mesa softpipe test.
 *
 * The self-built musl shared libc exports most symbols, but a few compiler
 * helper functions (memcpy/memset/memcmp/bcmp) end up localized in
 * libc.so. Mesa's libEGL needs them from the global scope. This shim is
 * preloaded (LD_PRELOAD) for the GLES probe only.
 *
 * This is a workaround for the musl shared-lib build, not a normal OS part.
 */
typedef unsigned long size_t;

void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    while (n--)
        *d++ = *s++;
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = dst;
    while (n--)
        *d++ = (unsigned char)c;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < n; i++) {
        if (x[i] != y[i])
            return (int)x[i] - (int)y[i];
    }
    return 0;
}

int bcmp(const void *a, const void *b, size_t n)
{
    return memcmp(a, b, n);
}
