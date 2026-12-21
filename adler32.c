/* adler32.c -- compute the Adler-32 checksum of a data stream
 * Copyright (C) 1995-2026 Mark Adler
 * For conditions of distribution and use, see copyright notice in zlib.h
 */

/* @(#) $Id$ */

#include "zutil.h"

#define BASE 65521U     /* largest prime smaller than 65536 */
#define NMAX 5552
/* NMAX is the largest n such that 255n(n+1)/2 + (n+1)(BASE-1) <= 2^32-1 */

#define DO1(buf,i)  {adler += (buf)[i]; sum2 += adler;}
#define DO2(buf,i)  DO1(buf,i); DO1(buf,i+1);
#define DO4(buf,i)  DO2(buf,i); DO2(buf,i+2);
#define DO8(buf,i)  DO4(buf,i); DO4(buf,i+4);
#define DO16(buf)   DO8(buf,0); DO8(buf,8);

/* use NO_DIVIDE if your processor does not do division in hardware --
   try it both ways to see which is faster */
#ifdef NO_DIVIDE
/* note that this assumes BASE is 65521, where 65536 % 65521 == 15
   (thank you to John Reiser for pointing this out) */
#  define CHOP(a) \
    do { \
        unsigned long tmp = a >> 16; \
        a &= 0xffffUL; \
        a += (unsigned)((tmp << 4) - tmp); \
    } while (0)
#  define MOD28(a) \
    do { \
        CHOP(a); \
        if (a >= BASE) a -= BASE; \
    } while (0)
#  define MOD(a) \
    do { \
        CHOP(a); \
        MOD28(a); \
    } while (0)
#  define MOD63(a) \
    do { /* this assumes a is not negative */ \
        z_off64_t tmp = (a >> 16) >> 16; \
        a &= (z_off64_t)0xffffffffL; \
        a += (tmp << 8) - (tmp << 5) + tmp; \
        tmp = a >> 16; \
        a &= 0xffffL; \
        a += (tmp << 4) - tmp; \
        tmp = a >> 16; \
        a &= 0xffffL; \
        a += (tmp << 4) - tmp; \
        if (a >= (z_off64_t)BASE) a -= (z_off64_t)BASE; \
    } while (0)
#else
#  define MOD(a) a %= BASE
#  define MOD28(a) a %= BASE
#  define MOD63(a) a %= (z_off64_t)BASE
#endif

/*
  If ADLER32_SIMD is defined, then adler32_simd() is called for lengths of
  ADLER32_SIMD_MIN or more. If ADLER32_SIMD_RT is defined, then the presence of
  the vector instructions is determined at run time using adler32_simd_ask().
  Z_NO_ADLER32_SIMD can be defined to not use the vector instructions at all.
  Z_TEST_ADLER32_SIMD_ABSENT can be defined to force the run-time check to
  fail, for testing purposes. Z_ADLER32_SIMD_MIN can be defined to set the
  minimum length at which to use the SIMD code, for benchmarking purposes, or
  for fine tuning by the fussy builder. If not, ADLER32_SIMD_DEF_MIN is used.
 */

/* NOINLINE keeps the vector code from being inlined, so adler32() on short
   lengths doesn't pay the penalty of saving and restoring vector registers. */
#if defined(__GNUC__) || defined(__clang__)
#  define NOINLINE __attribute__((noinline))
#elif defined(_MSC_VER)
#  define NOINLINE __declspec(noinline)
#else
#  define NOINLINE
#endif

/*
  Define ADLER32_ATOMIC to 1 for lock-free C11 atomics, 2 for the lock-free
  built-ins of gcc and clang, or 3 for MSVC, which guarantees atomic loads and
  stores of aligned 32-bit values. If none of those are available, it is not
  defined, in which case the vector code is not used if a real-time check would
  be required.
 */
#ifndef Z_NO_ADLER32_SIMD
#  if defined(__STDC__) && defined(__STDC_VERSION__) && \
      __STDC_VERSION__ >= 201112L && !defined(__STDC_NO_ATOMICS__)
#    include <stdatomic.h>
#    if ATOMIC_INT_LOCK_FREE == 2
#      define ADLER32_ATOMIC 1
#    endif
#  elif (defined(__GNUC__) || defined(__clang__)) && \
        defined(__GCC_ATOMIC_INT_LOCK_FREE) && __GCC_ATOMIC_INT_LOCK_FREE == 2
#    define ADLER32_ATOMIC 2
#  elif defined(_MSC_VER)
#    define ADLER32_ATOMIC 3
#  endif
#endif

#if !defined(Z_NO_ADLER32_SIMD) && !defined(ADLER32_SIMD) && \
    defined(ADLER32_ATOMIC) && \
    (defined(__x86_64__) || defined(__i386__) || \
     ((defined(_M_X64) || defined(_M_IX86)) && !defined(_M_ARM64EC))) && \
    ((defined(__GNUC__) && \
      (__GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 9))) || \
     defined(__clang__) || defined(_MSC_VER))
/* =========================================================================
 * SSSE3 on x86 and x86-64. cpuid is used to check for the extensions.
 */
#define ADLER32_SIMD
#define ADLER32_SIMD_RT
#define ADLER32_SIMD_DEF_MIN 32

#include <tmmintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#  include <intrin.h>
#  define SSSE3_ATTR
#else
#  include <cpuid.h>
#  define SSSE3_ATTR __attribute__((target("ssse3")))
#endif

/* 16 ones then 16 zeros for masking the vector */
local const unsigned char adler32_mask[32] = {
    255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 255, 255, 255, 255, 255, 255
};

/* at this length or more, align to a 16-byte boundary */
#define SSSE3_ALIGN 8192

/* Return true if cpuid reports SSSE3. */
local int adler32_simd_ask(void) {
#if defined(_MSC_VER) && !defined(__clang__)
    int info[4];

    __cpuid(info, 1);
    return (info[2] >> 9) & 1;
#else
    unsigned a, b, c, d;

    return __get_cpuid(1, &a, &b, &c, &d) ? (int)((c >> 9) & 1) : 0;
#endif
}

/*
  Return the Adler-32 of the len bytes at buf, given the sums in adler.
  Compute blocks of NMAX bytes at a time, breaking each into 16-byte chunks,
  four chunks per loop. The weighted sums for s2 of the four chunks are added
  in 16 bits, then into 32-bit sums once per loop. The byte sums for s1, and
  the running s1 for calculating the remainder of s2, are kept in 32 bits.

  For SSSE3_ALIGN bytes or more, sum the bytes up to the next 16-byte boundary.
 */
SSSE3_ATTR NOINLINE
local uLong adler32_simd(uLong adler, const Bytef *buf, z_size_t len) {
    __m128i taps, ones, zero, vs1, vps, vs2, x0, x1, x2, x3, w;
    unsigned s1, s2;
    z_size_t n, k;

    taps = _mm_setr_epi8(
        16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1);
    ones = _mm_set1_epi16(1);
    zero = _mm_setzero_si128();
    s1 = (unsigned)adler & 0xffff;
    s2 = (unsigned)(adler >> 16);
    k = (0 - (z_size_t)buf) & 15;
    if (len >= SSSE3_ALIGN && k) {
        x0 = _mm_and_si128(_mm_loadu_si128((const __m128i *)buf),
                           _mm_loadu_si128((const __m128i *)
                                           (adler32_mask + 16 - k)));
        vs1 = _mm_sad_epu8(x0, zero);
        vs2 = _mm_madd_epi16(_mm_maddubs_epi16(x0, taps), ones);
        vs1 = _mm_add_epi32(vs1, _mm_shuffle_epi32(vs1, 0x4e));
        vs2 = _mm_add_epi32(vs2, _mm_shuffle_epi32(vs2, 0x4e));
        vs2 = _mm_add_epi32(vs2, _mm_shuffle_epi32(vs2, 0xb1));
        n = (unsigned)_mm_cvtsi128_si32(vs1);
        s2 += s1 * (unsigned)k + (unsigned)_mm_cvtsi128_si32(vs2) -
              (unsigned)((16 - k) * n);
        s1 += (unsigned)n;
        MOD(s1);
        MOD(s2);
        buf += k;
        len -= k;
    }
    while (len) {
        n = len < NMAX ? len : NMAX;
        len -= n;
        s2 += s1 * (unsigned)(n & ~(z_size_t)15);
        vs1 = _mm_setzero_si128();
        vps = _mm_setzero_si128();
        vs2 = _mm_setzero_si128();
        for (k = n >> 6; k; k--) {
            x0 = _mm_loadu_si128((const __m128i *)buf);
            x1 = _mm_loadu_si128((const __m128i *)(buf + 16));
            x2 = _mm_loadu_si128((const __m128i *)(buf + 32));
            x3 = _mm_loadu_si128((const __m128i *)(buf + 48));
            buf += 64;
            vps = _mm_add_epi32(vps, vs1);
            vs1 = _mm_add_epi32(vs1, _mm_sad_epu8(x0, zero));
            vps = _mm_add_epi32(vps, vs1);
            vs1 = _mm_add_epi32(vs1, _mm_sad_epu8(x1, zero));
            vps = _mm_add_epi32(vps, vs1);
            vs1 = _mm_add_epi32(vs1, _mm_sad_epu8(x2, zero));
            vps = _mm_add_epi32(vps, vs1);
            vs1 = _mm_add_epi32(vs1, _mm_sad_epu8(x3, zero));
            w = _mm_add_epi16(_mm_maddubs_epi16(x0, taps),
                              _mm_maddubs_epi16(x1, taps));
            w = _mm_add_epi16(w, _mm_maddubs_epi16(x2, taps));
            w = _mm_add_epi16(w, _mm_maddubs_epi16(x3, taps));
            vs2 = _mm_add_epi32(vs2, _mm_madd_epi16(w, ones));
        }
        k = (n >> 4) & 3;
        if (k) {
            w = _mm_setzero_si128();
            do {
                x0 = _mm_loadu_si128((const __m128i *)buf);
                buf += 16;
                vps = _mm_add_epi32(vps, vs1);
                vs1 = _mm_add_epi32(vs1, _mm_sad_epu8(x0, zero));
                w = _mm_add_epi16(w, _mm_maddubs_epi16(x0, taps));
            } while (--k);
            vs2 = _mm_add_epi32(vs2, _mm_madd_epi16(w, ones));
        }

        /* add up the lanes, with s1 in lanes 0 and 2 from psadbw */
        vs2 = _mm_add_epi32(vs2, _mm_slli_epi32(vps, 4));
        vs2 = _mm_add_epi32(vs2, _mm_shuffle_epi32(vs2, 0x4e));
        vs1 = _mm_add_epi32(vs1, _mm_shuffle_epi32(vs1, 0x4e));
        vs2 = _mm_add_epi32(vs2, _mm_shuffle_epi32(vs2, 0xb1));
        s1 += (unsigned)_mm_cvtsi128_si32(vs1);
        s2 += (unsigned)_mm_cvtsi128_si32(vs2);
        for (n &= 15; n; n--) {
            s1 += *buf++;
            s2 += s1;
        }
        MOD(s1);
        MOD(s2);
    }
    return s1 | ((uLong)s2 << 16);
}
#endif /* SSSE3 */

#if !defined(Z_NO_ADLER32_SIMD) && !defined(ADLER32_SIMD) && \
    (defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(_M_ARM64)) && \
    !defined(__ARM_BIG_ENDIAN) && !defined(__AARCH64EB__) && \
    !defined(__ARMEB__)
/* =========================================================================
 * NEON on little-endian ARM. There is no run-time check. This is always used
 * for 64-bit ARM, which always has NEON, but is only used for 32-bit ARM if
 * the compiler is told it is targeting NEON. In that case, the compiled code
 * will only work on 32-bit processors with NEON.
 */
#define ADLER32_SIMD
#define ADLER32_SIMD_DEF_MIN 32

#if defined(_MSC_VER) && !defined(__clang__)
#  include <arm64_neon.h>
#else
#  include <arm_neon.h>
#endif

/* 16 ones then 16 zeros for masking the vector */
local const unsigned char adler32_mask[32] = {
    255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 255, 255, 255, 255, 255, 255
};

/* the weights 32..1, as bytes and as 16-bit values */
local const unsigned char adler32_taps8[32] = {
    32, 31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17,
    16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1
};
local const unsigned short adler32_taps16[32] = {
    32, 31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17,
    16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1
};

/*
  Each block is limited to NEON_BLOCK so that two 16-bit sums added together
  can't overflow. NEON_LONG and NEON_COLS are tuning choices. Blocks of
  NEON_LONG bytes or more use the long loop. Shorter blocks, and what is left
  after the long loop, use column sums if there are NEON_COLS bytes or more.
  Otherwise, each 32-byte piece is multiplied by its weights.

  On 32-bit ARM, which has half the vector registers, the long loop takes 64
  bytes a step, as two quarters.
 */
#if defined(__aarch64__) || defined(_M_ARM64)
#  define NEON_QUARTERS 4
#  define NEON_ALIGN 4096
#else
#  define NEON_QUARTERS 2
#  define NEON_ALIGN NEON_LONG
#  if !defined(__clang__) && defined(__GNUC__)
#    define NEON_PRELOAD
#  endif
#endif
#define NEON_BLOCK 4096
#define NEON_LONG 384
#define NEON_COLS 128

/* let the compiler know that p is aligned to 16 bytes */
#if defined(__GNUC__) || defined(__clang__)
#  define NEON_ALIGNED(p) ((const Bytef *)__builtin_assume_aligned(p, 16))
#else
#  define NEON_ALIGNED(p) (p)
#endif

#if NEON_QUARTERS == 4
#  define ADD_HIGH(c, x) vaddw_high_u8(c, x)
#  define MLAL_HIGH(acc, c, t) vmlal_high_u16(acc, c, t)
#  define MLAL8_HIGH(acc, x, t) vmlal_high_u8(acc, x, t)
#  define SUM32(v) vaddvq_u32(v)
#else
#  define ADD_HIGH(c, x) vaddw_u8(c, vget_high_u8(x))
#  define MLAL_HIGH(acc, c, t) \
    vmlal_u16(acc, vget_high_u16(c), vget_high_u16(t))
#  define MLAL8_HIGH(acc, x, t) \
    vmlal_u8(acc, vget_high_u8(x), vget_high_u8(t))
#  define SUM32(v) adler32_sum32(v)

/* Return the sum of the lanes of v. */
local unsigned adler32_sum32(uint32x4_t v) {
    uint32x2_t t;

    t = vadd_u32(vget_low_u32(v), vget_high_u32(v));
    return vget_lane_u32(vpadd_u32(t, t), 0);
}
#endif

/* h += the pairwise sums of a and b. gcc before 14 copies the accumulators
   in the 64-bit ARM long loop if this is done in place, so for those, a and
   b are summed and then added to h. */
#if NEON_QUARTERS == 4 && !defined(__clang__) && defined(__GNUC__) && \
    __GNUC__ < 14
#  define PAIRS(h, a, b) h = vaddq_u16(h, vpadalq_u8(vpaddlq_u8(a), b))
#else
#  define PAIRS(h, a, b) \
    do { \
        h = vpadalq_u8(h, a); \
        h = vpadalq_u8(h, b); \
    } while (0)
#endif

/* acc += c times t, lane by lane, widened to 32 bits */
#define MLAL(acc, c, t) \
    do { \
        acc = vmlal_u16(acc, vget_low_u16(c), vget_low_u16(t)); \
        acc = MLAL_HIGH(acc, c, t); \
    } while (0)

/*
  Add the n bytes at buf, n a multiple of 16, to the s1 and s2 lanes, 32 bytes
  at a time and then the 16 or 0 bytes left. Each piece adds to s2 its length
  times the s1 of the block before the piece, and the piece times its weights.
 */
local void adler32_pieces(uint32x4_t *s1v, uint32x4_t *s2v, const Bytef *buf,
                          unsigned n) {
    uint8x16_t x0, x1, t0, t1;
    uint16x8_t h, g, p;
    uint32x4_t vs1, vs2, vp;

    t0 = vld1q_u8(adler32_taps8);
    t1 = vld1q_u8(adler32_taps8 + 16);
    vs1 = *s1v;
    vs2 = *s2v;
    vp = vdupq_n_u32(0);
    if (n >= NEON_COLS) {
        uint16x8_t c0, c1, c2, c3;
        uint32x4_t w0, w1;

        c0 = vdupq_n_u16(0);
        c1 = c0;
        c2 = c0;
        c3 = c0;
        do {
            x0 = vld1q_u8(buf);
            x1 = vld1q_u8(buf + 16);
            buf += 32;
            n -= 32;
            vp = vaddq_u32(vp, vs1);
            c0 = vaddw_u8(c0, vget_low_u8(x0));
            c1 = ADD_HIGH(c1, x0);
            p = vpaddlq_u8(x0);
            c2 = vaddw_u8(c2, vget_low_u8(x1));
            c3 = ADD_HIGH(c3, x1);
            p = vpadalq_u8(p, x1);
            vs1 = vpadalq_u16(vs1, p);
        } while (n >= 32);
        w0 = vdupq_n_u32(0);
        w1 = w0;
        MLAL(w0, c0, vld1q_u16(adler32_taps16));
        MLAL(w1, c1, vld1q_u16(adler32_taps16 + 8));
        MLAL(w0, c2, vld1q_u16(adler32_taps16 + 16));
        MLAL(w1, c3, vld1q_u16(adler32_taps16 + 24));
        vs2 = vaddq_u32(vs2, vaddq_u32(w0, w1));
    }
    while (n >= 32) {
        x0 = vld1q_u8(buf);
        x1 = vld1q_u8(buf + 16);
        buf += 32;
        n -= 32;
        vp = vaddq_u32(vp, vs1);
        h = vmull_u8(vget_low_u8(x0), vget_low_u8(t0));
        g = vmull_u8(vget_low_u8(x1), vget_low_u8(t1));
        p = vpaddlq_u8(x0);
        h = MLAL8_HIGH(h, x0, t0);
        g = MLAL8_HIGH(g, x1, t1);
        p = vpadalq_u8(p, x1);
        vs2 = vpadalq_u16(vs2, h);
        vs1 = vpadalq_u16(vs1, p);
        vs2 = vpadalq_u16(vs2, g);
    }
    vs2 = vaddq_u32(vs2, vshlq_n_u32(vp, 5));
    if (n) {
        x0 = vld1q_u8(buf);
        vs2 = vaddq_u32(vs2, vshlq_n_u32(vs1, 4));
        vs1 = vpadalq_u16(vs1, vpaddlq_u8(x0));
        h = vmull_u8(vget_low_u8(x0), vget_low_u8(t1));
        h = MLAL8_HIGH(h, x0, t1);
        vs2 = vpadalq_u16(vs2, h);
    }
    *s1v = vs1;
    *s2v = vs2;
}

/*
  Return the Adler-32 of the len bytes at buf, given the sums in adler.
  Compute blocks of up to 4096 bytes at a time, 128 bytes per loop as four
  32-byte quarters. The bytes are added in 16 bits, into a running s1 per
  quarter and into a sum per byte position. The position sums are weighted
  into 32 bits for s2 once, at the end of the block. Once per loop, the s1
  sums are added into 32 bits for the remainder of s2.

  On 32-bit ARM do 64 bytes per loop instead, as two 32-byte quarters.

  For NEON_ALIGN bytes or more, sum the bytes up to the next 16-byte boundary.
 */
NOINLINE
local uLong adler32_simd(uLong adler, const Bytef *buf, z_size_t len) {
    uint8x16_t x0, x1;
    uint16x8_t ha, hb, c0, c1, c2, c3;
#if NEON_QUARTERS == 4
    uint16x8_t hc, hd, c4, c5, c6, c7;
#elif defined(NEON_PRELOAD)
    uint8x16_t x2, x3;
#endif
    uint32x4_t vp0, vp1, vs1, vs2, w0, w1, w2, w3;
    unsigned s1, s2, n, k;

    s1 = (unsigned)adler & 0xffff;
    s2 = (unsigned)(adler >> 16);
    if (len < NEON_LONG) {
        /* short: pieces only, kept apart so that the long setup is not
           done here */
        n = (unsigned)len & ~15U;
        s2 += s1 * n;
        vs1 = vdupq_n_u32(0);
        vs2 = vs1;
        adler32_pieces(&vs1, &vs2, buf, n);
        buf += n;
        s1 += SUM32(vs1);
        s2 += SUM32(vs2);
        for (len &= 15; len; len--) {
            s1 += *buf++;
            s2 += s1;
        }
        MOD(s1);
        MOD(s2);
        return s1 | ((uLong)s2 << 16);
    }
    k = (unsigned)(0 - (z_size_t)buf) & 15;
    if (len >= NEON_ALIGN && k) {
        x0 = vandq_u8(vld1q_u8(buf), vld1q_u8(adler32_mask + 16 - k));
        vs1 = vpaddlq_u16(vpaddlq_u8(x0));
        x1 = vld1q_u8(adler32_taps8 + 16);
        ha = vmull_u8(vget_low_u8(x0), vget_low_u8(x1));
        ha = MLAL8_HIGH(ha, x0, x1);
        vs2 = vpaddlq_u16(ha);
        n = SUM32(vs1);
        s2 += s1 * k + SUM32(vs2) - (16 - k) * n;
        s1 += n;
        buf += k;
        len -= k;
    }
    do {
        n = len < NEON_BLOCK ? (unsigned)len & ~15U : NEON_BLOCK;
        len -= n;
        s2 += s1 * n;
        vs1 = vdupq_n_u32(0);
        vs2 = vs1;
        if (n >= NEON_LONG) {
#if NEON_QUARTERS == 2
            buf = NEON_ALIGNED(buf);
#endif
            ha = vdupq_n_u16(0);
            hb = ha;
            c0 = ha;
            c1 = ha;
            c2 = ha;
            c3 = ha;
            vp0 = vs1;
            vp1 = vs1;
#define ADDC(h, a, b, d0, d1, d2, d3) \
            do { \
                PAIRS(h, a, b); \
                d0 = vaddw_u8(d0, vget_low_u8(a)); \
                d1 = ADD_HIGH(d1, a); \
                d2 = vaddw_u8(d2, vget_low_u8(b)); \
                d3 = ADD_HIGH(d3, b); \
            } while (0)
#define ADDQ(h, a, b) ADDC(h, a, b, c0, c1, c2, c3)
#define QUARTER(h, p) \
            do { \
                x0 = vld1q_u8(p); \
                x1 = vld1q_u8((p) + 16); \
                ADDQ(h, x0, x1); \
            } while (0)
#if NEON_QUARTERS == 4
#define QUARTER2(h, p) \
            do { \
                x0 = vld1q_u8(p); \
                x1 = vld1q_u8((p) + 16); \
                ADDC(h, x0, x1, c4, c5, c6, c7); \
            } while (0)
            hc = ha;
            hd = ha;
            c4 = ha;
            c5 = ha;
            c6 = ha;
            c7 = ha;
            k = n >> 7;
            n &= 127;
            do {
                QUARTER(ha, buf);
                QUARTER2(hb, buf + 32);
                QUARTER(hc, buf + 64);
                QUARTER2(hd, buf + 96);
                buf += 128;
                vp0 = vpadalq_u16(vp0, vaddq_u16(ha, hb));
                vp1 = vpadalq_u16(vp1, vaddq_u16(hc, hd));
            } while (--k);
#undef QUARTER2

            /* s1, and the sum over the quarters of s1 before each */
            vs1 = vpaddlq_u16(ha);
            w1 = vpaddlq_u16(hb);
            w2 = vpaddlq_u16(hc);
            w3 = vpaddlq_u16(hd);
            vs1 = vaddq_u32(vaddq_u32(vs1, w1), vaddq_u32(w2, w3));
            w0 = vshlq_n_u32(vaddq_u32(vp0, vp1), 2);
            w0 = vsubq_u32(w0, vaddq_u32(w1, vs1));
            w0 = vsubq_u32(w0, vshlq_n_u32(w2, 1));
            w0 = vsubq_u32(w0, vmulq_n_u32(w3, 3));
            c0 = vaddq_u16(c0, c4);
            c1 = vaddq_u16(c1, c5);
            c2 = vaddq_u16(c2, c6);
            c3 = vaddq_u16(c3, c7);
#else
            k = n >> 6;
            n &= 63;
#  ifdef NEON_PRELOAD
            /* load each quarter during the one before, with the last step
               after the loop */
            x0 = vld1q_u8(buf);
            x1 = vld1q_u8(buf + 16);
            while (--k) {
                x2 = vld1q_u8(buf + 32);
                x3 = vld1q_u8(buf + 48);
                ADDQ(ha, x0, x1);
                x0 = vld1q_u8(buf + 64);
                x1 = vld1q_u8(buf + 80);
                ADDQ(hb, x2, x3);
                buf += 64;
                vp0 = vpadalq_u16(vp0, ha);
                vp1 = vpadalq_u16(vp1, hb);
            }
            x2 = vld1q_u8(buf + 32);
            x3 = vld1q_u8(buf + 48);
            ADDQ(ha, x0, x1);
            ADDQ(hb, x2, x3);
            buf += 64;
            vp0 = vpadalq_u16(vp0, ha);
            vp1 = vpadalq_u16(vp1, hb);
#  else
            do {
                QUARTER(ha, buf);
                QUARTER(hb, buf + 32);
                buf += 64;
                vp0 = vpadalq_u16(vp0, ha);
                vp1 = vpadalq_u16(vp1, hb);
            } while (--k);
#  endif

            /* s1, and the sum over the halves of s1 before each */
            vs1 = vpaddlq_u16(ha);
            w1 = vpaddlq_u16(hb);
            vs1 = vaddq_u32(vs1, w1);
            w0 = vshlq_n_u32(vaddq_u32(vp0, vp1), 1);
            w0 = vsubq_u32(w0, vaddq_u32(w1, vs1));
#endif
#undef QUARTER
#undef ADDQ
#undef ADDC

            /* that times 32, plus the column sums times 32..1 */
            w0 = vshlq_n_u32(w0, 5);
            w1 = vdupq_n_u32(0);
            w2 = w1;
            w3 = w1;
            MLAL(w0, c0, vld1q_u16(adler32_taps16));
            MLAL(w1, c1, vld1q_u16(adler32_taps16 + 8));
            MLAL(w2, c2, vld1q_u16(adler32_taps16 + 16));
            MLAL(w3, c3, vld1q_u16(adler32_taps16 + 24));
            vs2 = vaddq_u32(vaddq_u32(w0, w1), vaddq_u32(w2, w3));
        }
        if (n)
            adler32_pieces(&vs1, &vs2, buf, n);
        buf += n;
        s1 += SUM32(vs1);
        s2 += SUM32(vs2);
        if (len < 16)
            for (; len; len--) {
                s1 += *buf++;
                s2 += s1;
            }
        MOD(s1);
        MOD(s2);
    } while (len);
    return s1 | ((uLong)s2 << 16);
}
#endif /* NEON */

#if !defined(Z_NO_ADLER32_SIMD) && !defined(ADLER32_SIMD) && \
    defined(__riscv) && defined(__riscv_xlen) && __riscv_xlen == 64 && \
    ((defined(__riscv_vector) && defined(__riscv_v_intrinsic) && \
      __riscv_v_intrinsic >= 12000) || \
     (defined(Z_HWCAP) && defined(ADLER32_ATOMIC) && \
      ((defined(__clang__) && __clang_major__ >= 19) || \
       (!defined(__clang__) && defined(__GNUC__) && __GNUC__ >= 14))))
/* =========================================================================
 * RISC-V (64-bit) using the RVV vector extension. This is use unconditionally
 * if the compiler is targeting RVV, or, if lock-free atomics are available,
 * it's used if the operating system reports that the processor has RVV.
 */
#define ADLER32_SIMD
#define ADLER32_SIMD_DEF_MIN 160

#include <riscv_vector.h>
#ifdef __riscv_vector
#  define RVV_ATTR
#else
#  define RVV_ATTR __attribute__((target("arch=+v")))
#  define ADLER32_SIMD_RT

/* Return true if the operating system reports that the processor has the
   vector extension, the bit for the letter V. (Cute.) */
local int adler32_simd_ask(void) {
    return (z_hwcap(0) >> ('V' - 'A')) & 1;
}
#endif

/*
  Return the Adler-32 of the len bytes at buf, given the sums in adler. Compute
  blocks of up to NMAX bytes at a time, a vector of up to 256 bytes per step,
  with a lane per byte position. The bytes are added in 16 bits into a sum per
  byte position, and once per step those position sums are added in 16 bits
  into a running total. Every 22 steps, the running total is added into 32
  bits, before it can overflow. At the end of the block, s1 is the sum of the
  position sums, and s2 is the step size times the 32-bit totals, plus the
  position sums weighted by their distance from the end of the step.

  This is compiled twice using a big ole macro. First with the bytes of a step
  in one vector register, the 16-bit sums in two, and the 32-bit sums in four
  (LMUL 1), and the second with twice each of those (LMUL 2). LMUL 1 is faster
  for shorter data, and LMUL 2 for longer, with the break at around 4K.
 */
#define RVV(f, l) __riscv_##f##l
#define RVV2(f, l, t) __riscv_##f##l##t
#define RVV_SPLIT 4096
#define RVV_KERNEL(NAME, L8, L16, L32, V8, V16, V32) \
RVV_ATTR NOINLINE \
local uLong NAME(uLong adler, const Bytef *buf, z_size_t len) { \
    V8 x; \
    V16 at, ab, bb; \
    V32 bt; \
    vuint32m1_t r; \
    unsigned s1, s2, sa, sb, pad; \
    z_size_t vl, full, part, mmax, m, batch; \
    \
    vl = RVV(vsetvl_e8, L8)(256); \
    s1 = (unsigned)adler & 0xffff; \
    s2 = (unsigned)(adler >> 16); \
    full = len / vl; \
    part = len % vl; \
    mmax = NMAX / vl; \
    if (mmax > 257) \
        mmax = 257; \
    do { \
        m = full; \
        if (m > mmax - (part != 0)) \
            m = mmax - (part != 0); \
        full -= m; \
        pad = full == 0 && part ? (unsigned)(vl - part) : 0; \
        s2 += s1 * (unsigned)(m * vl + (pad ? part : 0)); \
        at = RVV(vmv_v_x_u16, L16)(0, vl); \
        bt = RVV(vmv_v_x_u32, L32)(0, vl); \
        m += pad != 0; \
        while (m) { \
            batch = m < 22 ? m : 22; \
            m -= batch; \
            bt = RVV(vwmaccu_vx_u32, L32)(bt, (unsigned short)batch, at, \
                                          vl); \
            ab = RVV(vmv_v_x_u16, L16)(0, vl); \
            bb = ab; \
            if (m == 0 && pad) \
                batch--; \
            for (; batch; batch--) { \
                x = RVV(vle8_v_u8, L8)(buf, vl); \
                buf += vl; \
                bb = RVV(vadd_vv_u16, L16)(bb, ab, vl); \
                ab = RVV(vwaddu_wv_u16, L16)(ab, x, vl); \
            } \
            if (m == 0 && pad) { \
                x = RVV2(vle8_v_u8, L8, _tu)(RVV(vmv_v_x_u8, L8)(0, vl), \
                                             buf, part); \
                buf += part; \
                bb = RVV(vadd_vv_u16, L16)(bb, ab, vl); \
                ab = RVV(vwaddu_wv_u16, L16)(ab, x, vl); \
            } \
            bt = RVV(vwaddu_wv_u32, L32)(bt, bb, vl); \
            at = RVV(vadd_vv_u16, L16)(at, ab, vl); \
        } \
        \
        r = __riscv_vmv_v_x_u32m1(0, 1); \
        sa = __riscv_vmv_x_s_u32m1_u32( \
                RVV2(vwredsumu_vs_u16, L16, _u32m1)(at, r, vl)); \
        bt = RVV(vmul_vx_u32, L32)(bt, (unsigned)vl, vl); \
        bt = RVV(vwmaccu_vv_u32, L32)(bt, at, \
                RVV(vrsub_vx_u16, L16)(RVV(vid_v_u16, L16)(vl), \
                                       (unsigned short)vl, vl), vl); \
        sb = __riscv_vmv_x_s_u32m1_u32( \
                RVV2(vredsum_vs_u32, L32, _u32m1)(bt, r, vl)); \
        s1 += sa; \
        s2 += sb - pad * sa; \
        MOD(s1); \
        MOD(s2); \
    } while (full); \
    return s1 | ((uLong)s2 << 16); \
}
RVV_KERNEL(adler32_rvv1, m1, m2, m4, vuint8m1_t, vuint16m2_t, vuint32m4_t)
RVV_KERNEL(adler32_rvv2, m2, m4, m8, vuint8m2_t, vuint16m4_t, vuint32m8_t)

/* Use LMUL 1 or LMUL 2, depending on the length. */
local uLong adler32_simd(uLong adler, const Bytef *buf, z_size_t len) {
    return len < RVV_SPLIT ? adler32_rvv1(adler, buf, len) :
                             adler32_rvv2(adler, buf, len);
}
#endif /* RVV */
#ifdef ADLER32_SIMD
#  ifdef Z_ADLER32_SIMD_MIN
#    define ADLER32_SIMD_MIN Z_ADLER32_SIMD_MIN
#  else
#    define ADLER32_SIMD_MIN ADLER32_SIMD_DEF_MIN
#  endif
#endif

#ifdef ADLER32_SIMD_RT
/*
  adler32_known is 0 if it is not known yet, 1 if the vector instructions are
  absent, and 2 if they are present. Initially when adler32_known is 0,
  multiple threads may consult the oracle, which is fine.
 */
#  if ADLER32_ATOMIC == 1
local atomic_int adler32_known;
#    define ADLER32_GET() \
        atomic_load_explicit(&adler32_known, memory_order_relaxed)
#    define ADLER32_SET(v) \
        atomic_store_explicit(&adler32_known, v, memory_order_relaxed)
#  elif ADLER32_ATOMIC == 2
local int adler32_known;
#    define ADLER32_GET() __atomic_load_n(&adler32_known, __ATOMIC_RELAXED)
#    define ADLER32_SET(v) \
        __atomic_store_n(&adler32_known, v, __ATOMIC_RELAXED)
#  else
local volatile long adler32_known;
#    define ADLER32_GET() ((int)adler32_known)
#    define ADLER32_SET(v) (adler32_known = (v))
#  endif

/* Return true if the processor has vector instructions, saving the answer so
   as to not have to ask again. */
local int adler32_simd_have(void) {
    int known;

    known = ADLER32_GET();
    if (known == 0) {
        known = adler32_simd_ask() ? 2 : 1;
#  ifdef Z_TEST_ADLER32_SIMD_ABSENT
        known = 1;
#  endif
        ADLER32_SET(known);
    }
    return known == 2;
}
#  define ADLER32_SIMD_HAVE() adler32_simd_have()
#else
#  define ADLER32_SIMD_HAVE() 1
#endif

#if defined(ADLER32_RVV)
#include <riscv_vector.h>
#define ADLER32_RVV_MIN_LEN 64

/*
 * rvv-optimized adler32
 */
uLong ZLIB_INTERNAL adler32_rvv(uLong adler, const Bytef *buf, z_size_t len)
{
    /* initial Adler-32 value (deferred check for len == 1 speed) */
    if (buf == NULL)
        return 1L;

    uint32_t s1 = adler & 0xffff;
    uint32_t s2 = (adler >> 16) & 0xffff;

    if ((uintptr_t)buf & 0xf) {
        while ((uintptr_t)buf & 0xf && len) {
            s2 += (s1 += *buf++);
            --len;
        }
        if (s1 >= BASE) s1 -= BASE;
        s2 %= BASE;
    }

    size_t vl_max = __riscv_vsetvlmax_e8m4();
    z_size_t blocks = len / vl_max;
    len -= blocks * vl_max;

    while (blocks) {
        unsigned n = NMAX / vl_max;
        if (n > blocks)
            n = (unsigned) blocks;
        blocks -= n;

        do {
            vuint8m4_t v_buf = __riscv_vle8_v_u8m4(buf, vl_max);
            vuint16m8_t v_buf16 = __riscv_vzext_vf2_u16m8(v_buf, vl_max);
            vuint32m1_t v_sum = __riscv_vmv_v_x_u32m1(0, 1);
            v_sum = __riscv_vwredsumu_vs_u16m8_u32m1(v_buf16, v_sum, vl_max);

            s2 += s1 * vl_max;

            vuint16m8_t v_weights = __riscv_vid_v_u16m8(vl_max);
            vuint16m8_t v_max = __riscv_vmv_v_x_u16m8(vl_max, vl_max);
            v_weights = __riscv_vsub_vv_u16m8(v_max, v_weights, vl_max);

            vuint16m8_t v_weighted = __riscv_vmul_vv_u16m8(v_buf16, v_weights, vl_max);
            vuint32m1_t v_s2_sum = __riscv_vmv_v_x_u32m1(0, 1);
            v_s2_sum = __riscv_vwredsumu_vs_u16m8_u32m1(v_weighted, v_s2_sum, vl_max);

            s2 += __riscv_vmv_x_s_u32m1_u32(v_s2_sum);

            s1 += __riscv_vmv_x_s_u32m1_u32(v_sum);
            buf += vl_max;
        } while (--n);

        s1 %= BASE;
        s2 %= BASE;
    }

    if (len) {
        if (len >= 16) {
            s2 += (s1 += *buf++);
            s2 += (s1 += *buf++);
            s2 += (s1 += *buf++);
            s2 += (s1 += *buf++);

            s2 += (s1 += *buf++);
            s2 += (s1 += *buf++);
            s2 += (s1 += *buf++);
            s2 += (s1 += *buf++);

            s2 += (s1 += *buf++);
            s2 += (s1 += *buf++);
            s2 += (s1 += *buf++);
            s2 += (s1 += *buf++);

            s2 += (s1 += *buf++);
            s2 += (s1 += *buf++);
            s2 += (s1 += *buf++);
            s2 += (s1 += *buf++);

            len -= 16;
        }

        while (len--) {
            s2 += (s1 += *buf++);
        }

        if (s1 >= BASE)
            s1 -= BASE;
        s2 %= BASE;
    }

    return s1 | (s2 << 16);
}
#endif

/* ========================================================================= */
uLong ZEXPORT adler32_z(uLong adler, const Bytef *buf, z_size_t len) {
    unsigned long sum2;
    unsigned n;

#if defined(ADLER32_RVV)
    if (buf && len >= ADLER32_RVV_MIN_LEN)
	return adler32_rvv(adler, buf, len);
#endif

    /* split Adler-32 into component sums */
    sum2 = (adler >> 16) & 0xffff;
    adler &= 0xffff;

    /* in case user likes doing a byte at a time, keep it fast */
    if (len == 1) {
        adler += buf[0];
        if (adler >= BASE)
            adler -= BASE;
        sum2 += adler;
        if (sum2 >= BASE) {
            sum2 -= BASE;
            if (sum2 >= BASE)
                sum2 -= BASE;
        }
        return adler | (sum2 << 16);
    }

    /* initial Adler-32 value (deferred check for len == 1 speed) */
    if (buf == Z_NULL)
        return 1L;

    /* in case short lengths are provided, keep it somewhat fast */
    if (len < 16) {
        while (len--) {
            adler += *buf++;
            sum2 += adler;
        }
        if (adler >= BASE)
            adler -= BASE;
        MOD28(sum2);            /* only added so many BASE's */
        return adler | (sum2 << 16);
    }

#ifdef ADLER32_SIMD
    /* use the vector instructions if they are available and it's worth it */
    if (len >= ADLER32_SIMD_MIN && ADLER32_SIMD_HAVE()) {
        if (adler >= BASE)
            adler -= BASE;
        if (sum2 >= BASE)
            sum2 -= BASE;
        return adler32_simd(adler | (sum2 << 16), buf, len);
    }
#endif

    /* do length NMAX blocks -- requires just one modulo operation */
    while (len >= NMAX) {
        len -= NMAX;
        n = NMAX / 16;          /* NMAX is divisible by 16 */
        do {
            DO16(buf);          /* 16 sums unrolled */
            buf += 16;
        } while (--n);
        MOD(adler);
        MOD(sum2);
    }

    /* do remaining bytes (less than NMAX, still just one modulo) */
    if (len) {                  /* avoid modulos if none remaining */
        while (len >= 16) {
            len -= 16;
            DO16(buf);
            buf += 16;
        }
        while (len--) {
            adler += *buf++;
            sum2 += adler;
        }
        MOD(adler);
        MOD(sum2);
    }

    /* return recombined sums */
    return adler | (sum2 << 16);
}

/* ========================================================================= */
uLong ZEXPORT adler32(uLong adler, const Bytef *buf, uInt len) {
    return adler32_z(adler, buf, len);
}

/* ========================================================================= */
local uLong adler32_combine_(uLong adler1, uLong adler2, z_off64_t len2) {
    unsigned long sum1;
    unsigned long sum2;
    unsigned rem;

    /* for negative len, return invalid adler32 as a clue for debugging */
    if (len2 < 0)
        return 0xffffffffUL;

    /* the derivation of this formula is left as an exercise for the reader */
    MOD63(len2);                /* assumes len2 >= 0 */
    rem = (unsigned)len2;
    sum1 = adler1 & 0xffff;
    sum2 = rem * sum1;
    MOD(sum2);
    sum1 += (adler2 & 0xffff) + BASE - 1;
    sum2 += ((adler1 >> 16) & 0xffff) + ((adler2 >> 16) & 0xffff) + BASE - rem;
    if (sum1 >= BASE) sum1 -= BASE;
    if (sum1 >= BASE) sum1 -= BASE;
    if (sum2 >= ((unsigned long)BASE << 1)) sum2 -= ((unsigned long)BASE << 1);
    if (sum2 >= BASE) sum2 -= BASE;
    return sum1 | (sum2 << 16);
}

/* ========================================================================= */
uLong ZEXPORT adler32_combine(uLong adler1, uLong adler2, z_off_t len2) {
    return adler32_combine_(adler1, adler2, len2);
}

uLong ZEXPORT adler32_combine64(uLong adler1, uLong adler2, z_off64_t len2) {
    return adler32_combine_(adler1, adler2, len2);
}

/* =========================================================================
 * Return 1 if the vector Adler-32 code is compiled into this build, for
 * zlibCompileFlags().
 */
int ZLIB_INTERNAL adler32_simd_built(void) {
#ifdef ADLER32_SIMD
    return 1;
#else
    return 0;
#endif
}
