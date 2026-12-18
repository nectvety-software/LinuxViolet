/* Cryptographic primitives for qeaf-verify: SHA-256, HMAC-SHA256, SHA-512 and
 * Ed25519 verification (RFC 8032). The big-integer field arithmetic is kept
 * simple and affine on purpose: one signature check per install does not need
 * the speed of ref10, and affine formulas are easy to audit against the
 * publisher.py reference implementation. */
#include "qeaf_crypto.h"

#include <string.h>

/* ------------------------------- SHA-256 -------------------------------- */

static const uint32_t SHA256_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static uint32_t rotr32(uint32_t v, int n) { return (v >> n) | (v << (32 - n)); }

static void sha256_block(sha256_ctx *ctx, const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
    uint32_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], h = ctx->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + SHA256_K[i] + w[i];
        uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

void sha256_init(sha256_ctx *ctx)
{
    static const uint32_t init[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    memcpy(ctx->h, init, sizeof(ctx->h));
    ctx->bits = 0;
    ctx->used = 0;
}

void sha256_update(sha256_ctx *ctx, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    ctx->bits += (uint64_t)len * 8u;
    while (len > 0) {
        size_t take = sizeof(ctx->buf) - ctx->used;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->used, p, take);
        ctx->used += take;
        p += take;
        len -= take;
        if (ctx->used == sizeof(ctx->buf)) {
            sha256_block(ctx, ctx->buf);
            ctx->used = 0;
        }
    }
}

void sha256_final(sha256_ctx *ctx, uint8_t out[32])
{
    uint64_t bits = ctx->bits;
    uint8_t one = 0x80;
    sha256_update(ctx, &one, 1);
    uint8_t zero = 0;
    while (ctx->used != 56) sha256_update(ctx, &zero, 1);
    uint8_t tail[8];
    for (int i = 0; i < 8; i++) tail[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha256_update(ctx, tail, sizeof(tail));
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(ctx->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(ctx->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(ctx->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)ctx->h[i];
    }
}

/* ----------------------------- HMAC-SHA256 ------------------------------ */

void hmac_sha256_init(hmac_sha256_ctx *ctx, const uint8_t *key, size_t key_len)
{
    uint8_t block[64];
    memset(block, 0, sizeof(block));
    if (key_len > sizeof(block)) {
        sha256_ctx tmp;
        sha256_init(&tmp);
        sha256_update(&tmp, key, key_len);
        sha256_final(&tmp, block);
    } else if (key_len > 0) {
        memcpy(block, key, key_len);
    }
    uint8_t ipad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = (uint8_t)(block[i] ^ 0x36);
        ctx->opad[i] = (uint8_t)(block[i] ^ 0x5c);
    }
    sha256_init(&ctx->inner);
    sha256_update(&ctx->inner, ipad, sizeof(ipad));
    memset(ipad, 0, sizeof(ipad));
}

void hmac_sha256_update(hmac_sha256_ctx *ctx, const void *data, size_t len)
{
    sha256_update(&ctx->inner, data, len);
}

void hmac_sha256_final(hmac_sha256_ctx *ctx, uint8_t out[32])
{
    uint8_t inner[32];
    sha256_final(&ctx->inner, inner);
    sha256_ctx outer;
    sha256_init(&outer);
    sha256_update(&outer, ctx->opad, sizeof(ctx->opad));
    sha256_update(&outer, inner, sizeof(inner));
    sha256_final(&outer, out);
    memset(inner, 0, sizeof(inner));
    memset(ctx->opad, 0, sizeof(ctx->opad));
}

/* ------------------------------- SHA-512 -------------------------------- */

static const uint64_t SHA512_K[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};

static uint64_t rotr64(uint64_t v, int n) { return (v >> n) | (v << (64 - n)); }

static uint64_t rd64be(const uint8_t *p)
{
    return ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) |
           ((uint64_t)p[2] << 40) | ((uint64_t)p[3] << 32) |
           ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
           ((uint64_t)p[6] << 8) | (uint64_t)p[7];
}

static void sha512_block(sha512_ctx *ctx, const uint8_t *p)
{
    uint64_t w[80];
    for (int i = 0; i < 16; i++) w[i] = rd64be(p + i * 8);
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
    uint64_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], h = ctx->h[7];
    for (int i = 0; i < 80; i++) {
        uint64_t s1 = rotr64(e, 14) ^ rotr64(e, 18) ^ rotr64(e, 41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = h + s1 + ch + SHA512_K[i] + w[i];
        uint64_t s0 = rotr64(a, 28) ^ rotr64(a, 34) ^ rotr64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = s0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

void sha512_init(sha512_ctx *ctx)
{
    static const uint64_t init[8] = {
        0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
        0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL,
    };
    memcpy(ctx->h, init, sizeof(ctx->h));
    ctx->bits_lo = 0;
    ctx->bits_hi = 0;
    ctx->used = 0;
}

void sha512_update(sha512_ctx *ctx, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint64_t add = (uint64_t)len << 3;
    ctx->bits_lo += add;
    if (ctx->bits_lo < add) ctx->bits_hi++;
    ctx->bits_hi += (uint64_t)len >> 61;
    while (len > 0) {
        size_t take = sizeof(ctx->buf) - ctx->used;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->used, p, take);
        ctx->used += take;
        p += take;
        len -= take;
        if (ctx->used == sizeof(ctx->buf)) {
            sha512_block(ctx, ctx->buf);
            ctx->used = 0;
        }
    }
}

void sha512_final(sha512_ctx *ctx, uint8_t out[64])
{
    uint64_t lo = ctx->bits_lo, hi = ctx->bits_hi;
    uint8_t one = 0x80;
    sha512_update(ctx, &one, 1);
    uint8_t zero = 0;
    while (ctx->used != 112) sha512_update(ctx, &zero, 1);
    uint8_t tail[16];
    for (int i = 0; i < 8; i++) tail[i] = (uint8_t)(hi >> (56 - 8 * i));
    for (int i = 0; i < 8; i++) tail[8 + i] = (uint8_t)(lo >> (56 - 8 * i));
    sha512_update(ctx, tail, sizeof(tail));
    for (int i = 0; i < 8; i++) {
        for (int j = 0; j < 8; j++)
            out[i * 8 + j] = (uint8_t)(ctx->h[i] >> (56 - 8 * j));
    }
}

/* ------------------------- 256-bit helpers / field ----------------------- */

typedef struct { uint64_t w[4]; } u256;

typedef struct { u256 x, y; int ok; } ed_point;

static const u256 FE_P = {{
    0xffffffffffffffedULL, 0xffffffffffffffffULL,
    0xffffffffffffffffULL, 0x7fffffffffffffffULL
}};
/* Group order L = 2^252 + 27742317777372353535851937790883648493. */
static const u256 SC_L = {{
    0x5812631a5cf5d3edULL, 0x14def9dea2f79cd6ULL,
    0x0000000000000000ULL, 0x1000000000000000ULL
}};

static int u256_cmp(const u256 *a, const u256 *b)
{
    for (int i = 3; i >= 0; i--) {
        if (a->w[i] < b->w[i]) return -1;
        if (a->w[i] > b->w[i]) return 1;
    }
    return 0;
}

static int u256_is_zero(const u256 *a)
{
    return (a->w[0] | a->w[1] | a->w[2] | a->w[3]) == 0;
}

static u256 u256_zero(void) { u256 r = {{0, 0, 0, 0}}; return r; }

static u256 u256_from_u64(uint64_t v)
{
    u256 r = {{v, 0, 0, 0}};
    return r;
}

static uint64_t u256_add_raw(const u256 *a, const u256 *b, u256 *out)
{
    unsigned __int128 carry = 0;
    for (int i = 0; i < 4; i++) {
        unsigned __int128 v = (unsigned __int128)a->w[i] + b->w[i] + carry;
        out->w[i] = (uint64_t)v;
        carry = v >> 64;
    }
    return (uint64_t)carry;
}

static uint64_t u256_sub_raw(const u256 *a, const u256 *b, u256 *out)
{
    unsigned __int128 borrow = 0;
    for (int i = 0; i < 4; i++) {
        unsigned __int128 av = a->w[i];
        unsigned __int128 bv = (unsigned __int128)b->w[i] + borrow;
        out->w[i] = (uint64_t)(av - bv);
        borrow = av < bv ? 1 : 0;
    }
    return (uint64_t)borrow;
}

static u256 fe_add(const u256 *a, const u256 *b)
{
    u256 r;
    u256_add_raw(a, b, &r);
    if (u256_cmp(&r, &FE_P) >= 0) {
        u256 t;
        u256_sub_raw(&r, &FE_P, &t);
        r = t;
    }
    return r;
}

static u256 fe_sub(const u256 *a, const u256 *b)
{
    u256 r;
    if (u256_cmp(a, b) >= 0) {
        u256_sub_raw(a, b, &r);
        return r;
    }
    u256 t;
    u256_add_raw(a, &FE_P, &t);
    u256_sub_raw(&t, b, &r);
    return r;
}

static u256 fe_mul(const u256 *a, const u256 *b)
{
    uint64_t t[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 4; i++) {
        unsigned __int128 carry = 0;
        for (int j = 0; j < 4; j++) {
            unsigned __int128 v = (unsigned __int128)a->w[i] * b->w[j] +
                                  t[i + j] + carry;
            t[i + j] = (uint64_t)v;
            carry = v >> 64;
        }
        int k = i + 4;
        while (carry && k < 8) {
            unsigned __int128 s = (unsigned __int128)t[k] + carry;
            t[k] = (uint64_t)s;
            carry = s >> 64;
            k++;
        }
    }
    /* 2^256 == 38 (mod 2^255-19). Fold high 256 bits once. */
    uint64_t h[5] = {0, 0, 0, 0, 0};
    unsigned __int128 carry = 0;
    for (int i = 0; i < 4; i++) {
        unsigned __int128 v = (unsigned __int128)t[4 + i] * 38u + carry;
        h[i] = (uint64_t)v;
        carry = v >> 64;
    }
    h[4] = (uint64_t)carry;
    /* Add lo + h[0..3], keep carry and h[4] as an overflow count. */
    uint64_t r[4];
    carry = 0;
    for (int i = 0; i < 4; i++) {
        unsigned __int128 v = (unsigned __int128)t[i] + h[i] + carry;
        r[i] = (uint64_t)v;
        carry = v >> 64;
    }
    uint64_t extra = h[4] + (uint64_t)carry;
    /* Fold extra * 2^256 -> extra * 38. */
    while (extra != 0) {
        unsigned __int128 v = (unsigned __int128)r[0] + (unsigned __int128)extra * 38u;
        r[0] = (uint64_t)v;
        carry = v >> 64;
        for (int i = 1; i < 4; i++) {
            unsigned __int128 s = (unsigned __int128)r[i] + carry;
            r[i] = (uint64_t)s;
            carry = s >> 64;
        }
        extra = (uint64_t)carry;
    }
    u256 out = {{r[0], r[1], r[2], r[3]}};
    while (u256_cmp(&out, &FE_P) >= 0) {
        u256 tmp;
        u256_sub_raw(&out, &FE_P, &tmp);
        out = tmp;
    }
    return out;
}

static u256 fe_sqr(const u256 *a) { return fe_mul(a, a); }

static u256 fe_one(void) { return u256_from_u64(1); }

static int u256_bit(const u256 *a, int bit)
{
    if (bit < 0 || bit >= 256) return 0;
    return (int)((a->w[bit / 64] >> (bit % 64)) & 1u);
}

static u256 fe_pow(const u256 *base, const u256 *exp)
{
    u256 r = fe_one();
    for (int i = 255; i >= 0; i--) {
        r = fe_sqr(&r);
        if (u256_bit(exp, i)) r = fe_mul(&r, base);
    }
    return r;
}

static u256 fe_inv(const u256 *a)
{
    u256 exp;
    u256 two = u256_from_u64(2);
    u256_sub_raw(&FE_P, &two, &exp);          /* p - 2 */
    return fe_pow(a, &exp);
}

static u256 u256_shr3(const u256 *a)
{
    u256 r;
    for (int i = 0; i < 4; i++) {
        uint64_t lo = a->w[i] >> 3;
        uint64_t hi = (i < 3) ? (a->w[i + 1] << 61) : 0;
        r.w[i] = lo | hi;
    }
    return r;
}

static u256 u256_shr2(const u256 *a)
{
    u256 r;
    for (int i = 0; i < 4; i++) {
        uint64_t lo = a->w[i] >> 2;
        uint64_t hi = (i < 3) ? (a->w[i + 1] << 62) : 0;
        r.w[i] = lo | hi;
    }
    return r;
}

static u256 fe_odd_fix(const u256 *x)
{
    if ((x->w[0] & 1u) && !u256_is_zero(x))
        return fe_sub(&FE_P, x);
    return *x;
}

/* Ed25519 curve constants, computed once. */
static int ed_init_done;
static u256 ED_D, ED_SQRT_M1, ED_BX, ED_BY;

static void ed_init(void)
{
    if (ed_init_done) return;
    /* d = -121665 / 121666 mod p */
    u256 n = u256_from_u64(121665), den = u256_from_u64(121666);
    u256 inv = fe_inv(&den);
    u256 q = fe_mul(&n, &inv);
    ED_D = u256_is_zero(&q) ? u256_zero() : fe_sub(&FE_P, &q);
    u256 one = fe_one();
    u256 pm1;
    u256_sub_raw(&FE_P, &one, &pm1);
    u256 exp4 = u256_shr2(&pm1);
    u256 two = u256_from_u64(2);
    ED_SQRT_M1 = fe_pow(&two, &exp4); /* sqrt(-1) = 2^((p-1)/4) */
    /* y = 4/5, x = even root of x^2 = (y^2-1)/(d*y^2+1) */
    u256 five = u256_from_u64(5), four = u256_from_u64(4);
    u256 inv5 = fe_inv(&five);
    ED_BY = fe_mul(&four, &inv5);
    u256 y2 = fe_sqr(&ED_BY);
    u256 y2m1 = fe_sub(&y2, &one);
    u256 dy2 = fe_mul(&ED_D, &y2);
    u256 denom = fe_add(&dy2, &one);
    u256 invden = fe_inv(&denom);
    u256 xx = fe_mul(&y2m1, &invden);
    u256 p3;
    u256 three = u256_from_u64(3);
    u256_add_raw(&FE_P, &three, &p3);
    u256 sqexp = u256_shr3(&p3);
    u256 x = fe_pow(&xx, &sqexp);
    u256 xx2 = fe_sqr(&x);
    if (u256_cmp(&xx2, &xx) != 0)
        x = fe_mul(&x, &ED_SQRT_M1);
    ED_BX = fe_odd_fix(&x);
    ed_init_done = 1;
}

static int ed_decode_point(const uint8_t in[32], ed_point *out)
{
    ed_init();
    u256 y = u256_zero();
    for (int i = 0; i < 4; i++) {
        uint64_t v = 0;
        for (int j = 7; j >= 0; j--)
            v = (v << 8) | in[i * 8 + j];
        y.w[i] = v;
    }
    int sign = (int)(in[31] >> 7);
    uint64_t mask = ~(1ULL << 63);
    y.w[3] &= mask;
    if (u256_cmp(&y, &FE_P) >= 0) return -1;
    /* x^2 = (y^2 - 1) / (d*y^2 + 1) */
    u256 y2 = fe_sqr(&y);
    u256 one = fe_one();
    u256 y2m1 = fe_sub(&y2, &one);
    u256 dy2 = fe_mul(&ED_D, &y2);
    u256 denom = fe_add(&dy2, &one);
    if (u256_is_zero(&denom)) return -1;
    u256 invden = fe_inv(&denom);
    u256 xx = fe_mul(&y2m1, &invden);
    u256 p3;
    u256 three = u256_from_u64(3);
    u256_add_raw(&FE_P, &three, &p3);
    u256 sqexp = u256_shr3(&p3);
    u256 x = fe_pow(&xx, &sqexp);
    u256 sqx = fe_sqr(&x);
    if (u256_cmp(&sqx, &xx) != 0)
        x = fe_mul(&x, &ED_SQRT_M1);
    sqx = fe_sqr(&x);
    if (u256_cmp(&sqx, &xx) != 0) return -1;
    if (u256_is_zero(&x) && sign) return -1;
    if ((int)(x.w[0] & 1u) != sign)
        x = u256_is_zero(&x) ? x : fe_sub(&FE_P, &x);
    out->x = x;
    out->y = y;
    out->ok = 1;
    return 0;
}

static ed_point ed_point_add(ed_point a, ed_point b)
{
    ed_point r;
    memset(&r, 0, sizeof(r));
    if (!a.ok || !b.ok) return r;
    /* k = d*x1*x2*y1*y2 */
    u256 x1x2 = fe_mul(&a.x, &b.x);
    u256 y1y2 = fe_mul(&a.y, &b.y);
    u256 x1y2x2y1 = fe_mul(&x1x2, &y1y2);
    u256 k = fe_mul(&ED_D, &x1y2x2y1);
    u256 one = fe_one();
    u256 d1 = fe_add(&one, &k);
    u256 d2 = fe_sub(&one, &k);
    if (u256_is_zero(&d1) || u256_is_zero(&d2)) return r;
    /* x3 = (x1*y2 + x2*y1) / (1+k) */
    u256 axby = fe_mul(&a.x, &b.y);
    u256 bxay = fe_mul(&b.x, &a.y);
    u256 numx = fe_add(&axby, &bxay);
    u256 invd1 = fe_inv(&d1);
    r.x = fe_mul(&numx, &invd1);
    /* y3 = (y1*y2 + x1*x2) / (1-k) */
    u256 numy = fe_add(&y1y2, &x1x2);
    u256 invd2 = fe_inv(&d2);
    r.y = fe_mul(&numy, &invd2);
    r.ok = 1;
    return r;
}

static ed_point ed_scalar_mult(const uint8_t scalar[32], ed_point p)
{
    ed_point r;
    r.x = u256_zero();
    r.y = fe_one();
    r.ok = 1;
    for (int i = 0; i < 256; i++) {
        int bit = (scalar[i / 8] >> (i % 8)) & 1;
        if (bit) r = ed_point_add(r, p);
        p = ed_point_add(p, p);
        if (!p.ok || !r.ok) break;
    }
    return r;
}

static void ed_encode_point(const ed_point *p, uint8_t out[32])
{
    for (int i = 0; i < 4; i++) {
        uint64_t v = p->y.w[i];
        for (int j = 0; j < 8; j++)
            out[i * 8 + j] = (uint8_t)(v >> (8 * j));
    }
    if (p->x.w[0] & 1u) out[31] |= 0x80;
}

/* Reduce a 64-byte little-endian integer modulo L using long division bits. */
static void ed_scalar_mod_l(const uint8_t digest[64], u256 *out)
{
    u256 rem = u256_zero();
    for (int i = 511; i >= 0; i--) {
        int bit = (digest[i / 8] >> (i % 8)) & 1;
        unsigned __int128 v = (unsigned __int128)rem.w[0] * 2u + (unsigned)bit;
        rem.w[0] = (uint64_t)v;
        unsigned __int128 carry = v >> 64;
        for (int k = 1; k < 4; k++) {
            unsigned __int128 s = (unsigned __int128)rem.w[k] * 2u + carry;
            rem.w[k] = (uint64_t)s;
            carry = s >> 64;
        }
        if (u256_cmp(&rem, &SC_L) >= 0) {
            u256 t;
            u256_sub_raw(&rem, &SC_L, &t);
            rem = t;
        }
    }
    *out = rem;
}

int ed25519_verify(const uint8_t public_key[32], const uint8_t *message,
                   size_t message_len, const uint8_t signature[64])
{
    ed_init();
    ed_point A, R;
    if (ed_decode_point(public_key, &A) != 0) return 0;
    if (ed_decode_point(signature, &R) != 0) return 0;
    u256 S = u256_zero();
    for (int i = 0; i < 4; i++) {
        uint64_t v = 0;
        for (int j = 7; j >= 0; j--)
            v = (v << 8) | signature[32 + i * 8 + j];
        S.w[i] = v;
    }
    if (u256_cmp(&S, &SC_L) >= 0) return 0;
    sha512_ctx hctx;
    sha512_init(&hctx);
    sha512_update(&hctx, signature, 32);
    sha512_update(&hctx, public_key, 32);
    if (message_len) sha512_update(&hctx, message, message_len);
    uint8_t digest[64];
    sha512_final(&hctx, digest);
    u256 h;
    ed_scalar_mod_l(digest, &h);
    uint8_t h_bytes[32];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 8; j++)
            h_bytes[i * 8 + j] = (uint8_t)(h.w[i] >> (8 * j));
    ed_point hA = ed_scalar_mult(h_bytes, A);
    ed_point rhs = ed_point_add(R, hA);
    ed_point base;
    base.x = ED_BX;
    base.y = ED_BY;
    base.ok = 1;
    ed_point lhs = ed_scalar_mult(signature + 32, base);
    if (!rhs.ok || !lhs.ok) return 0;
    uint8_t a[32], b[32];
    /* ed_scalar_mult uses the scalar bytes directly; S is already in memory
     * little-endian at signature+32, matching its bit order. */
    ed_encode_point(&rhs, a);
    ed_encode_point(&lhs, b);
    uint8_t diff = 0;
    for (int i = 0; i < 32; i++) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}
