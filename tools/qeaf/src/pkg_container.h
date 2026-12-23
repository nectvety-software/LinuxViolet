/* pkg_container.h - VQEAF Container Format v1.0 reader for the device runtime.
 *
 * Parses a .qeapp/.vqea/.vqe written to the shared layout in
 * `qeaf_container.h`, verifies the header CRC, payload CRC and archive SHA-256
 * by streaming (no full-file buffer), and exposes the payload entry table.
 *
 * A file without the VQFA magic is not a v1.0 container: pkg_container_open()
 * returns 1 so the caller keeps using the legacy ZIP path. That is the whole
 * compatibility story - the new format is additive, and every package written
 * before v1.0 keeps loading exactly as it did.
 *
 * Limits are deliberate: the manifest is capped at 1 MiB (the spec limit) and
 * its JSON is parsed into a 4096-value pool (~114 KiB), which covers hundreds
 * of entries. A package that needs more is rejected rather than half-loaded.
 */
#ifndef PKG_CONTAINER_H
#define PKG_CONTAINER_H

#include <stddef.h>
#include <stdint.h>

#include "qeaf_container.h"

#define PKG_CONTAINER_MAX_ENTRIES 256
#define PKG_CONTAINER_PATH_MAX 200
#define PKG_CONTAINER_JSON_VALUES 4096

typedef struct {
    char path[PKG_CONTAINER_PATH_MAX];
    uint64_t offset;
    uint64_t size;
    uint8_t sha256[QEAF_CONTAINER_SHA256_SIZE];
    int has_sha256;
    int stream;
    char profile[24];               /* "" when the entry is profile-neutral */
    char variant_of[PKG_CONTAINER_PATH_MAX];
} pkg_entry_t;

/* Entry paths and patch constants come from the shared layout header. */
#define PKG_CONTAINER_SIGNATURE_ENTRY QEAF_CONTAINER_SIGNATURE_ENTRY
#define PKG_CONTAINER_DELTA_ENTRY QEAF_CONTAINER_DELTA_ENTRY
#define PKG_CONTAINER_DELTA_ALGORITHM QEAF_CONTAINER_DELTA_ALGORITHM

typedef struct {
    int fd;
    uint64_t size;
    int legacy;                     /* no trailer: legacy/unverified trust */
    qeaf_container_header_t header;
    int has_trailer;
    qeaf_container_trailer_t trailer;
    unsigned char *manifest;        /* raw JSON manifest bytes */
    size_t manifest_len;
    int entry_count;
    pkg_entry_t *entries;
    /* Spec 6: an Ed25519 signature over archive_sha256. `has_signature` is
     * only set once that signature verified against the manifest's key. */
    int has_signature;
    char signature_public_key[65];
    char signature_fingerprint[80];
    /* Spec 6.3: a delta payload rebuilds another package from a base. */
    int has_delta;
    char base_sha256[65];
    char delta_target_sha256[65];
    uint64_t delta_target_size;
} pkg_container_t;

/* Does this buffer start with the container magic? */
int pkg_container_is(const unsigned char *data, size_t size);

/* 0 = opened and fully verified, 1 = not a container (legacy path),
 * -1 = rejected, `err` says why. */
int pkg_container_open(const char *path, pkg_container_t *pkg,
                       char *err, size_t errlen);
void pkg_container_close(pkg_container_t *pkg);

/* Manifest string field ("entry", "spec", "kind"); 0 on success. */
int pkg_container_manifest_string(const pkg_container_t *pkg, const char *key,
                                  char *out, size_t outlen);

const pkg_entry_t *pkg_container_find(const pkg_container_t *pkg,
                                     const char *path);

/* Read one entry into a malloc()ed buffer (the caller frees). */
int pkg_container_read_entry(const pkg_container_t *pkg, const pkg_entry_t *entry,
                            unsigned char **data, size_t *len,
                            char *err, size_t errlen);

/* Re-hash every entry against its manifest SHA-256. 0 on success. */
int pkg_container_verify_entries(const pkg_container_t *pkg,
                                 char *err, size_t errlen);

/* Write every entry under `dir`, creating subdirectories. 0 on success. */
int pkg_container_extract(const pkg_container_t *pkg, const char *dir,
                          char *err, size_t errlen);

/* Same, but only entries whose `profile` is listed in `profiles` (comma
 * separated, e.g. "arm64,hdpi") or empty are written; the rest are skipped and
 * their size is added to *skipped_bytes. Profiles are the size lever from spec
 * 7.4: a device never installs artwork it cannot show. */
int pkg_container_extract_profiles(const pkg_container_t *pkg, const char *dir,
                                   const char *profiles,
                                   uint64_t *written_bytes,
                                   uint64_t *skipped_bytes,
                                   char *err, size_t errlen);

/* Apply a copy-range patch ("VQDP") to `base`, malloc()ing the result.
 * The output is not hash-checked here: pkg_container_apply_delta() does that
 * against the manifest's target_sha256. */
int pkg_container_apply_patch(const unsigned char *base, size_t base_len,
                              const unsigned char *patch, size_t patch_len,
                              unsigned char **out, size_t *out_len,
                              char *err, size_t errlen);

/* Rebuild a delta container's target from the base package at `base_path`,
 * verifying base_sha256 first and target_sha256 on the result. */
int pkg_container_apply_delta(const pkg_container_t *pkg, const char *base_path,
                              unsigned char **out, size_t *out_len,
                              char *err, size_t errlen);

/* Reads [offset, offset+len) of one entry (for `stream: true` assets). */
int pkg_container_read_range(const pkg_container_t *pkg, const pkg_entry_t *entry,
                             uint64_t offset, void *out, size_t len,
                             char *err, size_t errlen);

#endif /* PKG_CONTAINER_H */
