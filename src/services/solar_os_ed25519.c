/* Ed25519 (RFC 8032) for a 32-bit core.
 *
 * Field elements modulo p = 2^255 - 19 are ten signed limbs of alternating
 * 26 and 25 bits (limb i has weight 2^ceil(25.5 i)); products are summed
 * column by column in a 64-bit accumulator kept as two 32-bit halves.
 * Scalars modulo the group order L are eight 32-bit words.
 *
 * Everything that handles a secret (fixed-base multiplication, scalar
 * reduction and S = r + k a) has no branch, table index or loop count that
 * depends on it. That holds for the source; for the object code it has to be
 * checked per compiler (see MAC below), by looking for conditional branches
 * in the disassembly of this file. Functions named *_vartime are used by
 * signature verification only.
 *
 * SHA-512 comes from PSA Crypto in the firmware and from
 * src/vendor/ed25519/sha512.c in portable builds. */
#include "solar_os_ed25519.h"

#include <string.h>
#include "solar_os_ed25519_tables.h"
#include "solar_os_secure_wipe.h"

#if defined(ESP_PLATFORM) || defined(SOLAR_OS_SDK_PSA_CRYPTO)
#include "psa/crypto.h"
#else
#include "sha512.h"
#endif

#define NOINLINE __attribute__((noinline))
/* fe_mul and fe_sq are written as loops and unrolled by the compiler into
 * straight-line code. GCC's reassociation pass would then regroup the long
 * sums so that every product of a column is alive at once, which on Xtensa
 * means spilling them all; switching it off there makes those two functions
 * a third shorter. Both hints are about speed only. */
#define PRAGMA(x) _Pragma(#x)
#define UNROLL(n) PRAGMA(GCC unroll n)
#if defined(__GNUC__) && !defined(__clang__)
#define STRAIGHT_LINE __attribute__((optimize("no-tree-reassoc")))
#else
#define STRAIGHT_LINE
#endif

static uint32_t load32_le(const uint8_t *p)
{
    return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
}

static void store32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* ---- Field arithmetic ------------------------------------------------- */

/* A "reduced" element has |limb| <= 2^25 (even limbs) or 2^24 (odd limbs),
 * plus one on limb 1. fe_mul and fe_sq accept operands whose limbs are up to
 * six times larger than that (this file never exceeds four: sums of a few
 * reduced elements); a column of ten products then stays below 2^59. Their
 * results are always reduced. */
typedef int32_t fe[10];

static void fe_0(fe h) { memset(h, 0, sizeof(fe)); }
static void fe_1(fe h) { fe_0(h); h[0] = 1; }
static void fe_copy(fe h, const fe f) { memcpy(h, f, sizeof(fe)); }

static void fe_add(fe h, const fe f, const fe g)
{
    for (unsigned i = 0; i < 10; i++) h[i] = f[i] + g[i];
}

static void fe_sub(fe h, const fe f, const fe g)
{
    for (unsigned i = 0; i < 10; i++) h[i] = f[i] - g[i];
}

static void fe_neg(fe h, const fe f)
{
    for (unsigned i = 0; i < 10; i++) h[i] = -f[i];
}

/* sum = a + b and diff = a - b; either output may alias either input. */
static void fe_sum_diff(fe sum, fe diff, const fe a, const fe b)
{
    for (unsigned i = 0; i < 10; i++) {
        const int32_t x = a[i], y = b[i];
        sum[i] = x + y;
        diff[i] = x - y;
    }
}

/* Swap f and g when bit is 1, in constant time. */
static void fe_cswap(fe f, fe g, uint32_t bit)
{
    const uint32_t mask = 0U - bit;
    for (unsigned i = 0; i < 10; i++) {
        const uint32_t x = mask & ((uint32_t)f[i] ^ (uint32_t)g[i]);
        f[i] = (int32_t)((uint32_t)f[i] ^ x);
        g[i] = (int32_t)((uint32_t)g[i] ^ x);
    }
}

/* Negate f when bit is 1, in constant time. */
static void fe_cneg(fe f, uint32_t bit)
{
    const uint32_t mask = 0U - bit;
    for (unsigned i = 0; i < 10; i++) f[i] = (int32_t)((((uint32_t)f[i]) ^ mask) + bit);
}

/* The Xtensa compiler turns the carry of a 64-bit addition into a
 * conditional branch, which would make the running time depend on the
 * operands. So 64-bit sums are spelled out in 32-bit halves and every carry
 * comes from below(). */

/* 1 when a < b. Xtensa cores before the LX7 (ESP32) have no instruction that
 * stores a comparison result, and the compiler would branch instead. */
static inline uint32_t below(uint32_t a, uint32_t b)
{
#if defined(__XTENSA__) && __XTENSA_MARCH_EARLIEST < 270000
    return ((~a & b) | ((~a | b) & (a - b))) >> 31;
#else
    return a < b;
#endif
}

/* Add the signed 64-bit product x * y to the accumulator hi:lo. */
#define MAC(lo, hi, x, y) do { \
    const int64_t product_ = (int64_t)(x) * (y); \
    const uint32_t low_ = (uint32_t)product_; \
    (lo) += low_; \
    (hi) += (uint32_t)((uint64_t)product_ >> 32) + below(lo, low_); \
} while (0)

/* Move the low bits of the (signed) accumulator into a limb in
 * [0, 2^bits); what remains is the carry into the next limb. */
#define TAKE(limb, lo, hi, bits) do { \
    (limb) = (int32_t)((lo) & ((1U << (bits)) - 1U)); \
    (lo) = ((lo) >> (bits)) | ((hi) << (32U - (bits))); \
    (hi) = (uint32_t)((int32_t)(hi) >> (bits)); \
} while (0)

/* Reduce an element whose limbs are below 2^31 - 2^25 in magnitude. Carries
 * are rounded to nearest so the limbs end up centred on zero; the carry out
 * of limb 9 has weight 2^255 = 19 (mod p). */
static void fe_reduce(fe h)
{
    int32_t c = 0;
    for (unsigned i = 0; i < 10; i += 2) {
        h[i] += c;
        c = (h[i] + (1 << 25)) >> 26;
        h[i] -= c * (1 << 26);
        h[i + 1] += c;
        c = (h[i + 1] + (1 << 24)) >> 25;
        h[i + 1] -= c * (1 << 25);
    }
    h[0] += 19 * c;
    c = (h[0] + (1 << 25)) >> 26;
    h[0] -= c * (1 << 26);
    h[1] += c;
}

/* Fold a double-length value: twenty limbs in [0, 2^26) (limb 10 may be a
 * small signed carry instead) plus a small signed carry out of limb 19.
 * Limb k + 10 has weight 2^255 times that of limb k, i.e. 19 times, and the
 * last carry 19^2 times that of limb 0. */
static void fe_fold(fe h, const int32_t l[20], int32_t carry)
{
    for (unsigned k = 0; k < 10; k++) h[k] = l[k] + 19 * l[k + 10];
    h[0] += 361 * carry;
    fe_reduce(h);
}

/* Schoolbook product, one column at a time with the carry running through.
 * A product of two odd limbs lands one bit below the limb it is added to
 * (25.5 + 25.5 rounds up twice), hence the doubled odd limbs in fa, which
 * are used for the even columns only. */
static STRAIGHT_LINE void fe_mul(fe h, const fe f, const fe g)
{
    int32_t l[20], fa[10];
    uint32_t lo = 0, hi = 0;
    for (unsigned i = 0; i < 10; i += 2) { fa[i] = f[i]; fa[i + 1] = 2 * f[i + 1]; }
    UNROLL(19)
    for (unsigned k = 0; k < 19; k++) {
        const int32_t *a = (k & 1U) ? f : fa;
        const unsigned first = k > 9U ? k - 9U : 0U, last = k < 9U ? k : 9U;
        UNROLL(10)
        for (unsigned i = first; i <= last; i++) MAC(lo, hi, a[i], g[k - i]);
        TAKE(l[k], lo, hi, 26U - (k & 1U));
    }
    TAKE(l[19], lo, hi, 25U);
    fe_fold(h, l, (int32_t)lo);
}

/* Square: each off-diagonal product is computed once, against 2f. */
static STRAIGHT_LINE void fe_sq(fe h, const fe f)
{
    int32_t l[20], fa[10], f2[10];
    uint32_t lo = 0, hi = 0;
    for (unsigned i = 0; i < 10; i += 2) {
        fa[i] = f[i]; f2[i] = 2 * f[i];
        fa[i + 1] = f2[i + 1] = 2 * f[i + 1];
    }
    UNROLL(19)
    for (unsigned k = 0; k < 19; k++) {
        const int32_t *a = (k & 1U) ? f : fa;
        UNROLL(5)
        for (unsigned i = k > 9U ? k - 9U : 0U; 2U * i < k; i++) MAC(lo, hi, a[i], f2[k - i]);
        if (!(k & 1U)) MAC(lo, hi, fa[k / 2U], f[k / 2U]);
        TAKE(l[k], lo, hi, 26U - (k & 1U));
    }
    TAKE(l[19], lo, hi, 25U);
    fe_fold(h, l, (int32_t)lo);
}

static void fe_sq_times(fe h, const fe f, unsigned count)
{
    fe_sq(h, f);
    while (--count) fe_sq(h, h);
}

/* Load 255 bits, little endian; bit 255 is ignored. Values from p to
 * 2^255 - 1 are accepted and stand for themselves modulo p. */
static void fe_frombytes(fe h, const uint8_t s[32])
{
    unsigned offset = 0;
    for (unsigned i = 0; i < 10; i++) {
        const unsigned bits = 26U - (i & 1U);
        h[i] = (int32_t)((load32_le(s + (offset >> 3)) >> (offset & 7U)) & ((1U << bits) - 1U));
        offset += bits;
    }
    fe_reduce(h);
}

/* Carry with floor division, leaving every limb in [0, 2^26) or [0, 2^25).
 * Returns the carry out of limb 9 (weight 2^255). */
static int32_t fe_carry_floor(fe h)
{
    int32_t c = 0;
    for (unsigned i = 0; i < 10; i += 2) {
        h[i] += c;
        c = h[i] >> 26;
        h[i] = (int32_t)((uint32_t)h[i] & 0x3ffffffU);
        h[i + 1] += c;
        c = h[i + 1] >> 25;
        h[i + 1] = (int32_t)((uint32_t)h[i + 1] & 0x1ffffffU);
    }
    return c;
}

/* Store the unique representative in [0, p). Constant time. */
static void fe_tobytes(uint8_t s[32], const fe f)
{
    fe h;
    fe_copy(h, f);
    fe_reduce(h);                         /* |value| < 2^255 */
    int32_t q = fe_carry_floor(h);        /* -1 for a negative value, else 0 */
    h[0] += 19 * q;                       /* value now in [0, 2^255) */
    (void)fe_carry_floor(h);              /* limbs non-negative, no carry out */
    /* q = 1 exactly when value >= p, i.e. when value + 19 reaches 2^255. */
    q = (h[0] + 19) >> 26;
    for (unsigned i = 1; i < 10; i++) q = (h[i] + q) >> (26U - (i & 1U));
    h[0] += 19 * q;
    (void)fe_carry_floor(h);              /* drops q 2^255: value - q p */

    uint64_t acc = 0;
    unsigned bits = 0;
    for (unsigned i = 0; i < 10; i++) {
        acc |= (uint64_t)(uint32_t)h[i] << bits;
        bits += 26U - (i & 1U);
        while (bits >= 8U) { *s++ = (uint8_t)acc; acc >>= 8; bits -= 8U; }
    }
    *s = (uint8_t)acc;
    solar_os_secure_wipe(h, sizeof(h));
}

/* z250 = z^(2^250 - 1) and z11 = z^11: the shared part of the two
 * exponentiations below. Outputs must not alias z. */
static void fe_pow_common(fe z250, fe z11, const fe z)
{
    fe a, b;
    fe_sq(a, z);                    /* 2 */
    fe_sq_times(b, a, 2);           /* 8 */
    fe_mul(b, b, z);                /* 9 */
    fe_mul(z11, b, a);              /* 11 */
    fe_sq(a, z11);                  /* 22 */
    fe_mul(a, a, b);                /* 2^5 - 1 */
    fe_sq_times(b, a, 5);
    fe_mul(a, b, a);                /* 2^10 - 1 */
    fe_sq_times(b, a, 10);
    fe_mul(b, b, a);                /* 2^20 - 1 */
    fe_sq_times(z250, b, 20);
    fe_mul(b, z250, b);             /* 2^40 - 1 */
    fe_sq_times(b, b, 10);
    fe_mul(a, b, a);                /* 2^50 - 1 */
    fe_sq_times(b, a, 50);
    fe_mul(b, b, a);                /* 2^100 - 1 */
    fe_sq_times(z250, b, 100);
    fe_mul(b, z250, b);             /* 2^200 - 1 */
    fe_sq_times(b, b, 50);
    fe_mul(z250, b, a);             /* 2^250 - 1 */
    solar_os_secure_wipe(a, sizeof(a));
    solar_os_secure_wipe(b, sizeof(b));
}

/* h = z^(p - 2) = 1/z, or 0 when z is 0. */
static NOINLINE void fe_invert(fe h, const fe z)
{
    fe z250, z11;
    fe_pow_common(z250, z11, z);
    fe_sq_times(z250, z250, 5);     /* 2^255 - 32 */
    fe_mul(h, z250, z11);           /* 2^255 - 21 */
    solar_os_secure_wipe(z250, sizeof(z250));
    solar_os_secure_wipe(z11, sizeof(z11));
}

/* h = z^((p - 5) / 8) = z^(2^252 - 3). */
static NOINLINE void fe_pow22523(fe h, const fe z)
{
    fe z250, z11;
    fe_pow_common(z250, z11, z);
    fe_sq_times(z250, z250, 2);     /* 2^252 - 4 */
    fe_mul(h, z250, z);
}

static void clamp(uint8_t scalar[32])
{
    scalar[0] &= 248U;
    scalar[31] &= 127U;
    scalar[31] |= 64U;
}

/* ---- Edwards curve -x^2 + y^2 = 1 + d x^2 y^2 ------------------------- */

/* Extended coordinates: x = X/Z, y = Y/Z, T = XY/Z. Doubling ignores T. */
typedef struct { fe x, y, z, t; } ge;
/* Result of an addition or doubling before its last multiplications:
 * X = EF, Y = GH, Z = FG, T = EH. */
typedef struct { fe e, f, g, h; } ge_done;
/* Addend prepared for repeated use: Y + X, Y - X, 2dT, 2Z. */
typedef struct { fe ypx, ymx, t2d, z2; } ge_cached;
/* The same for an affine point (Z = 1): y + x, y - x, 2dxy. */
typedef ed25519_affine_t ge_affine;

static void ge_identity(ge *p)
{
    fe_0(p->x); fe_1(p->y); fe_1(p->z); fe_0(p->t);
}

/* Finish without T: enough when a doubling follows. */
static void ge_finish_xyz(ge *r, const ge_done *c)
{
    fe_mul(r->x, c->e, c->f);
    fe_mul(r->y, c->g, c->h);
    fe_mul(r->z, c->f, c->g);
}

static void ge_finish(ge *r, const ge_done *c)
{
    ge_finish_xyz(r, c);
    fe_mul(r->t, c->e, c->h);
}

/* r = 2p. Hisil-Wong-Carter-Dawson doubling for a = -1 with all four
 * outputs negated, which leaves the products unchanged. */
static void ge_double(ge_done *r, const ge *p)
{
    fe s;
    fe_add(s, p->x, p->y);
    fe_sq(s, s);
    fe_sq(r->e, p->x);                          /* A */
    fe_sq(r->h, p->y);                          /* B */
    fe_sq(r->f, p->z);
    fe_add(r->f, r->f, r->f);                   /* C = 2 Z^2 */
    fe_sum_diff(r->h, r->g, r->e, r->h);        /* H = A + B, G = A - B */
    fe_sub(r->e, r->h, s);                      /* E = H - (X + Y)^2 */
    fe_add(r->f, r->f, r->g);                   /* F = C + G */
}

/* Last step of the unified addition: A in r->e, B in r->h, C in r->g and
 * D in r->f become E = B - A, H = B + A, G = D + C, F = D - C. Subtracting
 * the addend instead exchanges the roles of F and G. */
static void ge_add_tail(ge_done *r, bool subtract)
{
    fe_sum_diff(r->h, r->e, r->h, r->e);
    if (subtract) fe_sum_diff(r->f, r->g, r->f, r->g);
    else fe_sum_diff(r->g, r->f, r->f, r->g);
}

/* r = p + q for an affine q. The addition law is complete on this curve, so
 * no input needs special treatment. */
static void ge_add_affine(ge_done *r, const ge *p, const ge_affine *q)
{
    fe_sum_diff(r->h, r->e, p->y, p->x);
    fe_mul(r->e, r->e, q->ymx);                 /* A */
    fe_mul(r->h, r->h, q->ypx);                 /* B */
    fe_mul(r->g, p->t, q->t2d);                 /* C */
    fe_add(r->f, p->z, p->z);                   /* D */
    ge_add_tail(r, false);
}

/* r = p + q, or p - q when subtract is set (that choice is not constant
 * time). */
static void ge_add_cached_vartime(ge_done *r, const ge *p, const ge_cached *q, bool subtract)
{
    fe_sum_diff(r->h, r->e, p->y, p->x);
    fe_mul(r->e, r->e, subtract ? q->ypx : q->ymx);
    fe_mul(r->h, r->h, subtract ? q->ymx : q->ypx);
    fe_mul(r->g, p->t, q->t2d);
    fe_mul(r->f, p->z, q->z2);
    ge_add_tail(r, subtract);
}

static void ge_to_cached(ge_cached *r, const ge *p)
{
    fe_sum_diff(r->ypx, r->ymx, p->y, p->x);
    fe_mul(r->t2d, p->t, ED25519_D2);
    fe_add(r->z2, p->z, p->z);
}

/* Negate the point when bit is 1, in constant time. */
static void ge_affine_cneg(ge_affine *r, uint32_t bit)
{
    fe_cswap(r->ypx, r->ymx, bit);
    fe_cneg(r->t2d, bit);
}

/* RFC 8032 section 5.1.2. */
static void ge_encode(uint8_t s[32], const ge *p)
{
    fe recip, x, y;
    uint8_t xs[32];
    fe_invert(recip, p->z);
    fe_mul(x, p->x, recip);
    fe_mul(y, p->y, recip);
    fe_tobytes(s, y);
    fe_tobytes(xs, x);
    s[31] ^= (uint8_t)((xs[0] & 1U) << 7);
    /* 1/Z ties the projective coordinates, which depend on how the secret
     * scalar was processed, to the public result. */
    solar_os_secure_wipe(recip, sizeof(recip));
}

static bool fe_iszero_vartime(const fe f)
{
    static const uint8_t zero[32] = { 0 };
    uint8_t s[32];
    fe_tobytes(s, f);
    return memcmp(s, zero, 32) == 0;
}

/* RFC 8032 section 5.1.3. Rejects y >= p, y without a matching x, and the
 * encoding of x = 0 with the sign bit set. Inputs are public. */
static NOINLINE bool ge_decode_vartime(ge *p, const uint8_t s[32])
{
    fe u, v, v3, check;
    uint8_t canonical[32];
    fe_frombytes(p->y, s);
    fe_tobytes(canonical, p->y);
    canonical[31] |= s[31] & 0x80U;
    if (memcmp(canonical, s, 32) != 0) return false;

    fe_1(p->z);
    fe_sq(u, p->y);
    fe_mul(v, u, ED25519_D);
    fe_sub(u, u, p->z);                         /* u = y^2 - 1 */
    fe_add(v, v, p->z);                         /* v = d y^2 + 1 */
    fe_sq(v3, v);
    fe_mul(v3, v3, v);                          /* v^3 */
    fe_sq(p->x, v3);
    fe_mul(p->x, p->x, v);
    fe_mul(p->x, p->x, u);                      /* u v^7 */
    fe_pow22523(p->x, p->x);
    fe_mul(p->x, p->x, v3);
    fe_mul(p->x, p->x, u);                      /* candidate root of u/v */
    fe_sq(check, p->x);
    fe_mul(check, check, v);                    /* v x^2: u, -u, or neither */
    fe_sub(v3, check, u);
    if (!fe_iszero_vartime(v3)) {
        fe_add(v3, check, u);
        if (!fe_iszero_vartime(v3)) return false;
        fe_mul(p->x, p->x, ED25519_SQRTM1);
    }
    fe_tobytes(canonical, p->x);
    if ((canonical[0] & 1U) != (uint32_t)(s[31] >> 7)) {
        if (fe_iszero_vartime(p->x)) return false;
        fe_neg(p->x, p->x);
    }
    fe_mul(p->t, p->x, p->y);
    return true;
}

/* Constant-time lookup of digit * 2^(32 i) * B for digit in [-8, 8]: every
 * entry of the subtable is read, and the sign is applied by masking. */
static void base_select(ge_affine *r, unsigned table, int32_t digit)
{
    const uint32_t negative = (uint32_t)digit >> 31;
    const uint32_t magnitude = ((uint32_t)digit ^ (0U - negative)) + negative;
    memset(r, 0, sizeof(*r));
    for (uint32_t j = 0; j < 8; j++) {
        const ge_affine *entry = &ED25519_BASE[table][j];
        /* x - 1 borrows into bit 31 only for x = 0 (x is at most 15). */
        const uint32_t mask = 0U - (((magnitude ^ (j + 1U)) - 1U) >> 31);
        for (unsigned i = 0; i < 10; i++) {
            r->ypx[i] |= (int32_t)((uint32_t)entry->ypx[i] & mask);
            r->ymx[i] |= (int32_t)((uint32_t)entry->ymx[i] & mask);
            r->t2d[i] |= (int32_t)((uint32_t)entry->t2d[i] & mask);
        }
    }
    /* Digit 0 selects nothing: turn the zeros into the neutral (1, 1, 0). */
    const int32_t is_zero = (int32_t)((magnitude - 1U) >> 31);
    r->ypx[0] |= is_zero;
    r->ymx[0] |= is_zero;
    ge_affine_cneg(r, negative);
}

/* q = scalar * B in constant time, for a little-endian scalar below 2^255.
 * The scalar is recoded into 64 signed radix-16 digits e[n]. Digit n uses
 * subtable n / 8, which already carries the factor 16^(8 (n / 8)), so the
 * digits with the same n % 8 are added together and only 28 doublings are
 * needed for the remaining factor 16^(n % 8). */
static NOINLINE void ge_base_mul(ge *q, const uint8_t scalar[32])
{
    int8_t e[64];
    ge_affine a;
    ge_done c;
    int32_t carry = 0;
    for (unsigned n = 0; n < 63; n++) {
        const int32_t v = (int32_t)((scalar[n >> 1] >> (4U * (n & 1U))) & 15U) + carry;
        carry = (v + 8) >> 4;
        e[n] = (int8_t)(v - carry * 16);        /* in [-8, 7] */
    }
    e[63] = (int8_t)((scalar[31] >> 4) + carry); /* at most 8 */

    ge_identity(q);
    for (unsigned j = 8; j-- > 0;) {
        if (j != 7) {
            for (unsigned n = 0; n < 3; n++) { ge_double(&c, q); ge_finish_xyz(q, &c); }
            ge_double(&c, q);
            ge_finish(q, &c);
        }
        for (unsigned i = 0; i < 8; i++) {
            base_select(&a, i, e[8U * i + j]);
            ge_add_affine(&c, q, &a);
            ge_finish(q, &c);
        }
    }
    solar_os_secure_wipe(e, sizeof(e));
    solar_os_secure_wipe(&a, sizeof(a));
    solar_os_secure_wipe(&c, sizeof(c));
}

/* Width-4 non-adjacent form: digits are 0 or odd in [-7, 7] and any four
 * consecutive digits hold at most one non-zero. Each digit is stored as a
 * nibble at the given shift, so two scalars share one array. The scalar
 * must be below 2^253 so that the last carry is absorbed. */
static void wnaf4_vartime(uint8_t naf[256], const uint8_t scalar[32], unsigned shift)
{
    unsigned carry = 0;
    for (unsigned i = 0; i < 256;) {
        if ((((scalar[i >> 3] >> (i & 7U)) & 1U) ^ carry) == 0U) { i++; continue; }
        unsigned v = carry;
        for (unsigned b = 0; b < 4 && i + b < 256; b++) v += ((scalar[(i + b) >> 3] >> ((i + b) & 7U)) & 1U) << b;
        carry = v > 8U;                         /* v is odd: 9..15 become -7..-1 */
        naf[i] |= (uint8_t)((v & 15U) << shift);
        i += 4;
    }
}

static int wnaf4_digit(uint8_t packed, unsigned shift)
{
    const int digit = (packed >> shift) & 15;
    return digit > 8 ? digit - 16 : digit;
}

/* q = s * B + k * q, variable time. Only X, Y, Z of the result are set. */
static NOINLINE void ge_double_mul_vartime(ge *q, const uint8_t s[32], const uint8_t k[32])
{
    uint8_t naf[256];                           /* low nibble: s, high nibble: k */
    ge_cached odd[4];                           /* q, 3q, 5q, 7q */
    ge_done c;
    union { ge twice; ge_affine base; } u;
    int i;

    memset(naf, 0, sizeof(naf));
    wnaf4_vartime(naf, s, 0);
    wnaf4_vartime(naf, k, 4);
    ge_to_cached(&odd[0], q);
    ge_double(&c, q);
    ge_finish(&u.twice, &c);
    for (i = 1; i < 4; i++) {
        ge_add_cached_vartime(&c, &u.twice, &odd[i - 1], false);
        ge_finish(q, &c);
        ge_to_cached(&odd[i], q);
    }

    ge_identity(q);
    for (i = 255; i >= 0 && !naf[i]; i--) { }
    for (; i >= 0; i--) {
        const int ds = wnaf4_digit(naf[i], 0), dk = wnaf4_digit(naf[i], 4);
        ge_double(&c, q);
        if (dk) {
            ge_finish(q, &c);
            ge_add_cached_vartime(&c, q, &odd[(dk < 0 ? -dk : dk) >> 1], dk < 0);
        }
        if (ds) {
            ge_finish(q, &c);
            u.base = ED25519_BASE[0][(ds < 0 ? -ds : ds) - 1];
            ge_affine_cneg(&u.base, ds < 0);
            ge_add_affine(&c, q, &u.base);
        }
        ge_finish_xyz(q, &c);
    }
}

/* ---- Scalars modulo L ------------------------------------------------- */

/* r = a + b over n words, returning the carry. As in the field code, carries
 * and borrows are explicit comparisons, never 64-bit additions. */
static uint32_t sc_add(uint32_t *r, const uint32_t *a, const uint32_t *b, unsigned n)
{
    uint32_t carry = 0;
    for (unsigned i = 0; i < n; i++) {
        const uint32_t x = a[i], sum = x + b[i], out = sum + carry;
        carry = below(sum, x) | below(out, sum);
        r[i] = out;
    }
    return carry;
}

/* r = a - b over eight words, returning the borrow (1 when a < b). */
static uint32_t sc_sub(uint32_t r[8], const uint32_t a[8], const uint32_t b[8])
{
    uint32_t borrow = 0;
    for (unsigned i = 0; i < 8; i++) {
        const uint32_t x = a[i], y = b[i], diff = x - y;
        r[i] = diff - borrow;
        borrow = below(x, y) | below(diff, borrow);
    }
    return borrow;
}

/* out[0 .. na + nb) = a * b. The lengths are public. */
static void sc_mul(uint32_t *out, const uint32_t *a, unsigned na, const uint32_t *b, unsigned nb)
{
    memset(out, 0, (na + nb) * sizeof(uint32_t));
    for (unsigned i = 0; i < na; i++) {
        uint32_t carry = 0;
        for (unsigned j = 0; j < nb; j++) {
            /* a b + out + carry <= (2^32 - 1)^2 + 2 (2^32 - 1) = 2^64 - 1 */
            const uint64_t product = (uint64_t)a[i] * b[j];
            uint32_t lo = (uint32_t)product, hi = (uint32_t)(product >> 32);
            lo += out[i + j]; hi += below(lo, out[i + j]);
            lo += carry; hi += below(lo, carry);
            out[i + j] = lo;
            carry = hi;
        }
        out[i + nb] = carry;
    }
}

/* out[0 .. n) = in >> 252, for an input of count words. */
static void sc_shift252(uint32_t *out, unsigned n, const uint32_t *in, unsigned count)
{
    for (unsigned i = 0; i < n; i++) {
        out[i] = in[i + 7] >> 28;
        if (i + 8 < count) out[i] |= in[i + 8] << 4;
    }
}

/* r = x mod L for a 512-bit x, in constant time.
 *
 * With L = 2^252 + c (c is the low four words of L, below 2^125),
 * 2^252 = -c (mod L). Splitting at bit 252 three times:
 *   x = xl + 2^252 xh,        xh < 2^260
 *   y = c xh = yl + 2^252 yh, yh < 2^133
 *   z = c yh = zl + 2^252 zh, zh < 2^6
 *   w = c zh                  w  < 2^131
 * gives x = xl - yl + zl - w (mod L). That value lies in (-2L, 2L), so 2L
 * is added first and L is then conditionally subtracted three times. */
static void sc_reduce(uint32_t r[8], const uint32_t x[16])
{
    uint32_t xh[9], y[13], yh[5], z[9], zh[1], w[8], d[8];
    sc_shift252(xh, 9, x, 16);
    sc_mul(y, xh, 9, ED25519_L, 4);
    sc_shift252(yh, 5, y, 13);
    sc_mul(z, yh, 5, ED25519_L, 4);
    sc_shift252(zh, 1, z, 9);
    memset(w, 0, sizeof(w));
    sc_mul(w, zh, 1, ED25519_L, 4);

    memcpy(r, x, 8 * sizeof(uint32_t));
    r[7] &= 0x0fffffffU;                        /* xl */
    y[7] &= 0x0fffffffU;                        /* yl */
    z[7] &= 0x0fffffffU;                        /* zl */
    (void)sc_add(r, r, z, 8);
    (void)sc_add(r, r, ED25519_L, 8);
    (void)sc_add(r, r, ED25519_L, 8);        /* xl + zl + 2L < 2^255 */
    (void)sc_add(y, y, w, 8);                   /* yl + w < 2^253 */
    (void)sc_sub(r, r, y);                      /* in (0, 4L) */
    for (unsigned pass = 0; pass < 3; pass++) {
        const uint32_t keep = 0U - sc_sub(d, r, ED25519_L);
        for (unsigned i = 0; i < 8; i++) r[i] = (r[i] & keep) | (d[i] & ~keep);
    }
    solar_os_secure_wipe(xh, sizeof(xh)); solar_os_secure_wipe(y, sizeof(y)); solar_os_secure_wipe(yh, sizeof(yh));
    solar_os_secure_wipe(z, sizeof(z)); solar_os_secure_wipe(zh, sizeof(zh)); solar_os_secure_wipe(w, sizeof(w));
    solar_os_secure_wipe(d, sizeof(d));
}

static void sc_load(uint32_t *words, const uint8_t *bytes, unsigned count)
{
    for (unsigned i = 0; i < count; i++) words[i] = load32_le(bytes + 4U * i);
}

static void sc_store(uint8_t bytes[32], const uint32_t words[8])
{
    for (unsigned i = 0; i < 8; i++) store32_le(bytes + 4U * i, words[i]);
}


/* digest = SHA-512(a || b || parts); b may be NULL. */
static bool hash_parts(uint8_t digest[64], const uint8_t a[32], const uint8_t b[32],
                       const solar_os_ed25519_part_t *parts, size_t count)
{
#if defined(ESP_PLATFORM) || defined(SOLAR_OS_SDK_PSA_CRYPTO)
    psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
    size_t written = 0;
    bool ok = psa_crypto_init() == PSA_SUCCESS && psa_hash_setup(&hash, PSA_ALG_SHA_512) == PSA_SUCCESS &&
              psa_hash_update(&hash, a, 32) == PSA_SUCCESS &&
              (!b || psa_hash_update(&hash, b, 32) == PSA_SUCCESS);
    for (size_t i = 0; ok && i < count; i++)
        ok = !parts[i].size || psa_hash_update(&hash, parts[i].data, parts[i].size) == PSA_SUCCESS;
    ok = ok && psa_hash_finish(&hash, digest, 64, &written) == PSA_SUCCESS && written == 64;
    (void)psa_hash_abort(&hash);
    return ok;
#else
    sha512_context hash;
    bool ok = !sha512_init(&hash) && !sha512_update(&hash, a, 32) && (!b || !sha512_update(&hash, b, 32));
    for (size_t i = 0; ok && i < count; i++)
        ok = !parts[i].size || !sha512_update(&hash, parts[i].data, parts[i].size);
    ok = ok && !sha512_final(&hash, digest);
    solar_os_secure_wipe(&hash, sizeof(hash));
    return ok;
#endif
}

/* out = SHA-512(a || b || parts) mod L. */
static NOINLINE bool hash_mod_l(uint8_t out[32], const uint8_t a[32], const uint8_t b[32],
                                const solar_os_ed25519_part_t *parts, size_t count)
{
    uint8_t digest[64];
    uint32_t wide[16], reduced[8];
    const bool ok = hash_parts(digest, a, b, parts, count);
    if (ok) {
        sc_load(wide, digest, 16);
        sc_reduce(reduced, wide);
        sc_store(out, reduced);
        solar_os_secure_wipe(wide, sizeof(wide));
        solar_os_secure_wipe(reduced, sizeof(reduced));
    }
    solar_os_secure_wipe(digest, sizeof(digest));
    return ok;
}

/* s = (r + k a) mod L in constant time; r and k are below L, a below 2^255,
 * so the sum fits 512 bits. */
static NOINLINE void sc_muladd(uint8_t s[32], const uint8_t k[32], const uint8_t a[32], const uint8_t r[32])
{
    uint32_t kw[8], aw[8], wide[16], reduced[8];
    uint32_t carry;
    sc_load(kw, k, 8);
    sc_load(aw, a, 8);
    sc_mul(wide, kw, 8, aw, 8);
    sc_load(reduced, r, 8);
    carry = sc_add(wide, wide, reduced, 8);
    for (unsigned i = 8; i < 16; i++) {
        wide[i] += carry;
        carry = below(wide[i], carry);
    }
    sc_reduce(reduced, wide);
    sc_store(s, reduced);
    solar_os_secure_wipe(aw, sizeof(aw));
    solar_os_secure_wipe(wide, sizeof(wide));
    solar_os_secure_wipe(reduced, sizeof(reduced));
}

/* ---- Public interface ------------------------------------------------- */

static bool ed25519_expand(uint8_t expanded[64], const uint8_t seed[32])
{
    if (!hash_parts(expanded, seed, NULL, NULL, 0)) return false;
    clamp(expanded);
    return true;
}

static void public_from_expanded(uint8_t public_key[32], const uint8_t expanded[64])
{
    ge a;
    ge_base_mul(&a, expanded);
    ge_encode(public_key, &a);
    solar_os_secure_wipe(&a, sizeof(a));
}

bool solar_os_ed25519_public(uint8_t public_key[32], const uint8_t seed[32])
{
    uint8_t expanded[64];
    const bool ok = ed25519_expand(expanded, seed);
    if (ok) public_from_expanded(public_key, expanded);
    solar_os_secure_wipe(expanded, sizeof(expanded));
    return ok;
}

bool solar_os_ed25519_sign(uint8_t signature[64], const uint8_t seed[32],
                           const solar_os_ed25519_part_t *parts, size_t count)
{
    uint8_t expanded[64], public_key[32], r[32], k[32], result[64];
    ge point;
    bool ok = ed25519_expand(expanded, seed) && hash_mod_l(r, expanded + 32, NULL, parts, count);
    if (ok) {
        public_from_expanded(public_key, expanded);
        ge_base_mul(&point, r);
        ge_encode(result, &point);
        /* The message is read a second time here, so signature, which may
         * share its buffer, is written only afterwards. Hashing a changed
         * message would use r for two different k and reveal the key. */
        ok = hash_mod_l(k, result, public_key, parts, count);
        if (ok) {
            sc_muladd(result + 32, k, expanded, r);
            memcpy(signature, result, sizeof(result));
        }
        solar_os_secure_wipe(&point, sizeof(point));
    }
    solar_os_secure_wipe(expanded, sizeof(expanded));
    solar_os_secure_wipe(r, sizeof(r));
    return ok;
}

/* Decode a canonical point and reject one whose order divides 8. */
static bool decode_strong_vartime(ge *p, const uint8_t s[32])
{
    static const uint8_t identity[32] = { 1 };
    uint8_t encoded[32];
    ge multiple;
    ge_done c;
    if (!ge_decode_vartime(p, s)) return false;
    multiple = *p;
    for (unsigned i = 0; i < 3; i++) { ge_double(&c, &multiple); ge_finish_xyz(&multiple, &c); }
    ge_encode(encoded, &multiple);
    return memcmp(encoded, identity, 32) != 0;
}

bool solar_os_ed25519_check_public(const uint8_t public_key[32])
{
    ge a;
    return decode_strong_vartime(&a, public_key);
}

bool solar_os_ed25519_verify(const uint8_t signature[64], const uint8_t public_key[32],
                             const solar_os_ed25519_part_t *parts, size_t count)
{
    uint8_t k[32], encoded[32];
    uint32_t s[8], unused[8];
    ge a;
    sc_load(s, signature + 32, 8);
    if (!sc_sub(unused, s, ED25519_L)) return false; /* S >= L */
    if (!decode_strong_vartime(&a, signature) || !decode_strong_vartime(&a, public_key)) return false;
    fe_neg(a.x, a.x);
    fe_neg(a.t, a.t);
    if (!hash_mod_l(k, signature, public_key, parts, count)) return false;
    ge_double_mul_vartime(&a, signature + 32, k);
    ge_encode(encoded, &a);
    return memcmp(encoded, signature, 32) == 0;
}
