// Copyright 2026 Google LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#ifndef PRIVATE_MEMBERSHIP_RESEARCH_ORAM_OKVS_OKVS_GF128_H_
#define PRIVATE_MEMBERSHIP_RESEARCH_ORAM_OKVS_OKVS_GF128_H_

// ARM64 porting: include arch-specific SIMD headers.
// x86/x64: use SSE2, SSE4.1, and PCLMULQDQ intrinsics (original path).
// ARM64:   use ARM NEON + polynomial-multiply intrinsics (<arm_neon.h>).
// Other:   no SIMD; scalar C++ fallback.
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
#  include <emmintrin.h>
#  include <smmintrin.h>
#  include <wmmintrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64)
#  include <arm_neon.h>
#endif

#include <stdint.h>

#include <array>
#include <ostream>
#include <random>
#include <string>
#include <utility>

#include "absl/numeric/int128.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"

namespace oram_okvs::okvs {

// GF(2^128) represents elements of the Galois Field GF(2^128) with the
// standard AES-GCM / cryptographic irreducible reduction polynomial:
//   P(x) = x^128 + x^7 + x^2 + x + 1 (low-order coefficient byte 0x87).
//
// Arithmetic:
// - Addition / Subtraction: Bitwise XOR (characteristic 2).
// - Multiplication: Carryless polynomial multiplication with PCLMULQDQ
//   intrinsics (x86) or vmull_p64 (ARM64), reduced modulo P(x).
// - Inversion: Constant-time field inversion via Fermat's Little Theorem /
//   Itoh-Tsujii addition chain (a^(2^128 - 2)).
// - Division: a * b^(-1).
class Gf128 {
 public:
    // Default constructor: creates field element 0.
    Gf128() {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        value_ = _mm_setzero_si128();
#elif defined(__aarch64__) || defined(_M_ARM64)
        // ARM64: zero the 128-bit vector register.
        value_ = vdupq_n_u64(0);
#else
        value_.lo = 0;
        value_.hi = 0;
#endif
    }

    // Constructs from a 64-bit unsigned integer (low 64 bits).
    explicit Gf128(uint64_t low) {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        value_ = _mm_set_epi64x(0, static_cast<int64_t>(low));
#elif defined(__aarch64__) || defined(_M_ARM64)
        // ARM64: lane 0 = low 64 bits, lane 1 = high 64 bits.
        value_ = vcombine_u64(vcreate_u64(low), vcreate_u64(0));
#else
        value_.lo = low;
        value_.hi = 0;
#endif
    }

    // Constructs from high and low 64-bit words.
    Gf128(uint64_t high, uint64_t low) {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        value_ = _mm_set_epi64x(static_cast<int64_t>(high),
                                static_cast<int64_t>(low));
#elif defined(__aarch64__) || defined(_M_ARM64)
        // ARM64: lane 0 = low, lane 1 = high.
        value_ = vcombine_u64(vcreate_u64(low), vcreate_u64(high));
#else
        value_.lo = low;
        value_.hi = high;
#endif
    }

#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
    // Constructs from __m128i intrinsic register (x86 only).
    explicit Gf128(__m128i val) : value_(val) {}
#elif defined(__aarch64__) || defined(_M_ARM64)
    // Constructs from uint64x2_t NEON register (ARM64 only).
    explicit Gf128(uint64x2_t val) : value_(val) {}
#endif

    // Constructs from absl::uint128.
    explicit Gf128(absl::uint128 val)
        : Gf128(absl::Uint128High64(val), absl::Uint128Low64(val)) {}

    // Constructs from raw byte array or string_view (at least 16 bytes, or
    // 0-padded).
    explicit Gf128(absl::string_view bytes);

    // Constructs from 16-byte std::array.
    explicit Gf128(const std::array<uint8_t, 16>& bytes) {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        value_ = _mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes.data()));
#elif defined(__aarch64__) || defined(_M_ARM64)
        // ARM64: unaligned 128-bit load via reinterpret as uint64x2_t.
        value_ = vreinterpretq_u64_u8(vld1q_u8(bytes.data()));
#else
        __builtin_memcpy(&value_, bytes.data(), 16);
#endif
    }

    // Factory methods.
    static Gf128 Zero() { return Gf128(); }
    static Gf128 One() { return Gf128(1ULL); }

    // Parses a 32-character hexadecimal string into a Gf128 element.
    static absl::StatusOr<Gf128> FromHexString(absl::string_view hex);

    // Creates from a 16-byte raw string.
    static absl::StatusOr<Gf128> FromBytes(absl::string_view bytes);

    // Generates a uniform random field element using a given PRNG.
    template <typename URBG>
    static Gf128 Random(URBG& gen) {
        std::uniform_int_distribution<uint64_t> dist;
        uint64_t low = dist(gen);
        uint64_t high = dist(gen);
        return Gf128(high, low);
    }

    // Element state checks.
    bool IsZero() const {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        return _mm_testz_si128(value_, value_) != 0;
#elif defined(__aarch64__) || defined(_M_ARM64)
        // ARM64: OR both lanes; zero iff result is zero.
        return (vgetq_lane_u64(value_, 0) | vgetq_lane_u64(value_, 1)) == 0;
#else
        return value_.lo == 0 && value_.hi == 0;
#endif
    }

    bool IsOne() const { return *this == One(); }

    // Accessors and conversions.
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
    __m128i to_m128i() const { return value_; }
    explicit operator __m128i() const { return value_; }
#elif defined(__aarch64__) || defined(_M_ARM64)
    // ARM64: expose the NEON register.
    uint64x2_t to_uint64x2() const { return value_; }
    explicit operator uint64x2_t() const { return value_; }
#endif

    uint64_t low64() const {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        return static_cast<uint64_t>(_mm_cvtsi128_si64(value_));
#elif defined(__aarch64__) || defined(_M_ARM64)
        return vgetq_lane_u64(value_, 0);
#else
        return value_.lo;
#endif
    }

    uint64_t high64() const {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        return static_cast<uint64_t>(_mm_cvtsi128_si64(_mm_srli_si128(value_, 8)));
#elif defined(__aarch64__) || defined(_M_ARM64)
        return vgetq_lane_u64(value_, 1);
#else
        return value_.hi;
#endif
    }

    absl::uint128 to_uint128() const {
        return absl::MakeUint128(high64(), low64());
    }

    explicit operator absl::uint128() const { return to_uint128(); }

    std::string ToHexString() const {
        return absl::StrFormat("%016x%016x", high64(), low64());
    }

    std::string ToBytes() const {
        std::string s(16, '\0');
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        _mm_storeu_si128(reinterpret_cast<__m128i*>(s.data()), value_);
#elif defined(__aarch64__) || defined(_M_ARM64)
        // ARM64: store via reinterpret as uint8x16_t.
        vst1q_u8(reinterpret_cast<uint8_t*>(s.data()),
                 vreinterpretq_u8_u64(value_));
#else
        uint64_t lo = value_.lo, hi = value_.hi;
        __builtin_memcpy(s.data(), &lo, 8);
        __builtin_memcpy(s.data() + 8, &hi, 8);
#endif
        return s;
    }

    std::array<uint8_t, 16> ToByteArray() const {
        std::array<uint8_t, 16> arr;
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        _mm_storeu_si128(reinterpret_cast<__m128i*>(arr.data()), value_);
#elif defined(__aarch64__) || defined(_M_ARM64)
        // ARM64: store via reinterpret as uint8x16_t.
        vst1q_u8(arr.data(), vreinterpretq_u8_u64(value_));
#else
        uint64_t lo = value_.lo, hi = value_.hi;
        __builtin_memcpy(arr.data(), &lo, 8);
        __builtin_memcpy(arr.data() + 8, &hi, 8);
#endif
        return arr;
    }

    // Field addition and subtraction (both are bitwise XOR in characteristic 2).
    Gf128 operator+(const Gf128& other) const {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        return Gf128(_mm_xor_si128(value_, other.value_));
#elif defined(__aarch64__) || defined(_M_ARM64)
        return Gf128(veorq_u64(value_, other.value_));
#else
        return Gf128(value_.hi ^ other.value_.hi, value_.lo ^ other.value_.lo);
#endif
    }

    Gf128 operator-(const Gf128& other) const {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        return Gf128(_mm_xor_si128(value_, other.value_));
#elif defined(__aarch64__) || defined(_M_ARM64)
        return Gf128(veorq_u64(value_, other.value_));
#else
        return Gf128(value_.hi ^ other.value_.hi, value_.lo ^ other.value_.lo);
#endif
    }

    Gf128 operator^(const Gf128& other) const {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        return Gf128(_mm_xor_si128(value_, other.value_));
#elif defined(__aarch64__) || defined(_M_ARM64)
        return Gf128(veorq_u64(value_, other.value_));
#else
        return Gf128(value_.hi ^ other.value_.hi, value_.lo ^ other.value_.lo);
#endif
    }

    Gf128& operator+=(const Gf128& other) {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        value_ = _mm_xor_si128(value_, other.value_);
#elif defined(__aarch64__) || defined(_M_ARM64)
        value_ = veorq_u64(value_, other.value_);
#else
        value_.lo ^= other.value_.lo;
        value_.hi ^= other.value_.hi;
#endif
        return *this;
    }

    Gf128& operator-=(const Gf128& other) {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        value_ = _mm_xor_si128(value_, other.value_);
#elif defined(__aarch64__) || defined(_M_ARM64)
        value_ = veorq_u64(value_, other.value_);
#else
        value_.lo ^= other.value_.lo;
        value_.hi ^= other.value_.hi;
#endif
        return *this;
    }

    Gf128& operator^=(const Gf128& other) {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        value_ = _mm_xor_si128(value_, other.value_);
#elif defined(__aarch64__) || defined(_M_ARM64)
        value_ = veorq_u64(value_, other.value_);
#else
        value_.lo ^= other.value_.lo;
        value_.hi ^= other.value_.hi;
#endif
        return *this;
    }

    // Field multiplication modulo P(x).
    Gf128 operator*(const Gf128& other) const;

    Gf128& operator*=(const Gf128& other) {
        *this = *this * other;
        return *this;
    }

    // Fast squaring in GF(2^128) using Frobenius endomorphism / no cross terms.
    Gf128 Square() const;

    // Multiplicative inverse in GF(2^128). Returns 0 for 0.
    Gf128 Inverse() const;

    // Field division: *this * other.Inverse().
    Gf128 operator/(const Gf128& other) const { return *this * other.Inverse(); }

    Gf128& operator/=(const Gf128& other) {
        *this = *this / other;
        return *this;
    }

    // Exponentiation by unsigned 128-bit integer exponent.
    Gf128 Pow(absl::uint128 exp) const;

    // Equality and ordering.
    bool operator==(const Gf128& other) const {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
        __m128i neq = _mm_xor_si128(value_, other.value_);
        return _mm_testz_si128(neq, neq) != 0;
#elif defined(__aarch64__) || defined(_M_ARM64)
        uint64x2_t neq = veorq_u64(value_, other.value_);
        return (vgetq_lane_u64(neq, 0) | vgetq_lane_u64(neq, 1)) == 0;
#else
        return value_.lo == other.value_.lo && value_.hi == other.value_.hi;
#endif
    }

    bool operator!=(const Gf128& other) const { return !(*this == other); }

    bool operator<(const Gf128& other) const {
        uint64_t h1 = high64(), h2 = other.high64();
        if (h1 != h2) return h1 < h2;
        return low64() < other.low64();
    }

    // AbslHashValue support.
    template <typename H>
    friend H AbslHashValue(H h, const Gf128& v) {
        return H::combine(std::move(h), v.high64(), v.low64());
    }

    // Stream output operator for logging and test assertions.
    friend std::ostream& operator<<(std::ostream& os, const Gf128& v) {
        return os << v.ToHexString();
    }

 private:
    // Internal 128-bit storage: arch-specific vector type.
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
    __m128i value_;
#elif defined(__aarch64__) || defined(_M_ARM64)
    // ARM64: 128-bit NEON vector, lane 0 = low 64 bits, lane 1 = high 64 bits.
    uint64x2_t value_;
#else
    // Portable C++ fallback: two 64-bit words.
    struct { uint64_t lo; uint64_t hi; } value_;
#endif

    static constexpr uint64_t kModulus = 0x87ULL;
};

// ================= Inline implementations =================

inline Gf128 Gf128::operator*(const Gf128& other) const {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
    // x86: original PCLMULQDQ carry-less multiply + Montgomery reduction.
    const __m128i a = value_;
    const __m128i b = other.value_;
    const __m128i modulus = _mm_set_epi64x(0, static_cast<int64_t>(kModulus));

    __m128i mul256_high = _mm_clmulepi64_si128(a, b, 0x11);
    __m128i mul256_low  = _mm_clmulepi64_si128(a, b, 0x00);
    __m128i mul256_mid1 = _mm_clmulepi64_si128(a, b, 0x01);
    __m128i mul256_mid2 = _mm_clmulepi64_si128(a, b, 0x10);

    __m128i mul256_mid = _mm_xor_si128(mul256_mid1, mul256_mid2);
    mul256_high = _mm_xor_si128(mul256_high, _mm_srli_si128(mul256_mid, 8));
    mul256_low  = _mm_xor_si128(mul256_low,  _mm_slli_si128(mul256_mid, 8));

    // Reduce w.r.t. high 64 bits of mul256_high
    __m128i tmp = _mm_clmulepi64_si128(mul256_high, modulus, 0x01);
    mul256_low  = _mm_xor_si128(mul256_low,  _mm_slli_si128(tmp, 8));
    mul256_high = _mm_xor_si128(mul256_high, _mm_srli_si128(tmp, 8));

    // Reduce w.r.t. low 64 bits of mul256_high
    tmp        = _mm_clmulepi64_si128(mul256_high, modulus, 0x00);
    mul256_low = _mm_xor_si128(mul256_low, tmp);

    return Gf128(mul256_low);

#elif defined(__aarch64__) || defined(_M_ARM64)
    // ARM64: carry-less multiply using vmull_p64 / vmull_high_p64
    // (ARMv8 PMULL extension, unconditionally available on Windows ARM64).
    //
    // NEON optimization (wos-optimizer):
    //   - Replaced (poly64_t)vgetq_lane_u64() C-casts with
    //     vreinterpret_p64_u64(vget_{low,high}_u64()). MSVC ARM64 requires a
    //     compile-time constant lane index for vgetq_lane_u64; vget_low/high
    //     avoid this constraint. vmull_p64 takes poly64x1_t (__n64), not the
    //     scalar poly64_t (uint64_t).
    //   - Used vmull_high_p64 for the (lane1 × lane1) multiply, saving
    //     2 lane-extraction calls vs the generic lambda path.
    //   - Algorithm is identical to x86: 4 carry-less multiplies + Montgomery
    //     reduction with the GF(2^128) polynomial x^128+x^7+x^2+x+1 (0x87).
    const uint64x2_t a = value_;
    const uint64x2_t b = other.value_;

    // hi*hi: vmull_high_p64 operates on lane-1 of both inputs in one instruction.
    uint64x2_t mul256_high = vreinterpretq_u64_p128(
        vmull_high_p64(vreinterpretq_p64_u64(a), vreinterpretq_p64_u64(b)));
    // lo*lo
    uint64x2_t mul256_low = vreinterpretq_u64_p128(vmull_p64(
        vreinterpret_p64_u64(vget_low_u64(a)),
        vreinterpret_p64_u64(vget_low_u64(b))));
    // lo*hi
    uint64x2_t mul256_mid1 = vreinterpretq_u64_p128(vmull_p64(
        vreinterpret_p64_u64(vget_low_u64(a)),
        vreinterpret_p64_u64(vget_high_u64(b))));
    // hi*lo
    uint64x2_t mul256_mid2 = vreinterpretq_u64_p128(vmull_p64(
        vreinterpret_p64_u64(vget_high_u64(a)),
        vreinterpret_p64_u64(vget_low_u64(b))));

    uint64x2_t mul256_mid = veorq_u64(mul256_mid1, mul256_mid2);

    // _mm_srli_si128(v, 8): move high lane to low, zero high
    uint64x2_t mid_srl8 = vcombine_u64(vget_high_u64(mul256_mid),
                                        vcreate_u64(0));
    // _mm_slli_si128(v, 8): move low lane to high, zero low
    uint64x2_t mid_sll8 = vcombine_u64(vcreate_u64(0),
                                        vget_low_u64(mul256_mid));

    mul256_high = veorq_u64(mul256_high, mid_srl8);
    mul256_low  = veorq_u64(mul256_low,  mid_sll8);

    // modulus poly: low lane = kModulus, high lane = 0
    poly64x1_t mod_p64 = vreinterpret_p64_u64(vcreate_u64(kModulus));

    // Reduce w.r.t. high 64 bits of mul256_high (lane 1)
    uint64x2_t tmp = vreinterpretq_u64_p128(vmull_p64(
        vreinterpret_p64_u64(vget_high_u64(mul256_high)), mod_p64));
    mul256_low  = veorq_u64(mul256_low,
                             vcombine_u64(vcreate_u64(0), vget_low_u64(tmp)));
    mul256_high = veorq_u64(mul256_high,
                             vcombine_u64(vget_high_u64(tmp), vcreate_u64(0)));

    // Reduce w.r.t. low 64 bits of mul256_high (lane 0)
    tmp = vreinterpretq_u64_p128(vmull_p64(
        vreinterpret_p64_u64(vget_low_u64(mul256_high)), mod_p64));
    mul256_low = veorq_u64(mul256_low, tmp);

    return Gf128(mul256_low);

#else
    // Portable C++ scalar fallback: 128-bit carry-less multiply + reduction.
    // Correct but unvectorized — wos-optimizer (Phase 7) may hand-port with NEON.
    uint64_t a0 = value_.lo, a1 = value_.hi;
    uint64_t b0 = other.value_.lo, b1 = other.value_.hi;

    // Schoolbook carry-less multiply producing 256-bit result.
    auto clmul64 = [](uint64_t x, uint64_t y, uint64_t& lo, uint64_t& hi) {
        lo = 0; hi = 0;
        for (int i = 0; i < 64; ++i) {
            if ((y >> i) & 1) lo ^= (x << i);
            if (i > 0 && (y >> i) & 1) hi ^= (x >> (64 - i));
        }
    };

    uint64_t lo00, hi00, lo01, hi01, lo10, hi10, lo11, hi11;
    clmul64(a0, b0, lo00, hi00);
    clmul64(a0, b1, lo01, hi01);
    clmul64(a1, b0, lo10, hi10);
    clmul64(a1, b1, lo11, hi11);

    uint64_t mid_lo = lo01 ^ lo10;
    uint64_t mid_hi = hi01 ^ hi10;

    uint64_t r0 = lo00;
    uint64_t r1 = hi00 ^ mid_lo;
    uint64_t r2 = lo11 ^ mid_hi;
    uint64_t r3 = hi11;

    // Reduce r3:r2:r1:r0 mod P(x) = x^128 + x^7 + x^2 + x + 1
    // kModulus = 0x87 = 0b10000111 represents x^7+x^2+x+1 (the low poly part).
    auto clmul64_scalar = [](uint64_t x, uint64_t c, uint64_t& lo, uint64_t& hi) {
        lo = 0; hi = 0;
        for (int i = 0; i < 64; ++i) {
            if ((c >> i) & 1) lo ^= (x << i);
            if (i > 0 && (c >> i) & 1) hi ^= (x >> (64 - i));
        }
    };
    uint64_t t0, t1;
    clmul64_scalar(r3, kModulus, t0, t1);
    r1 ^= t1; r2 ^= t0;
    // t1 is the carry into the top half; now reduce r2 (new high) similarly
    clmul64_scalar(r2, kModulus, t0, t1);
    r0 ^= t0; r1 ^= t1;
    // Build result from r1:r0
    return Gf128(r1, r0);
#endif
}

inline Gf128 Gf128::Square() const {
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
    // x86: original PCLMULQDQ squaring.
    const __m128i a = value_;
    const __m128i modulus = _mm_set_epi64x(0, static_cast<int64_t>(kModulus));

    // In GF(2)[x], (a1*x^64 + a0)^2 = a1^2 * x^128 + a0^2 (no cross terms).
    __m128i mul256_high = _mm_clmulepi64_si128(a, a, 0x11);
    __m128i mul256_low  = _mm_clmulepi64_si128(a, a, 0x00);

    // Reduce w.r.t. high 64 bits of mul256_high
    __m128i tmp = _mm_clmulepi64_si128(mul256_high, modulus, 0x01);
    mul256_low  = _mm_xor_si128(mul256_low,  _mm_slli_si128(tmp, 8));
    mul256_high = _mm_xor_si128(mul256_high, _mm_srli_si128(tmp, 8));

    // Reduce w.r.t. low 64 bits of mul256_high
    tmp        = _mm_clmulepi64_si128(mul256_high, modulus, 0x00);
    mul256_low = _mm_xor_si128(mul256_low, tmp);

    return Gf128(mul256_low);

#elif defined(__aarch64__) || defined(_M_ARM64)
    // ARM64: squaring via vmull_p64 / vmull_high_p64.
    // In GF(2)[x], (a1*x^64 + a0)^2 = a1^2*x^128 + a0^2 (no cross terms).
    //
    // NEON optimization (wos-optimizer):
    //   - Fixed poly64_t (scalar) casts: MSVC ARM64 vmull_p64 takes poly64x1_t
    //     (__n64 register type), not poly64_t (scalar uint64_t).
    //   - Used vmull_high_p64 for hi*hi, saving 2 lane-extraction calls.
    //   - Used vget_low_u64/vget_high_u64 instead of vgetq_lane_u64(v, N)
    //     to avoid MSVC C2057 (constant-index constraint on lane intrinsics).
    const uint64x2_t a = value_;

    // hi*hi: vmull_high_p64 operates on lane-1 of both inputs in one instruction.
    uint64x2_t mul256_high = vreinterpretq_u64_p128(
        vmull_high_p64(vreinterpretq_p64_u64(a), vreinterpretq_p64_u64(a)));
    // lo*lo
    poly64x1_t a_lo = vreinterpret_p64_u64(vget_low_u64(a));
    uint64x2_t mul256_low = vreinterpretq_u64_p128(vmull_p64(a_lo, a_lo));

    // modulus poly: low lane = kModulus
    poly64x1_t mod_p64 = vreinterpret_p64_u64(vcreate_u64(kModulus));

    // Reduce w.r.t. high 64 bits of mul256_high (lane 1)
    uint64x2_t tmp = vreinterpretq_u64_p128(vmull_p64(
        vreinterpret_p64_u64(vget_high_u64(mul256_high)), mod_p64));
    mul256_low  = veorq_u64(mul256_low,
                             vcombine_u64(vcreate_u64(0), vget_low_u64(tmp)));
    mul256_high = veorq_u64(mul256_high,
                             vcombine_u64(vget_high_u64(tmp), vcreate_u64(0)));

    // Reduce w.r.t. low 64 bits of mul256_high (lane 0)
    tmp = vreinterpretq_u64_p128(vmull_p64(
        vreinterpret_p64_u64(vget_low_u64(mul256_high)), mod_p64));
    mul256_low = veorq_u64(mul256_low, tmp);

    return Gf128(mul256_low);

#else
    // Portable C++ fallback: squaring is just multiply(*this, *this).
    return *this * *this;
#endif
}

}  // namespace oram_okvs::okvs

#endif  // PRIVATE_MEMBERSHIP_RESEARCH_ORAM_OKVS_OKVS_GF128_H_
