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

/* ========================================================================= */
uLong ZEXPORT adler32_z(uLong adler, const Bytef *buf, z_size_t len) {
    unsigned long sum2;
    unsigned n;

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
