// The desktop plug-in (src/cortex.cpp, compiled into this test with HDSLAVE_LOAD_HOOK) loading a state while it plays:
// a block that runs between two of the load's steps on the main thread, as the audio thread may, hears the whole
// load, settled, or none of it. That block and every one after it are the same, to the bit, as with the load just
// before it or just after it. Before this fix (the MPC's 0.3.9, carried onto this copy of 0.3.4) a block after the
// load published its values but before it asked for the settle took them gliding, and the settle came a block late.
// Then again with a value a flush changed still waiting when the load starts: the block takes the load whole, or that
// value alone, or nothing yet (the value and the load both at the next block). Then with a page edit to the bank
// waiting (Restore). The state carries a bank of its own (the MPC's 0.3.10): up to then the bank went in slot by slot
// before the values, so a block partway through heard the state's filters with the old values. And a page input that
// edits the bank (Copy) is heard all at once, values and bank, and a page's bank edit reaches the sound at all. And a
// block that has read what is waiting but not yet the count when the load ends (the hook's step 100) takes it whole.
//   load_test
#include <clap/clap.h>
#include "melodee_screen.h"
#include "filters.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

extern "C" const clap_plugin_entry clap_entry;

namespace
{
int checks = 0, failures = 0;
#define CHECK(c) do { ++checks; if (! (c)) { ++failures; std::printf ("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

// The hook the plug-in calls at each step of a load: `loadPoint` runs there.
std::function<void (int)> loadPoint;
struct LoadHook { void (*point) (const clap_host*, int step); };
const LoadHook loadHook { [] (const clap_host*, int step) { if (loadPoint) loadPoint (step); } };

const void* hostExtension (const clap_host*, const char* id)
{
    return std::strcmp (id, "hdslave.test.load-point") == 0 ? &loadHook : nullptr;
}

clap_host host {
    CLAP_VERSION, nullptr, "Cortex load test", "tests", "", "1",
    hostExtension, [] (const clap_host*) {}, [] (const clap_host*) {}, [] (const clap_host*) {},
};

// Parameter values for one block, at its first frame.
struct InEvents
{
    std::vector<clap_event_param_value> list;
    clap_input_events in { this,
                           [] (const clap_input_events* l) -> uint32_t { return (uint32_t) static_cast<const InEvents*> (l->ctx)->list.size(); },
                           [] (const clap_input_events* l, uint32_t i) -> const clap_event_header* {
                               return &static_cast<const InEvents*> (l->ctx)->list[i].header;
                           } };
};
clap_output_events anyOut { nullptr, [] (const clap_output_events*, const clap_event_header*) { return true; } };

struct Bytes
{
    std::vector<uint8_t> data;
    size_t read = 0;
    clap_ostream out { this, [] (const clap_ostream* s, const void* d, uint64_t n) -> int64_t {
        auto& b = *static_cast<Bytes*> (s->ctx);
        b.data.insert (b.data.end(), static_cast<const uint8_t*> (d), static_cast<const uint8_t*> (d) + n);
        return (int64_t) n;
    } };
    clap_istream in { this, [] (const clap_istream* s, void* d, uint64_t n) -> int64_t {
        auto& b = *static_cast<Bytes*> (s->ctx);
        const size_t k = std::min<size_t> ((size_t) n, b.data.size() - b.read);
        std::memcpy (d, b.data.data() + b.read, k);
        b.read += k;
        return (int64_t) k;
    } };
};

// A plug-in playing at 48 kHz, fed the same noise every run, one 128-frame block at a time.
struct Instance
{
    const clap_plugin_factory* factory = nullptr;
    const clap_plugin* plugin = nullptr;
    const clap_plugin_params* params = nullptr;
    const clap_plugin_state* state = nullptr;
    std::map<std::string, clap_id> ids;
    uint64_t played = 0;
    uint32_t noise = 7;

    Instance()
    {
        factory = static_cast<const clap_plugin_factory*> (clap_entry.get_factory (CLAP_PLUGIN_FACTORY_ID));
        plugin = factory->create_plugin (factory, &host, factory->get_plugin_descriptor (factory, 0)->id);
        CHECK (plugin != nullptr && plugin->init (plugin));
        params = static_cast<const clap_plugin_params*> (plugin->get_extension (plugin, CLAP_EXT_PARAMS));
        state = static_cast<const clap_plugin_state*> (plugin->get_extension (plugin, CLAP_EXT_STATE));
        for (uint32_t i = 0; params != nullptr && i < params->count (plugin); ++i)
        {
            clap_param_info info {};
            params->get_info (plugin, i, &info);
            ids[info.name] = info.id;
        }
        CHECK (plugin->activate (plugin, 48000.0, 1, 4096));
        CHECK (plugin->start_processing (plugin));
    }
    double value (const std::string& name)
    {
        double v = 0.0;
        CHECK (ids.count (name) == 1 && params->get_value (plugin, ids[name], &v));
        return v;
    }
    // An input on the plug-in's page, as the MPC's screen sends it.
    bool input (uint32_t kind, int value)
    {
        const auto* screen = static_cast<const melodee_screen_t*> (plugin->get_extension (plugin, MELODEE_SCREEN_CLAP));
        const melodee_screen_input_t e { kind, value, 0 };
        return screen != nullptr && screen->input (plugin, &e);
    }
    // A value set through a flush, outside the blocks.
    void flush (const std::string& name, double v)
    {
        InEvents e;
        clap_event_param_value pv {};
        pv.header = { sizeof (pv), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
        pv.param_id = ids[name];
        pv.note_id = pv.port_index = pv.channel = pv.key = -1;
        pv.value = v;
        e.list.push_back (pv);
        params->flush (plugin, &e.in, &anyOut);
    }
    ~Instance()
    {
        plugin->stop_processing (plugin);
        plugin->deactivate (plugin);
        plugin->destroy (plugin);
    }
    // One block; `set` values at its first frame. Appends both channels to `heard`.
    void block (std::vector<float>& heard, const std::vector<std::pair<std::string, double>>& set = {})
    {
        float inL[128], inR[128], outL[128] {}, outR[128] {};
        for (int i = 0; i < 128; ++i)
        {
            noise = noise * 1664525u + 1013904223u;
            inL[i] = ((float) (noise >> 8) / 16777216.0f - 0.5f);
            noise = noise * 1664525u + 1013904223u;
            inR[i] = ((float) (noise >> 8) / 16777216.0f - 0.5f);
        }
        InEvents e;
        for (const auto& [name, v] : set)
        {
            CHECK (ids.count (name) == 1);
            clap_event_param_value pv {};
            pv.header = { sizeof (pv), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
            pv.param_id = ids[name];
            pv.note_id = pv.port_index = pv.channel = pv.key = -1;
            pv.value = v;
            e.list.push_back (pv);
        }
        clap_event_transport tr {};
        tr.header = { sizeof (tr), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_TRANSPORT, 0 };
        tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_IS_PLAYING;
        tr.tempo = 120.0;
        tr.song_pos_beats = (clap_beattime) ((double) played * 2.0 / 48000.0 * (double) CLAP_BEATTIME_FACTOR);
        float* ins[2] = { inL, inR };
        float* outs[2] = { outL, outR };
        clap_audio_buffer input {}, output {};
        input.data32 = ins, input.channel_count = 2;
        output.data32 = outs, output.channel_count = 2;
        clap_process p {};
        p.steady_time = (int64_t) played;
        p.frames_count = 128;
        p.transport = &tr;
        p.audio_inputs = &input;
        p.audio_inputs_count = 1;
        p.audio_outputs = &output;
        p.audio_outputs_count = 1;
        p.in_events = &e.in;
        p.out_events = &anyOut;
        CHECK (plugin->process (plugin, &p) != CLAP_PROCESS_ERROR);
        played += 128;
        heard.insert (heard.end(), outL, outL + 128);
        heard.insert (heard.end(), outR, outR + 128);
    }
};

void testBlockInsideLoad()
{
    std::vector<uint8_t> state; // far from what plays: another filter, morphed, quieter, and a bank of its own
    {
        Instance s;
        std::vector<float> ignored;
        s.block (ignored, { { "Filter", 1 }, { "Left Gain", -12.0 }, { "Right Gain", -9.0 }, { "Morph Offset", 40.0 } });
        s.block (ignored, { { "Filter", 10 }, { "Freq Offset", -30.0 }, { "Morph", 0.9 }, { "Output", -12.0 } });
        for (int i = 0; i < 4; ++i)
            s.block (ignored);
        Bytes b;
        CHECK (s.state->save (s.plugin, &b.out));
        state = b.data;
    }
    for (const int waiting : { 0, 1, 2 }) // nothing, a flush's value, a page edit to the bank
    {
        // `where` -1: the load, then the blocks; -2: a block, the load, the rest; -3: a block before the waiting edit
        // too; -4: the load inside a block, after it read the flags (the hook's step 100); else a block at that step of
        // the load.
        auto run = [&] (int where, int* steps)
        {
            Instance a;
            std::vector<float> heard;
            if (waiting == 2) // F01 edited, and the page's Restore armed: its second push puts the factory's F01 back
            {
                a.block (heard, { { "Filter", 1 }, { "Freq Offset", -30.0 } });
                CHECK (a.input (MELODEE_SCREEN_STEP, 1) && a.input (MELODEE_SCREEN_WHEEL, 16) && a.input (MELODEE_SCREEN_PUSH, 0));
            }
            for (int i = 0; i < 8; ++i)
                a.block (heard);
            if (where == -3)
                a.block (heard);
            if (waiting == 1)
                a.flush ("Morph", 0.2);
            else if (waiting == 2)
                CHECK (a.input (MELODEE_SCREEN_PUSH, 0) && a.value ("Freq Offset") == 0.0);
            if (where == -2)
                a.block (heard);
            auto load = [&] {
                Bytes b;
                b.data = state;
                CHECK (a.state->load (a.plugin, &b.in));
            };
            if (where == -4)
            {
                bool loaded = false;
                loadPoint = [&] (int step) { if (step == 100 && ! loaded) loaded = true, load(); };
                a.block (heard);
                loadPoint = nullptr;
                CHECK (loaded);
            }
            else
            {
                loadPoint = [&] (int step) {
                    if (step == 100) // a block's own (-4's)
                        return;
                    if (steps != nullptr) *steps = std::max (*steps, step);
                    if (step == where) a.block (heard);
                };
                load();
                loadPoint = nullptr;
            }
            if (where == -1) // saved again before any block takes it: the state as it was loaded, bank and all
            {
                Bytes again;
                CHECK (a.state->save (a.plugin, &again.out) && again.data == state);
                a.block (heard);
            }
            for (int i = 0; i < 24; ++i)
                a.block (heard);
            return heard;
        };
        int steps = 0;
        const auto loadFirst = run (-1, &steps), blockFirst = run (-2, nullptr), blockBefore = run (-3, nullptr);
        CHECK (steps == 7); // a state's: before its bank, partway through it, after it, then as a preset's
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
                std::printf ("  a block at step %d of %d of a load%s heard part of it\n", step, steps,
                             waiting == 1 ? " (a value waiting)" : waiting == 2 ? " (a page edit waiting)" : "");
            CHECK (whole || none || held);
            CHECK (step != 1 || none);
            CHECK (step != steps || whole);
        }
    }
}

// A block that runs while a page input is being written hears all of it or none of it. Copy puts the filter Filter
// picks into the first empty one (the bank) and picks that one (a value) in one input; a block run partway through
// hears neither, and the next block both. Then a page's edit to the bank reaches the sound: Restore (two pushes) puts
// the factory's F01 back, heard just as a host setting back the one field it changed.
void testBlockInsidePageEdit()
{
    // `where` -1: the input, then the blocks; -2: a block, the input, the rest; else a block at that step of the input.
    auto run = [&] (int where, int* steps)
    {
        Instance a;
        std::vector<float> heard;
        a.block (heard, { { "Filter", 1 }, { "Freq Offset", -30.0 } });
        CHECK (a.input (MELODEE_SCREEN_STEP, 1) && a.input (MELODEE_SCREEN_WHEEL, 15)); // FILTER, its Copy
        for (int i = 0; i < 8; ++i)
            a.block (heard);
        if (where == -2)
            a.block (heard);
        loadPoint = [&] (int step) {
            if (step == 100) // a block's own
                return;
            if (steps != nullptr) *steps = std::max (*steps, step);
            if (step == where) a.block (heard);
        };
        CHECK (a.input (MELODEE_SCREEN_PUSH, 0));
        loadPoint = nullptr;
        CHECK (a.value ("Filter") == cortex::factoryFilterCount + 1.0 && a.value ("Freq Offset") == -30.0); // the first empty one: after the factory's
        if (where == -1)
            a.block (heard);
        for (int i = 0; i < 24; ++i)
            a.block (heard);
        return heard;
    };
    int steps = 0;
    const auto inputFirst = run (-1, &steps), blockFirst = run (-2, nullptr);
    CHECK (steps == 2);
    CHECK (inputFirst != blockFirst);
    for (int step = 1; step <= steps; ++step)
    {
        const auto heard = run (step, nullptr);
        if (heard != inputFirst && heard != blockFirst)
            std::printf ("  a block at step %d of %d of a page input heard part of it\n", step, steps);
        CHECK (step != 1 || heard == blockFirst);
        CHECK (step != steps || heard == inputFirst);
    }
    auto restore = [&] (bool page)
    {
        Instance a;
        std::vector<float> heard;
        a.block (heard, { { "Filter", 1 }, { "Freq Offset", -30.0 } });
        CHECK (a.input (MELODEE_SCREEN_STEP, 1) && a.input (MELODEE_SCREEN_WHEEL, 16) && a.input (MELODEE_SCREEN_PUSH, 0)); // Restore armed
        for (int i = 0; i < 33; ++i)
        {
            if (i == 8 && page)
                CHECK (a.input (MELODEE_SCREEN_PUSH, 0));
            else if (i == 8)
                a.flush ("Freq Offset", 0.0);
            a.block (heard);
        }
        CHECK (a.value ("Freq Offset") == 0.0);
        return heard;
    };
    CHECK (restore (true) == restore (false));
}
} // namespace

int main()
{
    CHECK (clap_entry.init ("load_test"));
    testBlockInsideLoad();
    testBlockInsidePageEdit();
    clap_entry.deinit();
    std::printf ("%s  load test: %d checks, %d failed\n", failures == 0 ? "PASS" : "FAIL", checks, failures);
    return failures == 0 ? 0 : 1;
}
