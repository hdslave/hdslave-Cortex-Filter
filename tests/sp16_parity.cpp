// The SP-16's NEON paths against the scalar ones they stand for, bit for bit, on the processor they are for (run under
// qemu-arm by `make sp16-test`): the filter's design with its corners blended in NEON against the design as every
// other processor makes it, over every cube; and an engine taking its NEON step against one taking its scalar step,
// given the same settings, changes and input. The thread is put in the mode in which the plug-in takes the NEON paths (rounding to nearest, denormals
// flushed to zero: tests/fpmode.h), which the scalar code is run in too. Built as the unit's object is.
#include "../src/engine.h"
#include "fpmode.h"
#include "signal.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

using namespace cortex;

#if CORTEX_NEON32
namespace
{
int failures = 0;
long checks = 0;

bool sameBits (float a, float b) { return std::memcmp (&a, &b, sizeof a) == 0; }

// How one design differs from another (0: not at all): which number first.
int differs (const Design& a, const Design& b)
{
    if (a.bands != b.bands || a.tailLowpass != b.tailLowpass)
        return 1;
    for (int band = 0; band < a.bands; ++band)
    {
        if (std::memcmp (&a.band[band], &b.band[band], sizeof (BandCoefs)) != 0)
            return 10 + band;
        if (! sameBits (a.g[band], b.g[band]) || ! sameBits (a.k[band], b.k[band]))
            return 20 + band;
    }
    return sameBits (a.wet, b.wet) && sameBits (a.dryGain, b.dryGain) && sameBits (a.gain, b.gain) && sameBits (a.parallel, b.parallel) ? 0 : 2;
}

void testDesign()
{
    std::mt19937 random (7);
    std::uniform_real_distribution<float> unit (0.0f, 1.0f);
    const float emphases[] = { -1.0f, -0.4f, 0.0f, 0.25f, 1.0f };
    const float rates[] = { 44100.0f, 48000.0f, 96000.0f, 22050.0f };
    long designs = 0, differing = 0;
    for (int cube = 0; cube < cubeCount; ++cube)
        for (float rate : rates)
        {
            const RateConstants of = rateConstantsOf (rate);
            for (float emphasis : emphases)
                for (int n = 0; n < 400; ++n)
                {
                    // The corners, edges and faces first, then anywhere.
                    Position p;
                    if (n < 125)
                        p = { (float) (n % 5) / 4.0f, (float) (n / 5 % 5) / 4.0f, (float) (n / 25) / 4.0f };
                    else
                        p = { unit (random), unit (random), unit (random) };
                    Design narrow, neon;
                    designAs<false> (cubeTable (cube), p, emphasis, of, narrow);
                    designAs<true> (cubeTable (cube), p, emphasis, of, neon);
                    ++designs;
                    if (const int where = differs (narrow, neon))
                        if (++differing <= 5)
                            std::printf ("FAIL design: cube %d at %g %g %g, Emphasis %g, %g Hz: differs at %d\n", cube, p.x, p.y, p.z, emphasis, rate, where);
                }
        }
    checks += designs;
    failures += differing != 0;
    std::printf ("design: %ld designs, %ld differ\n", designs, differing);
}

// Two engines side by side, one told its thread rounds as NEON does, given random settings, changes as they play and
// blocks of every length: every output sample must match. Some runs play the loop 1e30 times quieter or stop it after
// half a second (the filters then work among numbers too small for a float, which both paths must flush to zero
// alike), some write the output over the input, some have one side out.
void testEngine()
{
    const Stereo music = loop (44100.0, 3.0);
    const size_t frames = music.l.size();
    long scenarios = 0, differing = 0;
    for (uint32_t seed = 1; seed <= 120; ++seed) // the second sixty among the factory's filters from F33 (the later cubes)
    {
        std::mt19937 random (seed);
        std::uniform_real_distribution<float> unit (0.0f, 1.0f);
        Engine narrow, neon;
        narrow.prepare (44100.0, 4096), neon.prepare (44100.0, 4096);
        neon.roundsAsNeon (true);
        struct Range { uint32_t id; float lo, hi; bool whole; };
        using namespace ParamId;
        const Range ranges[] = { { morph, 0, 1, false }, { freq, 0, 1, false }, { transform, 0, 1, false }, { emphasis, -1, 1, false }, { glide, 0, 1, false },
                                 { drive, 0, 24, false }, { mix, 0, 1, false }, { output, -24, 12, false }, { spread, 0, 1, false }, { lfoSync, 0, 13, true },
                                 { lfoRate, 0, 1, false }, { lfoShape, 0, 6, true }, { lfoPhase, 0, 1, false }, { lfoMorph, -1, 1, false }, { lfoFreq, -1, 1, false },
                                 { lfoTransform, -1, 1, false }, { envGain, 0, 24, false }, { envAttack, 0, 1, false }, { envRelease, 0, 1, false },
                                 { envMorph, -1, 1, false }, { envFreq, -1, 1, false }, { envTransform, -1, 1, false },
                                 { filter, seed > 60 ? 33.0f : 1.0f, seed > 60 ? (float) factoryFilterCount : 32.0f, true },
                                 { sequence, 0, 8, true }, { incClock, 0, 12, true } };
        const auto any = [&] (const Range& r) {
            const float v = r.lo + (r.hi - r.lo) * unit (random);
            return r.whole ? std::round (v) : v;
        };
        const auto both = [&] (uint32_t id, float v) { narrow.set (id, v), neon.set (id, v); };
        for (const Range& r : ranges)
            if (unit (random) < 0.7f)
                both (r.id, any (r));
        if (seed % 3 == 0) // the filter's own distortion, as the edit filter's fields would set it
        {
            const int slot = seed > 60 ? 33 + (int) (random() % (uint32_t) (factoryFilterCount - 32)) : 1 + (int) (random() % 32);
            for (Engine* e : { &narrow, &neon })
            {
                e->bank().setField (slot, fieldDistLeft, 12.0f), e->bank().setField (slot, fieldDistRight, -6.0f);
                e->bank().setField (slot, fieldTransformDist, seed % 2 == 0 ? 1.0f : 0.0f);
            }
            both (filter, (float) slot);
        }
        // The input: the loop, or it 1e30 times quieter, or it for half a second and then nothing.
        std::vector<float> in[2] = { music.l, music.r };
        if (seed % 6 == 1)
            for (auto& side : in)
                for (float& x : side)
                    x *= 1e-30f;
        if (seed % 6 == 2)
            for (auto& side : in)
                std::fill (side.begin() + 22050, side.end(), 0.0f);
        const bool inPlace = seed % 5 == 3, oneSide = seed % 7 == 5;
        std::vector<float> a[2], b[2];
        for (auto* v : { &a[0], &a[1], &b[0], &b[1] })
            v->assign (frames, 0.0f);
        if (inPlace)
            a[0] = b[0] = in[0], a[1] = b[1] = in[1];
        size_t at = 0;
        while (at < frames)
        {
            const uint32_t n = (uint32_t) std::min<size_t> (frames - at, seed % 4 == 0 ? 64 : 1 + random() % 200);
            if (unit (random) < 0.15f)
            {
                const Range& r = ranges[random() % (sizeof ranges / sizeof ranges[0])];
                both (r.id, any (r));
            }
            const double beats = (double) at * 2.0 / 44100.0;
            narrow.transport (true, true, beats, 120.0), neon.transport (true, true, beats, 120.0);
            narrow.render ((inPlace ? a[0] : in[0]).data() + at, (inPlace ? a[1] : in[1]).data() + at, a[0].data() + at, oneSide ? nullptr : a[1].data() + at, n);
            neon.render ((inPlace ? b[0] : in[0]).data() + at, (inPlace ? b[1] : in[1]).data() + at, b[0].data() + at, oneSide ? nullptr : b[1].data() + at, n);
            at += n;
        }
        ++scenarios;
        size_t first = frames;
        for (size_t i = 0; i < frames && first == frames; ++i)
            if (! sameBits (a[0][i], b[0][i]) || ! sameBits (a[1][i], b[1][i]))
                first = i;
        if (first != frames)
        {
            ++differing;
            std::printf ("FAIL engine: seed %u differs from frame %zu (%g %g, not %g %g)\n", seed, first, b[0][first], b[1][first], a[0][first], a[1][first]);
        }
        // What the screen is fed must match too: the points, the envelope and the distortion's meter.
        float bentA[2], bentB[2];
        narrow.takeBend (bentA), neon.takeBend (bentB);
        if (! sameBits (bentA[0], bentB[0]) || ! sameBits (bentA[1], bentB[1]) || ! sameBits (narrow.envelope(), neon.envelope())
            || narrow.left() != neon.left() || narrow.right() != neon.right())
        {
            ++differing;
            std::printf ("FAIL engine: seed %u leaves the screen something else (%g %g, not %g %g)\n", seed, bentB[0], bentB[1], bentA[0], bentA[1]);
        }
    }
    checks += scenarios;
    failures += differing != 0;
    std::printf ("engine: %ld scenarios of %zu frames, %ld differ\n", scenarios, frames, differing);
}
} // namespace
#endif

int main()
{
#if CORTEX_NEON32
    setenv ("CORTEX_FP_MODE", "ftz", 1);
    setTestFpMode();
    testDesign();
    testEngine();
    std::printf ("%ld checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
#else
    std::printf ("nothing to compare on this processor\n");
    return 0;
#endif
}
