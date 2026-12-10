/* List GPT partitions: name, partno, sizeKiB. Usage: gptnames [device] */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    const char *dev = argc > 1 ? argv[1] : "/dev/mmcblk0";
    int fd = open(dev, O_RDONLY);
    if (fd < 0) {
        perror(dev);
        return 1;
    }

    unsigned char hdr[512];
    if (pread(fd, hdr, 512, 512) != 512) {
        perror("read gpt header");
        return 2;
    }
    if (memcmp(hdr, "EFI PART", 8) != 0) {
        fprintf(stderr, "no GPT on %s\n", dev);
        return 3;
    }

    uint64_t ent_lba;
    uint32_t nent, esz;
    memcpy(&ent_lba, hdr + 72, 8);
    memcpy(&nent, hdr + 80, 4);
    memcpy(&esz, hdr + 84, 4);
    if (esz < 128 || esz > 4096 || nent == 0 || nent > 1024) {
        fprintf(stderr, "bad GPT geometry\n");
        return 4;
    }

    unsigned char entry[4096];
    for (uint32_t i = 0; i < nent; i++) {
        off_t off = (off_t)ent_lba * 512 + (off_t)i * esz;
        if (pread(fd, entry, esz, off) != (ssize_t)esz)
            break;

        int used = 0;
        for (int k = 0; k < 16; k++)
            if (entry[k]) { used = 1; break; }
        if (!used)
            continue;

        char name[37];
        int n = 0;
        for (int k = 0; k < 36; k++) {
            uint16_t c = (uint16_t)(entry[56 + 2 * k] | (entry[57 + 2 * k] << 8));
            if (!c)
                break;
            name[n++] = (c < 128) ? (char)c : '?';
        }
        name[n] = 0;

        uint64_t first, last;
        memcpy(&first, entry + 32, 8);
        memcpy(&last, entry + 40, 8);
        printf("%s %u %llu\n", name, i + 1,
               (unsigned long long)((last - first + 1) / 2));
    }
    return 0;
}
