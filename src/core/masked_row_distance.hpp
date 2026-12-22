#pragma once

#include <cstdint>

#if defined(_M_X64) || defined(__x86_64__) || defined(__SSE2__)
#define PATCHY_ROW_DISTANCE_SSE2 1
#include <emmintrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64)
#define PATCHY_ROW_DISTANCE_NEON 1
#include <arm_neon.h>
#endif

namespace patchy {

// Patch rows are compared in whole 16-byte chunks: the mask is 0 in the padding and in
// cells that do not count, and the target holds 0 there, so those source bytes never count.
constexpr std::int32_t kRowDistanceChunk = 16;

// Sum over `chunks` 16-byte chunks of |(source & mask) - target|. The SIMD paths and the
// scalar path produce the same integer, so results are identical across toolchains (the
// determinism rule).
inline std::uint32_t masked_row_distance(const std::uint8_t* source, const std::uint8_t* target,
                                         const std::uint8_t* mask, std::int32_t chunks) {
#if defined(PATCHY_ROW_DISTANCE_SSE2)
  __m128i accumulator = _mm_setzero_si128();
  for (std::int32_t chunk = 0; chunk < chunks; ++chunk) {
    const auto s = _mm_loadu_si128(reinterpret_cast<const __m128i*>(source + chunk * kRowDistanceChunk));
    const auto t = _mm_loadu_si128(reinterpret_cast<const __m128i*>(target + chunk * kRowDistanceChunk));
    const auto m = _mm_loadu_si128(reinterpret_cast<const __m128i*>(mask + chunk * kRowDistanceChunk));
    accumulator = _mm_add_epi64(accumulator, _mm_sad_epu8(_mm_and_si128(s, m), t));
  }
  return static_cast<std::uint32_t>(_mm_cvtsi128_si32(accumulator) +
                                    _mm_cvtsi128_si32(_mm_srli_si128(accumulator, 8)));
#elif defined(PATCHY_ROW_DISTANCE_NEON)
  std::uint32_t sum = 0;
  for (std::int32_t chunk = 0; chunk < chunks; ++chunk) {
    const auto s = vld1q_u8(source + chunk * kRowDistanceChunk);
    const auto t = vld1q_u8(target + chunk * kRowDistanceChunk);
    const auto m = vld1q_u8(mask + chunk * kRowDistanceChunk);
    sum += vaddlvq_u8(vabdq_u8(vandq_u8(s, m), t));
  }
  return sum;
#else
  std::uint32_t sum = 0;
  for (std::int32_t k = 0; k < chunks * kRowDistanceChunk; ++k) {
    const auto d = static_cast<std::int32_t>(source[k] & mask[k]) - static_cast<std::int32_t>(target[k]);
    sum += static_cast<std::uint32_t>(d < 0 ? -d : d);
  }
  return sum;
#endif
}

// The same sum, counting only what each byte's difference has over `slack`.
inline std::uint32_t masked_row_excess(const std::uint8_t* source, const std::uint8_t* target,
                                       const std::uint8_t* mask, std::uint8_t slack, std::int32_t chunks) {
#if defined(PATCHY_ROW_DISTANCE_SSE2)
  const __m128i allowed = _mm_set1_epi8(static_cast<char>(slack));
  __m128i accumulator = _mm_setzero_si128();
  for (std::int32_t chunk = 0; chunk < chunks; ++chunk) {
    const auto s = _mm_and_si128(
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(source + chunk * kRowDistanceChunk)),
        _mm_loadu_si128(reinterpret_cast<const __m128i*>(mask + chunk * kRowDistanceChunk)));
    const auto t = _mm_loadu_si128(reinterpret_cast<const __m128i*>(target + chunk * kRowDistanceChunk));
    const auto difference = _mm_or_si128(_mm_subs_epu8(s, t), _mm_subs_epu8(t, s));
    accumulator = _mm_add_epi64(accumulator, _mm_sad_epu8(_mm_subs_epu8(difference, allowed), _mm_setzero_si128()));
  }
  return static_cast<std::uint32_t>(_mm_cvtsi128_si32(accumulator) +
                                    _mm_cvtsi128_si32(_mm_srli_si128(accumulator, 8)));
#elif defined(PATCHY_ROW_DISTANCE_NEON)
  const auto allowed = vdupq_n_u8(slack);
  std::uint32_t sum = 0;
  for (std::int32_t chunk = 0; chunk < chunks; ++chunk) {
    const auto s = vld1q_u8(source + chunk * kRowDistanceChunk);
    const auto t = vld1q_u8(target + chunk * kRowDistanceChunk);
    const auto m = vld1q_u8(mask + chunk * kRowDistanceChunk);
    sum += vaddlvq_u8(vqsubq_u8(vabdq_u8(vandq_u8(s, m), t), allowed));
  }
  return sum;
#else
  std::uint32_t sum = 0;
  for (std::int32_t k = 0; k < chunks * kRowDistanceChunk; ++k) {
    const auto d = static_cast<std::int32_t>(source[k] & mask[k]) - static_cast<std::int32_t>(target[k]);
    const auto over = (d < 0 ? -d : d) - static_cast<std::int32_t>(slack);
    sum += static_cast<std::uint32_t>(over > 0 ? over : 0);
  }
  return sum;
#endif
}

}  // namespace patchy
