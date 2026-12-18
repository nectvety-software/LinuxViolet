/* Cryptographic primitives for the QEAF package verifier (no external deps).
 *
 * SHA-256/HMAC-SHA256 match qeapp/package.py, and SHA-512 + Ed25519 verify
 * match sdk/qeapp/publisher.py. The verifier only needs verification, not
 * signing, so there is no secret material on the device. */
#ifndef QEAF_CRYPTO_H
#define QEAF_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t h[8];
    uint64_t bits;
    uint8_t buf[64];
    size_t used;
} sha256_ctx;

void sha256_init(sha256_ctx *ctx);
void sha256_update(sha256_ctx *ctx, const void *data, size_t len);
void sha256_final(sha256_ctx *ctx, uint8_t out[32]);

typedef struct {
    sha256_ctx inner;
    uint8_t opad[64];
} hmac_sha256_ctx;

void hmac_sha256_init(hmac_sha256_ctx *ctx, const uint8_t *key, size_t key_len);
void hmac_sha256_update(hmac_sha256_ctx *ctx, const void *data, size_t len);
void hmac_sha256_final(hmac_sha256_ctx *ctx, uint8_t out[32]);

typedef struct {
    uint64_t h[8];
    uint64_t bits_lo;
    uint64_t bits_hi;
    uint8_t buf[128];
    size_t used;
} sha512_ctx;

void sha512_init(sha512_ctx *ctx);
void sha512_update(sha512_ctx *ctx, const void *data, size_t len);
void sha512_final(sha512_ctx *ctx, uint8_t out[64]);

/* RFC 8032 Ed25519 verification. Returns 1 when the 64-byte signature is valid
 * for the 32-byte public key and arbitrary message, 0 otherwise. */
int ed25519_verify(const uint8_t public_key[32], const uint8_t *message,
                   size_t message_len, const uint8_t signature[64]);

#endif
