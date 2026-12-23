/* qeaf-extract: unpack a VQEAF Container Format v1.0 package with an optional
 * profile filter, for qeaf-install (spec 7.4).
 *
 *   qeaf-extract --list <package>
 *       PROFILE <name> <bytes> <entries>   (one line per profile, "" = neutral)
 *       TOTAL <bytes> <entries>
 *
 *   qeaf-extract <package> <dir> [--profiles a,b]
 *       EXTRACT written=<bytes> skipped=<bytes> entries=<n> skipped_entries=<n>
 *
 * The container is verified (header CRC, payload CRC, archive SHA-256, entry
 * hashes) before anything is written, exactly like qeaf-verify.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pkg_container.h"

static int list_profiles(const pkg_container_t *pkg)
{
    uint64_t total_bytes = 0;
    int total_entries = 0;
    /* Small fixed table: profile names come from the package, not the device. */
    enum { MAX_PROFILES = 32 };
    char names[MAX_PROFILES][24];
    uint64_t bytes[MAX_PROFILES];
    int counts[MAX_PROFILES];
    int profile_count = 0;

    for (int i = 0; i < pkg->entry_count; i++) {
        const pkg_entry_t *entry = &pkg->entries[i];
        total_bytes += entry->size;
        total_entries++;
        int slot = -1;
        for (int k = 0; k < profile_count; k++)
            if (strcmp(names[k], entry->profile) == 0) slot = k;
        if (slot < 0) {
            if (profile_count >= MAX_PROFILES) continue;
            slot = profile_count++;
            snprintf(names[slot], sizeof names[slot], "%s", entry->profile);
            bytes[slot] = 0;
            counts[slot] = 0;
        }
        bytes[slot] += entry->size;
        counts[slot]++;
    }
    for (int k = 0; k < profile_count; k++)
        printf("PROFILE %s %llu %d\n", names[k],
               (unsigned long long)bytes[k], counts[k]);
    printf("TOTAL %llu %d\n", (unsigned long long)total_bytes, total_entries);
    return 0;
}

static void usage(void)
{
    printf("usage: qeaf-extract --list <package>\n"
           "       qeaf-extract <package> <dir> [--profiles a,b]\n");
}

int main(int argc, char **argv)
{
    if (argc < 3 || strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
        usage();
        return argc < 3 ? 1 : 0;
    }
    const char *list_mode = NULL;
    const char *package = NULL;
    const char *dir = NULL;
    const char *profiles = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--list") == 0) {
            if (i + 1 >= argc) { usage(); return 1; }
            list_mode = argv[++i];
        } else if (strcmp(argv[i], "--profiles") == 0) {
            if (i + 1 >= argc) { usage(); return 1; }
            profiles = argv[++i];
        } else if (package == NULL) {
            package = argv[i];
        } else if (dir == NULL) {
            dir = argv[i];
        } else {
            usage();
            return 1;
        }
    }
    if (list_mode != NULL) package = list_mode;
    if (package == NULL || (list_mode == NULL && dir == NULL)) {
        usage();
        return 1;
    }

    pkg_container_t pkg;
    char err[240];
    int state = pkg_container_open(package, &pkg, err, sizeof err);
    if (state == 1) {
        printf("ERROR NOT_CONTAINER %s không phải hộp VQEAF v1.0\n", package);
        return 1;
    }
    if (state != 0) {
        printf("ERROR CONTAINER_INVALID %s\n", err);
        return 1;
    }
    if (list_mode != NULL) {
        int rc = list_profiles(&pkg);
        pkg_container_close(&pkg);
        return rc;
    }
    if (pkg_container_verify_entries(&pkg, err, sizeof err) != 0) {
        printf("ERROR ENTRY_HASH_INVALID %s\n", err);
        pkg_container_close(&pkg);
        return 1;
    }
    uint64_t written = 0, skipped = 0;
    int skipped_entries = 0;
    for (int i = 0; i < pkg.entry_count; i++) {
        const pkg_entry_t *entry = &pkg.entries[i];
        if (entry->profile[0] != '\0' && profiles != NULL) {
            int wanted = 0;
            const char *p = profiles;
            while (*p != '\0') {
                const char *comma = strchr(p, ',');
                size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
                if (len == strlen(entry->profile) &&
                    strncmp(p, entry->profile, len) == 0) wanted = 1;
                if (comma == NULL) break;
                p = comma + 1;
            }
            if (!wanted) skipped_entries++;
        }
    }
    if (pkg_container_extract_profiles(&pkg, dir, profiles, &written, &skipped,
                                       err, sizeof err) != 0) {
        printf("ERROR EXTRACT_FAILED %s\n", err);
        pkg_container_close(&pkg);
        return 1;
    }
    printf("EXTRACT written=%llu skipped=%llu entries=%d skipped_entries=%d profiles=%s\n",
           (unsigned long long)written, (unsigned long long)skipped,
           pkg.entry_count - skipped_entries, skipped_entries,
           profiles != NULL ? profiles : "*");
    pkg_container_close(&pkg);
    return 0;
}
