/* b64 - base64 encode a file to text lines for transfers over line-based ssh.
 *
 *   b64 <in> <out.txt>
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

static const char T[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: b64 <in> <out>\n");
        return 2;
    }
    FILE *in = fopen(argv[1], "rb");
    if (!in) { perror("in"); return 1; }
    FILE *out = fopen(argv[2], "w");
    if (!out) { perror("out"); return 1; }
    uint8_t buf[57];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        for (size_t i = 0; i < n; i += 3) {
            uint32_t v = (uint32_t)buf[i] << 16;
            if (i + 1 < n) v |= (uint32_t)buf[i + 1] << 8;
            if (i + 2 < n) v |= buf[i + 2];
            fputc(T[(v >> 18) & 63], out);
            fputc(T[(v >> 12) & 63], out);
            fputc(i + 1 < n ? T[(v >> 6) & 63] : '=', out);
            fputc(i + 2 < n ? T[v & 63] : '=', out);
        }
        fputc('\n', out);
    }
    fclose(in);
    fclose(out);
    return 0;
}
