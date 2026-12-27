#ifndef MPX_FB_SIMD_H
#define MPX_FB_SIMD_H

/*
 * The few vector operations the software renderer needs, for SSE2, NEON and
 * AltiVec/VMX. Lanes are in memory order on every CPU, so code written with
 * them does not care about endianness. Without MPX_FB_SIMD the renderer uses
 * its integer code, which gives the same pixels.
 *
 * Fb8 holds 16 bytes, Fb16 eight 16-bit lanes. fb16_mul keeps the low half.
 */

#include <stdint.h>

#if defined(MPX_FB_NO_SIMD)
/* The integer code, for comparing the two. */
#elif defined(__SSE2__) || defined(_M_X64)
#define MPX_FB_SIMD 1
#include <emmintrin.h>

typedef __m128i Fb8;
typedef __m128i Fb16;

/* The same 128 bits as the other type. MSVC has no cast between vectors. */
static inline Fb16 fb16_of(Fb8 v) { return v; }
static inline Fb8 fb8_of(Fb16 v) { return v; }

static inline Fb8 fb8_load(const void *p) {
  return _mm_loadu_si128((const __m128i *)p);
}
static inline void fb8_store(void *p, Fb8 v) {
  _mm_storeu_si128((__m128i *)p, v);
}
static inline Fb8 fb8_words(uint32_t w) { return _mm_set1_epi32((int)w); }
static inline Fb8 fb8_or(Fb8 a, Fb8 b) { return _mm_or_si128(a, b); }
static inline Fb8 fb8_and(Fb8 a, Fb8 b) { return _mm_and_si128(a, b); }
static inline Fb8 fb8_zip_lo(Fb8 a, Fb8 b) { return _mm_unpacklo_epi8(a, b); }
static inline Fb8 fb8_zip_hi(Fb8 a, Fb8 b) { return _mm_unpackhi_epi8(a, b); }
static inline Fb16 fb16_zip_lo(Fb16 a, Fb16 b) {
  return _mm_unpacklo_epi16(a, b);
}
static inline Fb16 fb16_zip_hi(Fb16 a, Fb16 b) {
  return _mm_unpackhi_epi16(a, b);
}
static inline Fb16 fb16_lo(Fb8 v) {
  return _mm_unpacklo_epi8(v, _mm_setzero_si128());
}
static inline Fb16 fb16_hi(Fb8 v) {
  return _mm_unpackhi_epi8(v, _mm_setzero_si128());
}
static inline Fb16 fb16_load(const void *p) { return fb8_load(p); }
static inline Fb16 fb16_set(uint16_t x) { return _mm_set1_epi16((short)x); }
static inline Fb16 fb16_add(Fb16 a, Fb16 b) { return _mm_add_epi16(a, b); }
static inline Fb16 fb16_sub(Fb16 a, Fb16 b) { return _mm_sub_epi16(a, b); }
static inline Fb16 fb16_mul(Fb16 a, Fb16 b) { return _mm_mullo_epi16(a, b); }
static inline Fb16 fb16_shr8(Fb16 a) { return _mm_srli_epi16(a, 8); }
static inline Fb16 fb16_sar8(Fb16 a) { return _mm_srai_epi16(a, 8); }
/* Signed lanes to bytes, clamped to 0 and 255. */
static inline Fb8 fb8_pack(Fb16 lo, Fb16 hi) { return _mm_packus_epi16(lo, hi); }
/* The lane of the byte at bit 24, for each of two pixels, four times. */
static inline Fb16 fb16_alpha(Fb16 v) {
  return _mm_shufflehi_epi16(_mm_shufflelo_epi16(v, 0xFF), 0xFF);
}
/* The sum of the first four lanes and the last four, in the first four. */
static inline Fb16 fb16_fold(Fb16 a, Fb16 b) {
  return _mm_add_epi16(_mm_unpacklo_epi64(a, b), _mm_unpackhi_epi64(a, b));
}
/* Two pixels that may lie anywhere. */
static inline Fb8 fb8_load_pair(const void *p) {
  return _mm_loadl_epi64((const __m128i *)p);
}

#elif defined(__ARM_NEON) && defined(__aarch64__)
#define MPX_FB_SIMD 1
#include <arm_neon.h>

typedef uint8x16_t Fb8;
typedef uint16x8_t Fb16;

static inline Fb16 fb16_of(Fb8 v) { return vreinterpretq_u16_u8(v); }
static inline Fb8 fb8_of(Fb16 v) { return vreinterpretq_u8_u16(v); }

static inline Fb8 fb8_load(const void *p) {
  return vld1q_u8((const uint8_t *)p);
}
static inline void fb8_store(void *p, Fb8 v) { vst1q_u8((uint8_t *)p, v); }
static inline Fb8 fb8_words(uint32_t w) {
  return vreinterpretq_u8_u32(vdupq_n_u32(w));
}
static inline Fb8 fb8_or(Fb8 a, Fb8 b) { return vorrq_u8(a, b); }
static inline Fb8 fb8_and(Fb8 a, Fb8 b) { return vandq_u8(a, b); }
static inline Fb8 fb8_zip_lo(Fb8 a, Fb8 b) { return vzip1q_u8(a, b); }
static inline Fb8 fb8_zip_hi(Fb8 a, Fb8 b) { return vzip2q_u8(a, b); }
static inline Fb16 fb16_zip_lo(Fb16 a, Fb16 b) { return vzip1q_u16(a, b); }
static inline Fb16 fb16_zip_hi(Fb16 a, Fb16 b) { return vzip2q_u16(a, b); }
static inline Fb16 fb16_lo(Fb8 v) { return vmovl_u8(vget_low_u8(v)); }
static inline Fb16 fb16_hi(Fb8 v) { return vmovl_high_u8(v); }
static inline Fb16 fb16_load(const void *p) {
  return vld1q_u16((const uint16_t *)p);
}
static inline Fb16 fb16_set(uint16_t x) { return vdupq_n_u16(x); }
static inline Fb16 fb16_add(Fb16 a, Fb16 b) { return vaddq_u16(a, b); }
static inline Fb16 fb16_sub(Fb16 a, Fb16 b) { return vsubq_u16(a, b); }
static inline Fb16 fb16_mul(Fb16 a, Fb16 b) { return vmulq_u16(a, b); }
static inline Fb16 fb16_shr8(Fb16 a) { return vshrq_n_u16(a, 8); }
static inline Fb16 fb16_sar8(Fb16 a) {
  return vreinterpretq_u16_s16(vshrq_n_s16(vreinterpretq_s16_u16(a), 8));
}
static inline Fb8 fb8_pack(Fb16 lo, Fb16 hi) {
  return vqmovun_high_s16(vqmovun_s16(vreinterpretq_s16_u16(lo)),
                          vreinterpretq_s16_u16(hi));
}
static inline Fb16 fb16_alpha(Fb16 v) {
  return vcombine_u16(vdup_laneq_u16(v, 3), vdup_laneq_u16(v, 7));
}
static inline Fb16 fb16_fold(Fb16 a, Fb16 b) {
  const uint64x2_t x = vreinterpretq_u64_u16(a), y = vreinterpretq_u64_u16(b);
  return vaddq_u16(vreinterpretq_u16_u64(vzip1q_u64(x, y)),
                   vreinterpretq_u16_u64(vzip2q_u64(x, y)));
}
static inline Fb8 fb8_load_pair(const void *p) {
  return vcombine_u8(vld1_u8((const uint8_t *)p), vdup_n_u8(0));
}

#elif defined(__ALTIVEC__) && defined(__BIG_ENDIAN__)
#define MPX_FB_SIMD 1
#include <altivec.h>
/* It may take these names over, stdbool.h's among them. */
#undef bool
#undef vector
#undef pixel
#define bool _Bool

typedef __vector unsigned char Fb8;
typedef __vector unsigned short Fb16;

static inline Fb16 fb16_of(Fb8 v) { return (Fb16)v; }
static inline Fb8 fb8_of(Fb16 v) { return (Fb8)v; }

/* VMX loads and stores whole aligned blocks, so an unaligned one takes two. */
static inline Fb8 fb8_load(const void *p) {
  const unsigned char *at = (const unsigned char *)p;
  return vec_perm(vec_ld(0, at), vec_ld(15, at), vec_lvsl(0, at));
}
static inline void fb8_store(void *p, Fb8 v) {
  uint32_t *out = (uint32_t *)p;
  if (((uintptr_t)p & 15u) == 0u) {
    vec_st(v, 0, (unsigned char *)p);
    return;
  }
  /* Words are always aligned: rotate each into its place. */
  const __vector unsigned int words =
      (__vector unsigned int)vec_perm(v, v, vec_lvsr(0, (unsigned char *)p));
  vec_ste(words, 0, (unsigned int *)out);
  vec_ste(words, 4, (unsigned int *)out);
  vec_ste(words, 8, (unsigned int *)out);
  vec_ste(words, 12, (unsigned int *)out);
}
static inline Fb8 fb8_words(uint32_t w) {
  const union {
    uint32_t w[4];
    Fb8 v;
  } u = {{w, w, w, w}};
  return u.v;
}
static inline Fb8 fb8_or(Fb8 a, Fb8 b) { return vec_or(a, b); }
static inline Fb8 fb8_and(Fb8 a, Fb8 b) { return vec_and(a, b); }
static inline Fb8 fb8_zip_lo(Fb8 a, Fb8 b) { return vec_mergeh(a, b); }
static inline Fb8 fb8_zip_hi(Fb8 a, Fb8 b) { return vec_mergel(a, b); }
static inline Fb16 fb16_zip_lo(Fb16 a, Fb16 b) { return vec_mergeh(a, b); }
static inline Fb16 fb16_zip_hi(Fb16 a, Fb16 b) { return vec_mergel(a, b); }
static inline Fb16 fb16_lo(Fb8 v) {
  return (Fb16)vec_mergeh(vec_splat_u8(0), v);
}
static inline Fb16 fb16_hi(Fb8 v) {
  return (Fb16)vec_mergel(vec_splat_u8(0), v);
}
static inline Fb16 fb16_load(const void *p) { return (Fb16)fb8_load(p); }
static inline Fb16 fb16_set(uint16_t x) {
  const union {
    uint16_t x[8];
    Fb16 v;
  } u = {{x, x, x, x, x, x, x, x}};
  return u.v;
}
static inline Fb16 fb16_add(Fb16 a, Fb16 b) { return vec_add(a, b); }
static inline Fb16 fb16_sub(Fb16 a, Fb16 b) { return vec_sub(a, b); }
static inline Fb16 fb16_mul(Fb16 a, Fb16 b) {
#if __GNUC__ >= 16
  /* vec_mladd as it is, or GCC 16 for the Xbox 360 crashes on an addition
   * after it. */
  Fb16 product;
  __asm__("vmladduhm %0,%1,%2,%3"
          : "=v"(product)
          : "v"(a), "v"(b), "v"(vec_splat_u16(0)));
  return product;
#else
  return vec_mladd(a, b, vec_splat_u16(0));
#endif
}
static inline Fb16 fb16_shr8(Fb16 a) { return vec_sr(a, vec_splat_u16(8)); }
static inline Fb16 fb16_sar8(Fb16 a) {
  return (Fb16)vec_sra((__vector signed short)a, vec_splat_u16(8));
}
static inline Fb8 fb8_pack(Fb16 lo, Fb16 hi) {
  return vec_packsu((__vector signed short)lo, (__vector signed short)hi);
}
static inline Fb16 fb16_alpha(Fb16 v) {
  static const union {
    uint8_t b[16];
    Fb8 v;
  } k = {{0, 1, 0, 1, 0, 1, 0, 1, 8, 9, 8, 9, 8, 9, 8, 9}};
  return vec_perm(v, v, k.v);
}
static inline Fb16 fb16_fold(Fb16 a, Fb16 b) {
  static const union {
    uint8_t b[16];
    Fb8 v;
  } first = {{0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23}},
    last = {{8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 26, 27, 28, 29, 30, 31}};
  return vec_add(vec_perm(a, b, first.v), vec_perm(a, b, last.v));
}
static inline Fb8 fb8_load_pair(const void *p) { return fb8_load(p); }
#endif

#ifdef MPX_FB_SIMD
/* x / 255, rounded down, for x up to 65534. */
static inline Fb16 fb16_div255(Fb16 x) {
  return fb16_shr8(fb16_add(fb16_add(x, fb16_set(1u)), fb16_shr8(x)));
}
/* (top * a + under * (255 - a) + 127) / 255 */
static inline Fb16 fb16_mix(Fb16 top, Fb16 under, Fb16 a) {
  return fb16_div255(fb16_add(
      fb16_add(fb16_mul(top, a), fb16_mul(under, fb16_sub(fb16_set(255u), a))),
      fb16_set(127u)));
}
#endif

#endif /* MPX_FB_SIMD_H */
