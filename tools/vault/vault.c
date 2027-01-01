/* nova-vault — Kho bảo mật: mã hoá tệp (ảnh, video, tài liệu) bằng
 * ChaCha20-Poly1305, khoá chính bọc bằng khoá dẫn xuất từ mật mã (PBKDF2).
 *
 * Mô hình (thiết kế đích, không phải ranh giới kernel — xem
 * docs/SECURITY_DESIGN.md): toàn hệ chạy root nên kho bảo vệ dữ liệu "nghỉ"
 * (mất máy, tắt máy, chép /opt), không chống kẻ đã có shell root khi máy đang
 * mở khoá. Không dùng OpenSSL: kernel không có CRYPTO_USER_API và rootfs không
 * có thư viện mã hoá, nên mọi nguyên thủy viết trong file này và được đối chiếu
 * vector RFC ở `selftest`.
 *
 *   /opt/vault/key.nvk        phong bì: NOVAKEY1 | iter | salt | nonce |
 *                             ChaCha20-Poly1305(master, KEK) || tag;
 *                             KEK = PBKDF2-HMAC-SHA256(mật mã, salt, iter)
 *   /opt/vault/index.nvi      mục lục mã hoá bằng HKDF(master, "index")
 *   /opt/vault/objects/<id>   tệp mã hoá; DEK = HKDF(master, salt = id)
 *   /opt/vault/thumbs/<id>    ảnh thu nhỏ mã hoá (tuỳ chọn, do app gửi vào)
 *   /opt/vault/count          số mục (không mật) để hiện khi đang khoá
 *   /run/nova-vault/key       master sau khi mở khoá (RAM, mất khi reboot)
 *   /run/nova-vault/tmp/      bản giải mã tạm để mở xem
 *
 * Mật mã là PIN màn hình khóa của shell (/opt/state/pin_sha256). Sau khi khởi
 * động phải nhập mật mã một lần (shell gọi `unlock` khi PIN đúng); vân tay chỉ
 * mở khóa màn hình/khóa ứng dụng, không dẫn xuất được khoá.
 *
 * CLI (exit 0 OK; 3 khoá đang khoá; 4 chưa khởi tạo; 1 lỗi/sai mật mã):
 *   status                      -> "INIT n=%u" | "LOCKED n=%u" | "UNLOCKED n=%u"
 *   init | unlock | lock        (mật mã đọc từ stdin, dòng đầu)
 *   changepin                   (stdin: mật mã cũ rồi mật mã mới)
 *   add [--keep] [--thumb F] FILE...   -> "OK <id> <name>" mỗi tệp
 *   extract ID DEST | open ID (-> in đường dẫn /run/nova-vault/tmp/<name>)
 *   thumb ID DEST | remove ID... | selftest
 *   list                        -> "id\tsize\tmtime\tmime\tthumb\tname"
 * Env NOVA_VAULT_DIR, NOVA_VAULT_RUN (test host).
 */
#define _GNU_SOURCE 1
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define VAULT_DIR_DEFAULT "/opt/vault"
#define RUN_DIR_DEFAULT "/run/nova-vault"
#define KEY_ITERS 200000
#define KEY_MAGIC "NOVAKEY1"
#define IDX_MAGIC "NOVAIDX1"
#define OBJ_MAGIC "NOVAENC1"
#define CHUNK 65536
#define THUMB_MAX (256 * 1024)
#define MAX_ENTRIES 4096
#define OBJ_F_THUMB 1u
#define OBJ_F_IS_THUMB 2u

static void die(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));
static void die(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	exit(1);
}

static void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);

	if(!p)
		die("nova-vault: out of memory (%zu)", n);
	return p;
}

/* ---------- little endian ---------- */
static uint32_t ld32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	       (uint32_t)p[3] << 24;
}

static uint64_t ld64(const uint8_t *p)
{
	return (uint64_t)ld32(p) | (uint64_t)ld32(p + 4) << 32;
}

static void st32(uint8_t *p, uint32_t v)
{
	for(int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

static void st64(uint8_t *p, uint64_t v)
{
	for(int i = 0; i < 8; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

/* ---------- SHA-256 (FIPS 180-4) ---------- */
typedef struct {
	uint32_t h[8];
	uint64_t len;
	uint8_t buf[64];
	size_t n;
} sha256_t;

static uint32_t ror(uint32_t x, int n) { return x >> n | x << (32 - n); }

static void sha256_compress(uint32_t *h, const uint8_t *p)
{
	static const uint32_t K[64] = {
		0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
		0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
		0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
		0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
		0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
		0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
		0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
		0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
		0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
		0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
		0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
	uint32_t w[64];

	for(int i = 0; i < 16; i++)
		w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 |
		       (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	for(int i = 16; i < 64; i++) {
		uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3;
		uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10;

		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6],
		 hh = h[7];

	for(int i = 0; i < 64; i++) {
		uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
		uint32_t ch = (e & f) ^ (~e & g);
		uint32_t t1 = hh + S1 + ch + K[i] + w[i];
		uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
		uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
		uint32_t t2 = S0 + mj;

		hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
	}
	h[0] += a; h[1] += b; h[2] += c; h[3] += d;
	h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

static void sha256_init(sha256_t *s)
{
	static const uint32_t iv[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372,
					0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab,
					0x5be0cd19 };

	memcpy(s->h, iv, sizeof iv);
	s->len = 0;
	s->n = 0;
}

static void sha256_update(sha256_t *s, const void *data, size_t len)
{
	const uint8_t *p = data;

	s->len += len;
	while(len) {
		size_t k = 64 - s->n;

		if(k > len)
			k = len;
		memcpy(s->buf + s->n, p, k);
		s->n += k;
		p += k;
		len -= k;
		if(s->n == 64) {
			sha256_compress(s->h, s->buf);
			s->n = 0;
		}
	}
}

static void sha256_final(sha256_t *s, uint8_t out[32])
{
	uint64_t bits = s->len * 8;
	uint8_t pad = 0x80, l[8];

	sha256_update(s, &pad, 1);
	pad = 0;
	while(s->n != 56)
		sha256_update(s, &pad, 1);
	for(int i = 0; i < 8; i++) /* chiều dài bit, big-endian */
		l[i] = (uint8_t)(bits >> (56 - 8 * i));
	sha256_update(s, l, 8);
	/* digest là big-endian */
	for(int i = 0; i < 8; i++) {
		out[4 * i] = (uint8_t)(s->h[i] >> 24);
		out[4 * i + 1] = (uint8_t)(s->h[i] >> 16);
		out[4 * i + 2] = (uint8_t)(s->h[i] >> 8);
		out[4 * i + 3] = (uint8_t)s->h[i];
	}
}

static void sha256_buf(const void *data, size_t len, uint8_t out[32])
{
	sha256_t s;

	sha256_init(&s);
	sha256_update(&s, data, len);
	sha256_final(&s, out);
}

static void hmac_sha256(const uint8_t *key, size_t klen, const void *msg,
			size_t mlen, uint8_t out[32])
{
	uint8_t k[64], ipad[64], opad[64], kd[32];
	sha256_t s;

	memset(k, 0, sizeof k);
	if(klen > 64) {
		sha256_buf(key, klen, kd);
		memcpy(k, kd, 32);
	} else
		memcpy(k, key, klen);
	for(int i = 0; i < 64; i++) {
		ipad[i] = k[i] ^ 0x36;
		opad[i] = k[i] ^ 0x5c;
	}
	sha256_init(&s);
	sha256_update(&s, ipad, 64);
	sha256_update(&s, msg, mlen);
	sha256_final(&s, kd);
	sha256_init(&s);
	sha256_update(&s, opad, 64);
	sha256_update(&s, kd, 32);
	sha256_final(&s, out);
}

/* HKDF-SHA256 (RFC 5869), L = 32 → một khối T(1). */
static void hkdf_sha256(const uint8_t *ikm, size_t ilen, const void *salt, size_t slen,
			const void *info, size_t ninfo, uint8_t okm[32])
{
	uint8_t prk[32], zero[32] = { 0 }, msg[128];

	if(ninfo > sizeof msg - 1)
		die("nova-vault: hkdf info too long");
	if(slen)
		hmac_sha256(salt, slen, ikm, ilen, prk);
	else
		hmac_sha256(zero, 32, ikm, ilen, prk);
	memcpy(msg, info, ninfo);
	msg[ninfo] = 1;
	hmac_sha256(prk, 32, msg, ninfo + 1, okm);
}

/* PBKDF2-HMAC-SHA256 (RFC 8018), dkLen = 32 → một khối. */
static void pbkdf2_sha256(const void *pw, size_t pwlen, const uint8_t *salt,
			  size_t slen, uint32_t iters, uint8_t out[32])
{
	uint8_t u[32], m[128];

	if(slen > sizeof m - 4)
		die("nova-vault: pbkdf2 salt too long");
	memcpy(m, salt, slen);
	m[slen] = 0;
	m[slen + 1] = 0;
	m[slen + 2] = 0;
	m[slen + 3] = 1;
	hmac_sha256(pw, pwlen, m, slen + 4, u);
	memcpy(out, u, 32);
	for(uint32_t i = 1; i < iters; i++) {
		hmac_sha256(pw, pwlen, u, 32, u);
		for(int j = 0; j < 32; j++)
			out[j] ^= u[j];
	}
}

/* ---------- ChaCha20 (RFC 8439 §2.3–2.4) ---------- */
typedef struct {
	uint32_t x[16];
	uint8_t buf[64];
	size_t n;
} chacha20_t;

static void chacha20_init(chacha20_t *c, const uint8_t key[32], const uint8_t nonce[12],
			  uint32_t counter)
{
	static const char sigma[] = "expand 32-byte k";

	for(int i = 0; i < 4; i++)
		c->x[i] = ld32((const uint8_t *)sigma + 4 * i);
	for(int i = 0; i < 8; i++)
		c->x[4 + i] = ld32(key + 4 * i);
	c->x[12] = counter;
	for(int i = 0; i < 3; i++)
		c->x[13 + i] = ld32(nonce + 4 * i);
	c->n = 64; /* buộc sinh khối đầu tiên ở lần xor đầu */
}

#define CHQR(a, b, c, d)                                                      \
	do {                                                                  \
		a += b; d ^= a; d = d << 16 | d >> 16;                         \
		c += d; b ^= c; b = b << 12 | b >> 20;                         \
		a += b; d ^= a; d = d << 8 | d >> 24;                          \
		c += d; b ^= c; b = b << 7 | b >> 25;                          \
	} while(0)

static void chacha20_block(chacha20_t *c)
{
	uint32_t s[16];

	memcpy(s, c->x, sizeof s);
	for(int i = 0; i < 10; i++) {
		CHQR(s[0], s[4], s[8], s[12]);
		CHQR(s[1], s[5], s[9], s[13]);
		CHQR(s[2], s[6], s[10], s[14]);
		CHQR(s[3], s[7], s[11], s[15]);
		CHQR(s[0], s[5], s[10], s[15]);
		CHQR(s[1], s[6], s[11], s[12]);
		CHQR(s[2], s[7], s[8], s[13]);
		CHQR(s[3], s[4], s[9], s[14]);
	}
	for(int i = 0; i < 16; i++)
		st32(c->buf + 4 * i, s[i] + c->x[i]);
	c->x[12]++;
}

static void chacha20_xor(chacha20_t *c, uint8_t *io, size_t len)
{
	while(len) {
		if(c->n == 64) {
			chacha20_block(c);
			c->n = 0;
		}
		size_t k = 64 - c->n;

		if(k > len)
			k = len;
		for(size_t i = 0; i < k; i++)
			io[i] ^= c->buf[c->n + i];
		io += k;
		c->n += k;
		len -= k;
	}
}

/* ---------- Poly1305 (RFC 8439 §2.5; limbs 26 bit như poly1305-donna-32) ---------- */
typedef struct {
	uint32_t r[5], h[5], pad[4];
	uint8_t buf[16];
	size_t n;
} poly1305_t;

static void poly1305_init(poly1305_t *p, const uint8_t key[32])
{
	uint32_t t0 = ld32(key), t1 = ld32(key + 4), t2 = ld32(key + 8),
		 t3 = ld32(key + 12);

	/* r &= 0x0ffffffc0ffffffc0ffffffc0fffffff */
	p->r[0] = t0 & 0x3ffffff;
	p->r[1] = ((t0 >> 26) | (t1 << 6)) & 0x3ffff03;
	p->r[2] = ((t1 >> 20) | (t2 << 12)) & 0x3ffc0ff;
	p->r[3] = ((t2 >> 14) | (t3 << 18)) & 0x3f03fff;
	p->r[4] = (t3 >> 8) & 0x00fffff;
	memset(p->h, 0, sizeof p->h);
	for(int i = 0; i < 4; i++)
		p->pad[i] = ld32(key + 16 + 4 * i);
	p->n = 0;
}

static void poly1305_block(poly1305_t *p, const uint8_t *m, uint32_t hibit)
{
	uint32_t *r = p->r, *h = p->h;
	uint32_t s1 = r[1] * 5, s2 = r[2] * 5, s3 = r[3] * 5, s4 = r[4] * 5;
	uint32_t t0 = ld32(m), t1 = ld32(m + 4), t2 = ld32(m + 8), t3 = ld32(m + 12);
	uint64_t d0, d1, d2, d3, d4;
	uint32_t c;

	h[0] += t0 & 0x3ffffff;
	h[1] += ((t0 >> 26) | (t1 << 6)) & 0x3ffffff;
	h[2] += ((t1 >> 20) | (t2 << 12)) & 0x3ffffff;
	h[3] += ((t2 >> 14) | (t3 << 18)) & 0x3ffffff;
	h[4] += (t3 >> 8) | hibit;
	d0 = (uint64_t)h[0] * r[0] + (uint64_t)h[1] * s4 + (uint64_t)h[2] * s3 +
	     (uint64_t)h[3] * s2 + (uint64_t)h[4] * s1;
	d1 = (uint64_t)h[0] * r[1] + (uint64_t)h[1] * r[0] + (uint64_t)h[2] * s4 +
	     (uint64_t)h[3] * s3 + (uint64_t)h[4] * s2;
	d2 = (uint64_t)h[0] * r[2] + (uint64_t)h[1] * r[1] + (uint64_t)h[2] * r[0] +
	     (uint64_t)h[3] * s4 + (uint64_t)h[4] * s3;
	d3 = (uint64_t)h[0] * r[3] + (uint64_t)h[1] * r[2] + (uint64_t)h[2] * r[1] +
	     (uint64_t)h[3] * r[0] + (uint64_t)h[4] * s4;
	d4 = (uint64_t)h[0] * r[4] + (uint64_t)h[1] * r[3] + (uint64_t)h[2] * r[2] +
	     (uint64_t)h[3] * r[1] + (uint64_t)h[4] * r[0];
	c = (uint32_t)(d0 >> 26); h[0] = (uint32_t)d0 & 0x3ffffff;
	d1 += c; c = (uint32_t)(d1 >> 26); h[1] = (uint32_t)d1 & 0x3ffffff;
	d2 += c; c = (uint32_t)(d2 >> 26); h[2] = (uint32_t)d2 & 0x3ffffff;
	d3 += c; c = (uint32_t)(d3 >> 26); h[3] = (uint32_t)d3 & 0x3ffffff;
	d4 += c; c = (uint32_t)(d4 >> 26); h[4] = (uint32_t)d4 & 0x3ffffff;
	h[0] += c * 5; c = h[0] >> 26; h[0] &= 0x3ffffff; h[1] += c;
}

static void poly1305_update(poly1305_t *p, const uint8_t *m, size_t len)
{
	while(len) {
		if(p->n == 16) {
			poly1305_block(p, p->buf, 1u << 24);
			p->n = 0;
		}
		size_t k = 16 - p->n;

		if(k > len)
			k = len;
		memcpy(p->buf + p->n, m, k);
		p->n += k;
		m += k;
		len -= k;
	}
}

static void poly1305_final(poly1305_t *p, uint8_t out[16])
{
	uint32_t *h = p->h, g0, g1, g2, g3, g4, c, mask;
	uint64_t f;

	if(p->n == 16) {
		poly1305_block(p, p->buf, 1u << 24);
	} else if(p->n) {
		/* khối cuối không đủ 16 byte: thêm 0x01 rồi đệm 0, không có bit cao. */
		p->buf[p->n] = 1;
		for(size_t i = p->n + 1; i < 16; i++)
			p->buf[i] = 0;
		poly1305_block(p, p->buf, 0);
	}
	p->n = 0;
	/* fully carry h */
	c = h[1] >> 26; h[1] &= 0x3ffffff;
	h[2] += c; c = h[2] >> 26; h[2] &= 0x3ffffff;
	h[3] += c; c = h[3] >> 26; h[3] &= 0x3ffffff;
	h[4] += c; c = h[4] >> 26; h[4] &= 0x3ffffff;
	h[0] += c * 5; c = h[0] >> 26; h[0] &= 0x3ffffff; h[1] += c;
	/* h + -p */
	g0 = h[0] + 5; c = g0 >> 26; g0 &= 0x3ffffff;
	g1 = h[1] + c; c = g1 >> 26; g1 &= 0x3ffffff;
	g2 = h[2] + c; c = g2 >> 26; g2 &= 0x3ffffff;
	g3 = h[3] + c; c = g3 >> 26; g3 &= 0x3ffffff;
	g4 = h[4] + c - (1u << 26);
	/* chọn h nếu h < p, chọn h + -p nếu h >= p */
	mask = (g4 >> 31) - 1;
	g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
	mask = ~mask;
	h[0] = (h[0] & mask) | g0;
	h[1] = (h[1] & mask) | g1;
	h[2] = (h[2] & mask) | g2;
	h[3] = (h[3] & mask) | g3;
	h[4] = (h[4] & mask) | g4;
	/* h = h % 2^128 */
	h[0] = (h[0] | (h[1] << 26)) & 0xffffffff;
	h[1] = ((h[1] >> 6) | (h[2] << 20)) & 0xffffffff;
	h[2] = ((h[2] >> 12) | (h[3] << 14)) & 0xffffffff;
	h[3] = ((h[3] >> 18) | (h[4] << 8)) & 0xffffffff;
	/* mac = (h + pad) % 2^128 */
	f = (uint64_t)h[0] + p->pad[0]; h[0] = (uint32_t)f;
	f = (uint64_t)h[1] + p->pad[1] + (f >> 32); h[1] = (uint32_t)f;
	f = (uint64_t)h[2] + p->pad[2] + (f >> 32); h[2] = (uint32_t)f;
	f = (uint64_t)h[3] + p->pad[3] + (f >> 32); h[3] = (uint32_t)f;
	for(int i = 0; i < 4; i++)
		st32(out + 4 * i, h[i]);
}

static int ct_equal(const uint8_t *a, const uint8_t *b, size_t n)
{
	uint8_t d = 0;

	for(size_t i = 0; i < n; i++)
		d |= a[i] ^ b[i];
	return d == 0;
}

/* ---------- AEAD ChaCha20-Poly1305 (RFC 8439 §2.8), dạng stream ---------- */
typedef struct {
	chacha20_t cc;
	poly1305_t poly;
	uint64_t aad_n, ct_n;
	uint8_t tag[16];
} aead_t;

static void aead_pad16(poly1305_t *p, uint64_t n)
{
	uint8_t z[16] = { 0 };

	if(n % 16)
		poly1305_update(p, z, 16 - n % 16);
}

static void aead_init(aead_t *a, const uint8_t key[32], const uint8_t nonce[12],
		      const uint8_t *aad, size_t alen)
{
	uint8_t block0[64];

	chacha20_init(&a->cc, key, nonce, 0);
	chacha20_block(&a->cc); /* khối counter 0: 32 byte đầu = khoá poly1305 */
	memcpy(block0, a->cc.buf, 64);
	a->cc.n = 64;            /* dữ liệu dùng counter 1.. */
	poly1305_init(&a->poly, block0);
	a->aad_n = alen;
	a->ct_n = 0;
	if(alen)
		poly1305_update(&a->poly, aad, alen);
	aead_pad16(&a->poly, alen);
}

/* Mã hoá in place: xor trước rồi tính Poly1305 trên ciphertext. */
static void aead_push(aead_t *a, uint8_t *io, size_t len)
{
	if(!len)
		return;
	chacha20_xor(&a->cc, io, len);
	poly1305_update(&a->poly, io, len);
	a->ct_n += len;
}

/* Giải mã in place: Poly1305 phải nhận ciphertext (dữ liệu vào) TRƯỚC khi xor. */
static void aead_pull(aead_t *a, uint8_t *io, size_t len)
{
	if(!len)
		return;
	poly1305_update(&a->poly, io, len);
	chacha20_xor(&a->cc, io, len);
	a->ct_n += len;
}

static void aead_final(aead_t *a)
{
	uint8_t lb[16];

	aead_pad16(&a->poly, a->ct_n);
	st64(lb, a->aad_n);
	st64(lb + 8, a->ct_n);
	poly1305_update(&a->poly, lb, 16);
	poly1305_final(&a->poly, a->tag);
}

static void hex(const uint8_t *b, size_t n, char *out)
{
	static const char hx[] = "0123456789abcdef";

	for(size_t i = 0; i < n; i++) {
		out[2 * i] = hx[b[i] >> 4];
		out[2 * i + 1] = hx[b[i] & 15];
	}
	out[2 * n] = 0;
}

static int unhex32(const char *s, uint8_t out[16])
{
	if(strlen(s) != 32)
		return 0;
	for(int i = 0; i < 16; i++) {
		unsigned v;

		if(sscanf(s + 2 * i, "%2x", &v) != 1)
			return 0;
		out[i] = (uint8_t)v;
	}
	return 1;
}

static void rand_bytes(uint8_t *b, size_t n)
{
	FILE *f = fopen("/dev/urandom", "rb");

	if(!f || fread(b, 1, n, f) != n)
		die("nova-vault: cannot read /dev/urandom");
	fclose(f);
}

/* ---------- đường dẫn / file ---------- */
static void vdir(char *out, size_t n)
{
	const char *e = getenv("NOVA_VAULT_DIR");

	snprintf(out, n, "%s", (e && *e) ? e : VAULT_DIR_DEFAULT);
}

static void rundir(char *out, size_t n)
{
	const char *e = getenv("NOVA_VAULT_RUN");

	snprintf(out, n, "%s", (e && *e) ? e : RUN_DIR_DEFAULT);
}

static void mkdirs(const char *path)
{
	char tmp[1024];

	snprintf(tmp, sizeof tmp, "%s", path);
	for(char *p = tmp + 1; *p; p++) {
		if(*p != '/')
			continue;
		*p = 0;
		mkdir(tmp, 0700);
		*p = '/';
	}
	mkdir(path, 0700);
}

static void mkdir_parent(const char *path)
{
	char tmp[1024], *slash = strrchr(tmp, '/');

	snprintf(tmp, sizeof tmp, "%s", path);
	slash = strrchr(tmp, '/');
	if(!slash || slash == tmp)
		return;
	*slash = 0;
	mkdirs(tmp);
}

static void rmtree(const char *path)
{
	DIR *d = opendir(path);
	struct dirent *e;
	char sub[1024];

	if(!d)
		return;
	while((e = readdir(d)) != NULL) {
		if(!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
		if (unlink(sub) < 0)
			rmtree(sub);
	}
	closedir(d);
	rmdir(path);
}

static void write_atomic(const char *path, const void *data, size_t len, mode_t mode)
{
	char tmp[1024];
	FILE *f;

	mkdir_parent(path);
	snprintf(tmp, sizeof tmp, "%s.tmp.%d", path, (int)getpid());
	f = fopen(tmp, "wb");
	if(!f)
		die("nova-vault: cannot write %s: %s", tmp, strerror(errno));
	if(len && fwrite(data, 1, len, f) != len) {
		fclose(f);
		unlink(tmp);
		die("nova-vault: short write %s", tmp);
	}
	fflush(f);
	fsync(fileno(f));
	fclose(f);
	chmod(tmp, mode);
	if(rename(tmp, path) < 0) {
		unlink(tmp);
		die("nova-vault: rename to %s: %s", path, strerror(errno));
	}
}

static uint8_t *read_all(const char *path, size_t *len, size_t max)
{
	FILE *f = fopen(path, "rb");
	uint8_t *b = NULL;
	size_t n = 0, cap = 0;

	if(!f)
		return NULL;
	for(;;) {
		if(n == cap) {
			cap = cap ? cap * 2 : 4096;
			b = realloc(b, cap);
			if(!b)
				die("nova-vault: out of memory");
		}
		size_t k = fread(b + n, 1, cap - n, f);

		n += k;
		if(n > max) {
			fclose(f);
			free(b);
			return NULL;
		}
		if(k == 0)
			break;
	}
	fclose(f);
	*len = n;
	return b;
}

static int read_pin(char *out, size_t n)
{
	if(!fgets(out, (int)n, stdin))
		return 0;
	size_t l = strlen(out);

	while(l && (out[l - 1] == '\n' || out[l - 1] == '\r'))
		out[--l] = 0;
	return l > 0;
}

static const char *mime_of(const char *name)
{
	const char *e = strrchr(name, '.');

	if(!e)
		return "application/octet-stream";
	e++;
	if(!strcasecmp(e, "jpg") || !strcasecmp(e, "jpeg"))
		return "image/jpeg";
	if(!strcasecmp(e, "png"))
		return "image/png";
	if(!strcasecmp(e, "gif"))
		return "image/gif";
	if(!strcasecmp(e, "bmp"))
		return "image/bmp";
	if(!strcasecmp(e, "webp"))
		return "image/webp";
	if(!strcasecmp(e, "mp4") || !strcasecmp(e, "m4v"))
		return "video/mp4";
	if(!strcasecmp(e, "mkv"))
		return "video/x-matroska";
	if(!strcasecmp(e, "webm"))
		return "video/webm";
	if(!strcasecmp(e, "3gp"))
		return "video/3gpp";
	if(!strcasecmp(e, "mov"))
		return "video/quicktime";
	if(!strcasecmp(e, "mp3"))
		return "audio/mpeg";
	if(!strcasecmp(e, "m4a") || !strcasecmp(e, "aac"))
		return "audio/mp4";
	if(!strcasecmp(e, "flac"))
		return "audio/flac";
	if(!strcasecmp(e, "wav"))
		return "audio/wav";
	if(!strcasecmp(e, "ogg") || !strcasecmp(e, "oga"))
		return "audio/ogg";
	if(!strcasecmp(e, "pdf"))
		return "application/pdf";
	if(!strcasecmp(e, "txt"))
		return "text/plain";
	return "application/octet-stream";
}

/* ---------- mục lục ---------- */
typedef struct {
	uint8_t id[16];
	uint64_t size;
	int64_t mtime;
	char name[256];
	char mime[40];
	uint8_t has_thumb;
	uint8_t sha[32];
} ent_t;

typedef struct {
	int n;
	ent_t e[MAX_ENTRIES];
} index_t;

/* Phong bì khoá: AAD = 40 byte đầu (magic..nonce). */
static const size_t ENV_AAD = 8 + 4 + 16 + 12;
static const size_t ENV_LEN = 8 + 4 + 16 + 12 + 32 + 16;

static int load_master(uint8_t master[32])
{
	char rd[512];
	size_t n;
	uint8_t *b;

	rundir(rd, sizeof rd);
	snprintf(rd + strlen(rd), sizeof(rd) - strlen(rd), "/key");
	b = read_all(rd, &n, 32);
	if(!b || n != 32) {
		free(b);
		return -1;
	}
	memcpy(master, b, 32);
	free(b);
	return 0;
}

static void idx_key(const uint8_t master[32], uint8_t key[32])
{
	hkdf_sha256(master, 32, "nova-vault-index", 16, "index", 5, key);
}

static void obj_key(const uint8_t master[32], const uint8_t id[16], uint8_t key[32])
{
	hkdf_sha256(master, 32, id, 16, "nova-vault-file", 14, key);
}

static int index_load(const uint8_t master[32], index_t *ix)
{
	char vd[512], path[600];
	size_t n;
	uint8_t *b, key[32], nonce[12];
	aead_t a;

	ix->n = 0;
	vdir(vd, sizeof vd);
	snprintf(path, sizeof path, "%s/index.nvi", vd);
	b = read_all(path, &n, 16 + sizeof(ent_t) * MAX_ENTRIES + 1024);
	if(!b)
		return 0; /* chưa có mục lục = rỗng */
	if(n < 8 + 12 + 16 || memcmp(b, IDX_MAGIC, 8)) {
		free(b);
		return -1;
	}
	idx_key(master, key);
	memcpy(nonce, b + 8, 12);
	aead_init(&a, key, nonce, b, 20);
	aead_pull(&a, b + 20, n - 36);
	aead_final(&a);
	if(!ct_equal(a.tag, b + n - 16, 16)) {
		if(getenv("NOVA_VAULT_DEBUG")) {
			char g[33], w[33], k2[65];

			hex(a.tag, 16, g);
			hex(b + n - 16, 16, w);
			hex(key, 32, k2);
			fprintf(stderr, "index tag mismatch n=%zu got=%s want=%s key=%s\n",
				n, g, w, k2);
		}
		free(b);
		return -1;
	}
	uint8_t *p = b + 20;
	size_t left = n - 36;
	uint32_t cnt;

	if(left < 4)
		goto bad;
	cnt = ld32(p);
	p += 4;
	left -= 4;
	if(cnt > MAX_ENTRIES)
		goto bad;
	for(uint32_t i = 0; i < cnt; i++) {
		ent_t *e = &ix->e[ix->n];
		uint32_t nl, ml;

		if(left < 16 + 8 + 8 + 4 + 2)
			goto bad;
		memcpy(e->id, p, 16);
		e->size = ld64(p + 16);
		e->mtime = (int64_t)ld64(p + 24);
		e->has_thumb = p[32];
		memcpy(e->sha, p + 33, 32);
		nl = ld32(p + 65);
		ml = ld32(p + 69);
		p += 73;
		left -= 73;
		if(nl >= sizeof e->name || ml >= sizeof e->mime || left < (size_t)nl + ml)
			goto bad;
		memcpy(e->name, p, nl);
		e->name[nl] = 0;
		memcpy(e->mime, p + nl, ml);
		e->mime[ml] = 0;
		p += nl + ml;
		left -= nl + ml;
		ix->n++;
	}
	free(b);
	return 0;
bad:
	free(b);
	return -1;
}

static void index_save(const uint8_t master[32], const index_t *ix)
{
	char vd[512], path[600], cb[32];
	uint8_t key[32], nonce[12];
	uint8_t *buf = xmalloc(8 + 12 + 4 + (size_t)ix->n * (73 + 296) + 16);
	uint8_t *p = buf + 20;
	aead_t a;

	idx_key(master, key);
	rand_bytes(nonce, 12);
	memcpy(buf, IDX_MAGIC, 8);
	memcpy(buf + 8, nonce, 12);
	st32(p, (uint32_t)ix->n);
	p += 4;
	for(int i = 0; i < ix->n; i++) {
		const ent_t *e = &ix->e[i];
		size_t nl = strlen(e->name), ml = strlen(e->mime);

		memcpy(p, e->id, 16);
		st64(p + 16, e->size);
		st64(p + 24, (uint64_t)e->mtime);
		p[32] = e->has_thumb;
		memcpy(p + 33, e->sha, 32);
		st32(p + 65, (uint32_t)nl);
		st32(p + 69, (uint32_t)ml);
		memcpy(p + 73, e->name, nl);
		memcpy(p + 73 + nl, e->mime, ml);
		p += 73 + nl + ml;
	}
	aead_init(&a, key, nonce, buf, 20);
	aead_push(&a, buf + 20, (size_t)(p - buf - 20));
	aead_final(&a);
	if(getenv("NOVA_VAULT_DEBUG")) {
		char k2[65];

		hex(key, 32, k2);
		fprintf(stderr, "index save key=%s len=%d\n", k2, (int)(p - buf - 20));
	}
	memcpy(p, a.tag, 16);
	vdir(vd, sizeof vd);
	snprintf(path, sizeof path, "%s/index.nvi", vd);
	write_atomic(path, buf, (size_t)(p - buf) + 16, 0600);
	free(buf);
	snprintf(cb, sizeof cb, "%d\n", ix->n);
	snprintf(path, sizeof path, "%s/count", vd);
	write_atomic(path, cb, strlen(cb), 0600);
}

static int index_find(const index_t *ix, const uint8_t id[16])
{
	for(int i = 0; i < ix->n; i++)
		if(!memcmp(ix->e[i].id, id, 16))
			return i;
	return -1;
}

/* ---------- đối tượng mã hoá ----------
 * header (AAD): "NOVAENC1" | u32 ver | u32 flags | u64 ct_len | nonce[12]
 * plaintext: u32 name_len | name | u32 mime_len | mime | u64 size | nội dung */
static const size_t OBJ_HDR = 8 + 4 + 4 + 8 + 12;

static void obj_path(char *out, size_t n, const uint8_t id[16], int thumb)
{
	char vd[512], h[33];

	vdir(vd, sizeof vd);
	hex(id, 16, h);
	snprintf(out, n, "%s/%s/%s.nv%s", vd, thumb ? "thumbs" : "objects", h, thumb ? "t" : "o");
}

static int obj_seal(const uint8_t master[32], const uint8_t id[16], const char *name,
		    const char *mime, const char *src, uint64_t *size_out, uint8_t sha[32],
		    uint8_t *has_thumb_out)
{
	FILE *in = fopen(src, "rb");
	char path[700], tmp[760];
	uint8_t key[32], nonce[12], *buf;
	uint64_t total;
	size_t metalen;
	sha256_t hs;
	aead_t a;

	if(!in) {
		fprintf(stderr, "nova-vault: cannot open %s: %s\n", src, strerror(errno));
		return -1;
	}
	fseeko(in, 0, SEEK_END);
	total = (uint64_t)ftello(in);
	fseeko(in, 0, SEEK_SET);
	obj_path(path, sizeof path, id, 0);
	obj_key(master, id, key);
	rand_bytes(nonce, 12);
	metalen = 4 + strlen(name) + 4 + strlen(mime) + 8;
	buf = xmalloc(metalen + CHUNK);
	snprintf(tmp, sizeof tmp, "%s.tmp.%d", path, (int)getpid());
	mkdir_parent(path);
	FILE *out = fopen(tmp, "wb");

	if(!out) {
		fclose(in);
		free(buf);
		fprintf(stderr, "nova-vault: cannot write %s\n", tmp);
		return -1;
	}
	uint8_t hdr[OBJ_HDR];

	memcpy(hdr, OBJ_MAGIC, 8);
	st32(hdr + 8, 1);
	st32(hdr + 12, 0);
	st64(hdr + 16, total + metalen);
	memcpy(hdr + 24, nonce, 12);
	fwrite(hdr, 1, OBJ_HDR, out);
	aead_init(&a, key, nonce, hdr, OBJ_HDR);
	sha256_init(&hs);
	st32(buf, (uint32_t)strlen(name));
	memcpy(buf + 4, name, strlen(name));
	st32(buf + 4 + strlen(name), (uint32_t)strlen(mime));
	memcpy(buf + 8 + strlen(name), mime, strlen(mime));
	st64(buf + 8 + strlen(name) + strlen(mime), total);
	aead_push(&a, buf, metalen);
	fwrite(buf, 1, metalen, out);
	for(uint64_t left = total; left;) {
		size_t k = left > CHUNK ? CHUNK : (size_t)left;

		if(fread(buf, 1, k, in) != k) {
			fclose(in);
			fclose(out);
			unlink(tmp);
			free(buf);
			fprintf(stderr, "nova-vault: short read %s\n", src);
			return -1;
		}
		sha256_update(&hs, buf, k);
		aead_push(&a, buf, k);
		fwrite(buf, 1, k, out);
		left -= k;
	}
	aead_final(&a);
	fwrite(a.tag, 1, 16, out);
	fflush(out);
	fsync(fileno(out));
	fclose(out);
	fclose(in);
	free(buf);
	chmod(tmp, 0600);
	if(rename(tmp, path) < 0) {
		unlink(tmp);
		fprintf(stderr, "nova-vault: rename %s: %s\n", path, strerror(errno));
		return -1;
	}
	sha256_final(&hs, sha);
	*size_out = total;
	*has_thumb_out = 0;
	return 0;
}

static int obj_seal_small(const uint8_t master[32], const uint8_t id[16], uint32_t flags,
			  const uint8_t *data, size_t len)
{
	char path[700];
	uint8_t key[32], nonce[12], *buf;
	aead_t a;

	obj_key(master, id, key);
	rand_bytes(nonce, 12);
	buf = xmalloc(OBJ_HDR + len + 16);
	memcpy(buf, OBJ_MAGIC, 8);
	st32(buf + 8, 1);
	st32(buf + 12, flags);
	st64(buf + 16, len);
	memcpy(buf + 24, nonce, 12);
	memcpy(buf + OBJ_HDR, data, len);
	aead_init(&a, key, nonce, buf, OBJ_HDR);
	aead_push(&a, buf + OBJ_HDR, len);
	aead_final(&a);
	memcpy(buf + OBJ_HDR + len, a.tag, 16);
	obj_path(path, sizeof path, id, flags & OBJ_F_IS_THUMB);
	write_atomic(path, buf, OBJ_HDR + len + 16, 0600);
	free(buf);
	return 0;
}

/* Giải mã một đối tượng vào `dest`; trả -2 khi tag sai, -1 lỗi I/O. */
static int obj_open(const uint8_t master[32], const uint8_t id[16], int thumb,
		    const char *dest, char *name, size_t namesz)
{
	char path[700], tmp[1024];
	size_t n;
	uint8_t *b, key[32], tag[16];
	aead_t a;

	obj_path(path, sizeof path, id, thumb);
	b = read_all(path, &n, SIZE_MAX);
	if(!b)
		return -1;
	if(n < OBJ_HDR + 16 || memcmp(b, OBJ_MAGIC, 8) || ld32(b + 8) != 1) {
		free(b);
		return -1;
	}
	uint64_t ctlen = ld64(b + 16);

	if(ctlen != n - OBJ_HDR - 16) {
		free(b);
		return -1;
	}
	obj_key(master, id, key);
	memcpy(tag, b + n - 16, 16);
	aead_init(&a, key, b + 24, b, OBJ_HDR);
	aead_pull(&a, b + OBJ_HDR, (size_t)ctlen);
	aead_final(&a);
	if(!ct_equal(a.tag, tag, 16)) {
		free(b);
		return -2;
	}
	uint8_t *p = b + OBJ_HDR;
	size_t left = (size_t)ctlen;
	uint32_t nl, ml;

	if(thumb) {
		/* ảnh thu nhỏ: plaintext là đúng các byte ảnh đã niêm phong
		 * (obj_seal_small), không có đầu tên/mime như đối tượng thường */
		if(name && namesz)
			name[0] = 0;
		snprintf(tmp, sizeof tmp, "%s.tmp.%d", dest, (int)getpid());
		mkdir_parent(tmp);
		write_atomic(tmp, p, left, 0600);
		if(rename(tmp, dest) < 0) {
			unlink(tmp);
			free(b);
			return -1;
		}
		free(b);
		return 0;
	}
	if(left < 16)
		goto bad;
	nl = ld32(p);
	if(4 + (size_t)nl + 4 > left)
		goto bad;
	ml = ld32(p + 4 + nl);
	if(nl >= namesz || 4 + (size_t)nl + 4 + ml + 8 > left)
		goto bad;
	memcpy(name, p + 4, nl);
	name[nl] = 0;
	left -= 4 + nl + 4 + ml + 8;
	memmove(b, p + 4 + nl + 4 + ml + 8, left);
	snprintf(tmp, sizeof tmp, "%s.tmp.%d", dest, (int)getpid());
	mkdir_parent(tmp);
	write_atomic(tmp, b, left, 0600);
	if(rename(tmp, dest) < 0) {
		unlink(tmp);
		free(b);
		return -1;
	}
	free(b);
	return 0;
bad:
	free(b);
	return -1;
}

static void remove_obj(const uint8_t id[16], int thumb)
{
	char path[700];

	obj_path(path, sizeof path, id, thumb);
	unlink(path);
}

/* ---------- lệnh ---------- */
static int count_from_sidecar(void)
{
	char vd[512], path[600];
	size_t n;
	uint8_t *b;
	int v = 0;

	vdir(vd, sizeof vd);
	snprintf(path, sizeof path, "%s/count", vd);
	b = read_all(path, &n, 64);
	if(b) {
		v = atoi((char *)b);
		free(b);
	}
	return v;
}

static int cmd_status(void)
{
	char vd[512], path[600];
	uint8_t master[32];
	index_t ix;
	int inited;

	vdir(vd, sizeof vd);
	snprintf(path, sizeof path, "%s/key.nvk", vd);
	inited = access(path, R_OK) == 0;
	if(!inited) {
		printf("INIT n=%d\n", count_from_sidecar());
		return 4;
	}
	if(load_master(master) < 0) {
		printf("LOCKED n=%d\n", count_from_sidecar());
		return 3;
	}
	if(index_load(master, &ix) < 0)
		die("nova-vault: index corrupted");
	printf("UNLOCKED n=%d\n", ix.n);
	return 0;
}

static void save_master(const uint8_t master[32])
{
	char rd[512], path[600];

	rundir(rd, sizeof rd);
	mkdirs(rd);
	snprintf(path, sizeof path, "%s/key", rd);
	write_atomic(path, master, 32, 0600);
	snprintf(path, sizeof path, "%s/tmp", rd);
	mkdir(path, 0700);
}

static int cmd_init(const char *pin)
{
	char vd[512], path[600];
	size_t n;
	uint8_t *old;
	uint8_t master[32], salt[16], nonce[12], kek[32];
	uint8_t *env;
	aead_t a;
	index_t ix;

	vdir(vd, sizeof vd);
	snprintf(path, sizeof path, "%s/key.nvk", vd);
	old = read_all(path, &n, 1024);
	if(old) {
		free(old);
		fprintf(stderr, "nova-vault: already initialised\n");
		return 1;
	}
	rand_bytes(master, 32);
	rand_bytes(salt, 16);
	rand_bytes(nonce, 12);
	env = xmalloc(ENV_LEN);
	memcpy(env, KEY_MAGIC, 8);
	st32(env + 8, KEY_ITERS);
	memcpy(env + 12, salt, 16);
	memcpy(env + 28, nonce, 12);
	pbkdf2_sha256(pin, strlen(pin), salt, 16, KEY_ITERS, kek);
	memcpy(env + ENV_AAD, master, 32);
	aead_init(&a, kek, nonce, env, ENV_AAD);
	aead_push(&a, env + ENV_AAD, 32);
	aead_final(&a);
	memcpy(env + ENV_AAD + 32, a.tag, 16);
	snprintf(path, sizeof path, "%s/objects", vd);
	mkdirs(path);
	snprintf(path, sizeof path, "%s/thumbs", vd);
	mkdirs(path);
	snprintf(path, sizeof path, "%s/key.nvk", vd);
	write_atomic(path, env, ENV_LEN, 0600);
	free(env);
	ix.n = 0;
	index_save(master, &ix);
	save_master(master);
	return 0;
}

/* Giải master từ phong bì bằng mật mã; -1 = sai mật mã/phong bì hỏng. */
static int unwrap(const char *pin, uint8_t master[32])
{
	char vd[512], path[600];
	size_t n;
	uint8_t *env, kek[32];
	aead_t a;
	int ok;

	vdir(vd, sizeof vd);
	snprintf(path, sizeof path, "%s/key.nvk", vd);
	env = read_all(path, &n, 1024);
	if(!env || n != ENV_LEN || memcmp(env, KEY_MAGIC, 8)) {
		free(env);
		return -2; /* chưa khởi tạo */
	}
	pbkdf2_sha256(pin, strlen(pin), env + 12, 16, ld32(env + 8), kek);
	memcpy(master, env + ENV_AAD, 32);
	aead_init(&a, kek, env + 28, env, ENV_AAD);
	aead_pull(&a, master, 32);
	aead_final(&a);
	ok = ct_equal(a.tag, env + ENV_AAD + 32, 16);
	free(env);
	return ok ? 0 : -1;
}

static int cmd_unlock(const char *pin)
{
	uint8_t master[32];
	int r = unwrap(pin, master);

	if(r == -2) {
		fprintf(stderr, "nova-vault: not initialised\n");
		return 4;
	}
	if(r < 0)
		return 1;
	save_master(master);
	return 0;
}

static int cmd_lock(void)
{
	char rd[512], path[600];

	rundir(rd, sizeof rd);
	snprintf(path, sizeof path, "%s/key", rd);
	unlink(path);
	snprintf(path, sizeof path, "%s/tmp", rd);
	rmtree(path);
	mkdir(path, 0700);
	return 0;
}

/* Dỡ kho: chỉ khi đang mở và rỗng — xoá phong bì, mục lục, đối tượng, khoá RAM. */
static int cmd_destroy(void)
{
	char vd[512], path[600];
	uint8_t master[32];
	index_t ix;

	if(load_master(master) < 0) {
		fprintf(stderr, "nova-vault: locked\n");
		return 3;
	}
	if(index_load(master, &ix) < 0)
		return 1;
	if(ix.n > 0) {
		fprintf(stderr, "nova-vault: vault still has %d item(s)\n", ix.n);
		return 1;
	}
	cmd_lock();
	vdir(vd, sizeof vd);
	snprintf(path, sizeof path, "%s/key.nvk", vd);
	unlink(path);
	snprintf(path, sizeof path, "%s/index.nvi", vd);
	unlink(path);
	snprintf(path, sizeof path, "%s/count", vd);
	unlink(path);
	snprintf(path, sizeof path, "%s/objects", vd);
	rmtree(path);
	snprintf(path, sizeof path, "%s/thumbs", vd);
	rmtree(path);
	return 0;
}

static int cmd_changepin(const char *old, const char *nw)
{
	char vd[512], path[600];
	size_t n;
	uint8_t *env, master[32], kek[32], nonce[12];
	aead_t a;
	int r;

	vdir(vd, sizeof vd);
	snprintf(path, sizeof path, "%s/key.nvk", vd);
	env = read_all(path, &n, 1024);
	if(!env || n != ENV_LEN || memcmp(env, KEY_MAGIC, 8)) {
		free(env);
		fprintf(stderr, "nova-vault: not initialised\n");
		return 4;
	}
	r = unwrap(old, master);
	if(r < 0) {
		free(env);
		return 1;
	}
	rand_bytes(env + 12, 16); /* salt mới */
	rand_bytes(nonce, 12);
	memcpy(env + 28, nonce, 12);
	st32(env + 8, KEY_ITERS);
	pbkdf2_sha256(nw, strlen(nw), env + 12, 16, KEY_ITERS, kek);
	memcpy(env + ENV_AAD, master, 32);
	aead_init(&a, kek, nonce, env, ENV_AAD);
	aead_push(&a, env + ENV_AAD, 32); /* mã hoá tại chỗ trong phong bì */
	aead_final(&a);
	memcpy(env + ENV_AAD + 32, a.tag, 16);
	write_atomic(path, env, ENV_LEN, 0600);
	free(env);
	save_master(master);
	return 0;
}

static int need_master(uint8_t master[32])
{
	if(load_master(master) < 0) {
		fprintf(stderr, "nova-vault: locked\n");
		return -1;
	}
	return 0;
}

static int cmd_add(int nargs, char **args)
{
	uint8_t master[32], id[16], sha[32];
	index_t ix;
	int keep = 0, rc = 0, added = 0;
	const char *thumb = NULL;

	if(need_master(master) < 0)
		return 3;
	if(index_load(master, &ix) < 0)
		die("nova-vault: index corrupted");
	for(int i = 0; i < nargs; i++) {
		if(!strcmp(args[i], "--keep")) {
			keep = 1;
			continue;
		}
		if(!strcmp(args[i], "--thumb") && i + 1 < nargs) {
			thumb = args[++i];
			continue;
		}
		const char *src = args[i];
		struct stat st;

		if(stat(src, &st) < 0 || !S_ISREG(st.st_mode)) {
			fprintf(stderr, "nova-vault: not a file: %s\n", src);
			rc = 1;
			continue;
		}
		if(ix.n >= MAX_ENTRIES) {
			fprintf(stderr, "nova-vault: vault is full\n");
			return 1;
		}
		const char *bn = strrchr(src, '/');

		bn = bn ? bn + 1 : src;
		char name[256];

		snprintf(name, sizeof name, "%s", bn);
		rand_bytes(id, 16);
		uint64_t size = 0;
		uint8_t ht = 0;

		if(obj_seal(master, id, name, mime_of(name), src, &size, sha, &ht) < 0) {
			remove_obj(id, 0);
			rc = 1;
			continue;
		}
		int has_thumb = 0;

		if(thumb) {
			size_t tn;
			uint8_t *tb = read_all(thumb, &tn, THUMB_MAX);

			if(tb && tn) {
				obj_seal_small(master, id, OBJ_F_IS_THUMB, tb, tn);
				has_thumb = 1;
			}
			free(tb);
		}
		ent_t *e = &ix.e[ix.n++];

		memcpy(e->id, id, 16);
		e->size = size;
		e->mtime = (int64_t)st.st_mtime;
		snprintf(e->name, sizeof e->name, "%s", name);
		snprintf(e->mime, sizeof e->mime, "%s", mime_of(name));
		e->has_thumb = (uint8_t)has_thumb;
		memcpy(e->sha, sha, 32);
		if(!keep && unlink(src) < 0)
			fprintf(stderr, "nova-vault: cannot remove %s: %s\n", src, strerror(errno));
		char h[33];

		hex(id, 16, h);
		printf("OK %s %s\n", h, name);
		added++;
		thumb = NULL; /* ảnh thu nhỏ chỉ áp cho tệp kế tiếp */
	}
	index_save(master, &ix);
	if(added)
		cmd_status();
	return rc;
}

static int find_arg(const index_t *ix, const char *hexid, uint8_t id[16])
{
	if(!unhex32(hexid, id)) {
		fprintf(stderr, "nova-vault: bad id %s\n", hexid);
		return -2;
	}
	int i = index_find(ix, id);

	if(i < 0)
		fprintf(stderr, "nova-vault: no such id %s\n", hexid);
	return i;
}

static int cmd_extract(const char *hexid, const char *dest)
{
	uint8_t master[32], id[16];
	index_t ix;
	char name[256];

	if(need_master(master) < 0)
		return 3;
	if(index_load(master, &ix) < 0)
		return 1;
	int i = find_arg(&ix, hexid, id);

	if(i < 0)
		return 1;
	int r = obj_open(master, id, 0, dest, name, sizeof name);

	if(r == -2)
		fprintf(stderr, "nova-vault: authentication failed for %s\n", hexid);
	return r == 0 ? 0 : 1;
}

static int cmd_open(const char *hexid)
{
	uint8_t master[32], id[16];
	index_t ix;
	char rd[512], dest[900], name[256];

	if(need_master(master) < 0)
		return 3;
	if(index_load(master, &ix) < 0)
		return 1;
	int i = find_arg(&ix, hexid, id);

	if(i < 0)
		return 1;
	rundir(rd, sizeof rd);
	snprintf(dest, sizeof dest, "%s/tmp/%s", rd, ix.e[i].name);
	int r = obj_open(master, id, 0, dest, name, sizeof name);

	if(r != 0) {
		if(r == -2)
			fprintf(stderr, "nova-vault: authentication failed for %s\n", hexid);
		return 1;
	}
	printf("%s\n", dest);
	return 0;
}

static int cmd_thumb(const char *hexid, const char *dest)
{
	uint8_t master[32], id[16];
	index_t ix;
	char name[256];

	if(need_master(master) < 0)
		return 3;
	if(index_load(master, &ix) < 0)
		return 1;
	int i = find_arg(&ix, hexid, id);

	if(i < 0)
		return 1;
	if(!ix.e[i].has_thumb)
		return 1;
	return obj_open(master, id, 1, dest, name, sizeof name) == 0 ? 0 : 1;
}

static int cmd_remove(int nargs, char **args)
{
	uint8_t master[32], id[16];
	index_t ix;
	int removed = 0, rc = 0;

	if(need_master(master) < 0)
		return 3;
	if(index_load(master, &ix) < 0)
		return 1;
	for(int i = 0; i < nargs; i++) {
		int k = find_arg(&ix, args[i], id);

		if(k == -2)
			return 1;
		if(k < 0) {
			rc = 1;
			continue;
		}
		remove_obj(id, 0);
		remove_obj(id, 1);
		memmove(&ix.e[k], &ix.e[k + 1], sizeof(ent_t) * (size_t)(ix.n - k - 1));
		ix.n--;
		removed++;
	}
	if(removed)
		index_save(master, &ix);
	return rc;
}

static int cmd_list(void)
{
	uint8_t master[32];
	index_t ix;
	char h[33];

	if(need_master(master) < 0)
		return 3;
	if(index_load(master, &ix) < 0)
		return 1;
	for(int i = 0; i < ix.n; i++) {
		hex(ix.e[i].id, 16, h);
		printf("%s\t%llu\t%lld\t%s\t%d\t%s\n", h, (unsigned long long)ix.e[i].size,
		       (long long)ix.e[i].mtime, ix.e[i].mime, ix.e[i].has_thumb, ix.e[i].name);
	}
	return 0;
}

/* ---------- selftest ---------- */
static int tv_check(const char *what, const uint8_t *got, const uint8_t *want, size_t n)
{
	if(!memcmp(got, want, n))
		return 0;
	char g[600], w[600];

	hex(got, n, g);
	hex(want, n, w);
	fprintf(stderr, "FAIL %s\n  got  %s\n  want %s\n", what, g, w);
	return 1;
}

static void unhex(const char *s, uint8_t *out, size_t n)
{
	for(size_t i = 0; i < n; i++)
		sscanf(s + 2 * i, "%2hhx", &out[i]);
}

static int selftest(void)
{
	int fails = 0;
	uint8_t out[64];
	sha256_t s;

	/* SHA-256("abc") */
	sha256_buf("abc", 3, out);
	unhex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", out + 32, 32);
	fails += tv_check("sha256(abc)", out, out + 32, 32);
	/* streaming qua ranh giới khối */
	sha256_init(&s);
	for(int i = 0; i < 3; i++)
		sha256_update(&s, &"abc"[i], 1);
	sha256_final(&s, out);
	fails += tv_check("sha256 stream", out, out + 32, 32);

	/* HMAC-SHA256("key", "The quick brown fox jumps over the lazy dog") */
	hmac_sha256((const uint8_t *)"key", 3, "The quick brown fox jumps over the lazy dog", 43, out);
	unhex("f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8", out + 32, 32);
	fails += tv_check("hmac", out, out + 32, 32);

	/* HKDF RFC 5869 case 1 (L = 32) */
	{
		uint8_t ikm[22], salt[13], info[10];

		memset(ikm, 0x0b, 22);
		unhex("000102030405060708090a0b0c", salt, 13);
		unhex("f0f1f2f3f4f5f6f7f8f9", info, 10);
		hkdf_sha256(ikm, 22, salt, 13, info, 10, out);
		unhex("3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf", out + 32, 32);
		fails += tv_check("hkdf", out, out + 32, 32);
	}

	/* PBKDF2-HMAC-SHA256("password", "salt", c, 32) */
	{
		uint8_t o2[32], o4096[32];

		pbkdf2_sha256("password", 8, (const uint8_t *)"salt", 4, 1, out);
		unhex("120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b", out + 32, 32);
		fails += tv_check("pbkdf2 c=1", out, out + 32, 32);
		pbkdf2_sha256("password", 8, (const uint8_t *)"salt", 4, 2, o2);
		unhex("ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43", out + 32, 32);
		fails += tv_check("pbkdf2 c=2", o2, out + 32, 32);
		pbkdf2_sha256("password", 8, (const uint8_t *)"salt", 4, 4096, o4096);
		unhex("c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a", out + 32, 32);
		fails += tv_check("pbkdf2 c=4096", o4096, out + 32, 32);
	}

	/* ChaCha20 block §2.3.2 và mã hoá §2.4.2 */
	{
		uint8_t key[32], nonce[12], buf[128];
		chacha20_t c;

		for(int i = 0; i < 32; i++)
			key[i] = (uint8_t)i;
		unhex("000000090000004a00000000", nonce, 12);
		chacha20_init(&c, key, nonce, 1);
		chacha20_block(&c);
		unhex("10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4e"
		      "d2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e",
		      out, 64);
		fails += tv_check("chacha20 block", c.buf, out, 64);
		unhex("000000000000004a00000000", nonce, 12);
		memcpy(buf, "Ladies and Gentlemen of the class of '99: If I could offer you "
			    "only one tip for the future, sunscreen would be it.", 114);
		chacha20_init(&c, key, nonce, 1);
		chacha20_xor(&c, buf, 114);
		unhex("6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0b", out + 32, 32);
		fails += tv_check("chacha20 encrypt", buf, out + 32, 32);
		unhex("91c0854cb2cf4eea1eb7c823", out + 32, 12);
		unhex("5be6b40b8eedf2785e42874d", out + 32, 12);
		fails += tv_check("chacha20 encrypt tail", buf + 102, out + 32, 12);
	}

	/* Poly1305 §2.5.2 */
	{
		uint8_t key[32], tag[16];
		poly1305_t p;

		unhex("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b", key, 32);
		poly1305_init(&p, key);
		poly1305_update(&p, (const uint8_t *)"Cryptographic Forum Research Group", 34);
		poly1305_final(&p, tag);
		unhex("a8061dc1305136c6c22b8baf0c0127a9", out, 16);
		fails += tv_check("poly1305", tag, out, 16);
	}

	/* AEAD §2.8.2 */
	{
		uint8_t key[32], nonce[12], aad[12], buf[128], tag[16];
		aead_t a;

		for(int i = 0; i < 32; i++)
			key[i] = (uint8_t)(0x80 + i);
		unhex("070000004041424344454647", nonce, 12);
		unhex("50515253c0c1c2c3c4c5c6c7", aad, 12);
		memcpy(buf, "Ladies and Gentlemen of the class of '99: If I could offer you "
			    "only one tip for the future, sunscreen would be it.", 114);
		aead_init(&a, key, nonce, aad, 12);
		aead_push(&a, buf, 114);
		aead_final(&a);
		unhex("d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d6", out, 32);
		fails += tv_check("aead ct", buf, out, 32);
		unhex("3dbe31d4e5db7cbca9d4b1a3", out, 12);
		unhex("7a9de576d26586cec64b6116", out, 12);
		fails += tv_check("aead ct tail", buf + 102, out, 12);
		memcpy(tag, a.tag, 16);
		unhex("1ae10b044ba37b3cbed0088b8b71cfae", out, 16);
		unhex("1ae10b594f09e26a7e902ecbd0600691", out, 16);
		fails += tv_check("aead tag", tag, out, 16);
		/* cùng dữ liệu đẩy thành 3 mảnh → cùng kết quả */
		uint8_t buf2[128];

		memcpy(buf2, "Ladies and Gentlemen of the class of '99: If I could offer you "
			     "only one tip for the future, sunscreen would be it.", 114);
		aead_init(&a, key, nonce, aad, 12);
		aead_push(&a, buf2, 7);
		aead_push(&a, buf2 + 7, 64);
		aead_push(&a, buf2 + 71, 43);
		aead_final(&a);
		fails += tv_check("aead ct chunked", buf2, buf, 114);
		fails += tv_check("aead tag chunked", a.tag, tag, 16);
		/* AAD rỗng + plaintext rỗng vẫn ra tag xác định */
		aead_init(&a, key, nonce, NULL, 0);
		aead_final(&a);
		memcpy(tag, a.tag, 16);
		aead_init(&a, key, nonce, NULL, 0);
		aead_push(&a, buf2, 0);
		aead_final(&a);
		fails += tv_check("aead empty", a.tag, tag, 16);
		/* Giải mã (aead_pull): trả lại plaintext, tag khớp */
		{
			uint8_t pt[128], ct2[128], tag2[16];

			memcpy(ct2, buf, 114); /* buf hiện là ciphertext RFC */
			aead_init(&a, key, nonce, aad, 12);
			aead_pull(&a, buf, 114);
			aead_final(&a);
			memcpy(pt, "Ladies and Gentlemen of the class of '99: If I could offer you "
				   "only one tip for the future, sunscreen would be it.", 114);
			fails += tv_check("aead decrypt", buf, pt, 114);
			memcpy(tag2, a.tag, 16);
			unhex("1ae10b594f09e26a7e902ecbd0600691", out, 16);
			fails += tv_check("aead decrypt tag", tag2, out, 16);
			/* đẩy 2 mảnh khi giải mã cũng ra cùng kết quả */
			memcpy(buf, ct2, 114);
			aead_init(&a, key, nonce, aad, 12);
			aead_pull(&a, buf, 40);
			aead_pull(&a, buf + 40, 74);
			aead_final(&a);
			fails += tv_check("aead decrypt chunked", buf, pt, 114);
			fails += tv_check("aead decrypt tag chunked", a.tag, tag2, 16);
			/* sai một bit ciphertext → tag khác */
			memcpy(buf, ct2, 114);
			buf[7] ^= 1;
			aead_init(&a, key, nonce, aad, 12);
			aead_pull(&a, buf, 114);
			aead_final(&a);
			fails += ct_equal(a.tag, tag2, 16);
		}
	}

	/* Vòng tròn kho: init → add → lock → sai mật mã → unlock → extract → remove */
	{
		char td[] = "/tmp/nova-vault-selftest-XXXXXX";
		char vd[600], rd[600], f[700], dest[700], cmd[1200];
		FILE *fp;

		if(!mkdtemp(td))
			die("mkdtemp");
		snprintf(vd, sizeof vd, "%s/vault", td);
		snprintf(rd, sizeof rd, "%s/run", td);
		setenv("NOVA_VAULT_DIR", vd, 1);
		setenv("NOVA_VAULT_RUN", rd, 1);
		fails += cmd_init("1234") != 0;
		snprintf(f, sizeof f, "%s/secret photo.jpg", td);
		fp = fopen(f, "w");
		if(!fp)
			die("open");
		for(int i = 0; i < 300000; i++)
			fputc((i * 7) & 0xff, fp);
		fclose(fp);
		char *args[4] = { "--thumb", NULL, f, NULL };
		char tf[700];
		unsigned char tpat[600];

		snprintf(tf, sizeof tf, "%s/thumb.bmp", td);
		for(size_t i = 0; i < sizeof tpat; i++)
			tpat[i] = (unsigned char)(0xA5 ^ (i * 13));
		fp = fopen(tf, "wb");
		if(!fp)
			die("open");
		fwrite(tpat, 1, sizeof tpat, fp);
		fclose(fp);
		args[1] = tf;

		fflush(stdout);
		if(cmd_add(3, args) != 0)
			fails++;
		if(access(f, F_OK) == 0) {
			fprintf(stderr, "FAIL source not removed\n");
			fails++;
		}
		uint8_t master[32];
		index_t ix;

		fails += load_master(master) < 0;
		fails += index_load(master, &ix) < 0 || ix.n != 1;
		fails += ix.n == 1 && ix.e[0].has_thumb != 1;
		fails += cmd_lock() != 0;
		fails += load_master(master) >= 0;
		fails += cmd_unlock("0000") != 1;
		fails += cmd_unlock("1234") != 0;
		char h[33];

		hex(ix.e[0].id, 16, h);
		/* ảnh thu nhỏ: giải mã ra đúng các byte BMP đã gửi kèm */
		{
			char tdst[700];
			uint8_t got[600];

			snprintf(tdst, sizeof tdst, "%s/thumb_out.bmp", td);
			fails += cmd_thumb(h, tdst) != 0;
			fp = fopen(tdst, "rb");
			if(!fp) {
				fprintf(stderr, "FAIL thumb not extracted\n");
				fails++;
			} else {
				size_t n = fread(got, 1, sizeof got, fp);

				fclose(fp);
				fails += n != sizeof tpat ||
					 memcmp(got, tpat, sizeof tpat) != 0;
			}
		}
		snprintf(dest, sizeof dest, "%s/out.jpg", td);
		fails += cmd_extract(h, dest) != 0;
		/* so nội dung với bản gốc đã ghi (300000 byte (i*7)&0xff) */
		fp = fopen(dest, "rb");
		if(!fp) {
			fails++;
		} else {
			int bad = 0;

			for(int i = 0; i < 300000; i++) {
				int ch = fgetc(fp);

				if(ch != ((i * 7) & 0xff)) {
					bad = 1;
					break;
				}
			}
			if(fgetc(fp) != EOF)
				bad = 1;
			fclose(fp);
			fails += bad;
			if(bad)
				fprintf(stderr, "FAIL roundtrip content\n");
		}
		/* sửa 1 byte ciphertext → phải từ chối */
		{
			char path[900];
			FILE *g;

			obj_path(path, sizeof path, ix.e[0].id, 0);
			g = fopen(path, "r+b");
			fseek(g, -5, SEEK_END);
			fputc(fgetc(g) ^ 1, g);
			fclose(g);
			int before = fails;

			fails += cmd_extract(h, dest) == 0;
			if(fails != before)
				fprintf(stderr, "FAIL tampered object accepted\n");
		}
		fails += cmd_changepin("1234", "4321") != 0;
		fails += cmd_lock() != 0;
		fails += cmd_unlock("1234") != 1;
		fails += cmd_unlock("4321") != 0;
		char *rm[1] = { h };

		fails += cmd_remove(1, rm) != 0;
		fails += index_load(master, &ix) < 0 || ix.n != 0;
		/* dỡ kho khi rỗng: phong bì biến mất, status về INIT */
		fails += cmd_destroy() != 0;
		snprintf(dest, sizeof dest, "%s/key.nvk", vd);
		fails += access(dest, F_OK) == 0;
		fails += cmd_status() != 4;
		snprintf(cmd, sizeof cmd, "rm -rf '%s'", td);
		if(system(cmd) != 0)
			fails++;
		unsetenv("NOVA_VAULT_DIR");
		unsetenv("NOVA_VAULT_RUN");
	}
	printf("VAULT_SELFTEST_%s fails=%d\n", fails ? "FAIL" : "PASS", fails);
	return fails ? 1 : 0;
}

static void usage(void)
{
	fprintf(stderr, "usage: nova-vault status | init | unlock | lock | changepin\n"
			"       nova-vault add [--keep] [--thumb F] FILE...\n"
			"       nova-vault extract ID DEST | open ID | thumb ID DEST\n"
			"       nova-vault remove ID... | list | selftest | destroy (kho rỗng)\n");
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "";
	char pin[128], pin2[128];

	if(!strcmp(cmd, "status"))
		return cmd_status();
	if(!strcmp(cmd, "list"))
		return cmd_list();
	if(!strcmp(cmd, "selftest"))
		return selftest();
	if(!strcmp(cmd, "lock"))
		return cmd_lock();
	if(!strcmp(cmd, "destroy"))
		return cmd_destroy();
	if(!strcmp(cmd, "init")) {
		if(!read_pin(pin, sizeof pin))
			die("nova-vault: passcode expected on stdin");
		return cmd_init(pin);
	}
	if(!strcmp(cmd, "unlock")) {
		if(!read_pin(pin, sizeof pin))
			die("nova-vault: passcode expected on stdin");
		return cmd_unlock(pin);
	}
	if(!strcmp(cmd, "changepin")) {
		if(!read_pin(pin, sizeof pin) || !read_pin(pin2, sizeof pin2))
			die("nova-vault: old and new passcode expected on stdin");
		return cmd_changepin(pin, pin2);
	}
	if(!strcmp(cmd, "add")) {
		if(argc < 3) {
			usage();
			return 1;
		}
		return cmd_add(argc - 2, argv + 2);
	}
	if(!strcmp(cmd, "extract")) {
		if(argc != 4) {
			usage();
			return 1;
		}
		return cmd_extract(argv[2], argv[3]);
	}
	if(!strcmp(cmd, "open")) {
		if(argc != 3) {
			usage();
			return 1;
		}
		return cmd_open(argv[2]);
	}
	if(!strcmp(cmd, "thumb")) {
		if(argc != 4) {
			usage();
			return 1;
		}
		return cmd_thumb(argv[2], argv[3]);
	}
	if(!strcmp(cmd, "remove")) {
		if(argc < 3) {
			usage();
			return 1;
		}
		return cmd_remove(argc - 2, argv + 2);
	}
	usage();
	return 1;
}
