// Plays the unit's object through its CLAP entry the way DriftOS calls an insert effect: 44.1 kHz, 64 frames a callback,
// the input copied into the host's own buffers, the output in others, a transport and a steady time on every call. Each
// process call sits between bench_begin() and bench_end(), which probe.c watches for; nothing else is counted.
//   callbacks CLAP SCENE [SECONDS [ftz|plain|rz]]   one scene, its output's hash on the last line
//   callbacks CLAP --list              the scenes
//   callbacks --signal FILE SECONDS    writes the input (tests/signal.h's loop) once, so a counted run does not make it
// The scenes are the factory presets (the first fifteen, as a player loads them) and settings made to cost the most.
#include "../../tests/signal.h"
#include "params.h"
#include "sixteen/screen.h"

#include <clap/clap.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <vector>

extern "C" __attribute__ ((noinline)) void bench_begin() { __asm__ volatile (""); }
extern "C" __attribute__ ((noinline)) void bench_end() { __asm__ volatile (""); }

namespace
{
constexpr double rate = 44100.0;
constexpr uint32_t block = 64;
const char* const presets[] = { "init", "talking-loop", "phase-drift", "envelope-wah", "harmonic-swirl", "bell-ringer", "acid-envelope", "radio-drift",
                                "wide-space", "chord-glow", "acid-sequence", "vowel-walk", "hit-steps", "bar-gate", "wander" };
// still: a cube standing still. typical: a five-band cube moved slowly by the LFO. worst: a seven-band cube, both sides
// apart, the point always moving (a fast LFO on all three axes and the envelope), Drive on. distort: the same with the
// filter's distortion on both sides. sequence: the same, Acid Steps stepping every sixteenth. knob: typical, with Morph
// turned by the host seven frames into every callback (a knob held and turned, or automation). page: distort with the
// SP-16 editor open and painted once a second, so its meters are kept (the paints themselves are not counted).
// count-in: typical from the middle of Morph, with the song before its top for the first half of the run (a count-in),
// so the synced LFO's place is below zero. spread: a cube standing still at Morph 0 with Spread turned up and back to
// nothing every half second, so the two sides part and become one again with the left where it was; spread-moving:
// the same under typical's LFO from the middle of Morph.
const char* const made[] = { "still", "typical", "worst", "distort", "sequence", "knob", "page", "count-in", "spread", "spread-moving" };

struct Events
{
    std::vector<clap_event_param_value> list;
    clap_input_events in { this, [] (const clap_input_events* e) { return (uint32_t) static_cast<const Events*> (e->ctx)->list.size(); },
                           [] (const clap_input_events* e, uint32_t i) { return &static_cast<const Events*> (e->ctx)->list[i].header; } };
    void add (uint32_t id, double value, uint32_t time)
    {
        clap_event_param_value e {};
        e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
        e.param_id = id;
        e.note_id = e.port_index = e.channel = e.key = -1;
        e.value = value;
        list.push_back (e);
    }
};

uint64_t fnv (uint64_t h, const void* data, size_t n)
{
    const auto* p = static_cast<const uint8_t*> (data);
    for (size_t i = 0; i < n; ++i)
        h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

const void* hostExtension (const clap_host*, const char*) { return nullptr; }
const clap_host host { CLAP_VERSION, nullptr, "sp16-audio", "", "", "1", hostExtension, [] (const clap_host*) {}, [] (const clap_host*) {},
                       [] (const clap_host*) {} };
} // namespace

int main (int argc, char** argv)
{
    if (argc == 4 && std::strcmp (argv[1], "--signal") == 0)
    {
        const Stereo music = loop (rate, std::atof (argv[3]));
        FILE* f = std::fopen (argv[2], "wb");
        if (f == nullptr)
            return 2;
        std::fwrite (music.l.data(), sizeof (float), music.l.size(), f);
        std::fwrite (music.r.data(), sizeof (float), music.r.size(), f);
        return std::fclose (f) == 0 ? 0 : 2;
    }
    if (argc < 3)
    {
        std::fprintf (stderr, "usage: callbacks CLAP SCENE [SECONDS] | callbacks CLAP --list | callbacks --signal FILE SECONDS\n");
        return 2;
    }
    const std::string scene = argv[2];
    if (scene == "--list")
    {
        for (const char* p : presets)
            std::printf ("preset-%s\n", p);
        for (const char* m : made)
            std::printf ("%s\n", m);
        return 0;
    }
    const double seconds = argc > 3 ? std::atof (argv[3]) : 2.0;
    // The thread's floating-point mode. ftz: to nearest with denormals flushed to zero, as DriftOS sets its audio
    // thread. plain: as a thread starts. rz: flushed, but rounding towards zero (no host is known to).
    const std::string mode = argc > 4 ? argv[4] : "ftz";
#if defined(__arm__)
    {
        uint32_t fpscr;
        __asm__ volatile ("vmrs %0, fpscr" : "=r"(fpscr));
        fpscr &= ~((3u << 22) | (1u << 24));
        fpscr |= mode == "plain" ? 0u : (1u << 24) | (mode == "rz" ? 3u << 22 : 0u);
        __asm__ volatile ("vmsr fpscr, %0" : : "r"(fpscr));
    }
#endif

    // The input: the loop written by --signal beside the object (left then right), else made here.
    Stereo music;
    {
        std::string path = argv[1];
        path = path.substr (0, path.rfind ('/') + 1) + "signal.f32";
        if (FILE* f = std::fopen (path.c_str(), "rb"))
        {
            std::fseek (f, 0, SEEK_END);
            const size_t each = (size_t) std::ftell (f) / sizeof (float) / 2;
            std::fseek (f, 0, SEEK_SET);
            music.l.resize (each), music.r.resize (each);
            if (std::fread (music.l.data(), sizeof (float), each, f) != each || std::fread (music.r.data(), sizeof (float), each, f) != each)
                return 2;
            std::fclose (f);
        }
        else
            music = loop (rate, 4.0);
    }

    void* lib = dlopen (argv[1], RTLD_NOW | RTLD_LOCAL);
    if (lib == nullptr)
    {
        std::fprintf (stderr, "%s\n", dlerror());
        return 2;
    }
    const auto& entry = *static_cast<const clap_plugin_entry_t*> (dlsym (lib, "clap_entry"));
    Dl_info info {};
    dladdr (&entry, &info);
    std::printf ("BASE clap %p\n", info.dli_fbase);
    entry.init (argv[1]);
    const auto* factory = static_cast<const clap_plugin_factory*> (entry.get_factory (CLAP_PLUGIN_FACTORY_ID));
    const clap_plugin* plugin = factory->create_plugin (factory, &host, factory->get_plugin_descriptor (factory, 0)->id);
    plugin->init (plugin);

    Events first, none, turned;
    bool known = false, knob = false, page = false;
    const bool countIn = scene == "count-in", parting = scene == "spread" || scene == "spread-moving";
    if (scene.rfind ("preset-", 0) == 0)
    {
        const auto* load = static_cast<const clap_plugin_preset_load*> (plugin->get_extension (plugin, CLAP_EXT_PRESET_LOAD));
        known = load != nullptr && load->from_location (plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, scene.c_str() + 7);
    }
    else
    {
        using namespace cortex::ParamId;
        const bool busy = scene == "worst" || scene == "distort" || scene == "sequence" || scene == "page";
        const bool bent = scene == "distort" || scene == "sequence" || scene == "page";
        known = busy || scene == "still" || scene == "typical" || scene == "knob" || scene == "count-in" || parting;
        knob = scene == "knob", page = scene == "page";
        if (busy)
        {
            for (auto [id, v] : { std::pair<uint32_t, double> { filter, 3 }, { spread, 0.6 }, { lfoRate, 0.9 }, { lfoMorph, 0.7 }, { lfoFreq, 0.5 },
                                  { lfoTransform, 0.6 }, { envFreq, 0.4 }, { drive, 9 }, { mix, 0.8 } })
                first.add (id, v, 0);
            if (bent)
                for (uint32_t f : { 3u, 10u, 17u, 18u }) // the edit filter's fields change the filter Filter picks
                    first.add (filter, f, 0), first.add (distLeft, 20, 0), first.add (distRight, 14, 0);
            if (scene != "sequence")
                first.add (filter, 3, 0);
            else
                first.add (sequence, 5, 0), first.add (incClock, 11, 0);
        }
        else if (scene == "still")
            first.add (filter, 5, 0), first.add (morph, 0.4, 0);
        else if (scene == "spread")
            first.add (filter, 7, 0);
        else
        {
            first.add (filter, 7, 0), first.add (lfoSync, 4, 0), first.add (lfoMorph, 0.5, 0);
            if (countIn || parting) // Morph in the middle, so the LFO's swing below it is heard too
                first.add (morph, 0.5, 0);
        }
    }
    if (! known)
    {
        std::fprintf (stderr, "no scene %s\n", scene.c_str());
        return 2;
    }
    plugin->activate (plugin, rate, 1, block);
    plugin->start_processing (plugin);
    // For `profile`: where the instance and everything mapped lie.
    std::printf ("DATA instance %p\n", plugin->plugin_data);
    if (FILE* maps = std::fopen ("/proc/self/maps", "r"))
    {
        char line[512];
        while (std::fgets (line, sizeof line, maps))
            std::printf ("MAP %s", line);
        std::fclose (maps);
    }

    const auto* editor = static_cast<const sixteen_plugin_screen_t*> (plugin->get_extension (plugin, SIXTEEN_EXT_SCREEN));
    std::vector<uint32_t> pixels;
    sixteen_screen_surface_t surface {};
    if (page)
    {
        uint16_t width = 0, height = 0;
        if (editor == nullptr || ! editor->preferred_size (plugin, &width, &height))
            return 2;
        editor->on_open (plugin, width, height);
        pixels.resize ((size_t) width * height);
        surface.struct_size = sizeof (surface), surface.version = SIXTEEN_SCREEN_VERSION, surface.pixels = pixels.data();
        surface.width = surface.stride = width, surface.height = height;
    }

    // The host's buffers, the same ones every callback and a cache line apart, as DriftOS keeps its port buffers.
    alignas (32) static float inL[block], inR[block], outL[block], outR[block];
    float* ins[2] = { inL, inR };
    float* outs[2] = { outL, outR };
    clap_audio_buffer input {}, output {};
    input.data32 = ins, input.channel_count = 2;
    output.data32 = outs, output.channel_count = 2;
    clap_output_events out { nullptr, [] (const clap_output_events*, const clap_event_header*) { return true; } };
    std::printf ("DATA buffers %p %p\n", (void*) inL, (void*) (outR + block));
    const uint64_t blocks = (uint64_t) (seconds * rate / block);
    uint64_t hash = 0xcbf29ce484222325ull;
    for (uint64_t b = 0; b < blocks; ++b)
    {
        const size_t at = (size_t) (b * block) % (music.l.size() - block);
        std::memcpy (inL, music.l.data() + at, sizeof (inL));
        std::memcpy (inR, music.r.data() + at, sizeof (inR));
        clap_event_transport t {};
        t.header = { sizeof (t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0 };
        t.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_IS_PLAYING;
        t.tempo = 120.0;
        const double beats = (double) (b * block) * 2.0 / rate - (countIn ? seconds : 0.0); // 120 bpm
        t.song_pos_beats = (clap_beattime) std::llround (beats * (double) CLAP_BEATTIME_FACTOR);
        if (parting && b % 344 == 0) // every half second: apart, then one again
        {
            turned.list.clear();
            turned.add (cortex::ParamId::spread, b / 344 % 2 == 0 ? 0.6 : 0.0, 0);
        }
        else if (parting)
            turned.list.clear();
        if (knob) // a triangle between 0.1 and 0.9, two seconds a lap
        {
            const double lap = (double) (b % 1378) / 1378.0;
            turned.list.clear();
            turned.add (cortex::ParamId::morph, 0.1 + 0.8 * (lap < 0.5 ? 2.0 * lap : 2.0 - 2.0 * lap), 7);
        }
        if (page && b % 620 == 0) // 0.9 s: the meters are kept for a second after a paint
        {
            surface.now_ms = 1000 + b * block * 1000 / (uint64_t) rate;
            sixteen_screen_rect_t rects[8] {};
            editor->render (plugin, &surface, b == 0, rects, 8);
        }
        clap_process p {};
        p.steady_time = (int64_t) (b * block);
        p.frames_count = block;
        p.transport = &t;
        p.audio_inputs = &input, p.audio_inputs_count = 1;
        p.audio_outputs = &output, p.audio_outputs_count = 1;
        if (b == 0 && parting)
            first.list.insert (first.list.end(), turned.list.begin(), turned.list.end());
        p.in_events = b == 0 ? &first.in : (knob || parting ? &turned.in : &none.in);
        p.out_events = &out;
        bench_begin();
        plugin->process (plugin, &p);
        bench_end();
        hash = fnv (hash, outL, sizeof (outL));
        hash = fnv (hash, outR, sizeof (outR));
    }
    plugin->stop_processing (plugin);
    plugin->deactivate (plugin);
    plugin->destroy (plugin);
    entry.deinit();
    std::printf ("SCENE %s %llu %016llx\n", scene.c_str(), (unsigned long long) blocks, (unsigned long long) hash);
    return 0;
}
