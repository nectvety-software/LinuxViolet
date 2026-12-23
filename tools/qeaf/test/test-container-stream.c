/* test-container-stream.c - reads one `stream: true` entry in chunks.
 *
 * The runtime never loads a streamed asset whole; it asks for ranges (spec
 * 7.4). This proves a container entry can be served that way: it hashes the
 * file in 4 KiB reads and prints the digest so the caller can compare it with
 * the manifest value.
 *
 *     gcc -Iinclude -Isrc -o test-container-stream \
 *         test/test-container-stream.c src/pkg_container.c src/qeaf_crypto.c
 *     ./test-container-stream <package> <entry-path>
 *     STREAM_OK bytes=<n> chunks=<n> sha256=<hex>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pkg_container.h"
#include "qeaf_crypto.h"

#define CHUNK 4096

int main(int argc, char **argv)
{
    if (argc != 3) {
        printf("usage: test-container-stream <package> <entry-path>\n");
        return 1;
    }
    pkg_container_t pkg;
    char err[240];
    int state = pkg_container_open(argv[1], &pkg, err, sizeof err);
    if (state != 0) {
        printf("OPEN_FAIL %s\n", state == 1 ? "not a container" : err);
        return 1;
    }
    const pkg_entry_t *entry = pkg_container_find(&pkg, argv[2]);
    if (entry == NULL) {
        printf("ENTRY_MISSING %s\n", argv[2]);
        pkg_container_close(&pkg);
        return 1;
    }
    if (!entry->stream) {
        printf("NOT_STREAM %s\n", argv[2]);
        pkg_container_close(&pkg);
        return 1;
    }
    unsigned char *buffer = malloc(CHUNK);
    if (buffer == NULL) {
        pkg_container_close(&pkg);
        return 1;
    }
    sha256_ctx sha;
    uint8_t digest[32];
    sha256_init(&sha);
    uint64_t offset = 0;
    int chunks = 0;
    while (offset < entry->size) {
        size_t take = entry->size - offset > CHUNK ? CHUNK : (size_t)(entry->size - offset);
        if (pkg_container_read_range(&pkg, entry, offset, buffer, take,
                                     err, sizeof err) != 0) {
            printf("READ_FAIL %s\n", err);
            free(buffer);
            pkg_container_close(&pkg);
            return 1;
        }
        sha256_update(&sha, buffer, take);
        offset += take;
        chunks++;
    }
    sha256_final(&sha, digest);
    char hex[65];
    for (int i = 0; i < 32; i++) sprintf(hex + i * 2, "%02x", digest[i]);
    hex[64] = '\0';
    printf("STREAM_OK bytes=%llu chunks=%d sha256=%s\n",
           (unsigned long long)entry->size, chunks, hex);
    free(buffer);
    pkg_container_close(&pkg);
    return 0;
}
