// The morphing filter's maths, shared by the sound (engine.h) and the screen (screen.h), which draws the response
// from the same numbers the sound uses: a cube's corners blended at a point (design), each band a trapezoidal
// state-variable filter (Simper's form, steady under fast modulation), and the response of the whole filter at any
// frequency (responseDb), exact for that filter.
#pragma once

#include "cubes.h"
#include "params.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

// The SP-16's ARMv7: GCC keeps a float vector's arithmetic out of NEON registers there unless it is told the maths may
// be unsafe (NEON on ARMv7 always rounds to nearest and flushes denormals to zero, whatever the FPSCR says), so the
// vector types here and in engine.h come out as scalar code a lane at a time. Where that costs, the same sums are
// also written for NEON by hand, for a caller whose thread is known to round as NEON does. Not for a processor with a
// fused multiply-add (VFPv4): there the scalar code may fuse a product into a sum, and NEON's VMLA, which rounds the
// product first, would no longer be it.
#if defined(__arm__) && defined(__ARM_NEON) && ! defined(__aarch64__) && ! defined(__ARM_FEATURE_FMA)
#include <arm_neon.h>
#define CORTEX_NEON32 1
#else
#define CORTEX_NEON32 0
#endif

// A branch seldom taken (a filter changing, a load, a broken number): told to the compiler, which then lays that
// branch's code away from the code every control step and callback runs, so that code sits together in the
// instruction cache instead of spread through a function several times the cache's reach. It changes no number.
#define CORTEX_SELDOM(condition) (__builtin_expect (!! (condition), 0))

namespace cortex
{
constexpr float pi = 3.14159265358979f;
constexpr float dbToLog2 = 0.166096404744f; // 10^(dB/20) = 2^(dB * this)

// A point in the cube: Morph, Freq, Transform, each 0..1.
struct Position
{
    float x = 0.0f, y = 0.0f, z = 0.0f;
    bool operator== (const Position& o) const { return x == o.x && y == o.y && z == o.z; }
    bool operator!= (const Position& o) const { return ! (*this == o); }
};

// A cube as the filter reads it: each band's settings at the eight corners, on the scales they blend on.
enum Field { logHz, logQ, dryMix, lpMix, bpMix, hpMix, bellDb, blendFieldCount };
struct CubeTable
{
    // A band's setting at the eight corners is 32 bytes, laid on 32-byte boundaries: one line of the SP-16's data
    // cache for each setting a design blends, where a table laid a few bytes off put each across two.
    alignas (32) float band[maxBands][blendFieldCount][8] {};
    float gainDb[8] {}, dry[8] {};
    int bands = 0; // bands some corner uses; the rest pass everything everywhere and are skipped
    bool sameQ[maxBands] {}, sameMix[maxBands] {}; // all eight corners match the preceding band
    bool bell[maxBands] {}; // some corner has a bell on the band
    bool tailLowpass = false; // last band is a pure low pass at every corner (distortion saturates before it)
    bool fixedQ = false; // Emphasis leaves the bands' Qs as they are (cubes.h)
};
static_assert (alignof (CubeTable) == 32 && sizeof (CubeTable) % 32 == 0 && sizeof (float[8]) == 32, "a corner set a cache line");

inline bool atRest (const Band& b) { return b.dry == 1.0f && b.lp == 0.0f && b.bp == 0.0f && b.hp == 0.0f && b.bellDb == 0.0f; }
inline bool isPureLowpass (const Band& b) { return b.dry == 0.0f && b.lp > 0.0f && b.bp == 0.0f && b.hp == 0.0f && b.bellDb == 0.0f; }

// Built once, on first use (the plug-in asks at init, on the main thread).
inline const CubeTable* cubeTables()
{
    static const CubeTable* const tables = [] {
        static CubeTable t[cubeCount];
        for (int c = 0; c < cubeCount; ++c)
        {
            const CubeSpec& spec = cubeSpecs[c];
            for (int corner = 0; corner < 8; ++corner)
            {
                const Frame& f = spec.corner[corner];
                for (int b = 0; b < maxBands; ++b)
                {
                    const Band& band = f.band[b];
                    t[c].band[b][logHz][corner] = std::log2 (band.hz);
                    t[c].band[b][logQ][corner] = std::log2 (band.q);
                    t[c].band[b][dryMix][corner] = band.dry;
                    t[c].band[b][lpMix][corner] = band.lp;
                    t[c].band[b][bpMix][corner] = band.bp;
                    t[c].band[b][hpMix][corner] = band.hp;
                    t[c].band[b][bellDb][corner] = band.bellDb;
                    if (! atRest (band))
                        t[c].bands = std::max (t[c].bands, b + 1);
                    t[c].bell[b] |= band.bellDb != 0.0f;
                }
                t[c].gainDb[corner] = f.gainDb;
                t[c].dry[corner] = f.dry;
            }
            t[c].fixedQ = spec.fixedQ;
            for (int b = 1; b < t[c].bands; ++b)
            {
                const auto& prev = t[c].band[b - 1];
                const auto& curr = t[c].band[b];
                t[c].sameQ[b] = std::memcmp (prev[logQ], curr[logQ], sizeof (curr[logQ])) == 0;
                t[c].sameMix[b] = true;
                for (int field : { dryMix, lpMix, bpMix, hpMix })
                    t[c].sameMix[b] &= std::memcmp (prev[field], curr[field], sizeof (curr[field])) == 0;
            }
            if (t[c].bands > 1)
            {
                bool allLp = true;
                for (int corner = 0; corner < 8; ++corner)
                    allLp &= isPureLowpass (spec.corner[corner].band[t[c].bands - 1]);
                t[c].tailLowpass = allLp;
            }
        }
        return t;
    }();
    return tables;
}
inline const CubeTable& cubeTable (int index) { return cubeTables()[std::clamp (index, 0, cubeCount - 1)]; }

// The whole number nearest `x` (|x| under 2^31), as the thread's rounding mode has it: nearbyint's value. On the
// SP-16's ARMv7 nearbyint is a call into the C library, which saves and restores the floating-point environment
// around a few lines of arithmetic; VCVTR is the one instruction that rounds by the mode. It gives 0 where nearbyint
// gives -0 (for x in -0.5..-0), which fastExp2 cannot tell apart: x - 0 and x - -0 are the same number there, 1 for
// an x of -0 either way once the series adds 1, and both are the whole number 0.
struct Nearest
{
    int32_t whole;
    float value;
};
inline Nearest nearest (float x)
{
#if defined(__arm__) && defined(__VFP_FP__) && ! defined(__SOFTFP__)
    float bits, value;
    __asm__ ("vcvtr.s32.f32 %0, %2\n\tvcvt.f32.s32 %1, %0" : "=&t" (bits), "=t" (value) : "t" (x));
    Nearest n;
    std::memcpy (&n.whole, &bits, sizeof (n.whole));
    n.value = value;
    return n;
#else
    const float value = std::nearbyint (x);
    return { (int32_t) value, value };
#endif
}

// 2^x for an x already within -126..126, to about 1e-7: 2^round(x) from the float's exponent bits, 2^f for
// |f| <= 1/2 from its series.
inline float fastExp2Within (float x)
{
    const Nearest n = nearest (x);
    const float f = (x - n.value) * 0.6931471805599453f; // e^f now
    const float p = 1.0f + f * (1.0f + f * (0.5f + f * (1.0f / 6.0f + f * (1.0f / 24.0f + f * (1.0f / 120.0f + f * (1.0f / 720.0f + f * (1.0f / 5040.0f)))))));
    union { uint32_t bits; float value; } scale { (uint32_t) (n.whole + 127) << 23 };
    return p * scale.value;
}
// 2^x for any x, held to -126..126.
inline float fastExp2 (float x) { return fastExp2Within (std::clamp (x, -126.0f, 126.0f)); }

// tan(w) for 0 <= w <= 1.42 (a band's pi f / rate, f up to 0.45 of the rate), to about 1e-6 (the cosine near the top
// is small, 0.16, so its rounding weighs most there): sin over cos, each from its series.
inline float fastTan (float w)
{
    const float w2 = w * w;
    const float s = w * (1.0f + w2 * (-1.0f / 6.0f + w2 * (1.0f / 120.0f + w2 * (-1.0f / 5040.0f + w2 * (1.0f / 362880.0f + w2 * (-1.0f / 39916800.0f + w2 * (1.0f / 6227020800.0f)))))));
    const float c = 1.0f + w2 * (-0.5f + w2 * (1.0f / 24.0f + w2 * (-1.0f / 720.0f + w2 * (1.0f / 40320.0f + w2 * (-1.0f / 3628800.0f + w2 * (1.0f / 479001600.0f + w2 * (-1.0f / 87178291200.0f)))))));
    return s / c;
}

// How much of each corner a point takes (they sum to 1).
inline void cornerWeights (const Position& p, float w[8])
{
    const float x1 = p.x, x0 = 1.0f - p.x, y1 = p.y, y0 = 1.0f - p.y, z1 = p.z, z0 = 1.0f - p.z;
    w[0] = x0 * y0 * z0, w[1] = x1 * y0 * z0, w[2] = x0 * y1 * z0, w[3] = x1 * y1 * z0;
    w[4] = x0 * y0 * z1, w[5] = x1 * y0 * z1, w[6] = x0 * y1 * z1, w[7] = x1 * y1 * z1;
}

// One band as the sound runs it: y = m0 x + m1 BP + m2 LP of a state-variable filter with a1..a3 from its frequency
// and Q (BP here unnormalized: its peak is Q).
struct BandCoefs
{
    float a1, a2, a3, m0, m1, m2;
};
struct BandState
{
    float ic1 = 0.0f, ic2 = 0.0f;
};

// The filter at a point: its bands, then wet * (the bands' output) + dryGain * (their input). g and k (the
// frequency's prewarped tangent and 1 / Q) are kept for the response; gain and parallel are split out so in-filter
// distortion can stage the cube's gain before the bands instead of crushing saturated output under it.
struct Design
{
    int bands = 0;
    BandCoefs band[maxBands] {};
    float g[maxBands] {}, k[maxBands] {};
    float wet = 1.0f, dryGain = 0.0f, gain = 1.0f, parallel = 0.0f;
    bool tailLowpass = false;
    // Where designAs puts a band (the sound has a place of its own for one: Engine::designAt).
    void setBand (int b, float a1, float a2, float a3, float m0, float m1, float m2, float gOf, float kOf)
    {
        band[b] = { a1, a2, a3, m0, m1, m2 };
        g[b] = gOf, k[b] = kOf;
    }
};

// The corners' weights, four to a vector (a NEON register on the MPC), and a value blended by them: eight corners in
// two multiplies and a sum.
typedef float Quad __attribute__ ((vector_size (16)));
struct Weights
{
    Quad low, high; // corners 0-3, 4-7
};
inline Weights weightsOf (const Position& p)
{
    float w[8];
    cornerWeights (p, w);
    Weights out;
    std::memcpy (&out.low, w, sizeof (Quad));
    std::memcpy (&out.high, w + 4, sizeof (Quad));
    return out;
}
inline float blend (const float* v, const Weights& w)
{
    Quad low, high;
    std::memcpy (&low, v, sizeof (Quad));
    std::memcpy (&high, v + 4, sizeof (Quad));
    const Quad s = low * w.low + high * w.high;
    return (s[0] + s[1]) + (s[2] + s[3]);
}
// The same, in NEON where `neon` says the thread rounds as NEON does: the two products and their sum four lanes at
// once, then the lanes added in blend's order.
template <bool neon>
__attribute__ ((always_inline)) inline float blendAs (const float* v, const Weights& w)
{
#if CORTEX_NEON32
    if constexpr (neon)
    {
        const float32x4_t s = vaddq_f32 (vmulq_f32 (vld1q_f32 (v), (float32x4_t) w.low), vmulq_f32 (vld1q_f32 (v + 4), (float32x4_t) w.high));
        const float32x2_t halves = vpadd_f32 (vget_low_f32 (s), vget_high_f32 (s)); // s0 + s1, s2 + s3
        return vget_lane_f32 (vpadd_f32 (halves, halves), 0);
    }
#endif
    return blend (v, w);
}

// A sample rate's two constants for design(): pi over the rate, and log2 of 0.45 of the rate.
struct RateConstants
{
    float rate = 0.0f, piOverRate = 0.0f, highest = 0.0f;
};
inline RateConstants rateConstantsOf (float rate) { return { rate, pi / rate, std::log2 (0.45f * rate) }; }

// The filter at `p` in cube `c`, Emphasis `emphasis` (-1..1), for the sample rate `of` holds the constants of, into
// `d`: a Design, or anything else that takes its bands through setBand and has its other members.
template <bool neon, class Into = Design>
inline void designAs (const CubeTable& c, const Position& p, float emphasis, const RateConstants& of, Into& d)
{
    const Weights w = weightsOf (p);
    // Emphasis as octaves of Q; none for a cube whose Qs are fixed (every other cube's as it always was).
    const float qShift = c.fixedQ ? 0.0f : emphasis * (emphasis < 0.0f ? emphasisWideOctaves : emphasisOctaves), piOverRate = of.piOverRate;
    const float lowest = 3.321928f, highest = of.highest; // log2 of 10 Hz and of 0.45 of the rate
    constexpr float leastLogQ = -3.321928f, mostLogQ = 6.321928f;     // log2 of minQ and maxQ
    static_assert (minQ == 0.1f && maxQ == 80.0f, "the log2 above are these");
    // Emphasis below 0 widens the bands; a wider boost would add as much more energy as it is wider (its energy goes
    // as its gain squared times its width), so a boost comes down by as many dB as that, to no less than half.
    const float widen = qShift < 0.0f ? 3.0103f * qShift : 0.0f;
    float emphTrimDb = 0.0f;
    // Adjacent resonators often share their Q or routing at every corner. Their
    // blend at this position is identical, including its floating-point rounding.
    float baseLogQ = 0.0f, effLogQ = 0.0f, k = 0.0f;
    float dry = 0.0f, lp = 0.0f, bpMixAt = 0.0f, hp = 0.0f;
    d.bands = c.bands;
    d.tailLowpass = c.tailLowpass;
    // A band's frequency and 1 / Q are powers of 2 whose exponents are already held where fastExp2 would hold
    // them: the frequency's to `highest` or 126, whichever is less (the two clamps, one inside the other, as one),
    // Q's to the constants above. So they skip fastExp2's own clamp, which would hand them back.
    const float highestPower = std::min (highest, 126.0f);
    static_assert (-leastLogQ <= 126.0f && mostLogQ <= 126.0f && 3.321928f >= -126.0f, "exponents fastExp2 would leave alone");
    for (int b = 0; b < c.bands; ++b)
    {
        const auto& f = c.band[b];
        const float logAt = blendAs<neon> (f[logHz], w);
        const float hz = fastExp2Within (std::clamp (logAt, lowest, highestPower));
        if (! c.sameQ[b])
        {
            baseLogQ = blendAs<neon> (f[logQ], w);
            effLogQ = std::clamp (baseLogQ + qShift, leastLogQ, mostLogQ);
            k = fastExp2Within (-effLogQ); // 1 / Q
        }
        const float g = fastTan (hz * piOverRate);
        const float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
        float bell = 0.0f;
        if (c.bell[b])
        {
            float db = blendAs<neon> (f[bellDb], w);
            if (db > 0.0f && widen < 0.0f)
                db = std::max (0.5f * db, db + widen);
            // A band pushed past the top of the audio band (0.45 of the rate) stays there, so its bell fades flat over
            // the next half octave rather than piling up on the others there.
            if (logAt > highest)
                db *= std::max (0.0f, 1.0f - 2.0f * (logAt - highest));
            bell = fastExp2 (db * dbToLog2) - 1.0f;
        }
        if (! c.sameMix[b])
        {
            dry = blendAs<neon> (f[dryMix], w), lp = blendAs<neon> (f[lpMix], w);
            bpMixAt = blendAs<neon> (f[bpMix], w), hp = blendAs<neon> (f[hpMix], w);
        }
        const float bp = bpMixAt + bell;
        // Emphasis above 0 sharpens resonant LP/HP peaks (unlike bells and BP, which scale by k = 1 / Q). Compensate
        // by half the extra resonant peak growth above Q = 4 (log2 Q > 2), capped at 12 dB, so gentle utility HP/LP
        // edges on Vowels/Resonators keep their level while resonant LP/HP cubes don't blast +35 dB into the limiter.
        if (qShift > 0.0f)
        {
            const float lphp = std::min (std::fabs (lp) + std::fabs (hp), 1.0f);
            if (lphp > 0.0f)
            {
                const float growth = std::max (0.0f, effLogQ - 2.0f) - std::max (0.0f, baseLogQ - 2.0f);
                if (growth > 0.0f)
                    emphTrimDb += 3.0103f * growth * lphp;
            }
        }
        d.setBand (b, a1, a2, a3, dry + hp, k * (bp - hp), lp - hp, g, k);
    }
    const float gain = fastExp2 ((blendAs<neon> (c.gainDb, w) - std::min (emphTrimDb, 12.0f)) * dbToLog2), parallel = blendAs<neon> (c.dry, w);
    d.gain = gain;
    d.parallel = parallel;
    d.wet = gain * (1.0f - parallel);
    d.dryGain = gain * parallel;
}

// The filter at `p` in cube `c`, Emphasis `emphasis` (-1..1), at sample rate `rate`: the rate's constants are kept
// from the last design at this rate on this thread (the screen designs on its own thread; the sound keeps its own in
// its engine; worked out again only when the rate changes, and the same values either way).
inline void design (const CubeTable& c, const Position& p, float emphasis, float rate, Design& d)
{
    thread_local RateConstants cached {};
    if (rate != cached.rate)
        cached = rateConstantsOf (rate);
    designAs<false> (c, p, emphasis, cached, d);
}

// One sample through one band, on a lane of any width (a float here, engine.h's stereo pair in the sound):
// the one place the recurrence is written, so what the tests measure and what is heard cannot drift apart.
template <typename Coefs, typename State, typename Lane>
__attribute__ ((always_inline)) inline Lane runBandStep (const Coefs& c, State& s, Lane x)
{
    const Lane v3 = x - s.ic2;
    const Lane v1 = c.a1 * s.ic1 + c.a2 * v3;
    const Lane v2 = s.ic2 + c.a2 * s.ic1 + c.a3 * v3;
    s.ic1 = 2.0f * v1 - s.ic1;
    s.ic2 = 2.0f * v2 - s.ic2;
    return c.m0 * x + c.m1 * v1 + c.m2 * v2;
}
__attribute__ ((always_inline)) inline float runBand (const BandCoefs& c, BandState& s, float x) { return runBandStep (c, s, x); }

// The filter's gain at a frequency whose tan(pi f / rate) is `t`, as a power ratio (|H|^2). Each band is the analog
// prototype at s = j t / g, which is what the trapezoidal filter is.
inline double responsePowerAt (const Design& d, double t)
{
    double re = 1.0, im = 0.0;
    for (int b = 0; b < d.bands; ++b)
    {
        const BandCoefs& c = d.band[b];
        const double w = t / d.g[b], dr = 1.0 - w * w, di = d.k[b] * w;
        const double nr = c.m0 * dr + c.m2, ni = c.m0 * di + c.m1 * w;
        const double den = dr * dr + di * di;
        const double hr = (nr * dr + ni * di) / den, hi = (ni * dr - nr * di) / den;
        const double r2 = re * hr - im * hi, i2 = re * hi + im * hr;
        re = r2, im = i2;
    }
    re = d.wet * re + d.dryGain, im = d.wet * im;
    return re * re + im * im;
}
// The same in dB (down to -200).
inline float responseDbAt (const Design& d, double t) { return (float) (10.0 * std::log10 (responsePowerAt (d, t) + 1e-20)); }

// How long the longest ring lasts: Bell Tower's hum at 27.5 Hz and Q 80 (full Emphasis), measured in
// tests/engine.cpp by ringing it up and timing its fall to -100 dBFS. Reported to hosts as the tail.
constexpr float tailSeconds = 11.0f;

// The same at `hz`.
inline double tanOf (float hz, float rate) { return std::tan ((double) pi * std::min ((double) hz, 0.4999 * rate) / rate); }
inline float responseDb (const Design& d, float hz, float rate) { return responseDbAt (d, tanOf (hz, rate)); }
} // namespace cortex
