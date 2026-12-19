/*
 * Real camera Face ID pipeline for NovaLinux (violet).
 *
 * Pure C11 image/template logic shared by nova-camera --faceid and the
 * nova-faceid wrapper.  Templates are normalized 20x20 grayscale face
 * descriptors (not raw images) compared with cosine similarity.  This is
 * 2D camera face unlock, not a secure 3D/IR biometric.
 */
#ifndef NOVA_FACEID_H
#define NOVA_FACEID_H

#include <stdint.h>
#include <stddef.h>

#define FID_TEMPLATE_MAGIC   "NOVAFACE"
#define FID_TEMPLATE_VERSION 1u
#define FID_TEMPLATE_DIM     20
#define FID_TEMPLATE_LEN     (FID_TEMPLATE_DIM * FID_TEMPLATE_DIM)
#define FID_TEMPLATE_BYTES   (16 + FID_TEMPLATE_LEN)
#define FID_MATCH_THRESHOLD  760   /* cosine similarity * 1000 */
#define FID_LUMA_W 32
#define FID_LUMA_H 24

typedef struct {
    uint8_t magic[8];
    uint8_t version;
    uint8_t dim;
    uint16_t threshold;
    int8_t vec[FID_TEMPLATE_LEN];
} fid_template_t;

typedef struct {
    int x, y, w, h;      /* face bounding box in source pixels */
} fid_box_t;

/* Detect the largest skin-tone connected component. Returns 1 on success,
 * 0 when no plausible face is found. */
int fid_detect_face(const uint8_t *rgb, int w, int h, fid_box_t *out);

/* Detect + crop + histogram-equalize a normalized template. Returns 1 ok. */
int fid_extract_template(const uint8_t *rgb, int w, int h, fid_template_t *out);

/* Cosine similarity * 1000 between two templates. */
int fid_template_match(const fid_template_t *a, const fid_template_t *b);

/* Serialize/parse fixed-size template bytes. */
int fid_template_to_bytes(const fid_template_t *t, uint8_t *out, size_t cap);
int fid_template_from_bytes(const uint8_t *in, size_t len, fid_template_t *out);

int fid_write_template(const char *path, const fid_template_t *t);
int fid_read_template(const char *path, fid_template_t *t);
int fid_is_template_file(const char *path);

/* Downscaled luma signature for basic motion/liveness checks. */
void fid_luma_sig(const uint8_t *rgb, int w, int h, uint8_t *out);
int fid_luma_diff(const uint8_t *a, const uint8_t *b);

/* CLI shared entrypoint: `nova-camera --faceid <status|enroll|verify|...>`
 * and the nova-faceid wrapper. */
int faceid_cli_main(int argc, char **argv);

#endif
