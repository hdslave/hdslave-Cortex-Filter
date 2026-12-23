// Loads CortexFilter.clap as a host does and checks it: description and ports, parameters and their texts, state, presets,
// the filter's measured response against the response its screen draws (several cubes, points, Emphasis and rates),
// known filters measured with no help from the plug-in's maths, the same output whatever the block size, Mix 0 giving
// the input back to the bit, mono and missing inputs, in-place buffers, bounded output under abuse, and the page on
// Melodee's screen. Writes demo renders (OUT_FOLDER/demo-*.wav) and the page's pictures (OUT_FOLDER/screen-*.png).
//   host CortexFilter.clap OUT_FOLDER CortexFilter-loadhook.clap
// (the third: the plug-in built with HDSLAVE_LOAD_HOOK, for testBlockInsideLoad)
#include "png.h"
#include "fpmode.h"
#include "signal.h"
#include "wav.h"
#include "../src/melodee_screen.h"
#include "../src/sample_screen.h"
#include <sixteen/screen.h>
#include <sixteen/screen-v1.h>
#include "../src/filters.h"
#include "../src/morph.h"
#include "../src/presets.h"

#include <clap/clap.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace
{
int failures = 0, checks = 0;
#define CHECK(c) do { ++checks; if (! (c)) { ++failures; std::printf ("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
#define NEAR(a, b, tol) do { ++checks; const double _a = (a), _b = (b); if (! (std::fabs (_a - _b) <= (tol))) { ++failures; std::printf ("FAIL %s:%d  %s = %g, %s = %g (tolerance %g)\n", __FILE__, __LINE__, #a, _a, #b, _b, (double) (tol)); } } while (0)

const clap_plugin_entry* entry = nullptr;
const clap_plugin_factory* factory = nullptr;

int screenRuns = 0;
int rescans = 0, flushes = 0, paints = 0, presetsLoaded = 0, presetErrors = 0, processes = 0;
int redraw16Requests = 0, remoteChangedCount = 0;
bool melodeeAsked = false; // the plug-in looked for Melodee's screen
std::vector<clap_id> suggestedPages;
clap_id nextTimerId = 100;
std::vector<std::pair<clap_id, uint32_t>> registeredTimers;
std::vector<clap_id> unregisteredTimers;
// The hook a test build of the plug-in (HDSLAVE_LOAD_HOOK) calls at each step of a load: `loadPoint` runs there.
std::function<void (int)> loadPoint;
struct LoadHook { void (*point) (const clap_host*, int step); };
const LoadHook loadHook { [] (const clap_host*, int step) { if (loadPoint) loadPoint (step); } };

// A host with the MPC's printed keys to hand over (sample_screen.h), while testPageKeys plays one.
bool mpcHost = false;
uint32_t pageKeys = 0;
const void* hostExtension (const clap_host*, const char* id)
{
    static const sample_screen_host_2_t mpc { [] (const void*, uint32_t) {}, [] (const void*, uint32_t keys) { pageKeys = keys; }, nullptr };
    if (mpcHost && std::strcmp (id, SAMPLE_SCREEN_CLAP_HOST_2) == 0) return &mpc;
    if (std::strcmp (id, "hdslave.test.load-point") == 0) return &loadHook;
    static const clap_host_log log { [] (const clap_host*, clap_log_severity s, const char* m) { std::printf ("  [plug-in log %d] %s\n", (int) s, m); } };
    static const clap_host_params params { [] (const clap_host*, clap_param_rescan_flags f) { rescans += (f & CLAP_PARAM_RESCAN_VALUES) != 0; },
                                           [] (const clap_host*, clap_id, clap_param_clear_flags) {}, [] (const clap_host*) { ++flushes; } };
    static const melodee_screen_host_t screen { [] (const void*, uint32_t flags) {
        ++paints;
        if (flags & MELODEE_SCREEN_RUN)
            ++processes, ++screenRuns;
    } };
    static const sixteen_host_screen_t screen16 { sizeof (sixteen_host_screen_t), SIXTEEN_SCREEN_VERSION,
                                                  [] (const void*) { ++redraw16Requests; } };
    static const clap_host_remote_controls_t remote {
        [] (const clap_host*) { ++remoteChangedCount; },
        [] (const clap_host*, clap_id pageId) { suggestedPages.push_back (pageId); },
    };
    static const clap_host_timer_support_t timer {
        [] (const clap_host*, uint32_t periodMs, clap_id* timerId) {
            if (timerId == nullptr) return false;
            *timerId = nextTimerId++;
            registeredTimers.push_back ({ *timerId, periodMs });
            return true;
        },
        [] (const clap_host*, clap_id timerId) {
            unregisteredTimers.push_back (timerId);
            return true;
        },
    };
    static const clap_host_preset_load presetLoad {
        [] (const clap_host*, uint32_t, const char*, const char*, int32_t, const char*) { ++presetErrors; },
        [] (const clap_host*, uint32_t, const char*, const char*) { ++presetsLoaded; },
    };
    if (std::strcmp (id, MELODEE_SCREEN_CLAP_HOST) == 0) return melodeeAsked = true, &screen;
    if (std::strcmp (id, SIXTEEN_EXT_SCREEN_HOST) == 0) return &screen16;
    if (std::strcmp (id, CLAP_EXT_REMOTE_CONTROLS) == 0 || std::strcmp (id, CLAP_EXT_REMOTE_CONTROLS_COMPAT) == 0) return &remote;
    if (std::strcmp (id, CLAP_EXT_TIMER_SUPPORT) == 0) return &timer;
    if (std::strcmp (id, CLAP_EXT_LOG) == 0) return &log;
    if (std::strcmp (id, CLAP_EXT_PARAMS) == 0) return &params;
    if (std::strcmp (id, CLAP_EXT_PRESET_LOAD) == 0) return &presetLoad;
    return nullptr;
}

clap_host host {
    CLAP_VERSION, nullptr, "Cortex Filter test host", "tests", "", "1",
    hostExtension, [] (const clap_host*) {}, [] (const clap_host*) { ++processes; }, [] (const clap_host*) {},
};

// A parameter change at a frame of the render.
struct Change
{
    uint64_t frame;
    clap_id id;
    double value;
};

struct Events
{
    std::vector<clap_event_param_value> list;
    clap_input_events in { this, [] (const clap_input_events* e) { return (uint32_t) static_cast<const Events*> (e->ctx)->list.size(); },
                           [] (const clap_input_events* e, uint32_t i) { return &static_cast<const Events*> (e->ctx)->list[i].header; } };
    void param (uint32_t time, clap_id id, double value)
    {
        clap_event_param_value e {};
        e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
        e.param_id = id;
        e.note_id = e.port_index = e.channel = e.key = -1;
        e.value = value;
        list.push_back (e);
    }
};

struct OutEvents
{
    struct StreamEvent { uint16_t type; clap_id id; double value; };
    std::vector<std::pair<clap_id, double>> values;
    std::vector<StreamEvent> stream;
    clap_output_events out { this, [] (const clap_output_events* o, const clap_event_header* h) {
        auto* self = static_cast<OutEvents*> (o->ctx);
        if (h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE)
        {
            const auto* v = reinterpret_cast<const clap_event_param_value*> (h);
            self->values.push_back ({ v->param_id, v->value });
            self->stream.push_back ({ h->type, v->param_id, v->value });
        }
        else if (h->space_id == CLAP_CORE_EVENT_SPACE_ID
                 && (h->type == CLAP_EVENT_PARAM_GESTURE_BEGIN || h->type == CLAP_EVENT_PARAM_GESTURE_END))
        {
            const auto* g = reinterpret_cast<const clap_event_param_gesture*> (h);
            self->stream.push_back ({ h->type, g->param_id, 0.0 });
        }
        return true;
    } };
};

struct Instance
{
    const clap_plugin* plugin = nullptr;
    const clap_plugin_params* params = nullptr;
    const clap_plugin_state* state = nullptr;
    const clap_plugin_preset_load* presets = nullptr;
    std::map<std::string, clap_id> ids;
    double rate = 48000.0;
    uint64_t played = 0; // frames rendered, for the transport

    explicit Instance (double sampleRate = 48000.0, uint32_t maxFrames = 4096, const clap_host* with = &host) : rate (sampleRate)
    {
        const auto* d = factory->get_plugin_descriptor (factory, 0);
        plugin = factory->create_plugin (factory, with, d->id);
        CHECK (plugin != nullptr && plugin->init (plugin));
        params = static_cast<const clap_plugin_params*> (plugin->get_extension (plugin, CLAP_EXT_PARAMS));
        state = static_cast<const clap_plugin_state*> (plugin->get_extension (plugin, CLAP_EXT_STATE));
        presets = static_cast<const clap_plugin_preset_load*> (plugin->get_extension (plugin, CLAP_EXT_PRESET_LOAD));
        for (uint32_t i = 0; params && i < params->count (plugin); ++i)
        {
            clap_param_info info {};
            params->get_info (plugin, i, &info);
            ids[info.name] = info.id;
        }
        CHECK (plugin->activate (plugin, rate, 1, maxFrames));
        CHECK (plugin->start_processing (plugin));
    }
    ~Instance()
    {
        plugin->stop_processing (plugin);
        plugin->deactivate (plugin);
        plugin->destroy (plugin);
    }
    clap_id id (const std::string& name)
    {
        const auto it = ids.find (name);
        if (it == ids.end())
        {
            std::printf ("FAIL no parameter named \"%s\"\n", name.c_str());
            ++failures;
            return CLAP_INVALID_ID;
        }
        return it->second;
    }
    double value (const std::string& name)
    {
        double v = 0.0;
        params->get_value (plugin, id (name), &v);
        return v;
    }
    bool loadPreset (const char* key) { return presets != nullptr && presets->from_location (plugin, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key); }

    // `in` through the plug-in in blocks of `block`, with `changes` at their frames, the song playing at 120 bpm from
    // where the last render ended. `inChannels` 0: no input port's buffers at all; 1: a mono input.
    const Stereo* key = nullptr; // the sidechain of the runs to come, from each one's first frame (null: the host gives no port)
    Stereo run (const Stereo& in, uint32_t block, const std::vector<Change>& changes = {}, int inChannels = 2, OutEvents* out = nullptr, bool playing = true)
    {
        const size_t frames = in.l.size();
        Stereo o { std::vector<float> (frames, 0.0f), std::vector<float> (frames, 0.0f) };
        OutEvents ignored;
        for (size_t at = 0; at < frames; at += block)
        {
            const uint32_t n = (uint32_t) std::min<size_t> (block, frames - at);
            clap_event_transport tr {};
            tr.header = { sizeof (tr), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0 };
            tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | (playing ? CLAP_TRANSPORT_IS_PLAYING : 0);
            tr.tempo = 120.0;
            tr.song_pos_beats = (clap_beattime) std::llround ((double) (played + at) * 2.0 / rate * (double) CLAP_BEATTIME_FACTOR);
            Events e;
            for (const auto& c : changes)
                if (c.frame >= at && c.frame < at + n)
                    e.param ((uint32_t) (c.frame - at), c.id, c.value);
            std::stable_sort (e.list.begin(), e.list.end(), [] (const auto& a, const auto& b) { return a.header.time < b.header.time; });
            float* ins[2] = { const_cast<float*> (in.l.data()) + at, const_cast<float*> (in.r.data()) + at };
            float* outs[2] = { o.l.data() + at, o.r.data() + at };
            clap_audio_buffer inputs[2] {}, output {};
            auto& input = inputs[0];
            input.data32 = ins, input.channel_count = (uint32_t) inChannels;
            float* keys[2] = {};
            if (key != nullptr)
                keys[0] = const_cast<float*> (key->l.data()) + at, keys[1] = const_cast<float*> (key->r.data()) + at;
            inputs[1].data32 = keys, inputs[1].channel_count = 2;
            output.data32 = outs, output.channel_count = 2;
            clap_process p {};
            p.steady_time = (int64_t) (played + at);
            p.frames_count = n;
            p.transport = &tr;
            p.audio_inputs = inChannels > 0 ? &input : nullptr;
            p.audio_inputs_count = inChannels > 0 ? (key != nullptr ? 2 : 1) : 0;
            p.audio_outputs = &output;
            p.audio_outputs_count = 1;
            p.in_events = &e.in;
            p.out_events = out ? &out->out : &ignored.out;
            CHECK (plugin->process (plugin, &p) != CLAP_PROCESS_ERROR);
        }
        played += frames;
        return o;
    }
    // Settings, then a short silence for every glide to land.
    void setup (const std::vector<std::pair<std::string, double>>& values, double settleSeconds = 0.3)
    {
        std::vector<Change> changes;
        for (auto& [name, v] : values)
            changes.push_back ({ 0, id (name), v });
        run (Stereo { std::vector<float> ((size_t) (settleSeconds * rate), 0.0f), std::vector<float> ((size_t) (settleSeconds * rate), 0.0f) }, 128, changes);
    }
};

// The spectrum of `x` at `hz`, in dB.
double spectrumDb (const std::vector<float>& x, double hz, double rate)
{
    const double step = 2.0 * M_PI * hz / rate;
    const double cr = std::cos (step), ci = -std::sin (step);
    double wr = 1.0, wi = 0.0, re = 0.0, im = 0.0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        re += x[i] * wr, im += x[i] * wi;
        const double nr = wr * cr - wi * ci;
        wi = wr * ci + wi * cr, wr = nr;
        if ((i & 4095) == 4095) // keep the rotation on the circle
        {
            const double m = 1.0 / std::sqrt (wr * wr + wi * wi);
            wr *= m, wi *= m;
        }
    }
    return 10.0 * std::log10 (re * re + im * im + 1e-30);
}

// The plug-in's impulse response at a setting (left channel; the impulse at 1/1000 so nothing nears the limit).
std::vector<float> impulseResponse (Instance& a, const std::vector<std::pair<std::string, double>>& values, size_t frames)
{
    a.setup (values);
    const Stereo out = a.run (impulse (frames, 1e-3f), 128);
    std::vector<float> h (out.l);
    for (float& v : h)
        v *= 1000.0f;
    return h;
}

void testDescription()
{
    CHECK (factory->get_plugin_count (factory) == 1);
    const auto* d = factory->get_plugin_descriptor (factory, 0);
    CHECK (std::string (d->id) == "com.hdslave.cortex-filter" && std::string (d->name) == "hdslave Cortex Filter" && std::string (d->vendor) == "hdslave");
    bool effect = false, filter = false, stereo = false, instrument = false;
    for (const char* const* f = d->features; *f != nullptr; ++f)
        effect |= std::string (*f) == CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, filter |= std::string (*f) == CLAP_PLUGIN_FEATURE_FILTER,
            stereo |= std::string (*f) == CLAP_PLUGIN_FEATURE_STEREO, instrument |= std::string (*f) == CLAP_PLUGIN_FEATURE_INSTRUMENT;
    CHECK (effect && filter && stereo && ! instrument);
    Instance a;
    const auto* ports = static_cast<const clap_plugin_audio_ports*> (a.plugin->get_extension (a.plugin, CLAP_EXT_AUDIO_PORTS));
    const bool sidechain = ports != nullptr && ports->count (a.plugin, true) == 2; // the SP-16 build has none
#if defined(__arm__)
    CHECK (ports != nullptr && ports->count (a.plugin, true) == 1 && ports->count (a.plugin, false) == 1);
#else
    CHECK (sidechain && ports->count (a.plugin, false) == 1);
#endif
    for (bool input : { true, false })
    {
        clap_audio_port_info info {};
        CHECK (ports->get (a.plugin, 0, input, &info) && info.channel_count == 2 && (info.flags & CLAP_AUDIO_PORT_IS_MAIN)
               && std::string (info.port_type) == CLAP_PORT_STEREO);
        const clap_id main = info.id;
        CHECK (ports->get (a.plugin, 1, input, &info) == (input && sidechain));
        if (input && sidechain)
            CHECK (info.id != main && info.channel_count == 2 && ! (info.flags & CLAP_AUDIO_PORT_IS_MAIN)
                   && std::string (info.port_type) == CLAP_PORT_STEREO && info.in_place_pair == CLAP_INVALID_ID);
        CHECK (! ports->get (a.plugin, 2, input, &info));
    }
    CHECK (a.plugin->get_extension (a.plugin, CLAP_EXT_NOTE_PORTS) == nullptr);
    CHECK (factory->create_plugin (factory, &host, "com.example.other") == nullptr);
}

void testParameters()
{
    Instance a;
    CHECK (a.params->count (a.plugin) == cortex::paramCount);
    std::map<clap_id, int> seen;
    for (uint32_t i = 0; i < a.params->count (a.plugin); ++i)
    {
        clap_param_info info {};
        CHECK (a.params->get_info (a.plugin, i, &info));
        CHECK (seen[info.id]++ == 0 && info.id < cortex::ParamId::count);
        CHECK (info.min_value < info.max_value && info.default_value >= info.min_value && info.default_value <= info.max_value);
        double v = -1.0;
        static const cortex::Store factory;
        const double expect = cortex::isEditField (info.id) ? factory.field (1, (int) (info.id - cortex::ParamId::editCube)) : info.default_value;
        CHECK (a.params->get_value (a.plugin, info.id, &v) && v == expect); // the edit filter's fields show F01
        // Text there and back for a spread of values: the same text again, and a value within one text's step.
        for (int k = 0; k <= 8; ++k)
        {
            double x = info.min_value + (info.max_value - info.min_value) * k / 8.0;
            if (info.flags & CLAP_PARAM_IS_STEPPED)
                x = std::round (x);
            char text[64], again[64];
            CHECK (a.params->value_to_text (a.plugin, info.id, x, text, sizeof (text)));
            double back = 0.0;
            CHECK (a.params->text_to_value (a.plugin, info.id, text, &back));
            CHECK (a.params->value_to_text (a.plugin, info.id, back, again, sizeof (again)));
            if (std::string (text) != again)
                std::printf ("  %s: \"%s\" read back as \"%s\"\n", info.name, text, again);
            CHECK (std::string (text) == again);
        }
    }
    CHECK (! a.params->get_info (a.plugin, cortex::paramCount, nullptr));
    double v = 0.0;
    CHECK (! a.params->get_value (a.plugin, 999, &v));
    CHECK (a.params->text_to_value (a.plugin, a.id ("Cube"), "Bell Tower", &v) && v == 8.0); // the edit filter's: Null first
    CHECK (a.params->text_to_value (a.plugin, a.id ("Filter"), "F17 Deep Acid", &v) && v == 17.0);
    CHECK (a.params->text_to_value (a.plugin, a.id ("Filter"), "f5", &v) && v == 5.0);
    CHECK (! a.params->text_to_value (a.plugin, a.id ("Filter"), "five", &v));
    char text[64];
    CHECK (a.params->value_to_text (a.plugin, a.id ("Filter"), 8.0, text, sizeof (text)) && std::string (text) == "F08 Bell Tower");
    CHECK (a.params->value_to_text (a.plugin, a.id ("Filter"), 60.0, text, sizeof (text)) && std::string (text) == "F60 --empty--");
    CHECK (a.params->text_to_value (a.plugin, a.id ("Freq Gain"), "-1.5x", &v) && v == -15.0);
    CHECK (a.params->text_to_value (a.plugin, a.id ("Exit Fade"), "250 ms", &v) && std::fabs (cortex::fadeSeconds ((float) v) - 0.25f) < 1e-5f);
    CHECK (a.params->text_to_value (a.plugin, a.id ("LFO Sync"), "1/8T", &v) && v == 10.0);
    CHECK (a.params->text_to_value (a.plugin, a.id ("LFO Sync"), " 1/8 ", &v) && v == 9.0);
    CHECK (a.params->text_to_value (a.plugin, a.id ("LFO Sync"), "4 bars", &v) && v == 2.0);
    CHECK (a.params->text_to_value (a.plugin, a.id ("LFO Sync"), "3", &v) && v == 3.0);
    CHECK (! a.params->text_to_value (a.plugin, a.id ("LFO Sync"), "4 Bar", &v));
    CHECK (a.params->text_to_value (a.plugin, a.id ("Glide"), "100 ms", &v) && std::fabs (cortex::glideSeconds ((float) v) - 0.1f) < 1e-5f);
    CHECK (a.params->text_to_value (a.plugin, a.id ("LFO Rate"), "0", &v) && v == 0.0);
    CHECK (! a.params->text_to_value (a.plugin, a.id ("Mix"), "lots", &v));
    // A value out of range from the host is held to the range.
    a.setup ({ { "Mix", 7.0 }, { "Filter", -3.0 } }, 0.01);
    CHECK (a.value ("Mix") == 1.0 && a.value ("Filter") == 1.0);
}

struct Memory
{
    std::vector<uint8_t> bytes;
    size_t read = 0;
    clap_ostream out { this, [] (const clap_ostream* s, const void* data, uint64_t size) -> int64_t {
        auto& m = *static_cast<Memory*> (s->ctx);
        m.bytes.insert (m.bytes.end(), (const uint8_t*) data, (const uint8_t*) data + size);
        return (int64_t) size;
    } };
    clap_istream in { this, [] (const clap_istream* s, void* data, uint64_t size) -> int64_t {
        auto& m = *static_cast<Memory*> (s->ctx);
        const size_t n = std::min<size_t> (size, m.bytes.size() - m.read);
        std::memcpy (data, m.bytes.data() + m.read, n);
        m.read += n;
        return (int64_t) n;
    } };
};

// The page's wheel, Push and Minus / Plus from a script, as Melodee sends them. The SP-16 build has no Melodee page:
// there they are the selector's turns and presses and taps on the tabs.
struct PageInput
{
    const clap_plugin* plugin;
#if CORTEX_SP16
    const sixteen_plugin_screen_t* screen;
    int tab = 0;
    explicit PageInput (Instance& a)
        : plugin (a.plugin), screen (static_cast<const sixteen_plugin_screen_t*> (plugin->get_extension (plugin, SIXTEEN_EXT_SCREEN)))
    {
        screen->on_open (plugin, SIXTEEN_SCREEN_DEFAULT_WIDTH, SIXTEEN_SCREEN_DEFAULT_HEIGHT);
    }
    bool operator() (uint32_t kind, int value)
    {
        if (kind == MELODEE_SCREEN_WHEEL)
            return screen->selector_turn (plugin, value);
        if (kind == MELODEE_SCREEN_PUSH)
            return screen->selector_push (plugin);
        tab = std::clamp (tab + value, 0, 7);
        const int x = 218 + tab * 70 + 30;
        const bool used = screen->touch (plugin, SIXTEEN_TOUCH_DOWN, x, 24);
        screen->touch (plugin, SIXTEEN_TOUCH_UP, x, 24);
        return used;
    }
#else
    const melodee_screen_t* screen;
    explicit PageInput (Instance& a)
        : plugin (a.plugin), screen (static_cast<const melodee_screen_t*> (plugin->get_extension (plugin, MELODEE_SCREEN_CLAP)))
    {
    }
    bool operator() (uint32_t kind, int value)
    {
        const melodee_screen_input_t e { kind, value, 0 };
        return screen->input (plugin, &e);
    }
#endif
};

// The sidechain: heard by the envelope alone, and only with Env Source at Sidechain.
void testSidechain()
{
#if ! defined(__arm__)
    const auto same = [] (const Stereo& a, const Stereo& b) { return a.l == b.l && a.r == b.r; };
    const Stereo in = whiteNoise (48000, 0.4f, 11), quiet { std::vector<float> (48000, 0.0f), std::vector<float> (48000, 0.0f) };
    Stereo beat = whiteNoise (48000, 0.9f, 12); // four hits of 30 ms
    for (size_t i = 0; i < beat.l.size(); ++i)
        if (i % 12000 >= 1440)
            beat.l[i] = beat.r[i] = 0.0f;
    // One stretch of sound from a fresh instance with the envelope wide on Freq and Morph.
    const auto play = [&] (double source, const Stereo* key, const Stereo& sound, uint32_t block, std::vector<std::pair<std::string, double>> more = {}) {
        Instance a;
        CHECK (a.value ("Env Source") == 0.0); // a project from before it, too: the input
        std::vector<std::pair<std::string, double>> values { { "Freq", 0.2 }, { "Env > Freq", 0.7 }, { "Env > Morph", 0.4 }, { "Env Attack", 0.2 }, { "Env Source", source } };
        values.insert (values.end(), more.begin(), more.end());
        a.key = nullptr;
        a.setup (values);
        a.key = key;
        return a.run (sound, block);
    };
    const Stereo plain = play (0.0, nullptr, in, 128);
    CHECK (same (play (0.0, &beat, in, 128), plain));   // Input: whatever the sidechain plays
    // Keyed by the input itself: the same follower (its loop is another one, so a compiler may round it another way).
    const auto apart = [] (const Stereo& a, const Stereo& b) {
        double most = 0.0;
        for (size_t i = 0; i < a.l.size(); ++i)
            most = std::max ({ most, (double) std::fabs (a.l[i] - b.l[i]), (double) std::fabs (a.r[i] - b.r[i]) });
        return most;
    };
    CHECK (apart (play (1.0, &in, in, 128), plain) < 1e-5);
    CHECK (apart (play (1.0, &in, in, 128, { { "Drive", 9.0 } }), play (0.0, nullptr, in, 128, { { "Drive", 9.0 } })) < 1e-5);
    const Stereo keyed = play (1.0, &beat, in, 128), unkeyed = play (1.0, &quiet, in, 128);
    CHECK (! same (keyed, plain) && ! same (keyed, unkeyed));
    CHECK (same (play (1.0, nullptr, in, 128), unkeyed)); // no port given: a silent key
    for (uint32_t block : { 1u, 7u, 64u, 480u, 4096u })
        CHECK (same (play (1.0, &beat, in, block), keyed));
    Stereo leftOnly = beat;
    std::fill (leftOnly.r.begin(), leftOnly.r.end(), 0.0f);
    CHECK (! same (play (1.0, &leftOnly, in, 128), unkeyed)); // the louder side, as the input's
    // Ports of other shapes, a second at a time: one channel keys both sides and nothing past it is read, one with no
    // buffers is silence, and a key in the input's own buffers, played in place, is heard before the output is written.
    {
        const auto shaped = [&] (int shape, bool inPlace, const Stereo& sound, const Stereo& key) {
            Instance a;
            a.setup ({ { "Freq", 0.2 }, { "Env > Freq", 0.7 }, { "Env > Morph", 0.4 }, { "Env Attack", 0.2 }, { "Env Source", 1.0 } });
            Stereo buffers = sound, other = sound;
            for (size_t at = 0; at < sound.l.size(); at += 100)
            {
                const uint32_t n = (uint32_t) std::min<size_t> (100, sound.l.size() - at);
                float* ins[2] = { buffers.l.data() + at, buffers.r.data() + at };
                float* outs[2] = { inPlace ? ins[0] : other.l.data() + at, inPlace ? ins[1] : other.r.data() + at };
                float* keys[2] = { const_cast<float*> (key.l.data()) + at, const_cast<float*> (key.r.data()) + at };
                clap_audio_buffer inputs[2] {}, output {};
                inputs[0].data32 = ins, inputs[0].channel_count = 2, output.data32 = outs, output.channel_count = 2;
                inputs[1].data32 = shape == 0 ? nullptr : shape == 3 ? ins : keys; // 0 none, 1 mono, 2 stereo, 3 the input's own
                inputs[1].channel_count = shape == 1 ? 1 : 2;
                Events e;
                OutEvents ignored;
                clap_process p {};
                p.steady_time = -1, p.frames_count = n, p.audio_inputs = inputs, p.audio_inputs_count = 2;
                p.audio_outputs = &output, p.audio_outputs_count = 1, p.in_events = &e.in, p.out_events = &ignored.out;
                CHECK (a.plugin->process (a.plugin, &p) != CLAP_PROCESS_ERROR);
            }
            return inPlace ? buffers : other;
        };
        CHECK (same (shaped (0, false, in, beat), shaped (2, false, in, quiet)));
        const Stereo both { beat.l, beat.l }, besideNoise { beat.l, in.r };
        CHECK (same (shaped (1, false, in, besideNoise), shaped (2, false, in, both)) && ! same (shaped (2, false, in, besideNoise), shaped (2, false, in, both)));
        CHECK (same (shaped (3, true, in, beat), shaped (3, false, in, beat)) && same (shaped (2, true, in, beat), shaped (2, false, in, beat)));
        // A key gone bad for a block: nothing of it is heard but silence, and the hits after it are as with none.
        Stereo bad = beat, gap = beat;
        for (size_t i = 6000; i < 6100; ++i)
            bad.l[i] = i % 2 ? std::nanf ("") : INFINITY, gap.l[i] = bad.r[i] = gap.r[i] = 0.0f;
        const Stereo spoiled = shaped (2, false, in, bad), clean = shaped (2, false, in, gap);
        CHECK (std::all_of (spoiled.l.begin(), spoiled.l.end(), [] (float x) { return std::isfinite (x); }));
        float after = 0.0f;
        for (size_t i = 24000; i < in.l.size(); ++i)
            after = std::max ({ after, std::fabs (spoiled.l[i] - clean.l[i]), std::fabs (spoiled.r[i] - clean.r[i]) });
        CHECK (after < 1e-3f);
    }
    // A project keeps it; one at Input is saved as before there was a sidechain.
    {
        Instance a, b;
        Memory was, now;
        CHECK (a.state->save (a.plugin, &was.out));
        a.setup ({ { "Env Source", 1.0 } });
        CHECK (a.state->save (a.plugin, &now.out) && now.bytes.size() == was.bytes.size() + 8);
        CHECK (b.state->load (b.plugin, &now.in) && b.value ("Env Source") == 1.0);
        CHECK (b.state->load (b.plugin, &was.in) && b.value ("Env Source") == 0.0);
    }
    // The hits step a sequence under a silent input, and the plug-in asks to be run on: a host sleeps an effect by its
    // own input. With the input as the source it lets itself be put to sleep.
    for (const double source : { 0.0, 1.0 })
    {
        Instance a;
        a.setup ({ { "Sequence", 1 }, { "Inc Clock", 0 }, { "Env Trigger", 1 }, { "Trig Level", -20.0 }, { "Env Attack", 0.1 }, { "Env Release", 0.2 },
                   { "Env Source", source } });
        a.key = &quiet;
        a.run (quiet, 128);
        const int asked = processes;
        a.run (quiet, 128);
        CHECK ((processes > asked) == (source == 1.0));
        a.key = &beat;
        a.run (quiet, 128);
        a.key = &quiet;
        // Where the sequence stands now, by its sound: a twin that is stepped by hand says how many hits it took.
        const Stereo here = a.run (in, 128);
        int steps = -1;
        for (int taken = 0; taken <= 4 && steps < 0; ++taken)
        {
            Instance twin;
            twin.setup ({ { "Sequence", 1 }, { "Inc Clock", 0 }, { "Env Trigger", 1 }, { "Trig Level", -20.0 }, { "Env Attack", 0.1 }, { "Env Release", 0.2 },
                          { "Env Source", 1.0 } });
            for (int i = 0; i < taken; ++i)
                twin.setup ({ { "Inc", 1.0 } }, 0.1), twin.setup ({ { "Inc", 0.0 } }, 0.1);
            twin.setup ({}, 2.0);
            twin.key = &quiet;
            const Stereo there = twin.run (in, 128);
            double off = 0.0;
            for (size_t i = 24000; i < in.l.size(); ++i) off = std::max (off, (double) std::fabs (here.l[i] - there.l[i]));
            if (off < 1e-4) steps = taken;
        }
        CHECK (steps == (source == 1.0 ? 4 : 1)); // the hits, or the input's own start: the noise it is read by
    }
#endif
}

// A block that runs while a state loads, between two of the main thread's steps (as the audio thread may), hears the
// whole load, settled, or none of it: that block and every one after it are the same, to the bit, as with the load
// just before it or just after it. Before 0.3.9 a block after the load published its values but before it asked for
// the settle took them gliding, and the settle came a block late. The hook build runs a block at each step. Then again
// with a value a flush changed still waiting when the load starts: the block takes the load whole, or that value alone,
// or nothing yet (the value and the load both at the next block); before 0.3.9 the waiting value let a block take the
// loaded values with no settle. Then with a page edit to the bank waiting (Restore: F01 back to the factory's), which
// must not let a block take the bank while the load writes it. And a block that has read what is waiting but not yet
// the count when the load ends (the hook's step 100) takes the load whole. And all of it again for a preset, which
// glides to its values instead of settling. A state's bank (its filters and sequences) is part of the load: here its F01, the
// filter heard before it, and its F10, the one heard after, are not the factory's. Up to 0.3.9 the bank went in slot
// by slot before the values, so a block partway through it heard the state's F01 with the old values.
void testBlockInsideLoad (const clap_plugin_factory* hooked)
{
    const auto* shipped = factory;
    factory = hooked;
    std::vector<uint8_t> state; // far from what plays: another filter, morphed, quieter, and a bank of its own
    {
        Memory m;
        Instance s;
        s.setup ({ { "Filter", 1 }, { "Left Gain", -12.0 }, { "Right Gain", -9.0 }, { "Morph Offset", 40.0 } }, 0.01);
        s.setup ({ { "Filter", 10 }, { "Freq Offset", -30.0 }, { "Morph", 0.9 }, { "Output", -12.0 } }, 0.01);
        CHECK (s.state->save (s.plugin, &m.out));
        state = m.bytes;
    }
    const auto noise = whiteNoise (128 * 40, 0.5f, 7);
    for (const bool preset : { false, true })
    for (const int waiting : { 0, 1, 2 }) // nothing, a flush's value, a page edit to the bank
    {
        // `where` -1: the load, then the blocks; -2: a block, the load, the rest; -3: a block before the flush too;
        // -4: the load inside a block, after it read the flags (the hook's step 100); else a block at that step of the
        // load.
        auto run = [&] (int where, int* steps)
        {
            Instance a;
            PageInput input (a);
            if (waiting == 2) // F01 edited, and the page's Restore armed: its second push puts the factory's F01 back
            {
                a.setup ({ { "Filter", 1 }, { "Freq Offset", -30.0 } }, 0.01);
                CHECK (input (MELODEE_SCREEN_STEP, 1) && input (MELODEE_SCREEN_WHEEL, 16) && input (MELODEE_SCREEN_PUSH, 0));
            }
            size_t at = 0;
            std::vector<float> heard;
            auto block = [&] {
                const Stereo in { std::vector<float> (noise.l.begin() + (long) at, noise.l.begin() + (long) at + 128),
                                  std::vector<float> (noise.r.begin() + (long) at, noise.r.begin() + (long) at + 128) };
                at += 128;
                const auto o = a.run (in, 128);
                heard.insert (heard.end(), o.l.begin(), o.l.end());
                heard.insert (heard.end(), o.r.begin(), o.r.end());
            };
            for (int i = 0; i < 8; ++i)
                block();
            if (where == -3)
                block();
            if (waiting == 1)
            {
                Events edit;
                edit.param (0, a.id ("Morph"), 0.2);
                OutEvents told;
                a.params->flush (a.plugin, &edit.in, &told.out);
            }
            else if (waiting == 2)
                CHECK (input (MELODEE_SCREEN_PUSH, 0) && a.value ("Freq Offset") == 0.0);
            if (where == -2)
                block();
            auto load = [&] {
                if (preset)
                    CHECK (a.loadPreset ("wide-space"));
                else
                {
                    Memory m;
                    m.bytes = state;
                    CHECK (a.state->load (a.plugin, &m.in));
                    if (where == -1) // saved again before any block takes it: the state as it was loaded, bank and all
                    {
                        Memory again;
                        CHECK (a.state->save (a.plugin, &again.out) && again.bytes == state);
                    }
                }
            };
            if (where == -4)
            {
                bool loaded = false;
                loadPoint = [&] (int step) { if (step == 100 && ! loaded) loaded = true, load(); };
                block();
                loadPoint = nullptr;
                CHECK (loaded);
            }
            else
            {
                loadPoint = [&] (int step) {
                    if (step == 100) // a block's own (-4's)
                        return;
                    if (steps != nullptr) *steps = std::max (*steps, step);
                    if (step == where) block();
                };
                load();
                loadPoint = nullptr;
            }
            if (where == -1)
                block();
            for (int i = 0; i < 24; ++i)
                block();
            return heard;
        };
        int steps = 0;
        const auto loadFirst = run (-1, &steps), blockFirst = run (-2, nullptr), blockBefore = run (-3, nullptr);
        CHECK (steps == (preset ? 5 : 7)); // a state's three more: before its bank, partway through it, after it
        CHECK (loadFirst != blockFirst);
        CHECK ((waiting != 0) == (blockBefore != blockFirst) && loadFirst != blockBefore);
        // The load inside a block: with something waiting the block looked for it, and takes the load whole; with
        // nothing it took nothing, and the next block takes the load.
        CHECK (run (-4, nullptr) == (waiting != 0 ? loadFirst : blockFirst));
        for (int step = 1; step <= steps; ++step)
        {
            const auto heard = run (step, nullptr);
            const bool whole = heard == loadFirst, none = heard == blockFirst, held = heard == blockBefore;
            if (! whole && ! none && ! held)
                std::printf ("  a block at step %d of %d of a %s load%s heard part of it\n", step, steps, preset ? "preset" : "state",
                             waiting == 1 ? " (a value waiting)" : waiting == 2 ? " (a page edit waiting)" : "");
            CHECK (whole || none || held);
            CHECK (step != 1 || none);
            CHECK (step != steps || whole);
        }
    }
    factory = shipped;
}

// A block that runs while a page input is being written hears all of it or none of it. Copy puts the filter Filter
// picks into the first empty one (the bank) and picks that one (a value) in one input; a block run partway through
// hears neither, and the next block both. Were the input's writes not counted, a block there could take the new
// Filter before the copy was in the sound's bank: an empty filter.
void testBlockInsidePageEdit (const clap_plugin_factory* hooked)
{
    const auto* shipped = factory;
    factory = hooked;
    const auto noise = whiteNoise (128 * 40, 0.5f, 7);
    // `where` -1: the input, then the blocks; -2: a block, the input, the rest; else a block at that step of the input.
    auto run = [&] (int where, int* steps)
    {
        Instance a;
        a.setup ({ { "Filter", 1 }, { "Freq Offset", -30.0 } }, 0.01);
        PageInput in (a);
        CHECK (in (MELODEE_SCREEN_STEP, 1) && in (MELODEE_SCREEN_WHEEL, 15)); // FILTER, its Copy
        size_t at = 0;
        std::vector<float> heard;
        auto block = [&] {
            const Stereo in { std::vector<float> (noise.l.begin() + (long) at, noise.l.begin() + (long) at + 128),
                              std::vector<float> (noise.r.begin() + (long) at, noise.r.begin() + (long) at + 128) };
            at += 128;
            const auto o = a.run (in, 128);
            heard.insert (heard.end(), o.l.begin(), o.l.end());
            heard.insert (heard.end(), o.r.begin(), o.r.end());
        };
        for (int i = 0; i < 8; ++i)
            block();
        if (where == -2)
            block();
        loadPoint = [&] (int step) {
            if (step == 100) // a block's own
                return;
            if (steps != nullptr) *steps = std::max (*steps, step);
            if (step == where) block();
        };
        CHECK (in (MELODEE_SCREEN_PUSH, 0));
        loadPoint = nullptr;
        CHECK (a.value ("Filter") == cortex::factoryFilterCount + 1 && a.value ("Freq Offset") == -30.0);
        if (where == -1)
            block();
        for (int i = 0; i < 24; ++i)
            block();
        return heard;
    };
    int steps = 0;
    const auto inputFirst = run (-1, &steps), blockFirst = run (-2, nullptr);
    CHECK (steps == 2);
    CHECK (inputFirst != blockFirst);
    for (int step = 1; step <= steps; ++step)
    {
        const auto heard = run (step, nullptr);
        const bool whole = heard == inputFirst, none = heard == blockFirst;
        if (! whole && ! none)
            std::printf ("  a block at step %d of %d of a page input heard part of it\n", step, steps);
        CHECK (step != 1 || none);
        CHECK (step != steps || whole);
    }
    // And a page's edit to the bank reaches the sound: Restore (two pushes) puts the factory's F01 back, heard just as a
    // host setting back the one field it changed. Were the page's bank edits not handed over, the sound would keep the
    // edited F01.
    auto restore = [&] (bool page)
    {
        Instance a;
        a.setup ({ { "Filter", 1 }, { "Freq Offset", -30.0 } }, 0.01);
        PageInput in (a);
        CHECK (in (MELODEE_SCREEN_STEP, 1) && in (MELODEE_SCREEN_WHEEL, 16) && in (MELODEE_SCREEN_PUSH, 0)); // FILTER, Restore armed
        size_t at = 0;
        std::vector<float> heard;
        for (int i = 0; i < 33; ++i)
        {
            if (i == 8 && page)
                CHECK (in (MELODEE_SCREEN_PUSH, 0));
            else if (i == 8)
            {
                Events edit;
                edit.param (0, a.id ("Freq Offset"), 0.0);
                OutEvents told;
                a.params->flush (a.plugin, &edit.in, &told.out);
            }
            const Stereo block { std::vector<float> (noise.l.begin() + (long) at, noise.l.begin() + (long) at + 128),
                                 std::vector<float> (noise.r.begin() + (long) at, noise.r.begin() + (long) at + 128) };
            at += 128;
            const auto o = a.run (block, 128);
            heard.insert (heard.end(), o.l.begin(), o.l.end());
            heard.insert (heard.end(), o.r.begin(), o.r.end());
        }
        CHECK (a.value ("Freq Offset") == 0.0);
        return heard;
    };
    CHECK (restore (true) == restore (false));
    factory = shipped;
}

void testState()
{
    Memory m;
    {
        Instance a;
        a.setup ({ { "Filter", 10 }, { "Morph", 0.33 }, { "LFO Sync", 5 }, { "Env > Freq", -0.4 }, { "Output", -6.5 } }, 0.01);
        CHECK (a.state->save (a.plugin, &m.out));
    }
    Instance b;
    CHECK (b.state->load (b.plugin, &m.in));
    CHECK (b.value ("Filter") == 10 && std::fabs (b.value ("Morph") - 0.33) < 1e-6 && b.value ("LFO Sync") == 5
           && std::fabs (b.value ("Env > Freq") + 0.4) < 1e-6 && std::fabs (b.value ("Output") + 6.5) < 1e-6);
    // Another plug-in's state, or a cut-off one, is refused; one with fewer values (an older version) keeps the
    // defaults for the rest; an unknown id is passed over.
    Memory bad;
    bad.bytes = { 'A', 'N', 'V', 'L', 1, 0, 0, 0, 0, 0, 0, 0 };
    CHECK (! b.state->load (b.plugin, &bad.in));
    Memory cut;
    cut.bytes.assign (m.bytes.begin(), m.bytes.begin() + 20);
    CHECK (! b.state->load (b.plugin, &cut.in));
    Memory older;
    const uint32_t header[2] = { 1, 2 };
    const struct { uint32_t id; float value; } pairs[2] = { { cortex::ParamId::spread, 0.5f }, { 4000u, 1.0f } };
    older.bytes.insert (older.bytes.end(), { 'C', 'R', 'T', 'X' });
    older.bytes.insert (older.bytes.end(), (const uint8_t*) header, (const uint8_t*) header + sizeof (header));
    older.bytes.insert (older.bytes.end(), (const uint8_t*) pairs, (const uint8_t*) pairs + sizeof (pairs));
    CHECK (b.state->load (b.plugin, &older.in));
    CHECK (b.value ("Spread") == 0.5 && b.value ("Filter") == 1 && b.value ("Morph") == 0.0);

    // 0.1.0's state: its Cube (id 0) is the factory's filter for that cube.
    {
        Memory v1;
        const uint32_t head[2] = { 1, 2 };
        const struct { uint32_t id; float value; } old[2] = { { 0u, 9.0f }, { cortex::ParamId::morph, 0.25f } };
        v1.bytes.insert (v1.bytes.end(), { 'C', 'R', 'T', 'X' });
        v1.bytes.insert (v1.bytes.end(), (const uint8_t*) head, (const uint8_t*) head + sizeof (head));
        v1.bytes.insert (v1.bytes.end(), (const uint8_t*) old, (const uint8_t*) old + sizeof (old));
        Instance c;
        CHECK (c.state->load (c.plugin, &v1.in));
        CHECK (c.value ("Filter") == 10 && c.value ("Morph") == 0.25 && c.value ("Cube") == 10); // F10 Acid Twins
        // Such a project saved no bank: it opens with the factory's, as it always did, which now has F33 to F44 in it.
        char text[64];
        CHECK (c.params->value_to_text (c.plugin, c.id ("Filter"), 33.0, text, sizeof (text)) && std::string (text) == "F33 Low To High");
        CHECK (c.params->value_to_text (c.plugin, c.id ("Filter"), 45.0, text, sizeof (text)) && std::string (text) == "F45 --empty--");
    }
    // A project saved by 0.3.10, when the factory's filters ended at F32 (tests/state-0.3.10.bin: that release's own
    // build, after Filter 33, Cube 10, Freq Offset 20, Left Dist 6, Filter 9, Sequence 2): F33 is the filter its
    // owner made there and F34 on are empty, as saved, not what the factory now keeps in those places; and it saves
    // again to the very bytes. A filter's number means what it meant in the project.
    {
        Memory old;
        if (FILE* f = std::fopen ("tests/state-0.3.10.bin", "rb"))
        {
            uint8_t chunk[4096];
            for (size_t n; (n = std::fread (chunk, 1, sizeof (chunk), f)) > 0;)
                old.bytes.insert (old.bytes.end(), chunk, chunk + n);
            std::fclose (f);
        }
        CHECK (old.bytes.size() == 5412);
        Instance c;
        CHECK (c.state->load (c.plugin, &old.in));
        CHECK (c.value ("Filter") == 9 && c.value ("Sequence") == 2 && c.value ("Cube") == 9);
        Memory again;
        CHECK (c.state->save (c.plugin, &again.out) && again.bytes == old.bytes);
        char text[64];
        CHECK (c.params->value_to_text (c.plugin, c.id ("Filter"), 33.0, text, sizeof (text)) && std::string (text) == "F33 Acid Twins");
        for (int slot = 34; slot <= cortex::slotCount; ++slot)
        {
            char empty[32];
            std::snprintf (empty, sizeof (empty), "F%02d --empty--", slot);
            CHECK (c.params->value_to_text (c.plugin, c.id ("Filter"), slot, text, sizeof (text)) && std::string (text) == empty);
        }
        c.setup ({ { "Filter", 33 } }, 0.01);
        CHECK (c.value ("Cube") == 10 && c.value ("Freq Offset") == 20 && c.value ("Left Dist") == 6);
        // Restore on the page (pushed twice) puts the factory's filter in a place: for F33 to F44 of such a project that
        // is the later filter the factory now keeps there (before 0.4.0 it emptied the slot). It is how an older
        // project takes the later filters in.
        {
            PageInput in (c);
            CHECK (in (MELODEE_SCREEN_STEP, 1) && in (MELODEE_SCREEN_WHEEL, 16) && in (MELODEE_SCREEN_PUSH, 0) && in (MELODEE_SCREEN_PUSH, 0));
            CHECK (c.value ("Cube") == 17 && c.value ("Freq Offset") == 0 && c.value ("Left Dist") == -30);
            CHECK (c.params->value_to_text (c.plugin, c.id ("Filter"), 33.0, text, sizeof (text)) && std::string (text) == "F33 Low To High");
            CHECK (c.params->value_to_text (c.plugin, c.id ("Filter"), 34.0, text, sizeof (text)) && std::string (text) == "F34 --empty--");
        }
        // A plug-in opened fresh has the factory's filters there, and the six later cubes among the edit filter's.
        Instance fresh;
        CHECK (fresh.params->value_to_text (fresh.plugin, fresh.id ("Filter"), 33.0, text, sizeof (text)) && std::string (text) == "F33 Low To High");
        CHECK (fresh.params->value_to_text (fresh.plugin, fresh.id ("Filter"), 44.0, text, sizeof (text)) && std::string (text) == "F44 Driven Box");
        CHECK (fresh.params->value_to_text (fresh.plugin, fresh.id ("Filter"), 45.0, text, sizeof (text)) && std::string (text) == "F45 --empty--");
        double v = 0.0;
        CHECK (fresh.params->text_to_value (fresh.plugin, fresh.id ("Cube"), "Speaker Box", &v) && v == 22.0);
        clap_param_info info {};
        for (uint32_t i = 0; i < fresh.params->count (fresh.plugin); ++i)
            if (fresh.params->get_info (fresh.plugin, i, &info) && info.id == fresh.id ("Cube"))
                break;
        CHECK (info.id == fresh.id ("Cube") && info.min_value == 0.0 && info.max_value == (double) cortex::cubeCount);
        // And a state of this version, the later cubes in filters of its own (the first, one from the middle and the
        // last of them), comes back whole and saves again to the same bytes.
        Memory now;
        fresh.setup ({ { "Filter", 60 }, { "Cube", 22 }, { "Morph Gain", 5 }, { "Filter", 61 }, { "Cube", 17 }, { "Filter", 62 }, { "Cube", 20 },
                       { "Filter", 39 } }, 0.01);
        CHECK (fresh.state->save (fresh.plugin, &now.out));
        Instance back;
        CHECK (back.state->load (back.plugin, &now.in));
        CHECK (back.value ("Filter") == 39 && back.value ("Cube") == 19 && back.value ("Morph Gain") == 5 && back.value ("Morph Offset") == 50);
        Memory nowAgain;
        CHECK (back.state->save (back.plugin, &nowAgain.out) && nowAgain.bytes == now.bytes);
        CHECK (back.params->value_to_text (back.plugin, back.id ("Filter"), 60.0, text, sizeof (text)) && std::string (text) == "F60 Speaker Box");
        CHECK (back.params->value_to_text (back.plugin, back.id ("Filter"), 61.0, text, sizeof (text)) && std::string (text) == "F61 Low To High");
        CHECK (back.params->value_to_text (back.plugin, back.id ("Filter"), 62.0, text, sizeof (text)) && std::string (text) == "F62 Peak Sweep");
        back.setup ({ { "Filter", 60 } }, 0.01);
        CHECK (back.value ("Cube") == 22 && back.value ("Morph Gain") == 5);
    }
    // The bank and the sequences go with the state: an edited filter, a copied one, a sequence programmed; a state
    // cut off inside them is refused and changes nothing.
    {
        Memory bank;
        {
            Instance a;
            a.setup ({ { "Filter", 60 }, { "Cube", 13 }, { "Freq Offset", 25 }, { "Right Dist", 12 }, { "Filter", 9 }, { "Sequence", 12 } }, 0.01);
            PageInput in (a);
            // SEQ (two groups on), Sequence 12 empty: Add Step twice (the filter Filter picks, F09), then the first
            // step made a Halt: its choices are the filters in use (the factory's and F60), then Pause, Halt.
            CHECK (in (MELODEE_SCREEN_STEP, 1) && in (MELODEE_SCREEN_STEP, 1));
            CHECK (in (MELODEE_SCREEN_PUSH, 0) && in (MELODEE_SCREEN_PUSH, 0));
            CHECK (in (MELODEE_SCREEN_WHEEL, -5) && in (MELODEE_SCREEN_PUSH, 0)); // editing step 1, on F09 (choice 8)
            CHECK (in (MELODEE_SCREEN_WHEEL, cortex::factoryFilterCount + 1 + 1 - 8) && in (MELODEE_SCREEN_PUSH, 0));
            CHECK (a.state->save (a.plugin, &bank.out));
        }
        // Sequence 12 as saved: two steps, Halt then F09.
        const auto seqs = std::search (bank.bytes.begin(), bank.bytes.end(), std::begin ("SEQS"), std::begin ("SEQS") + 4);
        CHECK (seqs != bank.bytes.end());
        if (seqs != bank.bytes.end())
        {
            const size_t at = (size_t) (seqs - bank.bytes.begin()) + 12 + 11 * (1 + cortex::maxSteps);
            CHECK (bank.bytes[at] == 2 && bank.bytes[at + 1] == cortex::stepHalt && bank.bytes[at + 2] == 9);
        }
        Instance b;
        CHECK (b.state->load (b.plugin, &bank.in));
        Memory again;
        CHECK (b.state->save (b.plugin, &again.out) && again.bytes == bank.bytes); // all of it, back as it was
        b.setup ({ { "Filter", 60 } }, 0.01);
        CHECK (b.value ("Cube") == 13 && b.value ("Freq Offset") == 25 && b.value ("Right Dist") == 12);
        char text[64];
        CHECK (b.params->value_to_text (b.plugin, b.id ("Filter"), 60.0, text, sizeof (text)) && std::string (text) == "F60 Metal Plate");
        Memory cut;
        cut.bytes.assign (bank.bytes.begin(), bank.bytes.end() - 40);
        Instance c;
        c.setup ({ { "Filter", 60 } }, 0.01);
        CHECK (! c.state->load (c.plugin, &cut.in));
        CHECK (c.value ("Cube") == 0 && c.params->value_to_text (c.plugin, c.id ("Filter"), 60.0, text, sizeof (text)) && std::string (text) == "F60 --empty--");
    }

    // A state loaded into a running plug-in (as Melodee opens a project: activate, then load) sounds at once as it was
    // saved, the same to the bit as one loaded before activation, not gliding in from the defaults.
    Memory saved;
    {
        Instance a;
        a.setup ({ { "Glide", 1.0 }, { "Morph", 1.0 }, { "Freq", 0.0 }, { "Transform", 1.0 }, { "Filter", 8 }, { "Output", -24.0 }, { "Mix", 0.5 },
                   { "Spread", 0.5 }, { "LFO > Freq", 0.3 } }, 0.01);
        CHECK (a.state->save (a.plugin, &saved.out));
    }
    const Stereo x = loop (48000.0, 1.0);
    Instance running;
    Memory first; // a stream of its own (a copied Memory's streams would still read the original)
    first.bytes = saved.bytes;
    CHECK (running.state->load (running.plugin, &first.in));
    const Stereo heard = running.run (x, 128);
    Instance before;
    before.plugin->stop_processing (before.plugin);
    before.plugin->deactivate (before.plugin);
    Memory second;
    second.bytes = saved.bytes;
    CHECK (before.state->load (before.plugin, &second.in));
    CHECK (before.plugin->activate (before.plugin, 48000.0, 1, 4096) && before.plugin->start_processing (before.plugin));
    const Stereo expected = before.run (x, 128);
    CHECK (heard.l == expected.l && heard.r == expected.r);
}

struct Listed { std::string name, key; bool ours = false; uint32_t flags = 0; };
std::vector<Listed> listPresets()
{
    std::vector<Listed> out;
    const auto* f = static_cast<const clap_preset_discovery_factory*> (entry->get_factory (CLAP_PRESET_DISCOVERY_FACTORY_ID));
    CHECK (f != nullptr && entry->get_factory (CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT) == (const void*) f);
    if (f == nullptr || f->count (f) != 1)
        return out;
    const auto* d = f->get_descriptor (f, 0);
    struct Index
    {
        std::vector<clap_preset_discovery_location> found;
        clap_preset_discovery_indexer indexer {};
    } index;
    index.indexer = { CLAP_VERSION, "tests", "", "", "1", &index,
                      [] (const clap_preset_discovery_indexer*, const clap_preset_discovery_filetype*) { return true; },
                      [] (const clap_preset_discovery_indexer* i, const clap_preset_discovery_location* l) {
                          static_cast<Index*> (i->indexer_data)->found.push_back (*l);
                          return true;
                      },
                      [] (const clap_preset_discovery_indexer*, const clap_preset_discovery_soundpack*) { return true; },
                      [] (const clap_preset_discovery_indexer*, const char*) -> const void* { return nullptr; } };
    const auto* provider = f->create (f, &index.indexer, d->id);
    CHECK (provider != nullptr && provider->init (provider));
    if (provider == nullptr)
        return out;
    CHECK (index.found.size() == 1 && index.found[0].kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN);
    clap_preset_discovery_metadata_receiver r {};
    r.receiver_data = &out;
    auto list = [] (const clap_preset_discovery_metadata_receiver* r) -> std::vector<Listed>& { return *static_cast<std::vector<Listed>*> (r->receiver_data); };
    static std::vector<Listed>& (*of) (const clap_preset_discovery_metadata_receiver*) = list;
    r.on_error = [] (const clap_preset_discovery_metadata_receiver*, int32_t, const char*) { CHECK (false); };
    r.begin_preset = [] (const clap_preset_discovery_metadata_receiver* r, const char* name, const char* key) {
        of (r).push_back ({ name ? name : "", key ? key : "" });
        return true;
    };
    r.add_plugin_id = [] (const clap_preset_discovery_metadata_receiver* r, const clap_universal_plugin_id* id) {
        of (r).back().ours = std::string (id->abi) == "clap" && std::string (id->id) == "com.hdslave.cortex-filter";
    };
    r.set_soundpack_id = [] (const clap_preset_discovery_metadata_receiver*, const char*) {};
    r.set_flags = [] (const clap_preset_discovery_metadata_receiver* r, uint32_t flags) { of (r).back().flags = flags; };
    r.add_creator = [] (const clap_preset_discovery_metadata_receiver*, const char*) {};
    r.set_description = [] (const clap_preset_discovery_metadata_receiver*, const char*) {};
    r.set_timestamps = [] (const clap_preset_discovery_metadata_receiver*, clap_timestamp, clap_timestamp) {};
    r.add_feature = [] (const clap_preset_discovery_metadata_receiver*, const char*) {};
    r.add_extra_info = [] (const clap_preset_discovery_metadata_receiver*, const char*, const char*) {};
    CHECK (provider->get_metadata (provider, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, &r));
    provider->destroy (provider);
    return out;
}

void testPresets()
{
    const auto listed = listPresets();
    CHECK (listed.size() == cortex::presetCount);
    Instance a;
    for (size_t i = 0; i < listed.size(); ++i)
    {
        CHECK (listed[i].ours && (listed[i].flags & CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT));
        CHECK (listed[i].key == cortex::presetTable[i].key && listed[i].name == cortex::presetTable[i].name);
        const int before = presetsLoaded;
        CHECK (a.loadPreset (listed[i].key.c_str()) && presetsLoaded == before + 1);
        float expect[cortex::paramCount];
        cortex::presetValuesOf (cortex::presetTable[i], expect);
        static const cortex::Store factory;
        const int slot = (int) expect[cortex::paramIndex (cortex::ParamId::filter)];
        for (int f = 0; f < cortex::fieldCount; ++f) // the edit filter's fields: the filter the preset picks
            expect[cortex::paramIndex (cortex::fieldParam (f))] = factory.field (slot, f);
        bool same = true;
        for (uint32_t p = 0; p < cortex::paramCount; ++p)
        {
            double v = 0.0;
            a.params->get_value (a.plugin, cortex::paramTable[p].id, &v);
            same &= (float) v == expect[p];
        }
        CHECK (same);
    }
    const int errors = presetErrors;
    CHECK (! a.loadPreset ("no-such-preset") && presetErrors == errors + 1);
}

// The sound's response against the screen's: the impulse's spectrum at 40 frequencies is the response morph.h works
// out for the same cube, point, Emphasis and rate, within 0.05 dB (where the response is above -50 dB).
void testResponse()
{
    struct Case { int cube; cortex::Position p; float emphasis; double rate; };
    const Case cases[] = {
        { 0, { 0.0f, 0.5556f, 0.0f }, 0.0f, 48000.0 }, { 0, { 0.7f, 0.3f, 0.8f }, 0.5f, 48000.0 }, { 1, { 0.2f, 0.6f, 0.5f }, 0.0f, 44100.0 },
        { 2, { 0.3f, 0.5f, 0.6f }, 0.0f, 48000.0 }, { 3, { 0.8f, 0.4f, 0.2f }, -0.5f, 96000.0 }, { 4, { 0.5f, 0.5f, 0.5f }, 0.0f, 48000.0 },
        { 5, { 0.4f, 0.5f, 0.3f }, 0.0f, 48000.0 }, { 6, { 0.6f, 0.4f, 0.7f }, 0.3f, 44100.0 }, { 7, { 0.5f, 0.7f, 0.2f }, 0.0f, 48000.0 },
        { 8, { 0.9f, 0.5f, 0.6f }, 0.0f, 48000.0 }, { 9, { 0.3f, 0.45f, 0.9f }, 0.2f, 48000.0 }, { 10, { 0.5f, 0.5f, 0.5f }, 0.0f, 96000.0 },
        { 11, { 0.35f, 0.6f, 0.4f }, 0.0f, 48000.0 }, { 12, { 0.5f, 0.6f, 0.3f }, 0.0f, 48000.0 }, { 13, { 0.7f, 0.5f, 0.5f }, 0.0f, 48000.0 },
        { 14, { 0.4f, 0.5f, 0.8f }, 0.0f, 48000.0 }, { 15, { 0.5f, 0.6f, 0.4f }, 0.0f, 48000.0 },
        // The six later cubes, each through the factory's filter that is it as it is. Steep Wall with Emphasis up as
        // well: Emphasis leaves that cube alone, in the sound as on the screen.
        { 16, { 0.3f, 0.55f, 0.6f }, 0.4f, 48000.0 }, { 17, { 0.4f, 0.5f, 0.5f }, 0.0f, 44100.0 }, { 18, { 0.2f, 0.5f, 0.7f }, 0.6f, 48000.0 },
        { 18, { 0.9f, 0.4f, 1.0f }, 0.0f, 96000.0 }, { 19, { 0.1f, 0.6f, 0.8f }, 0.0f, 48000.0 }, { 20, { 0.5f, 0.5f, 1.0f }, 0.0f, 48000.0 },
        { 21, { 0.7f, 0.5f, 0.6f }, -0.4f, 44100.0 },
    };
    for (const Case& c : cases)
    {
        Instance a (c.rate);
        const auto h = impulseResponse (a, { { "Filter", cortex::plainFilterOf (c.cube) }, { "Morph", c.p.x }, { "Freq", c.p.y }, { "Transform", c.p.z }, { "Emphasis", c.emphasis },
                                             { "Glide", 0.0 } },
                                        (size_t) (c.rate * 5.5));
        cortex::Design d;
        cortex::design (cortex::cubeTable (c.cube), c.p, c.emphasis, (float) c.rate, d);
        double worst = 0.0;
        for (int i = 0; i < 40; ++i)
        {
            const double hz = 25.0 * std::pow (16000.0 / 25.0, i / 39.0);
            const double expect = cortex::responseDb (d, (float) hz, (float) c.rate);
            if (expect < -50.0)
                continue;
            worst = std::max (worst, std::fabs (spectrumDb (h, hz, c.rate) - expect));
        }
        if (worst > 0.05)
            std::printf ("  cube %d at (%g, %g, %g), %g Hz: %g dB off the screen's response\n", c.cube, c.p.x, c.p.y, c.p.z, c.rate, worst);
        CHECK (worst <= 0.05);
    }
}

// Known filters, measured with no help from morph.h: Low To Band at its corner with Freq for 1 kHz is a 2-pole
// Butterworth low pass, High To Band the high pass (the textbook responses through the bilinear transform, prewarped
// to 1 kHz); Vowels A E O U at A peaks at the vowel's first two formants.
double butterworthDb (double hz, double cutoff, double rate, bool high)
{
    const double w = std::tan (M_PI * hz / rate) / std::tan (M_PI * cutoff / rate), w2 = w * w;
    const double denominator = (1.0 - w2) * (1.0 - w2) + 2.0 * w2;
    return 10.0 * std::log10 ((high ? w2 * w2 : 1.0) / denominator);
}

void testKnownFilters()
{
    const double y1k = 5.0 / 9.0; // Freq for a ratio of 1 between 1/32 and 16
    for (int cube : { 0, 1 })
    {
        Instance a;
        const auto h = impulseResponse (a, { { "Filter", cube + 1 }, { "Morph", 0 }, { "Freq", y1k }, { "Transform", 0 }, { "Glide", 0.0 } }, 48000);
        NEAR (spectrumDb (h, 1000.0, 48000.0), -3.01, 0.02);
        for (double hz : { 30.0, 100.0, 300.0, 2000.0, 5000.0, 10000.0, 15000.0 })
            NEAR (spectrumDb (h, hz, 48000.0), butterworthDb (hz, 1000.0, 48000.0, cube == 1), 0.02);
    }
    {
        Instance a;
        const auto h = impulseResponse (a, { { "Filter", 3 }, { "Morph", 0 }, { "Freq", 0.5 }, { "Transform", 0 }, { "Glide", 0.0 } }, 48000);
        auto peakNear = [&] (double hz) {
            double best = -1e9, at = 0.0;
            for (double f = hz * 0.8; f <= hz * 1.2; f *= 1.005)
            {
                const double v = spectrumDb (h, f, 48000.0);
                if (v > best)
                    best = v, at = f;
            }
            return at;
        };
        NEAR (peakNear (650.0), 650.0, 650.0 * 0.06);
        NEAR (peakNear (1080.0), 1080.0, 1080.0 * 0.06);
        CHECK (spectrumDb (h, 650.0, 48000.0) > spectrumDb (h, 850.0, 48000.0) + 6.0); // a peak, not a slope
    }
}

// The same input and changes give the same output, to the bit, in any block size.
void testBlockSizes()
{
    const Stereo x = loop (48000.0, 1.75);
    std::vector<Change> changes;
    {
        Instance probe;
        changes = { { 0, probe.id ("Filter"), 7 }, { 0, probe.id ("LFO > Morph"), 0.8 }, { 0, probe.id ("LFO Sync"), 7 }, { 0, probe.id ("Env > Freq"), 0.6 },
                    { 0, probe.id ("Spread"), 0.4 }, { 0, probe.id ("Drive"), 6 }, { 5003, probe.id ("Filter"), 12 }, { 9001, probe.id ("Mix"), 0.5 },
                    { 20000, probe.id ("Freq"), 0.2 }, { 33333, probe.id ("Emphasis"), 0.7 }, { 47999, probe.id ("Drive"), 0 },
                    // The sequencer: Acid Steps on sixteenths with a bar's Reset, the envelope on Dec, a gate, Deep Acid
                    // distorted harder and faded slower, a Fade step put in.
                    { 50000, probe.id ("Filter"), 17 }, { 50000, probe.id ("Left Dist"), 24 }, { 50000, probe.id ("Exit Fade"), 0.3 },
                    { 50001, probe.id ("Sequence"), 5 }, { 50001, probe.id ("Inc Clock"), 11 }, { 50001, probe.id ("Reset Clock"), 1 },
                    { 51111, probe.id ("Env Trigger"), 2 }, { 51111, probe.id ("Trig Level"), -24 }, { 60000, probe.id ("Inc"), 1 },
                    { 60100, probe.id ("Inc"), 0 }, { 61000, probe.id ("Xform > Dist"), 1 } };
    }
    Stereo reference;
    for (uint32_t block : { 128u, 1u, 3u, 8u, 64u, 333u, 1024u, 4096u })
    {
        Instance a (48000.0, 4096);
        const Stereo o = a.run (x, block, changes);
        if (block == 128)
            reference = o;
        else
        {
            const bool same = std::memcmp (o.l.data(), reference.l.data(), o.l.size() * 4) == 0 && std::memcmp (o.r.data(), reference.r.data(), o.r.size() * 4) == 0;
            if (! same)
                std::printf ("  block %u differs\n", block);
            CHECK (same);
        }
    }
}

// Mix 0 is the input to the bit; a mono input is heard on both sides; no input at all is silence; the input and
// output may be the same buffers.
void testRouting()
{
    const Stereo x = loop (48000.0, 1.0);
    {
        Instance a;
        a.setup ({ { "Mix", 0.0 }, { "Filter", 10 }, { "Drive", 12 } }, 1.0);
        const Stereo o = a.run (x, 128);
        CHECK (o.l == x.l && o.r == x.r);
    }
    {
        Instance a;
        a.setup ({ { "Filter", 3 }, { "Morph", 0.3 } });
        const Stereo o = a.run (x, 128, {}, 1);
        CHECK (o.l == o.r);
        CHECK (std::any_of (o.l.begin(), o.l.end(), [] (float v) { return std::fabs (v) > 1e-3f; }));
    }
    {
        Instance a;
        const Stereo o = a.run (x, 128, {}, 0);
        CHECK (std::all_of (o.l.begin(), o.l.end(), [] (float v) { return v == 0.0f; }) && std::all_of (o.r.begin(), o.r.end(), [] (float v) { return v == 0.0f; }));
    }
    {
        Instance a, b;
        a.setup ({ { "Filter", 12 }, { "Spread", 0.7 }, { "LFO > Freq", 0.5 } });
        b.setup ({ { "Filter", 12 }, { "Spread", 0.7 }, { "LFO > Freq", 0.5 } });
        const Stereo apart = a.run (x, 128);
        Stereo buffer = x;
        for (size_t at = 0; at < buffer.l.size(); at += 128) // the same buffers in and out
        {
            const uint32_t n = (uint32_t) std::min<size_t> (128, buffer.l.size() - at);
            float* chans[2] = { buffer.l.data() + at, buffer.r.data() + at };
            clap_audio_buffer io {};
            io.data32 = chans, io.channel_count = 2;
            clap_event_transport tr {};
            tr.header = { sizeof (tr), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0 };
            tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_IS_PLAYING;
            tr.tempo = 120.0;
            tr.song_pos_beats = (clap_beattime) std::llround ((double) (b.played + at) * 2.0 / 48000.0 * (double) CLAP_BEATTIME_FACTOR);
            Events none;
            OutEvents ignored;
            clap_process p {};
            p.frames_count = n, p.transport = &tr, p.audio_inputs = &io, p.audio_inputs_count = 1, p.audio_outputs = &io, p.audio_outputs_count = 1;
            p.in_events = &none.in, p.out_events = &ignored.out;
            CHECK (b.plugin->process (b.plugin, &p) == CLAP_PROCESS_CONTINUE);
        }
        CHECK (buffer.l == apart.l && buffer.r == apart.r);
        CHECK (apart.l != apart.r); // Spread: two filters
    }
}

// Abuse: random settings changed every 64 frames, loud noise, full Drive, Emphasis and Output, the fastest LFO at
// full depth: the output stays finite and under 2.
void testExtremes()
{
    std::mt19937 random (11);
    for (int run = 0; run < 6; ++run)
    {
        Instance a;
        std::vector<Change> changes;
        const Stereo x = whiteNoise (48000 * 2, run < 3 ? 1.0f : 4.0f, (uint32_t) run);
        for (uint64_t at = 0; at < x.l.size(); at += 64)
            for (int k = 0; k < 3; ++k)
            {
                const auto& p = cortex::paramTable[random() % cortex::paramCount];
                std::uniform_real_distribution<double> any (p.min, p.max);
                changes.push_back ({ at, p.id, run % 2 == 0 ? any (random) : (random() % 2 ? p.max : p.min) });
            }
        changes.push_back ({ 0, a.id ("LFO Rate"), 1.0 });
        changes.push_back ({ 0, a.id ("Emphasis"), 1.0 });
        const Stereo o = a.run (x, 128, changes);
        bool ok = true;
        for (size_t i = 0; i < o.l.size(); ++i)
            ok &= std::isfinite (o.l[i]) && std::isfinite (o.r[i]) && std::fabs (o.l[i]) <= 2.0f && std::fabs (o.r[i]) <= 2.0f;
        CHECK (ok);
        // Then silence: it rings down to nothing.
        const Stereo quiet = a.run (Stereo { std::vector<float> (48000 * 25, 0.0f), std::vector<float> (48000 * 25, 0.0f) }, 128);
        CHECK (std::fabs (quiet.l.back()) < 1e-5f && std::fabs (quiet.r.back()) < 1e-5f);
    }
}

// The largest difference between two renders.
float maxDifference (const Stereo& a, const Stereo& b, size_t from = 0)
{
    float m = 0.0f;
    for (size_t i = from; i < a.l.size() && i < b.l.size(); ++i)
        m = std::max ({ m, std::fabs (a.l[i] - b.l[i]), std::fabs (a.r[i] - b.r[i]) });
    return m;
}

Stereo slice (const Stereo& x, size_t from, size_t frames)
{
    Stereo s;
    s.l.assign (x.l.begin() + (long) from, x.l.begin() + (long) (from + frames));
    s.r.assign (x.r.begin() + (long) from, x.r.begin() + (long) (from + frames));
    return s;
}

// The sequencer through a gap in the process calls while the song plays on, as Melodee's idle gate makes one (it lets
// an effect sleep after half a second of silence): Vowel Walk on a phrase with a bar's rest across its Reset sounds
// after the rest as it does with the rest played through. A loop one Reset long (the song back at the bar's start
// each time round) starts the sequence again each time: every pass sounds as the one before.
void testSequencerGaps()
{
    const Stereo phrase = loop (48000.0, 9.0);
    {
        Instance through, gapped;
        for (Instance* a : { &through, &gapped })
        {
            CHECK (a->loadPreset ("vowel-walk"));
            a->run (slice (phrase, 0, 144000), 128); // beats 0-6
        }
        through.run (Stereo { std::vector<float> (96000, 0.0f), std::vector<float> (96000, 0.0f) }, 128); // the rest, beats 6-10
        gapped.played += 96000; // the rest asleep: no process calls
        const Stereo a = through.run (slice (phrase, 240000, 192000), 128), b = gapped.run (slice (phrase, 240000, 192000), 128);
        const float apart = maxDifference (a, b, 48000); // from beat 11, past the first change after the rest
        if (apart >= 1e-3f)
            std::printf ("  after a rest asleep: %g from the rest played through\n", (double) apart);
        CHECK (apart < 1e-3f);
    }
    {
        Instance a;
        a.setup ({ { "Sequence", 1 }, { "Inc Clock", 7 }, { "Reset Clock", 1 } }, 0.3);
        const Stereo bar = slice (phrase, 0, 96000);
        std::vector<Stereo> passes;
        for (int pass = 0; pass < 4; ++pass)
        {
            a.played = 0;
            passes.push_back (a.run (bar, 128));
        }
        for (int pass = 2; pass < 4; ++pass) // (the first came in from the silence before it, with no change of filter)
        {
            const float apart = maxDifference (passes[pass], passes[pass - 1]);
            if (apart >= 1e-3f)
                std::printf ("  a loop one Reset long: pass %d is %g from the one before\n", pass + 1, (double) apart);
            CHECK (apart < 1e-3f);
        }
    }
}

// hdslaveOS's idle gate for an effect (src/melodee/plugin/idle_gate.h, as plugin_rack.cpp and clap_instance.cpp run
// it): before each block the plug-in is skipped once its input and output have been under -100 dB for half a second,
// or for the tail it reports when that is longer, at most 10 s (this one's 11 s tail: 10 s), unless the block's input
// is louder or the plug-in asked to be run (request_process: the host clears the wish as a block starts, so one asked
// for during a block runs the next). Skipped, it is not called at all: it hears no transport and gives silence. The
// song moves on regardless. What woke it counts it quiet again from that block. hdslaveOS from 0.8.3-hdslave.4, as the
// model has it unless told otherwise:
// - `transportWakes`: a sleeping plug-in is also run for the one block in which the transport starts, stops or jumps
//   (a locate, the loop going round), its place off by more than a 64th note from where the block before led;
// - `countsSleep`: steady_time counts the frames it slept, and those of `bypassed` blocks (a bypassed slot, a frozen
//   track: not run at all, nor woken, their input passed by); in every build before, it stood still;
// - the song's loop, on Song with its loop braced, told while it plays (CLAP_TRANSPORT_IS_LOOP_ACTIVE).
struct GatedHost
{
    clap_host host;
    bool asked = false, transportWakes = true, countsSleep = true;
    std::function<bool (uint64_t)> bypassed; // the blocks (by their first frame) the plug-in is bypassed for
    GatedHost()
        : host { CLAP_VERSION, this, "Cortex Filter gated test host", "tests", "", "1", hostExtension, [] (const clap_host*) {},
                 [] (const clap_host* h) { static_cast<GatedHost*> (h->host_data)->asked = true; }, [] (const clap_host*) {} }
    {
    }
};
struct SongAt
{
    bool playing;
    double beats, bpm = 120.0;
    bool looping = false; // the loop told, from loopStart to loopEnd (beats)
    double loopStart = 0.0, loopEnd = 0.0;
};
// `in` through `a` in 128-frame blocks, the song as `song` tells it at each block's first frame; with `gate` (the
// host `a` was made with), through the idle gate, `skipped` counting the blocks it slept.
// `a.key` is the sidechain (its silence or not says nothing to the gate, as in hdslaveOS); `changes` wake it, as a knob does.
Stereo hosted (Instance& a, const Stereo& in, const std::function<SongAt (uint64_t)>& song, GatedHost* gate, int* skipped = nullptr,
               const std::vector<Change>& changes = {})
{
    const size_t frames = in.l.size();
    Stereo o { std::vector<float> (frames, 0.0f), std::vector<float> (frames, 0.0f) };
    const auto* tail = static_cast<const clap_plugin_tail*> (a.plugin->get_extension (a.plugin, CLAP_EXT_TAIL));
    const double span = std::max (0.5, std::min (tail != nullptr ? (double) tail->get (a.plugin) / a.rate : 0.0, 10.0)); // IdleGate::set_tail
    const uint32_t needed = (uint32_t) std::lround (span * a.rate);
    uint32_t quiet = 0;
    uint64_t steady = 0;
    auto loud = [] (const float* l, const float* r, size_t n) {
        for (size_t i = 0; i < n; ++i)
            if (std::fabs (l[i]) > 1e-5f || std::fabs (r[i]) > 1e-5f)
                return true;
        return false;
    };
    OutEvents ignored;
    SongAt before { false, 0.0 };
    for (size_t at = 0; at < frames; at += 128)
    {
        const uint32_t n = (uint32_t) std::min<size_t> (128, frames - at);
        float* ins[2] = { const_cast<float*> (in.l.data()) + at, const_cast<float*> (in.r.data()) + at };
        float* outs[2] = { o.l.data() + at, o.r.data() + at };
        const SongAt now = song (at);
        // Started, stopped, or more than a 64th note from where the last block's frames took the song.
        const double expected = before.playing ? before.beats + 128.0 * before.bpm / 60.0 / a.rate : before.beats;
        const bool changed = at > 0 && (now.playing != before.playing || (now.playing && std::fabs (now.beats - expected) > 1.0 / 16.0));
        before = now;
        if (gate != nullptr && gate->bypassed && gate->bypassed (at))
        {
            std::copy (ins[0], ins[0] + n, outs[0]), std::copy (ins[1], ins[1] + n, outs[1]);
            if (gate->countsSleep)
                steady += n;
            continue;
        }
        if (gate != nullptr)
        {
            const bool turned = std::any_of (changes.begin(), changes.end(), [&] (const Change& c) { return c.frame >= at && c.frame < at + n; });
            const bool waking = gate->asked || turned || loud (ins[0], ins[1], n) || (changed && gate->transportWakes);
            if (waking)
                quiet = 0;
            if (! waking && quiet >= needed)
            {
                if (skipped != nullptr)
                    ++*skipped;
                if (gate->countsSleep)
                    steady += n;
                continue;
            }
            gate->asked = false;
        }
        clap_event_transport tr {};
        tr.header = { sizeof (tr), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0 };
        tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | (now.playing ? CLAP_TRANSPORT_IS_PLAYING : 0);
        tr.tempo = now.bpm;
        tr.song_pos_beats = (clap_beattime) std::llround (now.beats * (double) CLAP_BEATTIME_FACTOR);
        if (now.playing && now.looping)
        {
            tr.flags |= CLAP_TRANSPORT_IS_LOOP_ACTIVE;
            tr.loop_start_beats = (clap_beattime) std::llround (now.loopStart * (double) CLAP_BEATTIME_FACTOR);
            tr.loop_end_beats = (clap_beattime) std::llround (now.loopEnd * (double) CLAP_BEATTIME_FACTOR);
        }
        Events e;
        for (const auto& c : changes)
            if (c.frame >= at && c.frame < at + n)
                e.param ((uint32_t) (c.frame - at), c.id, c.value);
        clap_audio_buffer inputs[2] {}, output {};
        inputs[0].data32 = ins, inputs[0].channel_count = 2;
        float* keys[2] = {};
        if (a.key != nullptr)
            keys[0] = const_cast<float*> (a.key->l.data()) + at, keys[1] = const_cast<float*> (a.key->r.data()) + at;
        inputs[1].data32 = keys, inputs[1].channel_count = 2;
        output.data32 = outs, output.channel_count = 2;
        clap_process p {};
        p.steady_time = (int64_t) steady;
        p.frames_count = n;
        p.transport = &tr;
        p.audio_inputs = inputs;
        p.audio_inputs_count = a.key != nullptr ? 2 : 1;
        p.audio_outputs = &output;
        p.audio_outputs_count = 1;
        p.in_events = &e.in;
        p.out_events = &ignored.out;
        CHECK (a.plugin->process (a.plugin, &p) != CLAP_PROCESS_ERROR);
        steady += n;
        if (gate != nullptr)
            quiet = loud (outs[0], outs[1], n) ? 0 : std::min<uint32_t> (quiet + n, needed);
    }
    return o;
}

// Short noise bursts (30 ms, then exact silence) every `every` frames from the first.
Stereo bursts (size_t frames, size_t every, float level)
{
    Stereo s = whiteNoise (frames, level, 7);
    for (size_t i = 0; i < frames; ++i)
        if (i % every >= 1440)
            s.l[i] = s.r[i] = 0.0f;
    return s;
}

// Compare an idle-gated host with one that processes every block. Running sequencer clocks need
// the same filter and fade at the first audible frame after silence. Stopped and plain effects can
// still sleep, and bypass continues to exercise gap recovery.
void testIdleGate()
{
    const double rate = 48000.0;
    const size_t second = 48000;
    auto silenceFrom = [] (Stereo x, size_t from, size_t to) {
        for (size_t i = from; i < to && i < x.l.size(); ++i)
            x.l[i] = x.r[i] = 0.0f;
        return x;
    };
    // How far the gated render is from the one run every block, from frame `from` (reported when `what` names it and
    // they differ by more than `allowed`, or always with CORTEX_DEBUG set).
    auto compare = [&] (const char* what, const std::function<void (Instance&)>& patch, const Stereo& in,
                        const std::function<SongAt (uint64_t)>& song, int& skipped, size_t from = 0, float allowed = 0.0f,
                        bool transportWakes = true, bool countsSleep = true, const std::function<bool (uint64_t)>& bypassed = {}) {
        Instance through;
        GatedHost gate;
        gate.transportWakes = transportWakes, gate.countsSleep = countsSleep, gate.bypassed = bypassed;
        Instance gated (rate, 4096, &gate.host);
        patch (through), patch (gated);
        const Stereo a = hosted (through, in, song, nullptr), b = hosted (gated, in, song, &gate, &skipped);
        const float apart = maxDifference (a, b, from);
        if ((apart > allowed || std::getenv ("CORTEX_DEBUG") != nullptr) && what != nullptr)
            std::printf ("  %s: %g apart from it run every block (%d blocks asleep)\n", what, (double) apart, skipped);
        return apart;
    };
    auto beatsFrom = [&] (double beats, size_t since, uint64_t at, double bpm = 120.0) { return beats + (double) (at - since) * bpm / 60.0 / rate; };
    auto s = [&] (double seconds) { return (uint64_t) (seconds * (double) second); };

    // Keyed, with nothing using the envelope: the effect sleeps through its input's rest whatever the key plays (3 s to
    // 15 s), and what is turned up at 18 s, the key long silent, hears no more of it than run every block. The same with
    // Env Trigger on and no sequence for it to step: it sleeps, and a sequence loaded then starts on its first step.
    if (cortex::hasSidechain)
    {
        const Stereo in = silenceFrom (loop (rate, 22.0), second, 18 * second + 2400), key = silenceFrom (whiteNoise (22 * second, 0.9f, 21), 15 * second, 22 * second);
        struct Case { const char* what; std::vector<std::pair<std::string, double>> patch; const char* turned; double to; };
        for (const Case& c : { Case { "keyed, Env > Freq turned up after a rest", { { "Freq", 0.2 } }, "Env > Freq", 0.8 },
                               Case { "keyed, Env Trigger turned on after a rest", { { "Sequence", 1 }, { "Inc Clock", 0 }, { "Trig Level", -30.0 } }, "Env Trigger", 1.0 },
                               Case { "keyed, a sequence loaded after a rest", { { "Env Trigger", 1 }, { "Inc Clock", 0 }, { "Trig Level", -30.0 } }, "Sequence", 1.0 } })
            for (const bool countsSleep : { true, false })
            {
                Instance through;
                GatedHost gate;
                gate.countsSleep = countsSleep;
                Instance gated (rate, 4096, &gate.host);
                int skipped = 0;
                Stereo out[2];
                for (Instance* a : { &through, &gated })
                {
                    auto patch = c.patch;
                    patch.push_back ({ "Env Source", 1.0 });
                    a->setup (patch);
                    a->key = &key;
                    out[a == &gated] = hosted (*a, in, [] (uint64_t) -> SongAt { return { false, 0.0 }; }, a == &gated ? &gate : nullptr, &skipped,
                                              { { s (18.0), a->id (c.turned), c.to } });
                }
                // Asleep, it plays zeros; run every block, the filter may still be ringing down to its flushed zero (near
                // 1e-36 in the sanitizers' -O1 build). From the change on they are the same to the bit.
                const float apart = maxDifference (out[0], out[1], 0), after = maxDifference (out[0], out[1], (size_t) s (18.0) + 4096);
                if (apart > 1e-30f || after != 0.0f || skipped == 0)
                    std::printf ("  %s: %g apart from it run every block, %g after the change (%d blocks asleep)\n", c.what, (double) apart, (double) after, skipped);
                CHECK (apart <= 1e-30f && after == 0.0f && skipped > 0);
            }
    }

    // Vowel Walk (a sequence on 1/8 clocks, reset every 2 bars) on a phrase with a rest from 2 s to 16 s, compared from
    // the first sample of the resumed phrase.
    const Stereo phrase = silenceFrom (loop (rate, 20.0), 2 * second, 16 * second);
    const size_t resumed = 16 * second;
    auto vowelWalk = [] (Instance& a) { CHECK (a.loadPreset ("vowel-walk")); };
    auto stopPlay = [&] (uint64_t at) -> SongAt {
        if (at < s (14.0)) return { true, beatsFrom (0.0, 0, at) }; // from the top: beat 28 at 14 s
        if (at < s (15.0)) return { false, 28.0 };                   // stopped a second
        return { true, beatsFrom (0.0, s (15.0), at) };             // Play from the top again
    };
    {
        int skipped = 0;
        CHECK (compare ("a Stop and a Play from the top in a rest", vowelWalk, phrase, stopPlay, skipped, resumed, 1e-3f) < 1e-3f);
        CHECK (skipped == 0);
        CHECK (compare ("the same without the host's transport wake", vowelWalk, phrase, stopPlay, skipped, resumed, 0.0f, false, false) == 0.0f);
    }
    {
        int skipped = 0;
        const Stereo in = silenceFrom (loop (rate, 19.0), second, 15 * second);
        auto song = [&] (uint64_t at) -> SongAt {
            if (at < s (13.0)) return { false, 0.0 };       // stopped at the top, the phrase heard
            return { true, beatsFrom (0.0, s (13.0), at) }; // Play at 13 s, in the rest
        };
        CHECK (compare ("a Play in a rest", vowelWalk, in, song, skipped, 16 * second, 1e-3f) < 1e-3f);
        CHECK (skipped > 0);
    }
    {
        int skipped = 0;
        auto song = [&] (uint64_t at) -> SongAt {
            if (at < s (13.5)) return { true, beatsFrom (0.0, 0, at) };
            return { true, beatsFrom (27.0, s (13.5), at, 90.0), 90.0 }; // 90 bpm from 13.5 s (beat 27), no jump
        };
        CHECK (compare ("the tempo changed in a rest", vowelWalk, phrase, song, skipped, resumed, 1e-3f) < 1e-3f);
        CHECK (skipped == 0);
    }
    {
        int skipped = 0;
        auto song = [&] (uint64_t at) -> SongAt {
            if (at < s (14.5)) return { true, beatsFrom (0.0, 0, at) };
            return { true, beatsFrom (40.0, s (14.5), at) }; // a locate to beat 40 at 14.5 s
        };
        CHECK (compare ("a locate forward in a rest", vowelWalk, phrase, song, skipped, resumed, 1e-3f) < 1e-3f);
        CHECK (skipped == 0);
    }
    // A loop of the song's first 30 beats, round at 15 s (onto beat 0: a Reset).
    auto loopRound = [&] (uint64_t at) -> SongAt { return { true, std::fmod (beatsFrom (0.0, 0, at), 30.0), 120.0, true, 0.0, 30.0 }; };
    {
        int skipped = 0;
        CHECK (compare ("a loop round onto its Reset in a rest", vowelWalk, phrase, loopRound, skipped, resumed, 1e-3f) < 1e-3f);
        CHECK (skipped == 0);
    }
    // Reset Clock Off, so only the Inc clocks place the sequence: the song playing on through the rest (patterns: the
    // place counts up), the loop going round at 15 s, a locate back to beat 1 at 14.5 s, and a Stop at 14.5 s (the sound
    // coming back stopped). Then the tempo to 90 bpm at 13.5 s (beat 27), and after it the loop going round (at 15.5 s)
    // or a Stop (at 15 s, beat 29.25); and with no loop told, the same turn is a locate back after a tempo change.
    auto noReset = [&] (Instance& a) { vowelWalk (a), a.setup ({ { "Reset Clock", 0 } }, 0.01); };
    auto playOn = [&] (uint64_t at) -> SongAt { return { true, beatsFrom (0.0, 0, at) }; };
    {
        auto locateBack = [&] (uint64_t at) -> SongAt {
            if (at < s (14.5)) return { true, beatsFrom (0.0, 0, at) };
            return { true, beatsFrom (1.0, s (14.5), at) };
        };
        auto stopIn = [&] (uint64_t at) -> SongAt {
            if (at < s (14.5)) return { true, beatsFrom (0.0, 0, at) };
            return { false, 29.0 };
        };
        auto slower = [&] (uint64_t at, bool told) -> SongAt {
            if (at < s (13.5)) return { true, beatsFrom (0.0, 0, at), 120.0, told, 0.0, 30.0 };
            return { true, std::fmod (beatsFrom (27.0, s (13.5), at, 90.0), 30.0), 90.0, told, 0.0, 30.0 }; // round at 15.5 s
        };
        auto slowerStop = [&] (uint64_t at) -> SongAt {
            if (at < s (13.5)) return { true, beatsFrom (0.0, 0, at) };
            if (at < s (15.0)) return { true, beatsFrom (27.0, s (13.5), at, 90.0), 90.0 };
            return { false, 29.25, 90.0 };
        };
        int skipped = 0;
        CHECK (compare ("the song playing on in a rest, Reset Clock Off", noReset, phrase, playOn, skipped, resumed, 1e-3f) < 1e-3f);
        CHECK (skipped == 0);
        CHECK (compare ("a loop round in a rest, Reset Clock Off", noReset, phrase, loopRound, skipped, resumed, 1e-3f) < 1e-3f);
        CHECK (compare ("a locate back in a rest, Reset Clock Off", noReset, phrase, locateBack, skipped, resumed, 1e-3f) < 1e-3f);
        CHECK (compare ("a Stop in a rest, Reset Clock Off", noReset, phrase, stopIn, skipped, resumed, 1e-3f) < 1e-3f);
        CHECK (compare ("the tempo changed, then the loop round, Reset Clock Off", noReset, phrase,
                        [&] (uint64_t at) { return slower (at, true); }, skipped, resumed, 1e-3f) < 1e-3f);
        CHECK (compare ("the tempo changed, then a Stop, Reset Clock Off", noReset, phrase, slowerStop, skipped, resumed, 1e-3f) < 1e-3f);
        CHECK (compare ("the tempo changed, then a locate back", noReset, phrase,
                        [&] (uint64_t at) { return slower (at, false); }, skipped, resumed, 0.0f) == 0.0f);
        CHECK (compare ("a loop round with no transport wake or sleep count", noReset, phrase,
                        loopRound, skipped, resumed, 0.0f, false, false) == 0.0f);
        CHECK (compare ("a locate back with no transport wake or sleep count", noReset, phrase,
                        locateBack, skipped, resumed, 0.0f, false, false) == 0.0f);
        CHECK (compare ("a Stop with no transport wake or sleep count", noReset, phrase,
                        stopIn, skipped, resumed, 0.0f, false, false) == 0.0f);
    }
    const size_t after = 17 * second;
    // Bypassed from 1 s to 8 s, begun while the phrase sounds: the song playing on; a Stop at 3 s (beat 6), the bypass
    // ended stopped; a locate back to beat 1 at 3 s (not counted: the limit, held so a change shows).
    {
        auto bypass = [&] (uint64_t at) { return at >= s (1.0) && at < s (8.0); };
        auto stopAt3 = [&] (uint64_t at) -> SongAt { return at < s (3.0) ? SongAt { true, beatsFrom (0.0, 0, at) } : SongAt { false, 6.0 }; };
        auto backAt3 = [&] (uint64_t at) -> SongAt {
            return at < s (3.0) ? SongAt { true, beatsFrom (0.0, 0, at) } : SongAt { true, beatsFrom (1.0, s (3.0), at) };
        };
        int skipped = 0;
        CHECK (compare ("bypassed, the song playing on", noReset, phrase, playOn, skipped, after, 1e-3f, true, true, bypass) < 1e-3f);
        CHECK (compare ("bypassed, a Stop in it", noReset, phrase, stopAt3, skipped, after, 1e-3f, true, true, bypass) < 1e-3f);
        CHECK (compare ("bypassed, a locate back in it (the limit)", noReset, phrase, backAt3, skipped, after, 1.0f, true, true, bypass) > 1e-2f);
    }
    // The plug-in's count of quiet against the host's (the review's three cases, each against its failure):
    // - one input sample just over -100 dB (1.2e-5) at 2.5 s, its block's output under it: the host counts that block
    //   quiet, and the sleep that follows still lands a locate back;
    // - never asleep, kept awake by an 8-beat loop's turns (a transport change each 4 s) or by Env > Morph's falling
    //   follower (its own request_process), then bypassed with 12 s and 15 s of quiet behind it, the song stopping in
    //   the bypass and put back to the top: no sleep, so nothing counted, with that one sample before the bypass or
    //   not (the host's count restarted at each of those, and taking the bypass for a sleep counted 10 s of play);
    //   with a plain Stop in the bypass instead, each lands as run every block.
    {
        auto rendered = [&] (const std::function<void (Instance&)>& patch, const Stereo& in, const std::function<SongAt (uint64_t)>& song,
                             const std::function<bool (uint64_t)>& bypassed, bool gated) {
            GatedHost gate;
            gate.bypassed = bypassed;
            Instance a (rate, 4096, gated ? &gate.host : &host);
            patch (a);
            int skipped = 0;
            return hosted (a, in, song, gated ? &gate : nullptr, &skipped);
        };
        auto ticked = [] (Stereo x, size_t at) { x.l[at] = x.r[at] = 1.2e-5f; return x; };
        auto none = [] (uint64_t) { return false; };
        auto locateBack = [&] (uint64_t at) -> SongAt {
            if (at < s (14.5)) return { true, beatsFrom (0.0, 0, at) };
            return { true, beatsFrom (1.0, s (14.5), at) };
        };
        const Stereo tickedPhrase = ticked (phrase, s (2.5) + 5);
        const float tickApart = maxDifference (rendered (noReset, tickedPhrase, locateBack, none, false),
                                               rendered (noReset, tickedPhrase, locateBack, none, true), after);
        if (tickApart >= 1e-3f)
            std::printf ("  a locate back in a rest, one 1.2e-5 input sample at 2.5 s: %g apart from it run every block\n", (double) tickApart);
        CHECK (tickApart < 1e-3f);
        struct Case
        {
            const char* what;
            std::function<void (Instance&)> patch;
            double seconds, rest, bypassFrom, stopAt, stopBeats;
            bool looped;
        };
        const Case cases[] = {
            { "kept awake by the loop's turns", noReset, 40.0, 34.0, 14.0, 15.0, 6.0, true },
            { "kept awake by the follower", [&] (Instance& a) {
                  noReset (a);
                  a.setup ({ { "Env > Morph", 1.0 }, { "Env Attack", 0.1 }, { "Env Release", 1.0 } }, 0.01);
              }, 50.0, 44.0, 17.0, 18.0, 36.0, false },
        };
        for (const Case& c : cases)
        {
            const Stereo plain = silenceFrom (loop (rate, c.seconds), 2 * second, s (c.rest));
            const Stereo tick = ticked (plain, s (c.bypassFrom - 0.05));
            auto bypass = [&] (uint64_t at) { return at >= s (c.bypassFrom) && at < s (c.bypassFrom + 10.0); };
            auto playing = [&] (uint64_t at) -> SongAt {
                const double beats = beatsFrom (0.0, 0, at);
                return c.looped ? SongAt { true, std::fmod (beats, 8.0), 120.0, true, 0.0, 8.0 } : SongAt { true, beats };
            };
            auto stopThenTop = [&] (uint64_t at) -> SongAt {
                if (at < s (c.stopAt)) return playing (at);
                return { false, at < s (c.stopAt + 1.0) ? c.stopBeats : 0.0 };
            };
            auto stop = [&] (uint64_t at) -> SongAt { return at < s (c.stopAt) ? playing (at) : SongAt { false, c.stopBeats }; };
            const size_t from = s (c.rest + 1.0);
            const float apart = maxDifference (rendered (c.patch, plain, stopThenTop, bypass, true), rendered (c.patch, tick, stopThenTop, bypass, true), from);
            if (apart >= 1e-3f)
                std::printf ("  %s, bypassed, a Stop then the top: %g apart with one input sample before the bypass and without\n", c.what, (double) apart);
            CHECK (apart < 1e-3f);
            const Stereo through = rendered (c.patch, plain, stop, bypass, false);
            for (const Stereo* in : { &plain, &tick })
            {
                const float off = maxDifference (through, rendered (c.patch, *in, stop, bypass, true), from);
                if (off >= 1e-3f)
                    std::printf ("  %s, bypassed, a Stop: %g apart from it run every block\n", c.what, (double) off);
                CHECK (off < 1e-3f);
            }
        }
    }
    // The LFO through the same rest, the song stopped: free (0.63 Hz) on Freq, and synced to 1/4T, which runs on at the
    // tempo while the song is stopped.
    {
        auto stoppedAt = [] (uint64_t) { return SongAt { false, 0.0 }; };
        auto freeLfo = [] (Instance& a) { a.setup ({ { "Filter", 2 }, { "LFO Rate", 0.5 }, { "LFO > Freq", 1.0 } }, 0.01); };
        auto synced = [] (Instance& a) { a.setup ({ { "Filter", 2 }, { "LFO Sync", 8 }, { "LFO > Freq", 1.0 } }, 0.01); };
        int skipped = 0;
        CHECK (compare ("a free LFO through a rest", freeLfo, phrase, stoppedAt, skipped, after, 1e-3f) < 1e-3f);
        CHECK (skipped > 0);
        skipped = 0;
        CHECK (compare ("a synced LFO through a rest, stopped", synced, phrase, stoppedAt, skipped, after, 1e-3f) < 1e-3f);
        CHECK (skipped > 0);
    }
    // Four hits 16 s apart, the song stopped: Env Trigger stepping the Lowpasses with the longest release (it falls
    // 6 dB under Trig Level about 4.6 s after a hit, and under -100 dB about 22 s after), and Env > Morph alone, no
    // sequence: the gate's 10 s pass in each rest with the follower still falling.
    const Stereo hits = bursts (64 * second, 16 * second, 0.5f);
    auto stopped = [] (uint64_t) { return SongAt { false, 0.0 }; };
    {
        int skipped = 0;
        auto trig = [] (Instance& a) {
            a.setup ({ { "Sequence", 1 }, { "Inc Clock", 0 }, { "Env Trigger", 1 }, { "Trig Level", -20.0 }, { "Env Attack", 0.1 },
                       { "Env Release", 1.0 } }, 0.01);
        };
        CHECK (compare ("Env Trigger through rests", trig, hits, stopped, skipped) == 0.0f && skipped == 0);
    }
    {
        int skipped = 0;
        auto morph = [] (Instance& a) {
            a.setup ({ { "Filter", 2 }, { "Env > Morph", 1.0 }, { "Env Attack", 0.1 }, { "Env Release", 1.0 } }, 0.01);
        };
        CHECK (compare ("Env > Morph through rests", morph, hits, stopped, skipped) == 0.0f && skipped == 0);
        // Then 40 s of silence: the follower falls under -100 dB (about 22 s at this release), and 10 s later it sleeps.
        Stereo tail = hits;
        tail.l.resize (104 * second, 0.0f), tail.r.resize (104 * second, 0.0f);
        skipped = 0;
        compare (nullptr, morph, tail, stopped, skipped);
        CHECK (skipped > 0);
    }
    // Neither in use (a filter, no sequence, no envelope depth): it sleeps in the rests as before.
    {
        int skipped = 0;
        compare (nullptr, [] (Instance& a) { a.setup ({ { "Filter", 8 } }, 0.01); }, hits, stopped, skipped);
        CHECK (skipped > 0);
    }
}

// The page's presses fire at the next block only while fresh: one the sound did not take within half a second (it
// was not running) is dropped, and stopping, resetting or deactivating the plug-in drops those not yet taken.
void testPagePresses()
{
    const Stereo x = loop (48000.0, 1.0);
    // Sequence 1 and no clocks: only a press moves it. `before` runs between the press (if any) and the render, which
    // has the song stopped (so a reset's or an activation's restart of the song does not drop a press itself).
    auto render = [&] (bool pressed, const std::function<void (Instance&)>& before) {
        Instance a;
        a.setup ({ { "Sequence", 1 }, { "Inc Clock", 0 } }, 0.3);
        PageInput in (a);
        CHECK (in (MELODEE_SCREEN_STEP, 1) && in (MELODEE_SCREEN_STEP, 1) && in (MELODEE_SCREEN_STEP, 1) && in (MELODEE_SCREEN_WHEEL, 6)); // TRIG, INC
        if (pressed)
            CHECK (in (MELODEE_SCREEN_PUSH, 0));
        if (before)
            before (a);
        return a.run (x, 128, {}, 2, nullptr, false);
    };
    auto restart = [] (Instance& a) { a.plugin->stop_processing (a.plugin), a.plugin->start_processing (a.plugin); };
    auto reset = [] (Instance& a) { a.plugin->reset (a.plugin); };
    auto reactivate = [] (Instance& a) {
        a.plugin->stop_processing (a.plugin), a.plugin->deactivate (a.plugin);
        CHECK (a.plugin->activate (a.plugin, 48000.0, 1, 4096) && a.plugin->start_processing (a.plugin));
    };
    const Stereo quiet = render (false, nullptr);
    CHECK (maxDifference (render (true, nullptr), quiet) > 0.01f); // fresh: the sequence steps on
    // Freshness is counted in frames rendered, not wall time: a press made while no block ran for 600 ms (the host
    // had let the sound sleep; the press itself asks for a block) still fires, once. Stopped, reset or reactivated
    // in between, it does not (below): those clear what waits.
    CHECK (maxDifference (render (true, [] (Instance&) { std::this_thread::sleep_for (std::chrono::milliseconds (600)); }), quiet) > 0.01f);
    CHECK (maxDifference (render (true, restart), render (false, restart)) == 0.0f);
    CHECK (maxDifference (render (true, reset), render (false, reset)) == 0.0f);
    CHECK (maxDifference (render (true, reactivate), render (false, reactivate)) == 0.0f);
}

// The presets through the loop, to listen to: demo-dry.wav is the loop itself.
void demos (const std::string& folder)
{
    const Stereo x = loop (48000.0, 8.0);
    writeWav ((folder + "/demo-dry.wav").c_str(), x.l, x.r, 48000);
    for (const auto& p : cortex::presetTable)
    {
        Instance a;
        CHECK (a.loadPreset (p.key));
        a.setup ({}, 0.2);
        a.played = 0;
        const Stereo o = a.run (x, 128);
        float peak = 0.0f;
        for (size_t i = 0; i < o.l.size(); ++i)
            peak = std::max ({ peak, std::fabs (o.l[i]), std::fabs (o.r[i]) });
        CHECK (peak > 0.05f && peak <= 2.0f);
        std::printf ("  demo %-15s peak %5.2f\n", p.key, peak);
        writeWav ((folder + "/demo-" + p.key + ".wav").c_str(), o.l, o.r, 48000);
    }
    // Every cube, a sweep of Freq with the loop: one file, two seconds a cube.
    Stereo all;
    for (int c = 0; c < cortex::cubeCount; ++c)
    {
        Instance a;
        a.setup ({ { "Filter", cortex::plainFilterOf (c) }, { "Morph", 0.0 }, { "Freq", 0.1 }, { "Transform", 0.3 }, { "Glide", 1.0 } }, 0.05);
        a.played = 0;
        const Stereo x2 = loop (48000.0, 2.0);
        const Stereo o = a.run (x2, 128, { { 0, a.id ("Freq"), 0.9 }, { 0, a.id ("Morph"), 1.0 } });
        all.l.insert (all.l.end(), o.l.begin(), o.l.end());
        all.r.insert (all.r.end(), o.r.begin(), o.r.end());
    }
    writeWav ((folder + "/demo-every-cube.wav").c_str(), all.l, all.r, 48000);
}

#if ! CORTEX_SP16
// Melodee's screen: the page draws, follows the sound while it plays and the knobs while it does not, moves its title
// for 4 s after it opens, an input or the sound stopping and then rests it, asking for no paints, answers the wheel
// (filters), Push (views) and Minus / Plus (groups), edits, copies and
// restores filters, programs a sequence, fires the sequencer's triggers, names K1-K3, and tells the host what it
// changed. Its pictures go to OUT_FOLDER/screen-*.png.
// SEQ: ERASE deletes the step in hand, from the list or while it is being chosen. Past the last step it does nothing but
// stays the page's, or the host would take one tap too many for its own ERASE: the plug-in out of its chain. On other
// pages it is the host's.
void testPageKeys()
{
    { Instance without; CHECK (pageKeys == 0); }
    mpcHost = true;
    {
        Instance a;
        const auto* screen = static_cast<const melodee_screen_t*> (a.plugin->get_extension (a.plugin, SAMPLE_SCREEN_CLAP));
        CHECK (screen != nullptr && screen == a.plugin->get_extension (a.plugin, MELODEE_SCREEN_CLAP));
        const auto in = [&] (uint32_t kind, int value) { const melodee_screen_input_t e { kind, value, 0 }; return screen->input (a.plugin, &e); };
        std::vector<uint32_t> pixels (MELODEE_SCREEN_WIDTH * MELODEE_SCREEN_PAGE_HEIGHT, 0);
        melodee_screen_frame_t frame {};
        frame.pixels = pixels.data(), frame.redraw_all = 1;
        frame.width = frame.stride = MELODEE_SCREEN_WIDTH, frame.height = MELODEE_SCREEN_PAGE_HEIGHT;
        a.setup ({ { "Filter", 9 }, { "Sequence", 12 } }, 0.01); // an empty sequence
        CHECK (screen->draw (a.plugin, &frame) && pageKeys == 0);
        CHECK (in (SAMPLE_SCREEN_STEP, 1) && in (SAMPLE_SCREEN_STEP, 1) && pageKeys == SAMPLE_SCREEN_KEY_ERASE); // SEQ, on Add Step
        CHECK (in (SAMPLE_SCREEN_PUSH, 0) && in (SAMPLE_SCREEN_PUSH, 0) && in (SAMPLE_SCREEN_PUSH, 0)); // three steps
        const auto picture = [&] { CHECK (screen->draw (a.plugin, &frame)); return pixels; };
        CHECK (in (SAMPLE_SCREEN_WHEEL, -1) && pageKeys == SAMPLE_SCREEN_KEY_ERASE);
        const auto three = picture();
        CHECK (in (SAMPLE_SCREEN_ERASE, 0) && pageKeys == SAMPLE_SCREEN_KEY_ERASE && picture() != three); // the last one: the cursor on Add Step
        CHECK (in (SAMPLE_SCREEN_WHEEL, -2) && in (SAMPLE_SCREEN_PUSH, 0) && pageKeys == SAMPLE_SCREEN_KEY_ERASE); // choosing step 1
        CHECK (in (SAMPLE_SCREEN_ERASE, 0) && in (SAMPLE_SCREEN_ERASE, 0));
        const auto empty = picture();
        for (int more = 0; more < 3; ++more) in (SAMPLE_SCREEN_ERASE, 0);
        CHECK (pageKeys == SAMPLE_SCREEN_KEY_ERASE && picture() == empty);
        CHECK (! in (SAMPLE_SCREEN_MUTE, 0));
        a.setup ({ { "Sequence", 1 } }, 0.01);
        CHECK (in (SAMPLE_SCREEN_WHEEL, 1) && pageKeys == SAMPLE_SCREEN_KEY_ERASE);
        CHECK (in (SAMPLE_SCREEN_STEP, 1) && pageKeys == 0 && ! in (SAMPLE_SCREEN_ERASE, 0));
    }
    mpcHost = false, pageKeys = 0;
}

void testScreen (const std::string& folder)
{
    Instance a;
    const auto* screen = static_cast<const melodee_screen_t*> (a.plugin->get_extension (a.plugin, MELODEE_SCREEN_CLAP));
    CHECK (screen != nullptr);
    if (screen == nullptr)
        return;
    std::vector<uint32_t> pixels (MELODEE_SCREEN_WIDTH * MELODEE_SCREEN_PAGE_HEIGHT, 0);
    melodee_screen_frame_t canvas {};
    canvas.pixels = pixels.data();
    canvas.width = MELODEE_SCREEN_WIDTH, canvas.height = MELODEE_SCREEN_PAGE_HEIGHT, canvas.stride = MELODEE_SCREEN_WIDTH;
    canvas.colour = 0x003ee0ff;
    for (int k = 0; k < 3; ++k)
        canvas.pots[k] = -1, canvas.pots_live[k] = 1;
    uint64_t now = 960;
    auto paint = [&] (bool whole = false) { canvas.redraw_all = whole, canvas.time_ms = now; return screen->draw (a.plugin, &canvas); };
    auto outsideTitleMotion = [&] {
        auto copy = pixels;
        for (int y = 1; y < 26; ++y)
        {
            const int end = y < 11 ? 164 : 143;
            std::fill (copy.begin() + y * canvas.stride + 1, copy.begin() + y * canvas.stride + end, 0);
        }
        return copy;
    };
    auto shot = [&] (const char* name) {
        now += 40;
        paint (true);
        CHECK (writePng ((folder + "/screen-" + name + ".png").c_str(), pixels.data(), 320, 218, 320, 2));
    };
    auto in = [&] (uint32_t kind, int value, bool shift = false) { melodee_screen_input_t e { kind, value, shift }; return screen->input (a.plugin, &e); };
    auto knobs = [&] () { std::vector<clap_id> ids (3); screen->controls (a.plugin, ids.data()); return ids; };
    // Sound for `ms`, a frame painted every 40 ms of it.
    const Stereo music = loop (48000.0, 8.0);
    size_t musicAt = 0;
    int drawn = 0; // frames the page drew while sound played
    auto play = [&] (int ms, OutEvents* out = nullptr) {
        drawn = 0;
        for (int t = 0; t < ms; t += 40)
        {
            Stereo piece;
            piece.l.assign (music.l.begin() + (long) musicAt, music.l.begin() + (long) musicAt + 1920);
            piece.r.assign (music.r.begin() + (long) musicAt, music.r.begin() + (long) musicAt + 1920);
            musicAt = (musicAt + 1920) % (music.l.size() - 1920);
            a.run (piece, 128, {}, 2, out);
            now += 40;
            drawn += paint() ? 1 : 0;
        }
    };

    // For 4 s after the page opens the title moves while the effect sleeps, each paint asking for the next: both the
    // planet and the lettering, the lower word still, and the loop closes. Nothing asks the sound to run.
    CHECK (paint (true));
    const auto first = pixels, still = outsideTitleMotion();
    const int asleepRequests = processes;
    int requests = paints;
    now += 20;
    CHECK (! paint() && paints > requests);
    now += 40;
    CHECK (paint() && outsideTitleMotion() == still);
    auto titleChanged = [&] (int left, int right, int top, int bottom) {
        for (int y = top; y < bottom; ++y)
        {
            const int row = y * canvas.stride;
            if (! std::equal (first.begin() + row + left, first.begin() + row + right, pixels.begin() + row + left))
                return true;
        }
        return false;
    };
    CHECK (titleChanged (36, 43, 11, 16) && titleChanged (54, 128, 3, 22));
    CHECK (! titleChanged (140, 184, 12, 22) && ! titleChanged (164, 184, 0, 26));
    now += 3780;
    CHECK (paint() && pixels == first && processes == asleepRequests);
    // Then it rests on its rest frame, and no paint is asked for until something wakes it: an input (even one with
    // nothing to do, Minus on the first group), a whole paint (the page back in view), the host's Shift.
    now += 200;
    requests = paints;
    CHECK (paint() && paints == requests && outsideTitleMotion() == still);
    const auto resting = pixels;
    now += 1000;
    CHECK (! paint() && paints == requests && pixels == resting);
    CHECK (! in (MELODEE_SCREEN_STEP, -1) && paints > requests);
    now += 60;
    CHECK (paint() && pixels != resting && outsideTitleMotion() == still);
    now += 4100;
    CHECK (paint() && pixels == resting);
    requests = paints;
    now += 60;
    CHECK (! paint() && paints == requests);
    CHECK (paint (true) && paints > requests && pixels != resting);
    now += 60;
    CHECK (paint() && pixels != resting && processes == asleepRequests);
    canvas.shift = true;
    CHECK (paint() && outsideTitleMotion() != still);
    canvas.shift = false;
    CHECK (paint() && outsideTitleMotion() == still);
    // CUBE: K1-K3 are Morph, Freq, Transform; the wheel loads the next filter in use (and tells the host, with the
    // edit filter's fields that now show it).
    CHECK ((knobs() == std::vector<clap_id> { a.id ("Morph"), a.id ("Freq"), a.id ("Transform") }));
    const int flushesBefore = flushes;
    CHECK (in (MELODEE_SCREEN_WHEEL, 2));
    CHECK (a.value ("Filter") == 3 && a.value ("Cube") == 3 && flushes > flushesBefore);
    OutEvents told;
    a.run (Stereo { std::vector<float> (128, 0.0f), std::vector<float> (128, 0.0f) }, 128, {}, 2, &told);
    CHECK (std::any_of (told.values.begin(), told.values.end(), [&] (auto& v) { return v.first == a.id ("Filter") && v.second == 3.0; }));
    CHECK (std::any_of (told.values.begin(), told.values.end(), [&] (auto& v) { return v.first == a.id ("Cube") && v.second == 3.0; }));
    CHECK (in (MELODEE_SCREEN_WHEEL, -5) && a.value ("Filter") == 1);
    CHECK (in (MELODEE_SCREEN_WHEEL, 99) && a.value ("Filter") == cortex::factoryFilterCount); // the last in use
    // A knob moved while no sound runs moves the point on the page.
    a.setup ({ { "Filter", 3 }, { "Morph", 0.2 }, { "Freq", 0.5 }, { "Transform", 0.7 } }, 0.01);
    now += 1000;
    CHECK (paint());
    shot ("cube-still");
    // Sound with the LFO moving the point: the page animates, asking for paints, and draws a new frame each time.
    a.setup ({ { "LFO Sync", 4 }, { "LFO > Morph", 0.8 }, { "LFO > Transform", 0.7 }, { "LFO Phase", 0.25 }, { "Morph", 0.5 }, { "Transform", 0.5 } }, 0.01);
    const int paintsBefore = paints;
    play (1200);
    CHECK (paints > paintsBefore + 10 && drawn >= 28); // a new frame each 40 ms of the 30
    shot ("cube-time");
    CHECK (in (MELODEE_SCREEN_PUSH, 0)); // the MORPH view
    play (400);
    shot ("cube-morph");
    CHECK (in (MELODEE_SCREEN_PUSH, 0));
    // Spread: two points, two responses.
    a.setup ({ { "Spread", 0.8 }, { "Filter", 6 }, { "LFO > Freq", 0.4 } }, 0.01);
    play (1200);
    shot ("cube-spread");
    // Other cubes for a look (the factory's filter for each: the edit filter's Cube choice is its number).
    for (const char* name : { "Phase Drift", "Bell Tower", "Swirl", "Low To Band" })
    {
        double v = 0.0;
        a.params->text_to_value (a.plugin, a.id ("Cube"), name, &v);
        a.setup ({ { "Filter", v }, { "Spread", 0.0 } }, 0.01);
        play (900);
        std::string file = std::string ("cube-") + name;
        std::replace (file.begin(), file.end(), ' ', '-');
        std::transform (file.begin(), file.end(), file.begin(), [] (char c) { return (char) std::tolower ((unsigned char) c); });
        shot (file.c_str());
    }
    // Transform > Dist (F19 Vowel Crush, Transform up: the D bar and the distortion meters), then a sequence
    // running (its place in the header).
    a.setup ({ { "Filter", 19 }, { "Transform", 0.95 }, { "LFO > Morph", 0.0 }, { "LFO > Transform", 0.0 } }, 0.01);
    play (900);
    shot ("cube-distortion");
    CHECK (a.loadPreset ("acid-sequence"));
    play (1300);
    shot ("cube-sequence");
    a.setup ({ { "Sequence", 0 }, { "Filter", 1 } }, 0.01);
    // No sound for a while: the graphs settle. The next request is for the title.
    a.run (Stereo { std::vector<float> (48000, 0.0f), std::vector<float> (48000, 0.0f) }, 128);
    now += 2000;
    paint();
    now += 500; // no block since: the sound sleeps
    paint();
    const int quietPaints = paints;
    const auto quiet = outsideTitleMotion();
    now += 60;
    CHECK (paint() && paints > quietPaints && outsideTitleMotion() == quiet);
    // 4 s after the sound stopped the title rests, and the page asks for no more paints.
    now += 4000;
    paint();
    const int restingPaints = paints;
    now += 60;
    CHECK (! paint() && paints == restingPaints && outsideTitleMotion() == quiet);

    // FILTER: Plus moves to the next group; K1-K3 follow the cursor; Push edits the filter Filter picks (F01 here).
    CHECK (in (MELODEE_SCREEN_STEP, 1));
    CHECK ((knobs() == std::vector<clap_id> { a.id ("Filter"), a.id ("Cube"), a.id ("Morph Offset") }));
    CHECK (in (MELODEE_SCREEN_WHEEL, 3) && in (MELODEE_SCREEN_PUSH, 0) && in (MELODEE_SCREEN_WHEEL, 20) && in (MELODEE_SCREEN_PUSH, 0));
    CHECK (a.value ("Freq Offset") == 20);
    canvas.pots[1] = 90, canvas.pots_live[1] = 0; // K2 has yet to meet its value: the card shows where to move it
    shot ("filter");
    canvas.pots[1] = -1, canvas.pots_live[1] = 1;
    a.setup ({ { "Filter", 2 } }, 0.01);
    CHECK (a.value ("Freq Offset") == 0);
    a.setup ({ { "Filter", 1 } }, 0.01);
    CHECK (a.value ("Freq Offset") == 20); // kept in F01
    // Copy: into the first empty filter, which Filter then picks; Restore: two pushes, back to the factory's (empty).
    CHECK (in (MELODEE_SCREEN_WHEEL, 12) && in (MELODEE_SCREEN_PUSH, 0));
    CHECK (a.value ("Filter") == cortex::factoryFilterCount + 1 && a.value ("Freq Offset") == 20 && a.value ("Cube") == 1);
    CHECK (in (MELODEE_SCREEN_WHEEL, 1) && in (MELODEE_SCREEN_PUSH, 0) && a.value ("Cube") == 1);
    shot ("filter-restore");
    CHECK (in (MELODEE_SCREEN_PUSH, 0) && a.value ("Cube") == 0 && a.value ("Freq Offset") == 0);
    a.setup ({ { "Filter", 1 } }, 0.01);

    // SEQ: off, it says so; K1 picks the sequence. With one, its steps; Push edits a step; while editing, Minus and
    // Plus jump through the choices rather than leave; the step changes (the state saved shows it).
    CHECK (in (MELODEE_SCREEN_STEP, 1));
    shot ("seq-off");
    CHECK ((knobs() == std::vector<clap_id> { a.id ("Sequence"), a.id ("Inc Clock"), a.id ("Reset Clock") }));
    CHECK (a.loadPreset ("acid-sequence"));
    play (1300);
    shot ("seq");
    Memory beforeEdit, afterEdit;
    CHECK (a.state->save (a.plugin, &beforeEdit.out));
    CHECK (in (MELODEE_SCREEN_WHEEL, 2) && in (MELODEE_SCREEN_PUSH, 0) && in (MELODEE_SCREEN_STEP, 1) && in (MELODEE_SCREEN_WHEEL, 1));
    shot ("seq-edit");
    CHECK (in (MELODEE_SCREEN_PUSH, 0));
    CHECK (a.state->save (a.plugin, &afterEdit.out) && afterEdit.bytes != beforeEdit.bytes);
    // TRIG: Inc pressed asks the sound to run (even asleep) and steps the sequence.
    CHECK (in (MELODEE_SCREEN_STEP, 1));
    CHECK ((knobs() == std::vector<clap_id> { a.id ("Sequence"), a.id ("Inc Clock"), a.id ("Dec Clock") }));
    const int processesBefore = processes, runsBefore = screenRuns;
    CHECK (in (MELODEE_SCREEN_WHEEL, 6) && in (MELODEE_SCREEN_PUSH, 0) && processes == processesBefore + 1);
    CHECK (screenRuns == runsBefore + 1);
    play (200);
    shot ("trig");
    // KNOBS: the wheel changes Morph.
    CHECK (in (MELODEE_SCREEN_STEP, 1));
    a.setup ({ { "Sequence", 0 }, { "Morph", 0.5 } }, 0.01);
    CHECK ((knobs() == std::vector<clap_id> { a.id ("Morph"), a.id ("Freq"), a.id ("Transform") }));
    CHECK (in (MELODEE_SCREEN_PUSH, 0) && in (MELODEE_SCREEN_WHEEL, 16));
    CHECK (std::fabs (a.value ("Morph") - (0.5 + 16.0 / 128.0)) < 1e-6);
    CHECK (in (MELODEE_SCREEN_PUSH, 0));
    shot ("knobs");
    CHECK (in (MELODEE_SCREEN_STEP, 1));
    shot ("lfo");
    CHECK (in (MELODEE_SCREEN_STEP, 1));
    shot ("env");
    CHECK (in (MELODEE_SCREEN_STEP, 1));
    shot ("out");
    CHECK (! in (MELODEE_SCREEN_STEP, 1)); // the last group
    for (int i = 0; i < 7; ++i)
        in (MELODEE_SCREEN_STEP, -1);
    canvas.shift = true;
    shot ("cube-shift");
    canvas.shift = false;
    // Freq changed on KNOBS while asleep: the MORPH landscape catches up over four paints, then only the title moves.
    CHECK (in (MELODEE_SCREEN_PUSH, 0)); // MORPH
    now += 2000;
    paint();
    for (int i = 0; i < 4; ++i)
        CHECK (in (MELODEE_SCREEN_STEP, 1));
    CHECK (in (MELODEE_SCREEN_WHEEL, 1) && in (MELODEE_SCREEN_PUSH, 0) && in (MELODEE_SCREEN_WHEEL, -40) && in (MELODEE_SCREEN_PUSH, 0)
           && in (MELODEE_SCREEN_WHEEL, -1));
    for (int i = 0; i < 4; ++i)
        CHECK (in (MELODEE_SCREEN_STEP, -1));
    now += 40;
    paint();
    const auto catchingUp = outsideTitleMotion();
    for (int i = 0; i < 4; ++i)
        now += 60, paint();
    const auto caughtUp = outsideTitleMotion();
    CHECK (caughtUp != catchingUp);
    for (int i = 0; i < 6; ++i)
    {
        now += 60;
        CHECK (paint() && outsideTitleMotion() == caughtUp);
    }
    CHECK (in (MELODEE_SCREEN_PUSH, 0)); // TIME again

    // A preset and a host knob flush both reach the sleeping page within the same title frame.
    const int before = paints;
    CHECK (a.loadPreset ("wide-space"));
    CHECK (paints > before && paint());
    const auto presetBody = outsideTitleMotion();
    Events move;
    move.param (0, a.id ("Morph"), 0.99);
    OutEvents notified;
    a.params->flush (a.plugin, &move.in, &notified.out);
    CHECK (paint() && outsideTitleMotion() != presetBody);
}

void testFxStrip (const std::string& folder)
{
    Instance a;
    const auto* screen = static_cast<const melodee_screen_t*> (a.plugin->get_extension (a.plugin, MELODEE_SCREEN_CLAP));
    CHECK (screen != nullptr);
    if (! screen)
        return;

    constexpr uint32_t width = MELODEE_SCREEN_WIDTH, height = MELODEE_SCREEN_STRIP_HEIGHT, stride = width + 7;
    constexpr uint32_t sentinel = 0xab123456;
    std::vector<uint32_t> padded ((height + 1) * stride, sentinel);
    melodee_screen_frame_t frame {};
    frame.pixels = padded.data();
    frame.width = width, frame.height = height, frame.stride = stride;
    frame.area = MELODEE_SCREEN_STRIP, frame.time_ms = 1440, frame.redraw_all = 1;
    frame.colour = 0x003ee0ff;
    for (int k = 0; k < 3; ++k)
        frame.pots[k] = -1, frame.pots_live[k] = 1;
    CHECK (screen->draw (a.plugin, &frame));
    for (uint32_t y = 0; y < height; ++y)
    {
        auto row = padded.begin() + y * stride;
        CHECK (std::none_of (row, row + width, [=] (auto p) { return p == sentinel; }));
        CHECK (std::all_of (row + width, row + stride, [=] (auto p) { return p == sentinel; }));
    }
    CHECK (std::all_of (padded.end() - stride, padded.end(), [=] (auto p) { return p == sentinel; }));
    const auto still = padded;
    CHECK (writePng ((folder + "/screen-fx-strip.png").c_str(), padded.data(), width, height, stride, 2));
    frame.redraw_all = 0;
    CHECK (! screen->draw (a.plugin, &frame) && padded == still);
    frame.colour = 0;
    CHECK (screen->draw (a.plugin, &frame) && padded[(height - 20) * stride + 4] == 0xff000000u);
    frame.colour = 0x003ee0ff;
    CHECK (screen->draw (a.plugin, &frame) && padded == still);
    frame.pots[1] = 90, frame.pots_live[1] = 0;
    CHECK (screen->draw (a.plugin, &frame));
    CHECK (std::equal (padded.begin(), padded.begin() + (height - 20) * stride, still.begin()));
    CHECK (! std::equal (padded.begin() + (height - 20) * stride, padded.end(), still.begin() + (height - 20) * stride));

    const auto beforeFilter = padded;
    a.setup ({ { "Filter", 5 }, { "Spread", 0.7 } }, 0.1);
    frame.time_ms += 100;
    CHECK (screen->draw (a.plugin, &frame));
    CHECK (! std::equal (padded.begin() + 40 * stride, padded.begin() + 105 * stride, beforeFilter.begin() + 40 * stride));
    const auto incremental = padded;
    frame.redraw_all = 1;
    CHECK (screen->draw (a.plugin, &frame) && padded == incremental);

    // Both area/height mismatches must be rejected before writing a pixel.
    frame.area = MELODEE_SCREEN_PAGE;
    CHECK (! screen->draw (a.plugin, &frame));
    frame.area = MELODEE_SCREEN_STRIP, frame.height = MELODEE_SCREEN_PAGE_HEIGHT;
    CHECK (! screen->draw (a.plugin, &frame) && padded == incremental);

    // Returning to the full page redraws it and preserves its group and current controls.
    std::vector<uint32_t> full (width * MELODEE_SCREEN_PAGE_HEIGHT, sentinel);
    frame.area = MELODEE_SCREEN_PAGE, frame.stride = width, frame.redraw_all = 0, frame.pixels = full.data();
    CHECK (screen->draw (a.plugin, &frame));
    CHECK (std::find (full.begin(), full.end(), sentinel) == full.end());
    const melodee_screen_input_t next { MELODEE_SCREEN_STEP, 1, 0 };
    CHECK (screen->input (a.plugin, &next));
    uint32_t ids[3] {};
    screen->controls (a.plugin, ids);
    CHECK (ids[0] == a.id ("Filter") && ids[1] == a.id ("Cube"));
    frame.area = MELODEE_SCREEN_STRIP, frame.height = height, frame.stride = stride, frame.pixels = padded.data();
    CHECK (screen->draw (a.plugin, &frame));
    screen->controls (a.plugin, ids);
    CHECK (ids[0] == a.id ("Filter") && ids[1] == a.id ("Cube"));
}
#else
// Nothing that only Melodee's screen uses is in the SP-16 build: not its extension, its page's text or a pad map. The
// plug-in never looks for that screen either.
void testSp16Only (const char* path)
{
    Instance a;
    CHECK (a.plugin->get_extension (a.plugin, MELODEE_SCREEN_CLAP) == nullptr && ! melodeeAsked);
    std::string bytes;
    if (std::FILE* f = std::fopen (path, "rb"))
    {
        char part[4096];
        while (const size_t got = std::fread (part, 1, sizeof (part), f))
            bytes.append (part, got);
        std::fclose (f);
    }
    CHECK (bytes.find ("org.sixteen.screen/2") != std::string::npos);
    for (const char* text : { "melodee.screen", "sample.screen", "pad_layout", "TURN K1", "WHEEL  ROW", "PUSH TO EDIT" })
        CHECK (bytes.find (text) == std::string::npos);
}
#endif
} // namespace

// The latency and tail the plug-in reports (measured in tests/engine.cpp), an absurd rate refused at activate,
// and a state loaded while the plug-in is deactivated — asleep, as after the host's idle gate — then played: it
// sounds from its first block as it was saved, the same to the bit as one loaded into a fresh instance, with
// nothing of what rang before the sleep.
void testLatencyTailAndSleep()
{
    {
        Instance a;
        const auto* latency = static_cast<const clap_plugin_latency*> (a.plugin->get_extension (a.plugin, CLAP_EXT_LATENCY));
        const auto* tail = static_cast<const clap_plugin_tail*> (a.plugin->get_extension (a.plugin, CLAP_EXT_TAIL));
        CHECK (latency != nullptr && latency->get (a.plugin) == 0);
        CHECK (tail != nullptr && tail->get (a.plugin) == 528000u); // the measured 11 s at 48 kHz, in frames
    }
    {
        Instance a (44100.0);
        const auto* tail = static_cast<const clap_plugin_tail*> (a.plugin->get_extension (a.plugin, CLAP_EXT_TAIL));
        CHECK (tail != nullptr && tail->get (a.plugin) == 485100u); // the same 11 s at 44.1 kHz
    }
    {
        const auto* d = factory->get_plugin_descriptor (factory, 0);
        const clap_plugin* p = factory->create_plugin (factory, &host, d->id);
        CHECK (p != nullptr && p->init (p));
        CHECK (! p->activate (p, 0.0, 1, 4096) && ! p->activate (p, std::numeric_limits<double>::quiet_NaN(), 1, 4096)
               && ! p->activate (p, 1e12, 1, 4096));
        CHECK (p->activate (p, 48000.0, 1, 4096));
        p->deactivate (p);
        p->destroy (p);
    }
    Memory saved;
    {
        Instance a;
        a.setup ({ { "Glide", 1.0 }, { "Morph", 0.8 }, { "Freq", 0.1 }, { "Filter", 8 }, { "Output", -12.0 }, { "Emphasis", 1.0 } }, 0.01);
        CHECK (a.state->save (a.plugin, &saved.out));
    }
    const Stereo x = loop (48000.0, 1.0);
    Instance asleep;
    asleep.setup ({ { "Filter", 8 }, { "Emphasis", 1.0 }, { "Freq", 0.0 } }, 0.01);
    asleep.run (x, 128); // rung up, then put to sleep
    asleep.plugin->stop_processing (asleep.plugin);
    asleep.plugin->deactivate (asleep.plugin);
    Memory intoAsleep;
    intoAsleep.bytes = saved.bytes;
    CHECK (asleep.state->load (asleep.plugin, &intoAsleep.in));
    CHECK (asleep.plugin->activate (asleep.plugin, 48000.0, 1, 4096) && asleep.plugin->start_processing (asleep.plugin));
    const Stereo woke = asleep.run (x, 128);
    Instance fresh;
    fresh.plugin->stop_processing (fresh.plugin);
    fresh.plugin->deactivate (fresh.plugin);
    Memory intoFresh;
    intoFresh.bytes = saved.bytes;
    CHECK (fresh.state->load (fresh.plugin, &intoFresh.in));
    CHECK (fresh.plugin->activate (fresh.plugin, 48000.0, 1, 4096) && fresh.plugin->start_processing (fresh.plugin));
    const Stereo expected = fresh.run (x, 128);
    CHECK (woke.l == expected.l && woke.r == expected.r);
}

// The SP-16 editor (org.sixteen.screen/1): its pages, the six encoders it names, and edits by touch.
void testSixteenScreen (const std::string& folder)
{
    Instance a;
    const auto* ext = static_cast<const sixteen_plugin_screen_v1_t*> (a.plugin->get_extension (a.plugin, SIXTEEN_EXT_SCREEN_V1));
    CHECK (ext != nullptr && ext->render != nullptr && ext->touch != nullptr && ext->selector_turn != nullptr
           && ext->selector_push != nullptr && ext->knobs != nullptr);
    if (ext == nullptr)
        return;
    uint32_t ids[6] = {};
    char tab[SIXTEEN_SCREEN_V1_TAB_NAME_SIZE] = {};
    auto known = [&] (uint32_t id) {
        if (id == SIXTEEN_SCREEN_V1_INVALID_PARAM_ID)
            return true;
        for (const auto& [name, have] : a.ids)
            if (have == id)
                return true;
        return false;
    };
    CHECK (ext->knobs (a.plugin, ids, tab));
    CHECK (std::strcmp (tab, "CORTEX - CUBE") == 0);
    CHECK (ids[0] == a.id ("Morph") && ids[1] == a.id ("Freq") && ids[2] == a.id ("Transform"));
    CHECK (ids[3] == a.id ("Emphasis") && ids[4] == a.id ("Filter") && ids[5] == a.id ("Glide"));
    // The editor is made on its first paint; a touch before it is not taken.
    CHECK (! ext->touch (a.plugin, SIXTEEN_TOUCH_V1_DOWN, 100, 150));

    std::vector<uint32_t> pixels ((size_t) SIXTEEN_SCREEN_V1_WIDTH * SIXTEEN_SCREEN_V1_HEIGHT, 0);
    sixteen_screen_surface_v1_t surf {};
    surf.pixels = pixels.data();
    surf.width = SIXTEEN_SCREEN_V1_WIDTH, surf.height = SIXTEEN_SCREEN_V1_HEIGHT, surf.stride = SIXTEEN_SCREEN_V1_WIDTH;
    surf.now_ms = 1000;
    CHECK (ext->render (a.plugin, &surf, true));
    CHECK (std::none_of (pixels.begin(), pixels.end(), [] (uint32_t px) { return (px >> 24) != 0xff; })); // all of it, opaque
    CHECK (writePng ((folder + "/screen-sp16-cube.png").c_str(), pixels.data(), surf.width, surf.height, surf.stride, 1));

    // Each tab opens its page and names its encoders, every one a parameter or empty.
    const char* pages[8] = { "CUBE", "FILTER", "SEQ", "TRIG", "KNOBS", "LFO", "ENV", "OUT" };
    const char* files[8] = { "cube", "filter", "seq", "trig", "knobs", "lfo", "env", "out" };
    for (int i = 7; i >= 0; --i)
    {
        const auto before = pixels;
        CHECK (ext->touch (a.plugin, SIXTEEN_TOUCH_V1_DOWN, 218 + i * 70 + 30, 24));
        ext->touch (a.plugin, SIXTEEN_TOUCH_V1_UP, 218 + i * 70 + 30, 24);
        CHECK (ext->knobs (a.plugin, ids, tab));
        CHECK (std::string (tab) == std::string ("CORTEX - ") + pages[i]);
        int bound = 0;
        for (const uint32_t id : ids)
        {
            CHECK (known (id));
            bound += id != SIXTEEN_SCREEN_V1_INVALID_PARAM_ID;
        }
        CHECK (bound >= 4);
        surf.now_ms += 40;
        CHECK (ext->render (a.plugin, &surf, false));
        CHECK (pixels != before);
        if (i > 0)
            CHECK (writePng ((folder + "/screen-sp16-" + files[i] + ".png").c_str(), pixels.data(), surf.width, surf.height, surf.stride, 1));
    }
    CHECK (std::strcmp (tab, "CORTEX - CUBE") == 0);

    // Dragging in the cube moves Morph across and Freq up, from where they were.
    const double morph0 = a.value ("Morph"), freq0 = a.value ("Freq");
    CHECK (ext->touch (a.plugin, SIXTEEN_TOUCH_V1_DOWN, 100, 150));
    CHECK (ext->touch (a.plugin, SIXTEEN_TOUCH_V1_MOVE, 150, 150));
    NEAR (a.value ("Morph"), morph0 + 50.0 / 192.0, 1e-6);
    NEAR (a.value ("Freq"), freq0, 1e-9);
    CHECK (ext->touch (a.plugin, SIXTEEN_TOUCH_V1_MOVE, 150, 100));
    NEAR (a.value ("Freq"), std::min (1.0, freq0 + 50.0 / 177.0), 1e-6);
    CHECK (ext->touch (a.plugin, SIXTEEN_TOUCH_V1_UP, 150, 100));
    const double morph1 = a.value ("Morph");

    // Dragging a card up 65 pixels adds half its range: the first card is Morph.
    CHECK (ext->touch (a.plugin, SIXTEEN_TOUCH_V1_DOWN, 520, 70));
    CHECK (ext->touch (a.plugin, SIXTEEN_TOUCH_V1_MOVE, 520, 5));
    NEAR (a.value ("Morph"), std::min (1.0, morph1 + 0.5), 1e-6);
    CHECK (ext->touch (a.plugin, SIXTEEN_TOUCH_V1_UP, 520, 5));
    // Outside the body's controls (the strip below the tabs, right of the plot) a touch is not taken.
    CHECK (! ext->touch (a.plugin, SIXTEEN_TOUCH_V1_DOWN, 100, 56));
    CHECK (! ext->touch (a.plugin, SIXTEEN_TOUCH_V1_DOWN, 503, 150));

    surf.now_ms += 40;
    CHECK (ext->render (a.plugin, &surf, false));
    // Left alone past its four awake seconds, with no sound and nothing moving, the page stops repainting.
    surf.now_ms += 5000;
    ext->render (a.plugin, &surf, false);
    surf.now_ms += 40;
    CHECK (! ext->render (a.plugin, &surf, false));
    surf.now_ms += 40;
    CHECK (! ext->render (a.plugin, &surf, false));
    // A full paint redraws the same picture, apart from the wordmark: a full paint wakes the page, and its title moves
    // while the page is awake.
    const auto settled = pixels;
    CHECK (ext->render (a.plugin, &surf, true));
    bool same = true;
    for (int y = 0; y < surf.height; ++y)
        for (int x = y < 54 ? 218 : 0; x < surf.width; ++x)
            same &= pixels[y * surf.stride + x] == settled[y * surf.stride + x];
    CHECK (same);
}

// A preset or project may be loaded between paints without the host running another audio block.
void testSixteenPresetCaption()
{
    Instance a;
    const auto* ext = static_cast<const sixteen_plugin_screen_v1_t*> (a.plugin->get_extension (a.plugin, SIXTEEN_EXT_SCREEN_V1));
    CHECK (ext != nullptr);
    if (ext == nullptr)
        return;
    std::vector<uint32_t> pixels (SIXTEEN_SCREEN_V1_WIDTH * SIXTEEN_SCREEN_V1_HEIGHT);
    sixteen_screen_surface_v1_t surf {};
    surf.width = surf.stride = SIXTEEN_SCREEN_V1_WIDTH;
    surf.height = SIXTEEN_SCREEN_V1_HEIGHT;
    surf.pixels = pixels.data();
    surf.now_ms = 1000;
    auto caption = [&] {
        CHECK (ext->render (a.plugin, &surf, true));
        std::vector<uint32_t> text;
        for (int y = 259; y < 279; ++y)
        {
            const auto row = pixels.begin() + y * surf.stride;
            text.insert (text.end(), row + 12, row + 211);
        }
        return text;
    };

    // Use the rendered bank names as references, including the first sequenced filter of Acid Steps.
    a.setup ({{"Filter", 10}});
    const auto acidTwins = caption();
    a.setup ({{"Filter", 3}});
    surf.now_ms += 40;
    const auto vowels = caption();
    a.setup ({{"Filter", 17}});
    surf.now_ms += 40;
    const auto deepAcid = caption();
    CHECK (vowels != deepAcid);

    CHECK (a.loadPreset ("talking-loop"));
    CHECK (caption() == vowels); // first paint at the same timestamp, with the previous block still recent
    Memory saved;
    CHECK (a.state->save (a.plugin, &saved.out));
    CHECK (a.loadPreset ("acid-sequence"));
    CHECK (a.value ("Filter") == 10);
    CHECK (caption() == acidTwins && acidTwins != deepAcid);
    a.played = 0;
    a.run (impulse (2048, 0.1f), 128);
    surf.now_ms += 40;
    CHECK (caption() == deepAcid); // the sounding step is F17 even though the Filter control is F10
    CHECK (a.state->load (a.plugin, &saved.in));
    CHECK (caption() == vowels);
    surf.now_ms += 2000;
    CHECK (caption() == vowels); // stays correct with the transport stopped
}

// sp16plugins SPEC 0.2: clap.remote-controls (12 pages), org.sixteen.screen/2 dirty rectangles,
// suggest_page, request_redraw coalescing, optional clap.timer-support, and paired touch gestures.
void testSixteenScreenV2AndRemoteControls ()
{
    Instance a;
    const auto* remote = static_cast<const clap_plugin_remote_controls_t*> (a.plugin->get_extension (a.plugin, CLAP_EXT_REMOTE_CONTROLS));
    const auto* remoteCompat = static_cast<const clap_plugin_remote_controls_t*> (a.plugin->get_extension (a.plugin, CLAP_EXT_REMOTE_CONTROLS_COMPAT));
    const auto* v2 = static_cast<const sixteen_plugin_screen_t*> (a.plugin->get_extension (a.plugin, SIXTEEN_EXT_SCREEN));
    const auto* v1 = static_cast<const sixteen_plugin_screen_v1_t*> (a.plugin->get_extension (a.plugin, SIXTEEN_EXT_SCREEN_V1));
    const auto* timer = static_cast<const clap_plugin_timer_support_t*> (a.plugin->get_extension (a.plugin, CLAP_EXT_TIMER_SUPPORT));
    CHECK (remote != nullptr && remote == remoteCompat);
    CHECK (v2 != nullptr && v2->struct_size >= sizeof (sixteen_plugin_screen_t) && v2->version == SIXTEEN_SCREEN_VERSION);
    CHECK (v2 != nullptr && v2->preferred_size != nullptr && v2->on_open != nullptr && v2->on_close != nullptr
           && v2->render != nullptr && v2->touch != nullptr && v2->selector_turn != nullptr && v2->selector_push != nullptr);
    CHECK (v1 != nullptr && timer != nullptr && timer->on_timer != nullptr);
    if (remote == nullptr || v2 == nullptr || v1 == nullptr || timer == nullptr)
        return;

    clap_remote_controls_page_t page {};
    const std::vector<const char*> expectedNames = cortex::hasSidechain // Env Source, ENV's seventh row, has a page of its own
        ? std::vector<const char*> { "CUBE", "FILTER 1/3", "FILTER 2/3", "FILTER 3/3", "SEQ", "TRIG 1/2", "TRIG 2/2", "KNOBS", "LFO 1/2", "LFO 2/2", "ENV 1/2", "ENV 2/2", "OUT" }
        : std::vector<const char*> { "CUBE", "FILTER 1/3", "FILTER 2/3", "FILTER 3/3", "SEQ", "TRIG 1/2", "TRIG 2/2", "KNOBS", "LFO 1/2", "LFO 2/2", "ENV", "OUT" };
    const uint32_t pageCount = (uint32_t) expectedNames.size();
    CHECK (remote->count (a.plugin) == pageCount && ! remote->get (a.plugin, pageCount, &page));
    for (uint32_t i = 0; i < pageCount; ++i)
    {
        std::memset (&page, 0, sizeof (page));
        CHECK (remote->get (a.plugin, i, &page));
        CHECK (page.page_id == i);
        CHECK (std::strcmp (page.page_name, expectedNames[i]) == 0);
        CHECK (page.param_ids[6] == CLAP_INVALID_ID && page.param_ids[7] == CLAP_INVALID_ID);
    }
    CHECK (remote->get (a.plugin, 0, &page) && page.param_ids[0] == a.id ("Morph") && page.param_ids[5] == a.id ("Glide"));
    CHECK (! cortex::hasSidechain || (remote->get (a.plugin, 11, &page) && page.param_ids[0] == a.id ("Env Source") && page.param_ids[1] == CLAP_INVALID_ID));
    CHECK (remote->get (a.plugin, pageCount - 1, &page) && page.param_ids[0] == a.id ("Drive") && page.param_ids[3] == a.id ("Spread")
           && page.param_ids[4] == CLAP_INVALID_ID);

    uint16_t prefW = 0, prefH = 0;
    CHECK (v2->preferred_size (a.plugin, &prefW, &prefH) && prefW == SIXTEEN_SCREEN_DEFAULT_WIDTH && prefH == SIXTEEN_SCREEN_DEFAULT_HEIGHT);

    const int redrawsBefore = redraw16Requests;
    const size_t timersBefore = registeredTimers.size();
    const size_t unregBefore = unregisteredTimers.size();
    suggestedPages.clear();
    v2->on_open (a.plugin, prefW, prefH);
    CHECK (registeredTimers.size() == timersBefore + 1 && registeredTimers.back().second == 40);
    CHECK (suggestedPages.size() == 1 && suggestedPages.back() == 0);
    const clap_id tid = registeredTimers.back().first;

    CHECK (redraw16Requests == redrawsBefore + 1); // opening requests the fresh canvas
    timer->on_timer (a.plugin, tid);
    timer->on_timer (a.plugin, tid);
    CHECK (redraw16Requests == redrawsBefore + 1);

    std::vector<uint32_t> pixels ((size_t) prefW * prefH, 0u);
    sixteen_screen_surface_t surf {};
    surf.struct_size = sizeof (surf);
    surf.version = SIXTEEN_SCREEN_VERSION;
    surf.pixels = pixels.data();
    surf.width = prefW;
    surf.height = prefH;
    surf.stride = prefW;
    surf.now_ms = 2000;

    auto outsideDirtyChanged = [&] (const std::vector<uint32_t>& prev, const sixteen_screen_rect_t* rects, uint32_t count) {
        for (int y = 0; y < prefH; ++y)
            for (int x = 0; x < prefW; ++x)
            {
                if (pixels[(size_t) y * prefW + (size_t) x] == prev[(size_t) y * prefW + (size_t) x])
                    continue;
                bool covered = false;
                for (uint32_t i = 0; i < count; ++i)
                    if (x >= rects[i].x && x < rects[i].x + rects[i].width && y >= rects[i].y && y < rects[i].y + rects[i].height)
                        covered = true;
                if (! covered)
                    return true;
            }
        return false;
    };

    sixteen_screen_rect_t rects[4] = {};
    // Defensive guard: no dirty-rect room paints nothing and returns 0.
    CHECK (v2->render (a.plugin, &surf, true, nullptr, 0) == 0);
    CHECK (std::all_of (pixels.begin(), pixels.end(), [] (uint32_t px) { return px == 0u; }));

    uint32_t n = v2->render (a.plugin, &surf, true, rects, 4);
    CHECK (n == 1 && rects[0].x == 0 && rects[0].y == 0 && rects[0].width == prefW && rects[0].height == prefH);
    CHECK (v2->render (a.plugin, &surf, false, rects, 4) == 0);

    // Tab switches and selector scrolling into the next 6-row bank emit suggest_page and clean dirty rects.
    suggestedPages.clear();
    auto prev = pixels;
    CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_DOWN, 218 + 1 * 70 + 30, 24)); // FILTER (page 1)
    v2->touch (a.plugin, SIXTEEN_TOUCH_UP, 218 + 1 * 70 + 30, 24);
    CHECK (suggestedPages.size() == 1 && suggestedPages.back() == 1);
    surf.now_ms += 40;
    n = v2->render (a.plugin, &surf, false, rects, 4);
    CHECK (n >= 1 && ! outsideDirtyChanged (prev, rects, n));

    // Advance selector from row 0 to row 6 -> FILTER 2/3 (page 2).
    for (int k = 0; k < 6; ++k)
        v2->selector_turn (a.plugin, 1);
    CHECK (suggestedPages.back() == 2);
    // The tab shown, tapped again, suggests its page again: the host's may have moved since. The rest of the page
    // suggests only a page that changed.
    suggestedPages.clear();
    CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_DOWN, 218 + 1 * 70 + 30, 24));
    v2->touch (a.plugin, SIXTEEN_TOUCH_UP, 218 + 1 * 70 + 30, 24);
    CHECK (suggestedPages.size() == 1 && suggestedPages.back() == 2);
    CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_DOWN, 300, 150));
    v2->touch (a.plugin, SIXTEEN_TOUCH_UP, 300, 150);
    CHECK (suggestedPages.size() == 1);

    // ENV, and down to its seventh row (Env Source), where there is one: the encoders follow to its own page.
    CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_DOWN, 218 + 6 * 70 + 30, 24));
    v2->touch (a.plugin, SIXTEEN_TOUCH_UP, 218 + 6 * 70 + 30, 24);
    CHECK (suggestedPages.back() == 10);
    for (int k = 0; k < 6; ++k)
        v2->selector_turn (a.plugin, 1);
    CHECK (suggestedPages.back() == (cortex::hasSidechain ? 11u : 10u));

    // Back to CUBE (page 0).
    CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_DOWN, 218 + 30, 24));
    v2->touch (a.plugin, SIXTEEN_TOUCH_UP, 218 + 30, 24);
    CHECK (suggestedPages.back() == 0);

    // Paired card drag gesture on Morph (first card on CUBE).
    Events emptyIn;
    OutEvents drain;
    a.params->flush (a.plugin, &emptyIn.in, &drain.out);
    const clap_id morphId = a.id ("Morph"), freqId = a.id ("Freq");
    CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_DOWN, 520, 70));
    CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_MOVE, 520, 40));
    CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_UP, 520, 40));
    OutEvents cardOut;
    a.params->flush (a.plugin, &emptyIn.in, &cardOut.out);
    CHECK (cardOut.stream.size() == 3);
    if (cardOut.stream.size() == 3)
    {
        CHECK (cardOut.stream[0].type == CLAP_EVENT_PARAM_GESTURE_BEGIN && cardOut.stream[0].id == morphId);
        CHECK (cardOut.stream[1].type == CLAP_EVENT_PARAM_VALUE && cardOut.stream[1].id == morphId);
        CHECK (cardOut.stream[2].type == CLAP_EVENT_PARAM_GESTURE_END && cardOut.stream[2].id == morphId);
    }

    // Dual-parameter cube drag (Morph + Freq), closed cleanly on on_close mid-drag.
    CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_DOWN, 100, 150));
    CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_MOVE, 130, 120));
    v2->on_close (a.plugin);
    CHECK (unregisteredTimers.size() == unregBefore + 1 && unregisteredTimers.back() == tid);
    OutEvents cubeOut;
    a.params->flush (a.plugin, &emptyIn.in, &cubeOut.out);
    int morphBeg = 0, morphEnd = 0, freqBeg = 0, freqEnd = 0, morphVal = 0, freqVal = 0;
    for (const auto& ev : cubeOut.stream)
    {
        if (ev.id == morphId && ev.type == CLAP_EVENT_PARAM_GESTURE_BEGIN) ++morphBeg;
        if (ev.id == morphId && ev.type == CLAP_EVENT_PARAM_GESTURE_END) ++morphEnd;
        if (ev.id == morphId && ev.type == CLAP_EVENT_PARAM_VALUE) ++morphVal;
        if (ev.id == freqId && ev.type == CLAP_EVENT_PARAM_GESTURE_BEGIN) ++freqBeg;
        if (ev.id == freqId && ev.type == CLAP_EVENT_PARAM_GESTURE_END) ++freqEnd;
        if (ev.id == freqId && ev.type == CLAP_EVENT_PARAM_VALUE) ++freqVal;
    }
    CHECK (morphBeg == 1 && morphEnd == 1 && morphVal >= 1);
    CHECK (freqBeg == 1 && freqEnd == 1 && freqVal >= 1);

    // Reopening syncs the host's encoder strip to a remembered non-zero tab (OUT, the last page),
    // and selector edits emit paired parameter gestures.
    v2->on_open (a.plugin, prefW, prefH);
    CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_DOWN, 218 + 7 * 70 + 30, 24)); // OUT
    v2->touch (a.plugin, SIXTEEN_TOUCH_UP, 218 + 7 * 70 + 30, 24);
    v2->on_close (a.plugin);
    suggestedPages.clear();
    v2->on_open (a.plugin, prefW, prefH);
    CHECK (suggestedPages.size() == 1 && suggestedPages.back() == pageCount - 1);
    v2->on_close (a.plugin);
}

// The SP-16's panel is resistive, so a finger that taps drifts. Up to 25 px of it, a tap on the plot, a list's row or a
// trigger's card is still a tap. Past that the plot and the card take it back, and a list scrolls by whole rows.
void testSixteenTapDrift()
{
    Instance a;
    const auto* v2 = static_cast<const sixteen_plugin_screen_t*> (a.plugin->get_extension (a.plugin, SIXTEEN_EXT_SCREEN));
    CHECK (v2 != nullptr);
    if (v2 == nullptr)
        return;
    const uint16_t W = SIXTEEN_SCREEN_DEFAULT_WIDTH, H = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
    v2->on_open (a.plugin, W, H);
    auto tap = [&] (Instance& on, int x, int y, int dx, int dy) {
        CHECK (v2->touch (on.plugin, SIXTEEN_TOUCH_DOWN, x, y));
        v2->touch (on.plugin, SIXTEEN_TOUCH_MOVE, x + dx, y + dy);
        v2->touch (on.plugin, SIXTEEN_TOUCH_UP, x + dx / 2, y + dy / 2);
    };
    std::vector<uint32_t> pixels ((size_t) W * H, 0u);
    sixteen_screen_surface_t surf { sizeof (surf), SIXTEEN_SCREEN_VERSION, pixels.data(), W, H, W, 0, 5000 };
    sixteen_screen_rect_t rects[SIXTEEN_SCREEN_MAX_DIRTY] = {};
    // CUBE's plot, the name of its view (no sound runs, so nothing else on it moves).
    auto plot = [&] {
        for (int i = 0; i < 6; ++i) // MORPH view's landscape is worked out over a few paints
            surf.now_ms += 40, v2->render (a.plugin, &surf, true, rects, SIXTEEN_SCREEN_MAX_DIRTY);
        std::vector<uint32_t> view;
        for (int y = 58; y < H; ++y)
            view.insert (view.end(), pixels.begin() + y * W + 217, pixels.begin() + y * W + 500);
        return view;
    };
    plot();
    const auto history = plot();
    tap (a, 350, 170, 0, 0);
    const auto landscape = plot();
    CHECK (history != landscape);
    tap (a, 350, 170, 18, -18);
    CHECK (plot() == history);
    tap (a, 350, 170, -25, 25);
    CHECK (plot() == landscape);
    tap (a, 350, 170, 40, 0);
    CHECK (plot() == landscape);
    tap (a, 350, 170, 0, 0);
    // KNOBS: a row tapped with some drift is picked (its knob is then the one the selector edits).
    v2->touch (a.plugin, SIXTEEN_TOUCH_DOWN, 218 + 4 * 70 + 30, 24);
    v2->touch (a.plugin, SIXTEEN_TOUCH_UP, 218 + 4 * 70 + 30, 24);
    const double freq = a.value ("Freq");
    tap (a, 100, 101 + 43 + 20, 14, -16);          // the second row, Freq
    CHECK (v2->selector_push (a.plugin) && v2->selector_turn (a.plugin, -4) && v2->selector_push (a.plugin));
    NEAR (a.value ("Freq"), freq - 4.0 / 128.0, 1e-6);
    v2->on_close (a.plugin);
    // TRIG 2/2's INC: a tap with some drift fires it, as a still one does (the sequence steps on).
    const Stereo x = loop (48000.0, 1.0);
    auto heard = [&] (int dx) {
        Instance b;
        b.setup ({ { "Sequence", 1 }, { "Inc Clock", 0 } }, 0.3);
        v2->on_open (b.plugin, W, H);
        CHECK (v2->touch (b.plugin, SIXTEEN_TOUCH_DOWN, 218 + 3 * 70 + 30, 24));
        v2->touch (b.plugin, SIXTEEN_TOUCH_UP, 218 + 3 * 70 + 30, 24);
        for (int k = 0; k < 6; ++k)
            v2->selector_turn (b.plugin, 1);
        if (dx >= 0)
            tap (b, 566, 115, dx, 0);
        return b.run (x, 128, {}, 2, nullptr, false);
    };
    const Stereo rest = heard (-1), fired = heard (0);
    CHECK (maxDifference (rest, fired) > 0.01f);
    CHECK (maxDifference (heard (20), fired) == 0.0f);
}

// A page edit and the host's own value (a knob, automation) for the same parameter, in one block and in one flush: the
// host's is the newer, so the filter plays it and the host never hears the page's after or beside it. Every control the
// page turns (the MPC's, or its own in the SP-16 build), found by walking its groups and rows; then the SP-16 page's
// drag, whose gesture still goes, in a pair.
void testPageAndHost()
{
    const Stereo quiet { std::vector<float> (128, 0.0f), std::vector<float> (128, 0.0f) };
    auto last = [] (const OutEvents& out, clap_id id, double otherwise) {
        for (const auto& v : out.values)
            if (v.first == id)
                otherwise = v.second;
        return otherwise;
    };
    for (const bool viaFlush : { false, true })
    {
        std::set<clap_id> seen;
        for (int group = 0; group < 9; ++group)
            for (int row = 0; row < 12; ++row)
            {
                Instance a;
                PageInput in (a);
                CHECK (in.screen != nullptr);
                if (in.screen == nullptr)
                    return;
                auto all = [&] {
                    std::map<clap_id, double> now;
                    for (const auto& [name, id] : a.ids)
                        a.params->get_value (a.plugin, id, &now[id]);
                    return now;
                };
                for (int k = 0; k < group; ++k)
                    in (MELODEE_SCREEN_STEP, 1);
                for (int k = 0; k < row; ++k)
                    in (MELODEE_SCREEN_WHEEL, 1);
                in (MELODEE_SCREEN_PUSH, 0);
                a.run (quiet, 128);
                const auto before = all();
                in (MELODEE_SCREEN_WHEEL, 1);
                clap_id moved = CLAP_INVALID_ID;
                for (const auto& [id, v] : all())
                    if (v != before.at (id) && (moved == CLAP_INVALID_ID || id == a.id ("Filter"))) // Filter brings its fields along
                        moved = id;
                if (moved == CLAP_INVALID_ID || ! seen.insert (moved).second)
                    continue;
                clap_param_info info {};
                for (uint32_t i = 0; i < a.params->count (a.plugin); ++i)
                    if (a.params->get_info (a.plugin, i, &info) && info.id == moved)
                        break;
                const double hosts = all()[moved] == info.min_value ? info.max_value : info.min_value;
                OutEvents out;
                Events host;
                host.param (0, moved, hosts);
                if (viaFlush)
                    a.params->flush (a.plugin, &host.in, &out.out);
                else
                    a.run (quiet, 128, { { 0, moved, hosts } }, 2, &out);
                a.run (quiet, 128, {}, 2, &out);
                const double now = all()[moved];
                CHECK (now == hosts);
                CHECK (last (out, moved, hosts) == now); // told nothing: the host keeps its own
            }
        CHECK (seen.size() > 25);
    }

    // The SP-16 page: a drag of Morph's card, queued, and the host's Morph (and, the third time, its Freq, which takes
    // nothing from the drag's Morph).
    for (int how = 0; how < 3; ++how)
    {
        Instance a;
        const auto* v2 = static_cast<const sixteen_plugin_screen_t*> (a.plugin->get_extension (a.plugin, SIXTEEN_EXT_SCREEN));
        CHECK (v2 != nullptr);
        if (v2 == nullptr)
            return;
        v2->on_open (a.plugin, SIXTEEN_SCREEN_DEFAULT_WIDTH, SIXTEEN_SCREEN_DEFAULT_HEIGHT);
        CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_DOWN, 520, 70));
        CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_MOVE, 520, 40));
        CHECK (v2->touch (a.plugin, SIXTEEN_TOUCH_UP, 520, 40));
        const clap_id morph = a.id ("Morph"), set = how == 2 ? a.id ("Freq") : morph;
        const double dragged = a.value ("Morph");
        CHECK (dragged != 0.125);
        OutEvents out;
        Events host;
        host.param (0, set, 0.125);
        if (how == 1)
            a.params->flush (a.plugin, &host.in, &out.out);
        else
            a.run (quiet, 128, { { 0, set, 0.125 } }, 2, &out);
        a.run (quiet, 128, {}, 2, &out);
        int begins = 0, ends = 0;
        for (const auto& e : out.stream)
            if (e.id == morph)
                begins += e.type == CLAP_EVENT_PARAM_GESTURE_BEGIN, ends += e.type == CLAP_EVENT_PARAM_GESTURE_END;
        CHECK (begins == 1 && ends == 1);
        CHECK (a.value ("Morph") == (how == 2 ? dragged : 0.125));
        CHECK (last (out, morph, how == 2 ? -1.0 : 0.125) == a.value ("Morph"));
        v2->on_close (a.plugin);
    }
}

// An SP-16 host that saves a plug-in's state only once it is marked dirty (freesp16 0.4.1): this one offers no
// Melodee screen, and clap.state's mark_dirty (counted). Every other test runs on `host`, without it.
int stateMarks = 0;
const void* sp16SaveHostExtension (const clap_host* h, const char* id)
{
    static const clap_host_state state { [] (const clap_host*) { ++stateMarks; } };
    if (std::strcmp (id, CLAP_EXT_STATE) == 0)
        return &state;
    if (std::strcmp (id, MELODEE_SCREEN_CLAP_HOST) == 0)
        return nullptr;
    return hostExtension (h, id);
}

clap_host sp16SaveHost {
    CLAP_VERSION, nullptr, "Cortex Filter SP-16 save test host", "tests", "", "1",
    sp16SaveHostExtension, [] (const clap_host*) {}, [] (const clap_host*) { ++processes; }, [] (const clap_host*) {},
};

// A state's sequence `q`'s length (its "SEQS" block: tag, count, steps, then each sequence's length and steps).
int sequenceLength (Instance& a, int q)
{
    Memory m;
    if (! a.state->save (a.plugin, &m.out))
        return -1;
    const auto seqs = std::search (m.bytes.begin(), m.bytes.end(), std::begin ("SEQS"), std::begin ("SEQS") + 4);
    const size_t at = (size_t) (seqs - m.bytes.begin()) + 12 + (size_t) (q - 1) * (1 + cortex::maxSteps);
    return seqs == m.bytes.end() || at >= m.bytes.size() ? -1 : m.bytes[at];
}

// The SP-16 page's edits are what a state holds, and the host does not count the page's own value reports as a change
// of state, so the page calls mark_dirty: once a drag ends (never while the finger moves), once for a selector edit,
// once for a step added to a sequence (no parameter moves), and once for a drag the closing page ends. Tabs, the
// selector's rows, the sequencer's triggers, opening and closing the page, a host's own edits and the sequence playing
// mark nothing.
void testSixteenSaveMarks()
{
    stateMarks = 0;
    Instance a (48000.0, 4096, &sp16SaveHost);
    const auto* v2 = static_cast<const sixteen_plugin_screen_t*> (a.plugin->get_extension (a.plugin, SIXTEEN_EXT_SCREEN));
    CHECK (v2 != nullptr);
    if (v2 == nullptr)
        return;
    auto touch = [&] (int phase, int x, int y) { return v2->touch (a.plugin, phase, x, y); };
    auto tap = [&] (int x, int y) {
        CHECK (touch (SIXTEEN_TOUCH_DOWN, x, y));
        touch (SIXTEEN_TOUCH_UP, x, y);
    };
    auto tab = [&] (int i) { tap (218 + i * 70 + 30, 24); }; // CUBE, FILTER, SEQ, TRIG ...
    uint16_t w = 0, h = 0;
    CHECK (v2->preferred_size (a.plugin, &w, &h));

    // Opening, the tabs, the selector's rows and closing with no edit: nothing.
    v2->on_open (a.plugin, w, h);
    for (int i : { 1, 2, 3, 4, 5, 6, 7, 1 })
        tab (i);
    CHECK (v2->selector_turn (a.plugin, 2));
    CHECK (v2->selector_turn (a.plugin, -2));
    tab (0);
    v2->on_close (a.plugin);
    v2->on_open (a.plugin, w, h);
    CHECK (stateMarks == 0);

    // The cube dragged: nothing while the finger moves, one mark at its release. The selector on CUBE picks the next
    // filter: one mark.
    const double morph = a.value ("Morph"), filter = a.value ("Filter");
    CHECK (touch (SIXTEEN_TOUCH_DOWN, 100, 150));
    CHECK (touch (SIXTEEN_TOUCH_MOVE, 125, 125));
    CHECK (touch (SIXTEEN_TOUCH_MOVE, 150, 100));
    CHECK (a.value ("Morph") != morph);
    CHECK (stateMarks == 0);
    CHECK (touch (SIXTEEN_TOUCH_UP, 150, 100));
    CHECK (stateMarks == 1);
    CHECK (v2->selector_turn (a.plugin, 1));
    CHECK (a.value ("Filter") != filter);
    CHECK (stateMarks == 2);

    // FILTER's second card (a field of the edit filter, kept in the bank): one mark, at the release.
    tab (1);
    const double cube = a.value ("Cube");
    CHECK (touch (SIXTEEN_TOUCH_DOWN, 657, 120));
    CHECK (touch (SIXTEEN_TOUCH_MOVE, 657, 100));
    CHECK (touch (SIXTEEN_TOUCH_MOVE, 657, 80));
    CHECK (a.value ("Cube") != cube);
    CHECK (stateMarks == 2);
    CHECK (touch (SIXTEEN_TOUCH_UP, 657, 80));
    CHECK (stateMarks == 3);

    // TRIG 2/2's INC, DEC and RESET fire the sequencer and save nothing.
    tab (3);
    for (int k = 0; k < 6; ++k)
        v2->selector_turn (a.plugin, 1);
    clap_remote_controls_page_t page {};
    const auto* remote = static_cast<const clap_plugin_remote_controls_t*> (a.plugin->get_extension (a.plugin, CLAP_EXT_REMOTE_CONTROLS));
    CHECK (remote != nullptr && remote->get (a.plugin, 6, &page) && page.param_ids[0] == a.id ("Inc") && page.param_ids[2] == a.id ("Reset"));
    for (int k = 0; k < 3; ++k)
    {
        const int asked = processes;
        tap (506 + (k % 2) * 137 + 60, 58 + (k / 2) * 114 + 57);
        CHECK (processes > asked); // the press reached the sequencer's queue, so the page asked for a process call
    }
    CHECK (stateMarks == 3);

    // A host's edit (Sequence 1, the factory's), the sequence playing on a phrase for two seconds, and stopped: nothing.
    // The same state with no sequence sounds otherwise, so the sequence is heard stepping.
    a.setup ({ { "Sequence", 1 }, { "Inc Clock", 7 }, { "Reset Clock", 1 } }, 0.05);
    Memory copy;
    CHECK (a.state->save (a.plugin, &copy.out));
    Instance still;
    CHECK (still.state->load (still.plugin, &copy.in));
    still.setup ({ { "Sequence", 0 } }, 0.05);
    const Stereo phrase = loop (48000.0, 2.0);
    still.played = a.played;
    const Stereo stepped = a.run (phrase, 128), held = still.run (phrase, 128);
    CHECK (maxDifference (stepped, held) > 1e-3f);
    a.run (Stereo { std::vector<float> (9600, 0.0f), std::vector<float> (9600, 0.0f) }, 128, {}, 2, nullptr, false);
    CHECK (stateMarks == 3);

    // SEQ: the selector to "+ Add step" (the row after the last step), then Push: a step added, no parameter moved,
    // one mark.
    tab (2);
    const int length = sequenceLength (a, 1);
    CHECK (length > 0 && length < cortex::maxSteps);
    CHECK (v2->selector_turn (a.plugin, length));
    CHECK (stateMarks == 3);
    CHECK (v2->selector_push (a.plugin));
    CHECK (sequenceLength (a, 1) == length + 1);
    CHECK (stateMarks == 4);

    // A cube drag the closing page ends: one mark, at the close.
    tab (0);
    CHECK (touch (SIXTEEN_TOUCH_DOWN, 100, 150));
    CHECK (touch (SIXTEEN_TOUCH_MOVE, 60, 190));
    CHECK (stateMarks == 4);
    v2->on_close (a.plugin);
    CHECK (stateMarks == 5);
}

// The SP-16 editor paints in parts. Two instances are played and touched alike: one is only ever painted in parts,
// the other whole on every frame. Every pixel a partial paint changes lies in a rectangle it reports, the parts add
// up to the whole picture on every frame, and a list that reads the same is left alone while sound moves the plot
// beside it. A pixel scribbled on the list before each partial paint shows a repaint that went unreported.
void testSixteenPartialPaints()
{
    Instance parts, whole;
    Instance* both[2] = { &parts, &whole };
    const sixteen_plugin_screen_t* ext[2] = {};
    for (int i = 0; i < 2; ++i)
        ext[i] = static_cast<const sixteen_plugin_screen_t*> (both[i]->plugin->get_extension (both[i]->plugin, SIXTEEN_EXT_SCREEN));
    CHECK (ext[0] != nullptr && ext[1] != nullptr);
    if (ext[0] == nullptr || ext[1] == nullptr)
        return;
    const uint16_t W = SIXTEEN_SCREEN_DEFAULT_WIDTH, H = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
    const int listRight = 217, scopeRight = 500, tabsBottom = 58; // the list panel's and the plot's right edges
    const int markX = 100, markY = 280;                           // in the list panel, under its rows
    const uint32_t mark = 0xffff00ffu;
    std::vector<uint32_t> pixels[2] { std::vector<uint32_t> ((size_t) W * H, 0u), std::vector<uint32_t> ((size_t) W * H, 0u) };
    sixteen_screen_surface_t surf[2] {};
    sixteen_screen_rect_t rects[SIXTEEN_SCREEN_MAX_DIRTY] = {}, all[SIXTEEN_SCREEN_MAX_DIRTY] = {};
    for (int i = 0; i < 2; ++i)
    {
        ext[i]->on_open (both[i]->plugin, W, H);
        surf[i].struct_size = sizeof (surf[i]), surf[i].version = SIXTEEN_SCREEN_VERSION, surf[i].pixels = pixels[i].data();
        surf[i].width = W, surf[i].height = H, surf[i].stride = W, surf[i].now_ms = 5000;
        CHECK (ext[i]->render (both[i]->plugin, &surf[i], true, all, SIXTEEN_SCREEN_MAX_DIRTY) == 1);
    }
    const Stereo sound = loop (48000.0, 6.0, 3);
    size_t at = 0;
    int outside = 0, unequal = 0, paints = 0, listChanges = 0;
    uint32_t count = 0;        // the rectangles of the last partial paint
    bool listPainted = false;  // it took in the list panel
    auto listOf = [&] (const std::vector<uint32_t>& px) {
        std::vector<uint32_t> list;
        for (int y = tabsBottom; y < H; ++y)
            list.insert (list.end(), px.begin() + y * W, px.begin() + y * W + listRight);
        return list;
    };
    auto frame = [&] (bool withSound, const std::vector<Change>& changes = {}) {
        if (withSound)
        {
            const size_t n = 1920; // 40 ms
            if (at + n > sound.l.size())
                at = 0;
            const Stereo slice { std::vector<float> (sound.l.begin() + at, sound.l.begin() + at + n), std::vector<float> (sound.r.begin() + at, sound.r.begin() + at + n) };
            at += n;
            for (Instance* inst : both)
                inst->run (slice, 128, changes);
        }
        surf[0].now_ms += 40, surf[1].now_ms += 40;
        // In parts, with the scribble on the list.
        uint32_t& scribbled = pixels[0][(size_t) markY * W + markX];
        const uint32_t under = scribbled;
        scribbled = mark;
        const auto before = pixels[0];
        count = ext[0]->render (parts.plugin, &surf[0], false, rects, SIXTEEN_SCREEN_MAX_DIRTY);
        listPainted = false;
        for (uint32_t i = 0; i < count; ++i)
            listPainted |= rects[i].x < listRight && rects[i].y + rects[i].height > tabsBottom;
        bool out = false;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                if (pixels[0][(size_t) y * W + x] != before[(size_t) y * W + x])
                {
                    bool covered = false;
                    for (uint32_t i = 0; i < count; ++i)
                        covered |= x >= rects[i].x && x < rects[i].x + rects[i].width && y >= rects[i].y && y < rects[i].y + rects[i].height;
                    out |= ! covered;
                }
        outside += out;
        if (scribbled == mark)
            scribbled = under; // left alone: the scribble comes off again
        // Whole, on the other instance: the same picture, the wordmark's cell aside (a whole paint keeps it awake).
        const auto listBefore = listOf (pixels[1]);
        ext[1]->render (whole.plugin, &surf[1], true, all, SIXTEEN_SCREEN_MAX_DIRTY);
        listChanges += listOf (pixels[1]) != listBefore;
        bool same = true;
        for (int y = 0; y < H; ++y)
            for (int x = y < 54 ? 218 : 0; x < W; ++x)
                same &= pixels[0][(size_t) y * W + x] == pixels[1][(size_t) y * W + x];
        unequal += ! same;
        ++paints;
    };
    auto touch = [&] (int phase, int x, int y) {
        bool used = false;
        for (int i = 0; i < 2; ++i)
            used = ext[i]->touch (both[i]->plugin, phase, x, y);
        return used;
    };
    auto tab = [&] (int i) {
        touch (SIXTEEN_TOUCH_DOWN, 218 + i * 70 + 30, 24);
        touch (SIXTEEN_TOUCH_UP, 218 + i * 70 + 30, 24);
    };
    auto turn = [&] (int delta) {
        for (int i = 0; i < 2; ++i)
            ext[i]->selector_turn (both[i]->plugin, delta);
    };

    // CUBE with sound: the cube sways and the waterfall runs, so both panels are painted on every frame. (Sound runs
    // from the first frame to the last but the rest at the end: the twin is painted on every frame, and a rest before
    // a sounding frame would set the two instances' sway clocks apart.)
    for (int i = 0; i < 24; ++i)
    {
        frame (true);
        CHECK (count >= 1 && listPainted);
    }
    // FILTER with sound: once the page has been drawn, only the plot beside the list is, frame after frame.
    tab (1);
    frame (true);
    int listPaints = 0, plotOnly = 0;
    for (int i = 0; i < 24; ++i)
    {
        frame (true);
        CHECK (count >= 1);
        listPaints += listPainted;
        for (uint32_t k = 0; k < count; ++k)
            plotOnly += rects[k].x == listRight && rects[k].x + rects[k].width == scopeRight && rects[k].y == tabsBottom;
    }
    CHECK (listPaints == 0);
    CHECK (plotOnly == 24);
    // A turn of the selector moves the cursor: the list is painted with the next frame, and then rests again.
    turn (1);
    frame (true);
    CHECK (listPainted);
    frame (true);
    CHECK (! listPainted);
    // A value the host moves is painted too, when its row is on the list but not among the six cards: LFO > Morph
    // with the cursor on LFO's last row.
    tab (5);
    for (int i = 0; i < 6; ++i)
        turn (1);
    frame (true);
    frame (true);
    CHECK (! listPainted);
    frame (true, { { 0, parts.id ("LFO > Morph"), 0.5 } });
    CHECK (listPainted);
    frame (true);
    CHECK (! listPainted);
    // SEQ with a sequence running: the list is painted in the frames in which it changes (the step lit moves on),
    // and in no other.
    CHECK (parts.loadPreset ("acid-sequence") && whole.loadPreset ("acid-sequence"));
    tab (2);
    for (int i = 0; i < 8; ++i)
        frame (true);
    listPaints = 0, listChanges = 0;
    for (int i = 0; i < 60; ++i)
        frame (true), listPaints += listPainted;
    CHECK (listChanges > 2 && listChanges < 30);
    CHECK (listPaints == listChanges);
    // A card dragged on CUBE, then left alone until the page rests.
    tab (0);
    touch (SIXTEEN_TOUCH_DOWN, 520, 70);
    for (int i = 1; i <= 6; ++i)
    {
        touch (SIXTEEN_TOUCH_MOVE, 520, 70 - 5 * i);
        frame (true);
        CHECK (count >= 1);
    }
    touch (SIXTEEN_TOUCH_UP, 520, 40);
    for (int i = 0; i < 130; ++i)
        frame (false);
    CHECK (count == 0);
    CHECK (paints > 250 && outside == 0);
    CHECK (unequal == 0);
    for (int i = 0; i < 2; ++i)
        ext[i]->on_close (both[i]->plugin);
}

int main (int argc, char** argv)
{
    setTestFpMode();
    if (argc < 3)
    {
        std::fprintf (stderr, "usage: host CortexFilter.clap OUT_FOLDER\n");
        return 2;
    }
    void* library = dlopen (argv[1], RTLD_NOW | RTLD_LOCAL);
    if (library == nullptr)
    {
        std::printf ("FAIL dlopen: %s\n", dlerror());
        return 1;
    }
    entry = static_cast<const clap_plugin_entry*> (dlsym (library, "clap_entry"));
    if (entry == nullptr || ! entry->init (argv[1]))
    {
        std::printf ("FAIL no clap_entry\n");
        return 1;
    }
    factory = static_cast<const clap_plugin_factory*> (entry->get_factory (CLAP_PLUGIN_FACTORY_ID));
    const std::string folder = argv[2];
    testDescription();
    testParameters();
    testSidechain();
    testState();
    testPresets();
    testResponse();
    testKnownFilters();
    testBlockSizes();
    testRouting();
    testExtremes();
    testSequencerGaps();
    testIdleGate();
    testPagePresses();
    testLatencyTailAndSleep();
    demos (folder);
#if CORTEX_SP16
    testSp16Only (argv[1]);
#else
    testScreen (folder);
    testPageKeys();
    testFxStrip (folder);
#endif
    testSixteenScreen (folder);
    testSixteenPresetCaption();
    testSixteenScreenV2AndRemoteControls ();
    testSixteenTapDrift();
    testPageAndHost();
    testSixteenSaveMarks();
    testSixteenPartialPaints();
    if (argc > 3)
    {
        void* hookLibrary = dlopen (argv[3], RTLD_NOW | RTLD_LOCAL);
        const auto* hookEntry = hookLibrary ? static_cast<const clap_plugin_entry*> (dlsym (hookLibrary, "clap_entry")) : nullptr;
        CHECK (hookEntry != nullptr && hookEntry->init (argv[3]));
        if (hookEntry != nullptr)
        {
            testBlockInsideLoad (static_cast<const clap_plugin_factory*> (hookEntry->get_factory (CLAP_PLUGIN_FACTORY_ID)));
            testBlockInsidePageEdit (static_cast<const clap_plugin_factory*> (hookEntry->get_factory (CLAP_PLUGIN_FACTORY_ID)));
            hookEntry->deinit();
        }
    }
    else
    {
        std::printf ("FAIL no load-hook build given (the third argument)\n");
        ++failures;
    }
    entry->deinit();
    std::printf ("host: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
