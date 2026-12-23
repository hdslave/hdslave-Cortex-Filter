// Cortex Filter: a stereo 3D morphing filter as a CLAP effect, made for the Akai MPC Sample. This file is the CLAP side: the
// factory, ports, parameters, state, presets, Melodee's screen and the process call, which cuts the block at each
// event so every change lands on its frame. The sound is in engine.h, the filter's maths in morph.h, the cubes in
// cubes.h, the filters, sequences and sequencer in filters.h, the page in screen.h.
#include "engine.h"
#include "params.h"
#include "presets.h"
#include "screen.h"
#if ! CORTEX_SP16
#include "melodee_screen.h"
#include "mpc_host.h"
#endif
#include "screen_sp16.h"
#include <memory>

#include <clap/clap.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>

namespace cortex
{
namespace
{
const char* const features[] = { CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_FILTER, CLAP_PLUGIN_FEATURE_STEREO, nullptr };

const clap_plugin_descriptor descriptor {
    CLAP_VERSION, "com.hdslave.cortex-filter", "hdslave Cortex Filter", "hdslave", "", "", "", CORTEX_VERSION,
    "A stereo filter that morphs through a cube of eight complex filters: Morph, Freq and Transform pick the point, an "
    "LFO and an envelope follower move it, a sequencer steps through a bank of filters, and the screen shows it in 3D",
    features,
};

struct Plugin
{
    clap_plugin clap {};
    const clap_host* host = nullptr;
    // Every parameter's value. The audio thread writes it from events; the main thread reads it, and writes it when
    // a state is loaded or the page changes one. The engine notices those at the next block.
    std::atomic<float> values[paramCount];
    std::atomic<bool> mainChanged { false };
    // The filters and sequences (filters.h) as the page, the host's edit-filter values and a state's load and save
    // have them. The sound reads its own copy (engine.bank()): the host's edit-filter values go into both at once on
    // the thread that runs the sound; what the main thread writes reaches it whole, at a block (pluginProcess).
    Store bank;
    Store bankCopy; // the audio thread's copy of `bank`, made before it knows whether the main thread wrote meanwhile
    // The main thread writes values (a load) or the bank (a state's load, the page) while this count is odd, and
    // makes it even after them (beginMain, endMain). A block takes what the main thread wrote only from an even count
    // that did not move while it read it: a load's values and bank together, whole, or none of it, whatever else set
    // mainChanged. `bankChanged` (set while the count is odd) says the bank moved. A state's load also sets `settleAt`
    // to its count: a block that takes a newer one than `settleTaken` (the audio side's) settles (Engine::settle).
    std::atomic<uint32_t> loadCount { 0 }, settleAt { 0 };
    std::atomic<bool> bankChanged { false };
    uint32_t settleTaken = 0;
    float applied[paramCount] {};
    Engine engine;
    bool active = false;
    int64_t steadyNext = -1; // the steady_time a call after the last one has if the host ran every frame (-1: unknown)
    // The host's idle-gate count of quiet frames as the plug-in can follow it (pluginProcess), to the last call's end;
    // whether that call asked the host to run the next one; and the transport it heard (for a change by the host's
    // own rule).
    uint64_t quietFrames = 0;
    bool askedRun = false, heardSong = false;
    Engine::SongNow lastSong;
    uint32_t lastFrames = 0;
    const clap_host_params* hostParams = nullptr;
    const clap_host_remote_controls_t* hostRemote = nullptr;
    const sixteen_host_screen_t* hostScreen16 = nullptr;
    const clap_host_timer_support_t* hostTimer = nullptr;
    clap_id screenTimerId = CLAP_INVALID_ID;
    std::atomic<bool> redraw16Pending { false };
    std::atomic<bool> sp16Open { false };
    std::atomic<bool> sp16Moving { true };
#if ! CORTEX_SP16
    const melodee_screen_host_t* hostScreen = nullptr; // Melodee's screen (melodee_screen.h)
    PageKeys keys;
#endif
    // The page, what the audio thread tells it, the values it changed (told to the host from the next process or
    // flush, a bit a row) and whether an input asked for a paint now.
    Feed feed;
    Commands commands;
    Screen screen { values, feed, bank, commands };
    std::unique_ptr<sp16::Editor> sp16Editor; // allocated only when its surface is opened or drawn
    std::atomic<uint64_t> outgoing { 0 };
    // Lock-free SPSC queue for paired SP-16 touch gestures (main thread produces; audio/flush consumes).
    enum class ScreenEvKind : uint8_t { GestureBegin, ParamValue, GestureEnd };
    struct ScreenEv { ScreenEvKind kind; uint32_t paramId; float value; };
    static constexpr uint32_t screenQueueMask = 255;
    ScreenEv screenQueue[screenQueueMask + 1] {};
    std::atomic<uint32_t> screenQueueHead { 0 }, screenQueueTail { 0 };
    int openGestureCount = 0;
    uint32_t openGestures[2] = { hdui::noParam, hdui::noParam };
    // What a state holds (a parameter, a filter of the bank, a sequence) changed on the SP-16 page and not yet told
    // to the host as unsaved: told once no drag of the page is open, so the host's next save keeps it (main thread).
    const clap_host_state* hostState = nullptr;
    bool sp16Unsaved = false;
    std::atomic<bool> paintAsked { false };
    std::atomic<uint64_t> meterUntilFrame { 0 }; // the page's meters are kept up until this frame (a second after a paint)
    uint32_t sincePaint = 0; // frames since the audio thread last asked for a paint
    std::atomic<bool> inputSeen { false }; // an input on the page since its last paint (used or not)
    // A state's bank and sequences as loadBank() reads them, whole before any of it is used (main thread; each
    // instance its own).
    struct BankLoad
    {
        struct Filter
        {
            bool used, own;
            char name[nameLength + 1];
            float fields[fieldCount];
        };
        Filter filters[slotCount + 1];
        uint8_t steps[sequenceCount + 1][maxSteps];
        int lengths[sequenceCount + 1];
        uint8_t seq[1 + 4096];
        int slots = 0, sequences = 0; // as many as the state has (up to this version's): those it changes
    } bankLoad;
};

Plugin& of (const clap_plugin* p) { return *static_cast<Plugin*> (p->plugin_data); }

void askRedraw16 (Plugin& p)
{
    if (p.hostScreen16 == nullptr || p.hostScreen16->request_redraw == nullptr)
        return;
    if (! p.redraw16Pending.exchange (true, std::memory_order_seq_cst))
        p.hostScreen16->request_redraw (p.host);
}

void clearRedraw16 (Plugin& p)
{
    p.redraw16Pending.store (false, std::memory_order_seq_cst);
}

void pushScreenEvent (Plugin& p, Plugin::ScreenEvKind kind, uint32_t paramId, float value = 0.0f)
{
    const uint32_t tail = p.screenQueueTail.load (std::memory_order_relaxed);
    const uint32_t head = p.screenQueueHead.load (std::memory_order_acquire);
    if (tail - head > Plugin::screenQueueMask)
        return;
    p.screenQueue[tail & Plugin::screenQueueMask] = { kind, paramId, value };
    p.screenQueueTail.store (tail + 1, std::memory_order_release);
}

void invalidatePage (Plugin& p)
{
    p.paintAsked.store (true, std::memory_order_release);
    p.sp16Moving.store (true, std::memory_order_relaxed);
#if ! CORTEX_SP16
    if (p.hostScreen != nullptr)
        p.hostScreen->redraw (p.host, 0);
#endif
    if (p.sp16Open.load (std::memory_order_relaxed))
        askRedraw16 (p);
}

// The values and gestures the screen's page set, told to the host (so its own copy, its automation and its knobs follow).
void askToReport (Plugin& p)
{
    if (p.active && p.host->request_process != nullptr)
        p.host->request_process (p.host);
    else if (! p.active && p.hostParams != nullptr && p.hostParams->request_flush != nullptr)
        p.hostParams->request_flush (p.host);
}

// The rows the host sets in a call's events.
uint64_t hostRows (const clap_input_events* in)
{
    static_assert (paramCount <= 64);
    uint64_t rows = 0;
    for (uint32_t i = 0, count = in != nullptr ? in->size (in) : 0; i < count; ++i)
    {
        const auto* e = in->get (in, i);
        if (e->space_id != CLAP_CORE_EVENT_SPACE_ID || e->type != CLAP_EVENT_PARAM_VALUE)
            continue;
        const int index = paramIndex (reinterpret_cast<const clap_event_param_value*> (e)->param_id);
        if (index >= 0)
            rows |= 1ull << index;
    }
    return rows;
}

// The queued page values up to `tail` that the host sets itself in `in`: never told (the gestures around them still are).
void yieldQueued (Plugin& p, const clap_input_events* in, uint32_t tail)
{
    uint32_t head = p.screenQueueHead.load (std::memory_order_relaxed);
    const uint64_t rows = head != tail ? hostRows (in) : 0;
    for (; rows != 0 && head != tail; ++head)
    {
        auto& ev = p.screenQueue[head & Plugin::screenQueueMask];
        const int index = ev.kind == Plugin::ScreenEvKind::ParamValue ? paramIndex (ev.paramId) : -1;
        if (index >= 0 && (rows >> index & 1u) != 0)
            ev.paramId = hdui::noParam;
    }
}

// `in`: the host's events that this call has still to apply. A value the host sets there is newer than the page's for the
// same parameter, which is not told: the host would take it for its own while the filter plays the host's. (A page edit
// made after the rows are taken waits for the next call.)
void tellHost (Plugin& p, const clap_output_events* out, uint32_t time, const clap_input_events* in = nullptr)
{
    const uint32_t tail = p.screenQueueTail.load (std::memory_order_acquire);
    yieldQueued (p, in, tail);
    if (out == nullptr)
        return;
    uint32_t head = p.screenQueueHead.load (std::memory_order_relaxed);
    bool refused = false;
    while (head != tail)
    {
        const auto& ev = p.screenQueue[head & Plugin::screenQueueMask];
        bool ok = true;
        if (ev.kind == Plugin::ScreenEvKind::ParamValue && ev.paramId == hdui::noParam)
        {
            ++head;
            continue;
        }
        if (ev.kind == Plugin::ScreenEvKind::ParamValue)
        {
            clap_event_param_value e {};
            e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
            e.param_id = ev.paramId;
            e.note_id = e.port_index = e.channel = e.key = -1;
            e.value = ev.value;
            ok = out->try_push (out, &e.header);
        }
        else
        {
            clap_event_param_gesture e {};
            e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID,
                         ev.kind == Plugin::ScreenEvKind::GestureBegin ? (uint16_t) CLAP_EVENT_PARAM_GESTURE_BEGIN
                                                                       : (uint16_t) CLAP_EVENT_PARAM_GESTURE_END, 0 };
            e.param_id = ev.paramId;
            ok = out->try_push (out, &e.header);
        }
        if (! ok)
        {
            refused = true; // the rest waits, in order
            break;
        }
        ++head;
    }
    p.screenQueueHead.store (head, std::memory_order_release);

    if (p.outgoing.load (std::memory_order_relaxed) == 0)
    {
        if (refused) askToReport (p);
        return;
    }
    uint64_t rows = p.outgoing.exchange (0, std::memory_order_acquire);
    rows &= ~hostRows (in);
    for (uint32_t i = 0; rows != 0; ++i, rows >>= 1)
    {
        if ((rows & 1u) == 0)
            continue;
        clap_event_param_value e {};
        e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
        e.param_id = paramTable[i].id;
        e.note_id = e.port_index = e.channel = e.key = -1;
        e.value = p.values[i].load (std::memory_order_relaxed);
        if (! out->try_push (out, &e.header))
            p.outgoing.fetch_or (1ull << i, std::memory_order_relaxed), refused = true; // again next time
    }
    if (refused) askToReport (p);
}

// Parameters --------------------------------------------------------------------------------------------------

uint32_t paramsCount (const clap_plugin*) { return paramCount; }

bool paramsInfo (const clap_plugin*, uint32_t index, clap_param_info* info)
{
    if (index >= paramCount)
        return false;
    const auto& p = paramTable[index];
    *info = {};
    info->id = p.id;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE | (p.kind != Kind::continuous ? (uint32_t) CLAP_PARAM_IS_STEPPED : 0u)
                | (p.kind == Kind::choice ? (uint32_t) CLAP_PARAM_IS_ENUM : 0u)
                | (p.id == ParamId::envSource && ! hasSidechain ? (uint32_t) CLAP_PARAM_IS_HIDDEN : 0u);
    std::snprintf (info->name, sizeof (info->name), "%s", p.name);
    std::snprintf (info->module, sizeof (info->module), "%s", p.module);
    info->min_value = p.min;
    info->max_value = p.max;
    info->default_value = p.def;
    return true;
}

bool paramsValue (const clap_plugin* plugin, clap_id id, double* value)
{
    const int index = paramIndex (id);
    if (index < 0)
        return false;
    *value = of (plugin).values[index].load (std::memory_order_relaxed);
    return true;
}

bool paramsToText (const clap_plugin* plugin, clap_id id, double value, char* text, uint32_t size)
{
    const int index = paramIndex (id);
    if (index < 0 || size == 0)
        return false;
    if (id == ParamId::filter) // its number and its name: "F07 Bell Tower"
    {
        const int slot = (int) clampParam (paramTable[index], (float) value);
        std::snprintf (text, size, "F%02d %s", slot, of (plugin).bank.name (slot));
        return true;
    }
    formatParam (paramTable[index], (float) value, text, size);
    return true;
}

bool paramsFromText (const clap_plugin*, clap_id id, const char* text, double* value)
{
    const int index = paramIndex (id);
    if (index < 0)
        return false;
    float v = 0.0f;
    if (! parseParam (paramTable[index], text, v))
        return false;
    *value = v;
    return true;
}

// The filter the edit filter's parameters show and change: the one Filter picks.
int editSlot (const Plugin& p) { return (int) p.values[paramIndex (ParamId::filter)].load (std::memory_order_relaxed); }

// The edit filter's parameters show filter `slot`'s settings; those that moved are told to the host. (`applied` is
// the audio thread's: the main thread leaves it, and the next block sees the new values and passes them by.)
void showFilter (Plugin& p, int slot, bool audio)
{
    for (int f = 0; f < fieldCount; ++f)
    {
        const int index = paramIndex (fieldParam (f));
        const float v = p.bank.field (slot, f);
        if (p.values[index].load (std::memory_order_relaxed) != v)
        {
            p.values[index].store (v, std::memory_order_relaxed);
            if (audio)
                p.applied[index] = v;
            p.outgoing.fetch_or (1ull << index, std::memory_order_release);
        }
    }
}

// Where a value comes from: a block's events (the engine takes it at once); a flush (on the thread that runs the
// sound, or while none runs: the value is taken at the next block); the page (the main thread, while blocks may run,
// between beginMain and endMain: a block takes it, and the bank it edited, whole).
enum class From { block, flush, page };

// A parameter's new value, on the thread it arrives on: kept, and from a block given to the engine (the others reach
// it at the next block). An edit filter's field goes into the bank's filter that Filter picks (and, but from the page,
// into the sound's copy at once); a new Filter shows its settings in those fields.
void setValue (Plugin& p, int index, float value, From from)
{
    const Param& info = paramTable[index];
    const bool audio = from == From::block;
    value = clampParam (info, value);
    p.values[index].store (value, std::memory_order_relaxed);
    if (isEditField (info.id))
    {
        const int slot = editSlot (p), field = (int) (info.id - ParamId::editCube);
        p.bank.setField (slot, field, value);
        if (from != From::page)
            p.engine.bank().setField (slot, field, value);
        // A flush runs on the thread that runs the sound, but a host that flushed from another while blocks run would
        // have its field overwritten by a block's copy of the bank as it was: the next block copies it again.
        if (from == From::flush)
            p.bankChanged.store (true, std::memory_order_release);
        if (audio)
            p.applied[index] = value;
        return;
    }
    if (audio)
        p.applied[index] = value, p.engine.set (info.id, value);
    if (info.id == ParamId::filter)
        showFilter (p, (int) value, audio);
}

// One event: parameter values go to the engine at once.
void handle (Plugin& p, const clap_event_header* e)
{
    if (e->space_id != CLAP_CORE_EVENT_SPACE_ID || e->type != CLAP_EVENT_PARAM_VALUE)
        return;
    const auto* v = reinterpret_cast<const clap_event_param_value*> (e);
    const int index = paramIndex (v->param_id);
    if (index >= 0)
        setValue (p, index, (float) v->value, From::block);
}

void paramsFlush (const clap_plugin* plugin, const clap_input_events* in, const clap_output_events* out)
{
    if (plugin == nullptr)
        return;
    auto& p = of (plugin);
    yieldQueued (p, in, p.screenQueueTail.load (std::memory_order_acquire));
    const uint32_t count = in != nullptr ? in->size (in) : 0;
    bool changed = false;
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto* e = in->get (in, i);
        // Outside process the engine is not running: the values are kept, and taken at the next block.
        if (e->space_id == CLAP_CORE_EVENT_SPACE_ID && e->type == CLAP_EVENT_PARAM_VALUE)
        {
            const auto* v = reinterpret_cast<const clap_event_param_value*> (e);
            const int index = paramIndex (v->param_id);
            if (index >= 0)
            {
                setValue (p, index, (float) v->value, From::flush);
                p.mainChanged.store (true, std::memory_order_release);
                changed = true;
            }
        }
    }
    tellHost (p, out, 0);
    if (changed)
        invalidatePage (p);
}

const clap_plugin_params paramsExtension { paramsCount, paramsInfo, paramsValue, paramsToText, paramsFromText, paramsFlush };

// State: "CRTX", a version, the number of values, then (id, value) pairs; unknown ids are skipped, missing ones keep
// their defaults, so a state saved by another version still loads. From version 2 the bank follows: "BANK", the
// number of filters and of fields, then each filter (in use, its own name or not, its name in 12 bytes, its fields);
// then "SEQS", the number of sequences and of steps, then each sequence (its length, its steps). A version 1 state
// (0.1.0) has no bank: its Cube (id 0) loads as the factory's filter for that cube.
constexpr char stateTag[4] = { 'C', 'R', 'T', 'X' }, bankTag[4] = { 'B', 'A', 'N', 'K' }, seqsTag[4] = { 'S', 'E', 'Q', 'S' };
constexpr uint32_t stateVersion = 2;

bool writeAll (const clap_ostream* s, const void* data, uint64_t size)
{
    const auto* at = static_cast<const uint8_t*> (data);
    while (size > 0)
    {
        const int64_t n = s->write (s, at, size);
        if (n <= 0)
            return false;
        at += n;
        size -= (uint64_t) n;
    }
    return true;
}

bool readAll (const clap_istream* s, void* data, uint64_t size)
{
    auto* at = static_cast<uint8_t*> (data);
    while (size > 0)
    {
        const int64_t n = s->read (s, at, size);
        if (n <= 0)
            return false;
        at += n;
        size -= (uint64_t) n;
    }
    return true;
}

// Test builds only (built with HDSLAVE_LOAD_HOOK: tests/host.cpp's for the MPC, mac-clap/tests/load_test.cpp for the
// desktop): a host offering this extension is called at each step of a load (and of a page input), and runs a block
// there, as an audio thread may while the main thread loads; and in each block at step 100, where it may run a whole
// load, as a main thread may meanwhile. The shipped builds have no hook.
#ifdef HDSLAVE_LOAD_HOOK
struct LoadHook { void (*point) (const clap_host* host, int step); };
#define LOAD_POINT(p, step) do { const auto* hook_ = (p).host != nullptr ? static_cast<const LoadHook*> ((p).host->get_extension ((p).host, "hdslave.test.load-point")) : nullptr; \
                                 if (hook_ != nullptr) hook_->point ((p).host, step); } while (0)
#else
#define LOAD_POINT(p, step) do {} while (0)
#endif

// The main thread starts writing values or the bank (a load, a page input): no block takes any of it until
// endMain(). Returns the count, even, that it found.
uint32_t beginMain (Plugin& p)
{
    const uint32_t count = p.loadCount.load (std::memory_order_relaxed);
    p.loadCount.store (count + 1, std::memory_order_relaxed); // odd: being written
    std::atomic_thread_fence (std::memory_order_release);     // ... before anything is
    return count;
}

// ... and is done (`bank`: the bank moved too): the next block takes all of it.
void endMain (Plugin& p, uint32_t count, bool bank)
{
    if (bank)
        p.bankChanged.store (true, std::memory_order_relaxed);
    p.loadCount.store (count + 2, std::memory_order_release); // even: whole
}

// Not processing, so no block will take it: the sound takes the bank the main thread changed now.
void takeBankNow (Plugin& p)
{
    if (p.bankChanged.exchange (false, std::memory_order_relaxed))
        p.engine.bank().copySound (p.bank);
}

// What a load does to the bank: a preset keeps it; a state brings its own (a version 1 state: the factory's).
enum class Bank { keep, factory, state };

// A state's filters and sequences, as readBank() left them in `bankLoad`, into the bank (the test hook's step 2
// partway through).
void writeBank (Plugin& p, Bank bank)
{
    if (bank == Bank::factory)
    {
        p.bank.factory();
        LOAD_POINT (p, 2);
        return;
    }
    const auto& load = p.bankLoad;
    for (int s = 1; s <= load.slots; ++s)
    {
        if (s == load.slots / 2 + 1)
            LOAD_POINT (p, 2); // part of the filters written
        if (load.filters[s].used)
        {
            for (int k = 0; k < fieldCount; ++k)
                p.bank.setField (s, k, load.filters[s].fields[k]);
            p.bank.setName (s, load.filters[s].own ? load.filters[s].name : nullptr);
        }
        else
            p.bank.clearSlot (s);
    }
    if (load.slots == 0)
        LOAD_POINT (p, 2);
    for (int q = 1; q <= load.sequences; ++q)
        p.bank.setSequence (q, load.steps[q], load.lengths[q]);
}

// Every value at once, from the main thread (a state or a preset loaded), and a state's bank. The edit filter's
// fields are not taken from `values`: they show the bank's filter that Filter picks. A state's values land at once
// (settled); a preset's glide in. The test hook's steps: 1 before anything is written; for a state 2 partway through
// its bank and 3 after it; then (a preset's 2 to 5) partway through the values, after them, once the count is even,
// and at the end.
void setAll (Plugin& p, const float* values, Bank bank)
{
    const bool state = bank != Bank::keep;
    [[maybe_unused]] const int b = state ? 2 : 0; // the steps a state's bank adds
    LOAD_POINT (p, 1);
    const uint32_t count = beginMain (p);
    if (state)
    {
        writeBank (p, bank);
        LOAD_POINT (p, 3);
    }
    for (uint32_t i = 0; i < paramCount; ++i)
    {
        if (paramTable[i].id == ParamId::output)
            LOAD_POINT (p, b + 2); // part of them written: those before Output
        if (! isEditField (paramTable[i].id))
            p.values[i].store (values[i], std::memory_order_relaxed);
    }
    showFilter (p, editSlot (p), false);
    if (state)
        p.settleAt.store (count + 2, std::memory_order_relaxed);
    LOAD_POINT (p, b + 3);
    endMain (p, count, state);
    LOAD_POINT (p, b + 4);
    p.mainChanged.store (true, std::memory_order_release);
    p.screen.presetLoaded();
    if (! p.active) // not processing: the engine takes them now; otherwise at the next block
    {
        takeBankNow (p);
        for (uint32_t i = 0; i < paramCount; ++i)
            p.applied[i] = p.values[i].load (std::memory_order_relaxed), p.engine.set (paramTable[i].id, p.applied[i]);
    }
    invalidatePage (p);
    LOAD_POINT (p, b + 5);
}

bool stateSave (const clap_plugin* plugin, const clap_ostream* stream)
{
    auto& p = of (plugin);
    // Env Source is left out at Input, its default, which is what a state without it loads as: a project from before
    // it saves again to the very bytes.
    float values[paramCount];
    for (uint32_t i = 0; i < paramCount; ++i)
        values[i] = p.values[i].load (std::memory_order_relaxed);
    const uint32_t source = (uint32_t) paramIndex (ParamId::envSource);
    const bool told = values[source] != paramTable[source].def;
    const uint32_t header[2] = { stateVersion, paramCount - (told ? 0u : 1u) };
    if (! writeAll (stream, stateTag, 4) || ! writeAll (stream, header, sizeof (header)))
        return false;
    for (uint32_t i = 0; i < paramCount; ++i)
    {
        if (i == source && ! told)
            continue;
        const struct { uint32_t id; float value; } pair { paramTable[i].id, values[i] };
        if (! writeAll (stream, &pair, sizeof (pair)))
            return false;
    }
    const Store& bank = p.bank;
    const uint32_t sizes[2] = { (uint32_t) slotCount, (uint32_t) fieldCount };
    if (! writeAll (stream, bankTag, 4) || ! writeAll (stream, sizes, sizeof (sizes)))
        return false;
    for (int s = 1; s <= slotCount; ++s)
    {
        uint8_t head[2 + nameLength] = {};
        head[0] = bank.used (s) ? 1 : 0;
        head[1] = bank.ownName (s) ? 1 : 0;
        if (head[1] != 0)
            std::strncpy (reinterpret_cast<char*> (head + 2), bank.name (s), nameLength);
        float fields[fieldCount];
        for (int f = 0; f < fieldCount; ++f)
            fields[f] = bank.field (s, f);
        if (! writeAll (stream, head, sizeof (head)) || ! writeAll (stream, fields, sizeof (fields)))
            return false;
    }
    const uint32_t seqSizes[2] = { (uint32_t) sequenceCount, (uint32_t) maxSteps };
    if (! writeAll (stream, seqsTag, 4) || ! writeAll (stream, seqSizes, sizeof (seqSizes)))
        return false;
    for (int q = 1; q <= sequenceCount; ++q)
    {
        uint8_t seq[1 + maxSteps] = {};
        seq[0] = (uint8_t) bank.length (q);
        for (int i = 0; i < maxSteps; ++i)
            seq[1 + i] = (uint8_t) bank.step (q, i);
        if (! writeAll (stream, seq, sizeof (seq)))
            return false;
    }
    return true;
}

// The bank and the sequences of a version 2 state, after its values, read into `bankLoad` (writeBank() puts them in
// the bank): each part read whole before any of it is used, so a cut-off state changes nothing. Counts other than
// this version's are read as far as both go.
bool readBank (Plugin& p, const clap_istream* stream)
{
    char tag[4];
    uint32_t sizes[2];
    if (! readAll (stream, tag, 4) || std::memcmp (tag, bankTag, 4) != 0 || ! readAll (stream, sizes, sizeof (sizes)) || sizes[0] > 4096
        || sizes[1] > 256)
        return false;
    auto& filters = p.bankLoad.filters;
    float fields[256];
    for (uint32_t s = 1; s <= sizes[0]; ++s)
    {
        uint8_t head[2 + nameLength];
        if (! readAll (stream, head, sizeof (head)) || ! readAll (stream, fields, sizes[1] * sizeof (float)))
            return false;
        if (s > (uint32_t) slotCount)
            continue;
        auto& f = filters[s];
        f.used = head[0] != 0, f.own = head[1] != 0;
        std::memcpy (f.name, head + 2, nameLength), f.name[nameLength] = 0;
        for (int k = 0; k < fieldCount; ++k)
            f.fields[k] = k < (int) sizes[1] ? clampParam (fieldInfo (k), fields[k]) : fieldInfo (k).def;
    }
    uint32_t seqSizes[2];
    if (! readAll (stream, tag, 4) || std::memcmp (tag, seqsTag, 4) != 0 || ! readAll (stream, seqSizes, sizeof (seqSizes)) || seqSizes[0] > 4096
        || seqSizes[1] > 4096)
        return false;
    auto& steps = p.bankLoad.steps;
    auto& lengths = p.bankLoad.lengths;
    uint8_t* const seq = p.bankLoad.seq;
    for (uint32_t q = 1; q <= seqSizes[0]; ++q)
    {
        if (! readAll (stream, seq, 1 + seqSizes[1]))
            return false;
        if (q > (uint32_t) sequenceCount)
            continue;
        lengths[q] = std::min<int> ({ seq[0], (int) seqSizes[1], maxSteps });
        for (int i = 0; i < maxSteps; ++i)
            steps[q][i] = i < lengths[q] ? seq[1 + (size_t) i] : 0;
    }
    p.bankLoad.slots = std::min<int> ((int) sizes[0], slotCount);
    p.bankLoad.sequences = std::min<int> ((int) seqSizes[0], sequenceCount);
    return true;
}

bool stateLoad (const clap_plugin* plugin, const clap_istream* stream)
{
    auto& p = of (plugin);
    char tag[4] = {};
    uint32_t header[2] = {};
    if (! readAll (stream, tag, 4) || std::memcmp (tag, stateTag, 4) != 0 || ! readAll (stream, header, sizeof (header))
        || header[0] == 0 || header[1] > 4096)
        return false;
    float loaded[paramCount];
    for (uint32_t i = 0; i < paramCount; ++i)
        loaded[i] = paramTable[i].def;
    bool sawFilter = false;
    float oldCube = -1.0f;
    for (uint32_t i = 0; i < header[1]; ++i)
    {
        struct { uint32_t id; float value; } pair {};
        if (! readAll (stream, &pair, sizeof (pair)))
            return false;
        if (pair.id == ParamId::retiredCube)
            oldCube = pair.value;
        const int index = paramIndex (pair.id);
        if (index >= 0)
            loaded[index] = clampParam (paramTable[index], pair.value), sawFilter |= pair.id == ParamId::filter;
    }
    if (! sawFilter && oldCube >= 0.0f) // 0.1.0's Cube: the factory's filter for it, F01..F16
        loaded[paramIndex (ParamId::filter)] = clampParam (paramTable[paramIndex (ParamId::filter)], std::round (oldCube) + 1.0f);
    if (header[0] >= 2 && ! readBank (p, stream))
        return false;
    setAll (p, loaded, header[0] >= 2 ? Bank::state : Bank::factory);
    return true;
}

const clap_plugin_state stateExtension { stateSave, stateLoad };

// Presets (presets.h): inside the plug-in, listed by the preset-discovery factory below and loaded by their key.
// A preset sets every value, as a state does; then the host is told the values moved.
bool presetFromLocation (const clap_plugin* plugin, uint32_t kind, const char*, const char* key)
{
    auto& p = of (plugin);
    const Preset* preset = kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN ? findPreset (key) : nullptr;
    const auto* hostPresets = static_cast<const clap_host_preset_load*> (p.host->get_extension (p.host, CLAP_EXT_PRESET_LOAD));
    if (preset == nullptr)
    {
        if (hostPresets != nullptr && hostPresets->on_error != nullptr)
            hostPresets->on_error (p.host, kind, nullptr, key, 0, "no such preset");
        return false;
    }
    float values[paramCount];
    presetValuesOf (*preset, values);
    setAll (p, values, Bank::keep);
    if (p.hostParams != nullptr && p.hostParams->rescan != nullptr)
        p.hostParams->rescan (p.host, CLAP_PARAM_RESCAN_VALUES);
    if (hostPresets != nullptr && hostPresets->loaded != nullptr)
        hostPresets->loaded (p.host, kind, nullptr, key);
    return true;
}

const clap_plugin_preset_load presetExtension { presetFromLocation };

// Ports: one stereo in, one stereo out, which may be the same buffers, and a stereo sidechain in, which only the
// envelope hears (Env Source). A mono input is heard on both sides.
uint32_t audioCount (const clap_plugin*, bool input) { return input && hasSidechain ? 2 : 1; }
bool audioGet (const clap_plugin*, uint32_t index, bool input, clap_audio_port_info* info)
{
    if (index >= audioCount (nullptr, input))
        return false;
    *info = {};
    info->id = index;
    std::snprintf (info->name, sizeof (info->name), "%s", index != 0 ? "Sidechain" : input ? "In" : "Out");
    info->flags = index == 0 ? (uint32_t) CLAP_AUDIO_PORT_IS_MAIN : 0u;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = index == 0 ? 0 : CLAP_INVALID_ID;
    return true;
}
const clap_plugin_audio_ports audioExtension { audioCount, audioGet };

// Latency and tail: none of the first (the answer to a sample begins on that sample; tests/engine.cpp holds it),
// and the worst ring of the second — Bell Tower's hum at 27.5 Hz and Q 80 (full Emphasis) — measured the same
// way there (rung up, then timed to -100 dBFS: 9.85 s from a 0.41 peak; tailSeconds covers a full-scale one).
uint32_t latencyGet (const clap_plugin*) { return 0; }
const clap_plugin_latency latencyExtension { latencyGet };
uint32_t tailGet (const clap_plugin* plugin) { return (uint32_t) (tailSeconds * of (plugin).engine.sampleRate() + 0.5f); }
const clap_plugin_tail tailExtension { tailGet };

// The plug-in -------------------------------------------------------------------------------------------------

bool pluginInit (const clap_plugin* plugin)
{
    auto& p = of (plugin);
    cubeTables(); // built here, on the main thread, before any audio
    for (uint32_t i = 0; i < paramCount; ++i)
    {
        p.values[i].store (paramTable[i].def, std::memory_order_relaxed);
        p.applied[i] = paramTable[i].def;
        p.engine.set (paramTable[i].id, paramTable[i].def);
    }
    showFilter (p, editSlot (p), true); // not processing yet: this thread is the only one
    p.outgoing.store (0, std::memory_order_relaxed); // nothing to tell: the host reads the values as they are
    p.hostParams = static_cast<const clap_host_params*> (p.host->get_extension (p.host, CLAP_EXT_PARAMS));
#if ! CORTEX_SP16
    p.hostScreen = static_cast<const melodee_screen_host_t*> (screenHostOf (p.host));
    p.keys.find (p.host);
#endif
    p.hostRemote = static_cast<const clap_host_remote_controls_t*> (p.host->get_extension (p.host, CLAP_EXT_REMOTE_CONTROLS));
    if (p.hostRemote == nullptr)
        p.hostRemote = static_cast<const clap_host_remote_controls_t*> (p.host->get_extension (p.host, CLAP_EXT_REMOTE_CONTROLS_COMPAT));
    const auto* s16 = static_cast<const sixteen_host_screen_t*> (p.host->get_extension (p.host, SIXTEEN_EXT_SCREEN_HOST));
    if (s16 != nullptr && s16->struct_size >= sizeof (sixteen_host_screen_t) && s16->version >= SIXTEEN_SCREEN_VERSION)
        p.hostScreen16 = s16;
    p.hostTimer = static_cast<const clap_host_timer_support_t*> (p.host->get_extension (p.host, CLAP_EXT_TIMER_SUPPORT));
    p.hostState = static_cast<const clap_host_state*> (p.host->get_extension (p.host, CLAP_EXT_STATE));
    return true;
}

void pluginDestroy (const clap_plugin* plugin)
{
    auto* p = &of (plugin);
    if (p->screenTimerId != CLAP_INVALID_ID && p->hostTimer != nullptr && p->hostTimer->unregister_timer != nullptr)
    {
        p->hostTimer->unregister_timer (p->host, p->screenTimerId);
        p->screenTimerId = CLAP_INVALID_ID;
    }
    p->~Plugin();
    ::operator delete (p, std::align_val_t (64));
}

bool pluginActivate (const clap_plugin* plugin, double rate, uint32_t, uint32_t maxFrames)
{
    if (! (rate >= 1000.0 && rate <= 768000.0)) // no real host's rate lies outside this; the maths needs a positive one
        return false;
    auto& p = of (plugin);
    takeBankNow (p); // a page edit no block took before the last deactivation
    for (uint32_t i = 0; i < paramCount; ++i) // values the host set while inactive: in place before the glides settle
        p.applied[i] = p.values[i].load (std::memory_order_relaxed), p.engine.set (paramTable[i].id, p.applied[i]);
    p.engine.prepare (rate, maxFrames);
    p.steadyNext = -1, p.quietFrames = 0, p.askedRun = p.heardSong = false; // a new run: no sleep to count before its first block
    p.commands.keepFor ((float) rate);
    p.feed.rate.store ((float) rate, std::memory_order_relaxed);
    p.active = true;
    invalidatePage (p);
    return true;
}

// Stopped, reset or deactivated: the page's presses not yet taken are dropped (none fires when the sound comes back).
void pluginDeactivate (const clap_plugin* plugin)
{
    auto& p = of (plugin);
    p.active = false;
    p.commands.clear();
}
bool pluginStart (const clap_plugin*) { return true; }
void pluginStop (const clap_plugin* plugin) { of (plugin).commands.clear(); }
void pluginReset (const clap_plugin* plugin)
{
    auto& p = of (plugin);
    p.commands.clear();
    p.engine.reset();
    p.steadyNext = -1, p.quietFrames = 0, p.askedRun = p.heardSong = false;
}

// Denormals: flush them to zero for the block (the filters ring down into them), as the FPU had it after.
struct FlushDenormals
{
#if defined(__aarch64__)
    uint64_t saved;
    FlushDenormals() { asm volatile ("mrs %0, fpcr" : "=r"(saved)); asm volatile ("msr fpcr, %0" ::"r"(saved | (1ull << 24))); }
    ~FlushDenormals() { asm volatile ("msr fpcr, %0" ::"r"(saved)); }
#elif defined(__SSE__)
    unsigned saved;
    FlushDenormals() { saved = __builtin_ia32_stmxcsr(); __builtin_ia32_ldmxcsr (saved | 0x8040); }
    ~FlushDenormals() { __builtin_ia32_ldmxcsr (saved); }
#endif
};

// On the SP-16 (ARMv7) the host's mode is left as it is, and read: whether this thread rounds to nearest and flushes
// denormals to zero, as NEON always does there and as DriftOS sets its audio thread (FPSCR's RMode 0, FZ 1). Only
// then may the engine's NEON step stand for its scalar one (Engine::roundsAsNeon). Anywhere else there is one path.
inline bool threadRoundsAsNeon()
{
#if CORTEX_NEON32
    uint32_t fpscr;
    asm volatile ("vmrs %0, fpscr" : "=r"(fpscr));
    return (fpscr & ((3u << 22) | (1u << 24))) == (1u << 24);
#else
    return false;
#endif
}

// The host's transport as the engine takes it: no transport is the song stopped at 120 bpm; the loop only while one
// is told.
Engine::SongNow songOf (const clap_event_transport* t)
{
    Engine::SongNow s;
    if (t == nullptr)
        return s;
    s.playing = (t->flags & CLAP_TRANSPORT_IS_PLAYING) != 0;
    s.placed = (t->flags & CLAP_TRANSPORT_HAS_BEATS_TIMELINE) != 0;
    s.bpm = (t->flags & CLAP_TRANSPORT_HAS_TEMPO) && std::isfinite (t->tempo) && t->tempo > 0.0 ? std::clamp (t->tempo, 1.0, 1000.0) : 120.0;
    s.beats = s.placed ? (double) t->song_pos_beats / (double) CLAP_BEATTIME_FACTOR : 0.0;
    s.looping = s.placed && (t->flags & CLAP_TRANSPORT_IS_LOOP_ACTIVE) != 0;
    if (s.looping)
        s.loopStart = (double) t->loop_start_beats / (double) CLAP_BEATTIME_FACTOR, s.loopEnd = (double) t->loop_end_beats / (double) CLAP_BEATTIME_FACTOR;
    return s;
}

// hdslaveOS's idle gate (src/melodee/plugin/idle_gate.h, as plugin_rack.cpp runs it): an effect sleeps once its input
// and output have been under -100 dB for half a second or the tail it reports, at most 10 s; this one's tail makes it
// 10 s. (From Melodee 1.0.4 on without that limit: 11 s here. A sleep there is still past 10 s, so it is told; a
// bypass begun in the eleventh second is taken for one.) Its count restarts before a block run for something waiting
// (the plug-in's request_process or request_flush, a value set for it, the transport started, stopped or moved by
// more than a 64th note from where the last block led) or with sound in its input; after the block, at sound in its output; and any wake from a sleep restarts it (a full
// count runs a block only for one of those). pluginProcess follows it so, from what reaches the plug-in. The host's
// MIDI for it (silence()'s CC 120/123) and a Stop and a Play taken inside one block restart it unseen: a gap begun
// within 10 s of one may be taken for a sleep.
constexpr float hostQuietLevel = 1e-5f;
constexpr double hostGateSeconds = std::max (0.5, std::min ((double) tailSeconds, 10.0));
// Whether any of `n` samples is over that level (in chunks, so a sounding block is told by its first).
bool overQuiet (const float* x, uint32_t n)
{
    if (x == nullptr)
        return false;
    uint32_t i = 0;
#if CORTEX_NEON32
    // The same sixteen at a time, four to a NEON compare. Whatever the thread's mode it answers as the loop below:
    // not-a-number is over nothing in both, and a number NEON takes for 0 is far under the level.
    const float32x4_t level = vdupq_n_f32 (hostQuietLevel);
    for (; i + 16 <= n; i += 16)
    {
        uint32x4_t over = aboveQuad (vabsq_f32 (vld1q_f32 (x + i)), level);
        over = vorrq_u32 (over, aboveQuad (vabsq_f32 (vld1q_f32 (x + i + 4)), level));
        over = vorrq_u32 (over, aboveQuad (vabsq_f32 (vld1q_f32 (x + i + 8)), level));
        over = vorrq_u32 (over, aboveQuad (vabsq_f32 (vld1q_f32 (x + i + 12)), level));
        if (anyQuad (over))
            return true;
    }
#else
    for (; i + 16 <= n; i += 16)
    {
        bool over = false;
        for (uint32_t k = 0; k < 16; ++k)
            over |= std::fabs (x[i + k]) > hostQuietLevel;
        if (over)
            return true;
    }
#endif
    for (; i < n; ++i)
        if (std::fabs (x[i]) > hostQuietLevel)
            return true;
    return false;
}

clap_process_status pluginProcess (const clap_plugin* plugin, const clap_process* process)
{
    auto& p = of (plugin);
    [[maybe_unused]] FlushDenormals flush;
    [[maybe_unused]] const bool asNeon = threadRoundsAsNeon();
    p.engine.roundsAsNeon (asNeon);
    const uint32_t frames = process->frames_count;
    if (process->audio_outputs_count < 1 || process->audio_outputs == nullptr || process->audio_outputs[0].channel_count < 1 || process->audio_outputs[0].data32 == nullptr
        || process->audio_outputs[0].data32[0] == nullptr
        || (process->audio_outputs[0].channel_count > 1 && process->audio_outputs[0].data32[1] == nullptr))
        return CLAP_PROCESS_ERROR;
    float* left = process->audio_outputs[0].data32[0];
    float* right = process->audio_outputs[0].channel_count > 1 ? process->audio_outputs[0].data32[1] : nullptr;
    const float* inL = nullptr;
    const float* inR = nullptr;
    if (process->audio_inputs_count >= 1 && process->audio_inputs[0].channel_count >= 1 && process->audio_inputs[0].data32 != nullptr
        && process->audio_inputs[0].data32[0] != nullptr)
    {
        inL = process->audio_inputs[0].data32[0];
        inR = process->audio_inputs[0].channel_count > 1 ? process->audio_inputs[0].data32[1] : nullptr;
    }
    const float* keyL = nullptr; // the sidechain, if the host gives one
    const float* keyR = nullptr;
    if (hasSidechain && process->audio_inputs_count >= 2 && process->audio_inputs[1].channel_count >= 1
        && process->audio_inputs[1].data32 != nullptr)
    {
        keyL = process->audio_inputs[1].data32[0];
        keyR = process->audio_inputs[1].channel_count > 1 ? process->audio_inputs[1].data32[1] : nullptr;
    }

    // What the main thread wrote (a state loaded while playing, a preset, the page): values, and the bank when it moved.
    // Taken only if no load or page input was writing while this block read it; otherwise none of it is, and a later
    // block takes it all. The values are taken with the bank even before mainChanged says so: a state's bank is never
    // heard without the state's values. The bank goes in now, before the sound moves on by frames the host did not run
    // it for (as before it was copied: that heard the page's edits at once); the values after that, a state's settled.
    // The preset revision is told after a load's count is even, so a block that reads a new one finds that load whole.
    const uint32_t presetRevision = p.feed.presetRevision.load (std::memory_order_acquire);
    const bool mainSet = p.mainChanged.exchange (false, std::memory_order_acquire);
    const bool bankPending = p.bankChanged.load (std::memory_order_relaxed);
    LOAD_POINT (p, 100); // the test hook's: a load may end here, after this block read the flags and before the count
    bool bankSet = false, take = false;
    float now[paramCount];
    uint32_t settleAt = 0;
    if CORTEX_SELDOM (mainSet || bankPending)
    {
        const uint32_t count = p.loadCount.load (std::memory_order_acquire);
        // The bank's flag only after the count: endMain sets it before it makes the count even, so a count that ends a
        // bank write shows that write's flag. Read before the count, a load ending in between would be taken without
        // its bank.
        bankSet = p.bankChanged.exchange (false, std::memory_order_acquire);
        for (uint32_t i = 0; i < paramCount; ++i)
            now[i] = p.values[i].load (std::memory_order_relaxed);
        settleAt = p.settleAt.load (std::memory_order_relaxed);
        if (bankSet)
            p.bankCopy.copySound (p.bank);
        std::atomic_thread_fence (std::memory_order_acquire);
        if ((count & 1u) != 0 || p.loadCount.load (std::memory_order_relaxed) != count)
        {
            // Being written: none of it yet.
            if (mainSet)
                p.mainChanged.store (true, std::memory_order_relaxed);
            if (bankSet)
                p.bankChanged.store (true, std::memory_order_relaxed);
        }
        else
        {
            if (bankSet)
                p.engine.bank().copySound (p.bankCopy);
            take = true;
        }
    }

    // Frames the host did not run it for since its last call: CLAP's steady_time counts on by more than the last
    // call's frames (hdslaveOS from 0.8.3-hdslave.4 counts every block it does not run it in: asleep, its slot
    // bypassed, its track frozen or empty). The sound moves on by them first, as it would have run every block, before
    // this block's values, events and transport (Engine::slept). They can only have been the idle gate's sleep, with
    // its block for every transport change, if the input and output had been quiet for as long as the gate waits. A
    // host whose steady_time stands still while asleep, or that has none (-1), tells no frames.
    const Engine::SongNow song = songOf (process->transport);
    const int64_t steady = process->steady_time;
    bool woke = false;
    if CORTEX_SELDOM (steady >= 0 && p.steadyNext >= 0 && steady > p.steadyNext)
    {
        const uint64_t gap = (uint64_t) (steady - p.steadyNext);
        const bool gated = (double) p.quietFrames >= hostGateSeconds * (double) p.engine.sampleRate() - 0.5;
        p.engine.slept (gap, song, frames, gated);
        woke = true;
    }
    p.steadyNext = steady >= 0 && steady <= INT64_MAX - (int64_t) frames ? steady + (int64_t) frames : -1;

    // The values the main thread changed, taken above (looked through only when it wrote some, or the bank). A state
    // among them settles its glides: its values land at once.
    bool settled = false;
    if CORTEX_SELDOM (take)
    {
        for (uint32_t i = 0; i < paramCount; ++i)
            if (now[i] != p.applied[i])
                p.applied[i] = now[i], p.engine.set (paramTable[i].id, now[i]);
        settled = settleAt != p.settleTaken;
        p.settleTaken = settleAt;
    }
    if CORTEX_SELDOM (settled)
        p.engine.settle();

    // Events at the block's first frame come first, with the page's triggers and wheel (the sequencer's Inc, Dec,
    // Reset; stepping through a sequence's filters: those given in the last half second of sound), the transport
    // after them. No wall clock is read here: their freshness is counted in frames (screen.h).
    const auto* in = process->in_events;
    const uint32_t count = in != nullptr ? in->size (in) : 0;
    const bool pressed = p.commands.waiting();

    // The host's quiet count before this block (when steady_time is told: only then is it needed). It restarted if
    // the block was run for something waiting: a request_process from the last call, a value set (an event in the
    // block, or the main thread's: the page, a preset, a state), the page's presses, the transport started, stopped
    // or moved by more than a 64th note from where the last call led (as follow_clock); and at a wake, or sound in
    // the input (before the sound: the output may be the input's buffers).
    if (steady >= 0)
    {
        bool waiting = woke || p.askedRun || mainSet || settled || pressed;
        for (uint32_t i = 0; i < count && ! waiting; ++i)
        {
            const auto* e = in->get (in, i);
            waiting = e->space_id == CLAP_CORE_EVENT_SPACE_ID && e->type == CLAP_EVENT_PARAM_VALUE;
        }
        if (! waiting && p.heardSong)
        {
            const Engine::SongNow& was = p.lastSong;
            const double led = was.beats + (double) p.lastFrames * was.bpm / 60.0 / (double) p.engine.sampleRate();
            waiting = song.playing != was.playing || (song.playing && std::fabs (song.beats - led) > 1.0 / 16.0);
        }
        if (waiting || overQuiet (inL, frames) || overQuiet (inR, frames))
            p.quietFrames = 0;
        p.lastSong = song, p.lastFrames = frames, p.heardSong = true;
    }
    p.askedRun = false;

    uint32_t next = 0;
    // Pending page reports go out before this block's own host values, but for the parameters the host sets here.
    tellHost (p, process->out_events, 0, in);
    for (; next < count && in->get (in, next)->time == 0; ++next)
        handle (p, in->get (in, next));
    if (p.commands.waiting())
        p.commands.take ([&p] (int kind, int amount) {
            if (kind == Commands::wheelKind)
                p.engine.browse (amount);
            else
                p.engine.trigger (kind, (uint32_t) amount);
        });

    p.engine.transport (song.playing, song.placed, song.beats, song.bpm);

    // The page's input and output meters, only while it is being painted: the loudest sample of each side.
    const bool metering = p.feed.frames.load (std::memory_order_relaxed) < p.meterUntilFrame.load (std::memory_order_relaxed);
    p.engine.bendMetering (metering);
    auto peak = [frames, asNeon] (const float* x) {
        float m = 0.0f;
        uint32_t i = 0;
#if CORTEX_NEON32
        // Where the thread rounds as NEON does: four loudest-so-far side by side, each lane taking a sample that is
        // over its own (not-a-number is over nothing, as std::max below leaves one out), then the loudest of the
        // four. The loudest is the same number in whatever order it is looked for.
        if (asNeon && x != nullptr)
        {
            float32x4_t most = vdupq_n_f32 (0.0f);
            for (; i + 4 <= frames; i += 4)
            {
                const float32x4_t a = vabsq_f32 (vld1q_f32 (x + i));
                most = vbslq_f32 (aboveQuad (a, most), a, most);
            }
            m = std::max (std::max (vgetq_lane_f32 (most, 0), vgetq_lane_f32 (most, 1)), std::max (vgetq_lane_f32 (most, 2), vgetq_lane_f32 (most, 3)));
        }
#else
        (void) asNeon;
#endif
        for (; x != nullptr && i < frames; ++i)
            m = std::max (m, std::fabs (x[i]));
        return m;
    };
    float meters[6] = {};
    const bool watching = p.feed.frames.load (std::memory_order_relaxed) < p.feed.watchAudioUntil.load (std::memory_order_relaxed);
    if (metering || watching) // before the sound: the output may be the input's buffers
        meters[0] = peak (inL), meters[1] = peak (inR != nullptr ? inR : inL);

    uint32_t done = 0;
    while (done < frames)
    {
        // Every event due by now, then sound up to the next one.
        while (next < count)
        {
            const auto* e = in->get (in, next);
            if (e->time > done)
                break;
            handle (p, e);
            ++next;
        }
        uint32_t until = frames;
        if (next < count)
            until = std::min<uint32_t> (frames, std::max<uint32_t> (in->get (in, next)->time, done + 1));
        p.engine.render (inL != nullptr ? inL + done : nullptr, inR != nullptr ? inR + done : nullptr, left + done,
                         right != nullptr ? right + done : nullptr, until - done,
                         keyL != nullptr ? keyL + done : nullptr, keyR != nullptr ? keyR + done : nullptr);
        done = until;
    }
    for (; next < count; ++next) // events stamped past the block (a host's mistake): applied at its end
        handle (p, in->get (in, next));
    if (steady >= 0) // and after it, as the host's heardPeak(): restarted at sound in the output, else on by the block
        p.quietFrames = overQuiet (left, frames) || overQuiet (right, frames) ? 0 : std::min<uint64_t> (p.quietFrames + frames, UINT64_MAX / 2);

    // The page: where the filter is now; a paint asked for about 40 times a second (the page paces its frames).
    const Position l = p.engine.left(), r = p.engine.right();
    p.feed.l[0].store (l.x, std::memory_order_relaxed), p.feed.l[1].store (l.y, std::memory_order_relaxed), p.feed.l[2].store (l.z, std::memory_order_relaxed);
    p.feed.r[0].store (r.x, std::memory_order_relaxed), p.feed.r[1].store (r.y, std::memory_order_relaxed), p.feed.r[2].store (r.z, std::memory_order_relaxed);
    p.feed.split.store (p.engine.split(), std::memory_order_relaxed);
    p.feed.env.store (p.engine.envelope(), std::memory_order_relaxed);
    p.feed.lfo.store (p.engine.lfoPlace(), std::memory_order_relaxed);
    const Sequencer& seq = p.engine.sequencer();
    p.feed.slot.store (p.engine.slotNow(), std::memory_order_relaxed);
    p.feed.sequence.store (p.engine.sequencing() ? seq.sequence : 0, std::memory_order_relaxed);
    p.feed.step.store (seq.pos, std::memory_order_relaxed);
    p.feed.mode.store ((int) seq.mode, std::memory_order_relaxed);
    p.feed.fade.store (seq.fade, std::memory_order_relaxed);
    p.feed.triggers.store (p.engine.triggerCount(), std::memory_order_relaxed);
    p.feed.drives.store (p.engine.transformDrives(), std::memory_order_relaxed);
    for (int a = 0; a < 3; ++a)
        p.feed.control[a].store (p.engine.control (a), std::memory_order_relaxed);
    p.engine.takeBend (meters + 2);
    if (metering)
    {
        meters[4] = peak (left), meters[5] = peak (right != nullptr ? right : left);
        for (int m = 0; m < 6; ++m) // the loudest since the page last looked (it takes them as it paints)
            if (meters[m] > p.feed.meters[m].load (std::memory_order_relaxed))
                p.feed.meters[m].store (meters[m], std::memory_order_relaxed);
    }
    // Asked for the next block whenever the engine must not sleep through what comes (Engine::keepAwake): the host
    // runs it then, its input silent or not (hdslaveOS clears the wish as each block starts).
    if (p.engine.keepAwake() && p.host->request_process != nullptr)
        p.host->request_process (p.host), p.askedRun = true; // the host's quiet count restarts before the next block
    if (watching && ((process->transport && (process->transport->flags & CLAP_TRANSPORT_IS_PLAYING)) ||
                     std::max (meters[0], meters[1]) > 0.000001f ||
                     std::max (meters[4], meters[5]) > 0.000001f))
        p.feed.audibleBlocks.fetch_add (1, std::memory_order_release);
    p.feed.audioPresetRevision.store (presetRevision, std::memory_order_release);
    p.feed.blocks.fetch_add (1, std::memory_order_release);
    p.feed.frames.fetch_add (frames, std::memory_order_release);
    p.commands.tick (frames);
    const bool spOpen = p.sp16Open.load (std::memory_order_relaxed);
#if CORTEX_SP16
    if (spOpen)
#else
    if (p.hostScreen != nullptr || spOpen)
#endif
    {
        p.sincePaint += frames;
        if (p.sincePaint >= (uint32_t) (p.engine.sampleRate() * 0.025f))
        {
            p.sincePaint = 0;
#if ! CORTEX_SP16
            if (p.hostScreen != nullptr)
                p.hostScreen->redraw (p.host, 0);
#endif
            if (spOpen)
                askRedraw16 (p);
        }
    }
    return CLAP_PROCESS_CONTINUE;
}

// The screens ---------------------------------------------------------------------------------------------------

#if ! CORTEX_SP16
// Melodee's: the page drawn, the paints it asks for.
hdui::Host hostOf (const melodee_screen_frame_t* c)
{
    hdui::Host h;
    h.nowMs = c->time_ms;
    h.accent = 0xff000000u | c->colour; // the page uses ARGB; black is a valid track colour
    h.shift = c->shift;
    h.playing = c->playing;
    for (int k = 0; k < 3; ++k)
        h.pot[k] = c->pots[k], h.engaged[k] = c->pots_live[k];
    return h;
}

bool screenDraw (const void* plugin, const melodee_screen_frame_t* c)
{
    if (plugin == nullptr || c == nullptr || c->pixels == nullptr || c->width != MELODEE_SCREEN_WIDTH
        || c->stride < c->width || c->stride > INT32_MAX
        || ! ((c->area == MELODEE_SCREEN_PAGE && c->height == MELODEE_SCREEN_PAGE_HEIGHT)
              || (c->area == MELODEE_SCREEN_STRIP && c->height == MELODEE_SCREEN_STRIP_HEIGHT)))
        return false;
    auto& p = of (static_cast<const clap_plugin*> (plugin));
    const hdui::Host h = hostOf (c);
    const bool compact = c->area == MELODEE_SCREEN_STRIP;
    const bool whole = c->redraw_all || compact != p.screen.inFxChain;
    p.screen.inFxChain = compact;
    const bool asked = p.paintAsked.exchange (false, std::memory_order_acq_rel), changed = p.screen.hostChanged (h);
    const bool input = p.inputSeen.exchange (false, std::memory_order_acq_rel);
    // The page wakes for a few seconds when it opens, on an input, a value changed, the host's own (a knob turned,
    // Shift, the song starting or stopping) and while sound runs (Screen::wake).
    if (whole || asked || changed || input || p.screen.newBlocks())
        p.screen.wake (h.nowMs);
    bool drew = false;
    if (! whole && ! asked && ! changed && p.screen.bodyAtRest (h))
        drew = p.screen.paintTitleOnly (h, c->pixels, (int) c->stride);
    else if (whole || asked || changed || p.screen.due (h.nowMs))
    {
        p.meterUntilFrame.store (p.feed.frames.load (std::memory_order_relaxed) + (uint64_t) p.engine.sampleRate(), std::memory_order_relaxed); // a second of frames, at any block size
        p.screen.update (h.nowMs);
        drew = p.screen.paint (h, c->pixels, (int) c->stride, whole, (int) c->height);
        p.screen.drew (h);
    }
    // The next frame only while something moves: otherwise the title rests and nothing is asked for until the sound,
    // a value or an input asks for a paint (each of them does), or the host paints on its own (the page in view
    // again, a knob, the transport).
    if (p.screen.moving (h) && p.hostScreen != nullptr)
        p.hostScreen->redraw (p.host, 0);
    p.keys.offer (p.host, p.screen.takes());
    return drew;
}
#endif

// A page input is done writing (it began with beginMain, before the page read it): a block takes the bank, if it
// moved, with the values. Not processing, the sound takes the bank now.
void endPage (Plugin& p, uint32_t count, uint32_t bankBefore)
{
    LOAD_POINT (p, 1); // the test hook's steps, as a load's: the input's writes made,
    endMain (p, count, p.bank.changes() != bankBefore);
    LOAD_POINT (p, 2); // ... and its count even
    if (! p.active)
        takeBankNow (p);
}

#if ! CORTEX_SP16
void applyScreenEdits (Plugin& p, const hdui::Edits& edits, bool used, uint32_t commandsBefore, uint32_t count, uint32_t bankBefore)
{
    bool changed = false;
    for (int i = 0; i < edits.count; ++i)
    {
        const auto& edit = edits.list[i];
        const int index = paramIndex (edit.id);
        if (index < 0)
            continue;
        if (edit.press) // the sequencer's Inc, Dec and Reset, pressed on the page
        {
            if (edit.id >= ParamId::trigInc && edit.id <= ParamId::trigReset)
                p.commands.press ((int) (edit.id - ParamId::trigInc));
            continue;
        }
        setValue (p, index, edit.value, From::page);
        p.outgoing.fetch_or (1ull << index, std::memory_order_release);
        p.mainChanged.store (true, std::memory_order_release);
        changed = true;
    }
    endPage (p, count, bankBefore);
    if (changed && ! p.active)
        for (uint32_t i = 0; i < paramCount; ++i)
            p.engine.set (paramTable[i].id, p.values[i].load (std::memory_order_relaxed));
    if (changed && p.hostParams != nullptr && p.hostParams->request_flush != nullptr)
        p.hostParams->request_flush (p.host);
    // A trigger or the wheel through a sequence: the sound must run a block to take it, even asleep.
    const bool command = p.commands.count() != commandsBefore;
    if (used)
        p.paintAsked.store (true, std::memory_order_release);
    if (p.hostScreen != nullptr)
        p.hostScreen->redraw (p.host, (changed || command) ? MELODEE_SCREEN_RUN : 0);
    else if (command && p.host->request_process != nullptr)
        p.host->request_process (p.host);
}

bool screenInput (const void* plugin, const melodee_screen_input_t* e)
{
    if (plugin == nullptr || e == nullptr || e->kind > SAMPLE_SCREEN_ERASE)
        return false;
    auto& p = of (static_cast<const clap_plugin*> (plugin));
    if (e->kind > SAMPLE_SCREEN_STEP && ! p.keys.takes (p.screen.takes(), e->kind))
        return false;
    p.inputSeen.store (true, std::memory_order_release); // wakes the page, even an input it has no use for
    hdui::Edits edits;
    const uint32_t commandsBefore = p.commands.count();
    const uint32_t count = beginMain (p), bankBefore = p.bank.changes(); // the page may edit the bank (filters, sequences)
    const bool used = p.screen.input ((hdui::Key) e->kind, e->value, e->shift, edits);
    applyScreenEdits (p, edits, used, commandsBefore, count, bankBefore);
    p.keys.offer (p.host, p.screen.takes());
    return used;
}

void screenControls (const void* plugin, uint32_t ids[3])
{
    uint32_t chosen[3];
    of (static_cast<const clap_plugin*> (plugin)).screen.knobs (chosen);
    for (int k = 0; k < 3; ++k)
        ids[k] = chosen[k] == hdui::noParam ? MELODEE_SCREEN_NO_CONTROL : chosen[k];
}
#endif

// sp16plugins screen (org.sixteen.screen/2 and /1), remote-controls (SPEC 6.2), and optional timer-support.

bool hasGesture (const Plugin& p, uint32_t id)
{
    for (int i = 0; i < p.openGestureCount; ++i)
        if (p.openGestures[i] == id)
            return true;
    return false;
}

bool listHas (const uint32_t* ids, int count, uint32_t id)
{
    for (int i = 0; i < count; ++i)
        if (ids[i] == id)
            return true;
    return false;
}

// The page's unsaved edits told to the host (clap.state's mark_dirty), once its drags have ended: one mark a drag,
// tap or press, none while a finger moves.
void markSp16Edits (Plugin& p)
{
    if (! p.sp16Unsaved || p.openGestureCount > 0)
        return;
    p.sp16Unsaved = false;
    if (p.hostState != nullptr && p.hostState->mark_dirty != nullptr)
        p.hostState->mark_dirty (p.host);
}

void applySp16Edits (Plugin& p, const uint32_t nextIds[2], int nextCount, const hdui::Edits& edits, bool used, uint32_t commandsBefore,
                     uint32_t count, uint32_t bankBefore)
{
    bool changed = false, gestureChanged = false;
    // Close any open gesture that is no longer active AND won't receive a final edit on this same call.
    if (nextCount > 0)
    {
        int kept = 0;
        for (int i = 0; i < p.openGestureCount; ++i)
        {
            if (listHas (nextIds, nextCount, p.openGestures[i]))
                p.openGestures[kept++] = p.openGestures[i];
            else
            {
                pushScreenEvent (p, Plugin::ScreenEvKind::GestureEnd, p.openGestures[i]);
                gestureChanged = true;
            }
        }
        p.openGestureCount = kept;
        for (int i = 0; i < nextCount; ++i)
        {
            if (! hasGesture (p, nextIds[i]) && p.openGestureCount < 2)
            {
                pushScreenEvent (p, Plugin::ScreenEvKind::GestureBegin, nextIds[i]);
                p.openGestures[p.openGestureCount++] = nextIds[i];
                gestureChanged = true;
            }
        }
    }
    for (int i = 0; i < edits.count; ++i)
    {
        const auto& edit = edits.list[i];
        const int index = paramIndex (edit.id);
        if (index < 0)
            continue;
        if (edit.press)
        {
            if (edit.id >= ParamId::trigInc && edit.id <= ParamId::trigReset)
                p.commands.press ((int) (edit.id - ParamId::trigInc));
            continue;
        }
        const float clamped = clampParam (paramTable[index], edit.value);
        setValue (p, index, clamped, From::page);
        p.mainChanged.store (true, std::memory_order_release);
        const bool standalone = ! hasGesture (p, edit.id);
        if (standalone)
            pushScreenEvent (p, Plugin::ScreenEvKind::GestureBegin, edit.id);
        pushScreenEvent (p, Plugin::ScreenEvKind::ParamValue, edit.id, clamped);
        if (standalone)
            pushScreenEvent (p, Plugin::ScreenEvKind::GestureEnd, edit.id);
        changed = true;
    }
    if (nextCount == 0 && p.openGestureCount > 0)
    {
        for (int i = 0; i < p.openGestureCount; ++i)
            pushScreenEvent (p, Plugin::ScreenEvKind::GestureEnd, p.openGestures[i]);
        p.openGestureCount = 0;
        gestureChanged = true;
    }
    endPage (p, count, bankBefore);
    if (changed && ! p.active)
        for (uint32_t i = 0; i < paramCount; ++i)
            p.engine.set (paramTable[i].id, p.values[i].load (std::memory_order_relaxed));
    if ((changed || gestureChanged) && p.hostParams != nullptr)
    {
        if (changed && p.hostParams->rescan != nullptr)
            p.hostParams->rescan (p.host, CLAP_PARAM_RESCAN_VALUES);
        if (p.hostParams->request_flush != nullptr)
            p.hostParams->request_flush (p.host);
    }
    const bool command = p.commands.count() != commandsBefore;
    if (used)
    {
        p.paintAsked.store (true, std::memory_order_release);
        p.sp16Moving.store (true, std::memory_order_relaxed);
    }
#if ! CORTEX_SP16
    if (p.hostScreen != nullptr)
        p.hostScreen->redraw (p.host, (changed || command) ? MELODEE_SCREEN_RUN : 0);
    else
#endif
    if ((changed || command || gestureChanged) && p.host != nullptr && p.host->request_process != nullptr)
        p.host->request_process (p.host);
    if (used && p.sp16Open.load (std::memory_order_relaxed))
        askRedraw16 (p);
    // A parameter set here, or a filter or sequence the page changed in the bank (a command is neither).
    p.sp16Unsaved |= changed || p.bank.changes() != bankBefore;
    markSp16Edits (p);
}

// The encoders' page for what the editor shows: when that changed, and on every tap of a tab, the one shown included,
// because the host's page may have moved since (SPEC 6.2).
void suggestSp16Page (Plugin& p, uint32_t prevPage, bool always = false)
{
    const uint32_t nowPage = p.screen.currentRemotePageId();
    if ((always || nowPage != prevPage) && p.hostRemote != nullptr && p.hostRemote->suggest_page != nullptr)
        p.hostRemote->suggest_page (p.host, nowPage);
}

void sp16CloseCommon (Plugin& p)
{
    if (p.sp16Editor)
        p.sp16Editor->resetDrag();
    if (p.openGestureCount > 0)
    {
        for (int i = 0; i < p.openGestureCount; ++i)
            pushScreenEvent (p, Plugin::ScreenEvKind::GestureEnd, p.openGestures[i]);
        p.openGestureCount = 0;
        if (p.hostParams != nullptr && p.hostParams->request_flush != nullptr)
            p.hostParams->request_flush (p.host);
        if (p.active && p.host != nullptr && p.host->request_process != nullptr)
            p.host->request_process (p.host);
    }
    markSp16Edits (p); // a drag the closing page ended
}

// clap.remote-controls (SPEC 6.2)
uint32_t remoteControlsCount (const clap_plugin*) { return Screen::remotePageCount; }

bool remoteControlsGet (const clap_plugin*, uint32_t index, clap_remote_controls_page_t* page)
{
    if (page == nullptr)
        return false;
    uint32_t ids[6] = {};
    const char* name = nullptr;
    if (! Screen::remotePageInfo (index, ids, name))
        return false;
    *page = {};
    std::snprintf (page->section_name, sizeof (page->section_name), "CORTEX");
    page->page_id = index;
    std::snprintf (page->page_name, sizeof (page->page_name), "%s", name);
    for (int i = 0; i < 6; ++i)
        page->param_ids[i] = ids[i] == hdui::noParam ? CLAP_INVALID_ID : ids[i];
    page->param_ids[6] = CLAP_INVALID_ID;
    page->param_ids[7] = CLAP_INVALID_ID;
    page->is_for_preset = false;
    return true;
}

const clap_plugin_remote_controls_t remoteControlsExtension { remoteControlsCount, remoteControlsGet };

// clap.timer-support: drives the animated logo/graphs under org.sixteen.screen/2 while awake.
void pluginOnTimer (const clap_plugin* plugin, clap_id timerId)
{
    auto& p = of (plugin);
    if (timerId == p.screenTimerId && p.sp16Open.load (std::memory_order_relaxed) && p.sp16Moving.load (std::memory_order_relaxed))
        askRedraw16 (p);
}

const clap_plugin_timer_support_t timerExtension { pluginOnTimer };

// org.sixteen.screen/2 (SPEC 9.1)
bool spV2PreferredSize (const void*, uint16_t* w, uint16_t* h)
{
    if (w == nullptr || h == nullptr)
        return false;
    *w = SIXTEEN_SCREEN_DEFAULT_WIDTH;
    *h = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
    return true;
}

void spV2Open (const void* plugin, uint16_t, uint16_t)
{
    if (plugin == nullptr)
        return;
    auto& p = of (static_cast<const clap_plugin*> (plugin));
    if (! p.sp16Editor)
        p.sp16Editor.reset (new (std::nothrow) sp16::Editor {});
    else
        p.sp16Editor->resetDrag();
    p.sp16Open.store (true, std::memory_order_release);
    p.sp16Moving.store (true, std::memory_order_relaxed);
    clearRedraw16 (p);
    if (p.screenTimerId == CLAP_INVALID_ID && p.hostTimer != nullptr && p.hostTimer->register_timer != nullptr)
    {
        clap_id id = CLAP_INVALID_ID;
        if (p.hostTimer->register_timer (p.host, 40u, &id))
            p.screenTimerId = id;
    }
    if (p.hostRemote != nullptr && p.hostRemote->suggest_page != nullptr)
        p.hostRemote->suggest_page (p.host, p.screen.currentRemotePageId());
    askRedraw16 (p);
}

void spV2Close (const void* plugin)
{
    if (plugin == nullptr)
        return;
    auto& p = of (static_cast<const clap_plugin*> (plugin));
    p.sp16Open.store (false, std::memory_order_release);
    if (p.screenTimerId != CLAP_INVALID_ID && p.hostTimer != nullptr && p.hostTimer->unregister_timer != nullptr)
    {
        p.hostTimer->unregister_timer (p.host, p.screenTimerId);
        p.screenTimerId = CLAP_INVALID_ID;
    }
    sp16CloseCommon (p);
}

uint32_t spV2Render (const void* plugin, const sixteen_screen_surface_t* out, bool full,
                     sixteen_screen_rect_t* dirty, uint32_t maxDirty)
{
    if (! plugin || ! out || ! out->pixels
        || out->struct_size < offsetof (sixteen_screen_surface_t, now_ms) + sizeof (out->now_ms)
        || out->version != SIXTEEN_SCREEN_VERSION || out->width < SIXTEEN_SCREEN_DEFAULT_WIDTH
        || out->height < SIXTEEN_SCREEN_DEFAULT_HEIGHT || out->stride < out->width)
        return 0;
    auto& p = of (static_cast<const clap_plugin*> (plugin));
    clearRedraw16 (p);
    if (! p.sp16Editor)
    {
        p.sp16Editor.reset (new (std::nothrow) sp16::Editor {});
        if (! p.sp16Editor)
            return 0;
        full = true;
    }
    const auto frame = p.feed.frames.load (std::memory_order_relaxed);
    const auto rate = (uint64_t) p.feed.rate.load (std::memory_order_relaxed);
    p.feed.watchAudioUntil.store (frame + rate, std::memory_order_relaxed);
    p.meterUntilFrame.store (frame + rate, std::memory_order_relaxed);
    const bool asked = p.paintAsked.exchange (false, std::memory_order_acq_rel);
    const bool input = p.inputSeen.exchange (false, std::memory_order_acq_rel);
    p.screen.useAudibleBlocks = true;
    bool moving = false;
    const uint32_t count = p.sp16Editor->paintV2 (out->pixels, out->width, out->height, out->stride, out->now_ms,
                                                  p.screen, p.values, asked || input, full, dirty, maxDirty, &moving);
    p.screen.useAudibleBlocks = false;
    p.sp16Moving.store (moving, std::memory_order_relaxed);
    return count;
}

bool spTouchCommon (const void* plugin, int32_t phase, int32_t x, int32_t y, bool suggest)
{
    if (plugin == nullptr)
        return false;
    auto& p = of (static_cast<const clap_plugin*> (plugin));
    if (! p.sp16Editor)
        return false;
    const uint32_t prevPage = p.screen.currentRemotePageId();
    hdui::Edits edits;
    const auto before = p.commands.count();
    const uint32_t count = beginMain (p), bankBefore = p.bank.changes(); // the page may edit the bank (filters, sequences)
    const bool used = p.sp16Editor->touch (phase, x, y, p.screen, p.values, edits);
    if (used)
        p.inputSeen.store (true, std::memory_order_release);
    uint32_t nextIds[2] = { hdui::noParam, hdui::noParam };
    const int nextCount = p.sp16Editor->activeDragParams (nextIds);
    applySp16Edits (p, nextIds, nextCount, edits, used, before, count, bankBefore);
    if (suggest)
        suggestSp16Page (p, prevPage, phase == SIXTEEN_TOUCH_DOWN && sp16::Editor::onTab (x, y));
    return used;
}

bool spTurnCommon (const void* plugin, int32_t delta, bool suggest)
{
    if (plugin == nullptr)
        return false;
    auto& p = of (static_cast<const clap_plugin*> (plugin));
    const uint32_t prevPage = p.screen.currentRemotePageId();
    p.inputSeen.store (true, std::memory_order_release);
    hdui::Edits edits;
    const uint32_t commandsBefore = p.commands.count();
    const uint32_t count = beginMain (p), bankBefore = p.bank.changes(); // the page may edit the bank (filters, sequences)
    const bool used = p.screen.input (hdui::Key::wheel, delta, false, edits);
    uint32_t nextIds[2] = { hdui::noParam, hdui::noParam };
    const int nextCount = p.sp16Editor ? p.sp16Editor->activeDragParams (nextIds) : 0;
    applySp16Edits (p, nextIds, nextCount, edits, used, commandsBefore, count, bankBefore);
    if (suggest)
        suggestSp16Page (p, prevPage);
    return used;
}

bool spPushCommon (const void* plugin, bool suggest)
{
    if (plugin == nullptr)
        return false;
    auto& p = of (static_cast<const clap_plugin*> (plugin));
    const uint32_t prevPage = p.screen.currentRemotePageId();
    p.inputSeen.store (true, std::memory_order_release);
    hdui::Edits edits;
    const uint32_t commandsBefore = p.commands.count();
    const uint32_t count = beginMain (p), bankBefore = p.bank.changes(); // the page may edit the bank (filters, sequences)
    const bool used = p.screen.input (hdui::Key::push, 1, false, edits);
    uint32_t nextIds[2] = { hdui::noParam, hdui::noParam };
    const int nextCount = p.sp16Editor ? p.sp16Editor->activeDragParams (nextIds) : 0;
    applySp16Edits (p, nextIds, nextCount, edits, used, commandsBefore, count, bankBefore);
    if (suggest)
        suggestSp16Page (p, prevPage);
    return used;
}

bool spV2Touch (const void* plugin, int32_t phase, int32_t x, int32_t y) { return spTouchCommon (plugin, phase, x, y, true); }
bool spV2Turn (const void* plugin, int32_t delta) { return spTurnCommon (plugin, delta, true); }
bool spV2Push (const void* plugin) { return spPushCommon (plugin, true); }

const sixteen_plugin_screen_t spV2Extension { sizeof (sixteen_plugin_screen_t),
                                              SIXTEEN_SCREEN_VERSION,
                                              spV2PreferredSize,
                                              spV2Open,
                                              spV2Close,
                                              spV2Render,
                                              spV2Touch,
                                              spV2Turn,
                                              spV2Push };

// org.sixteen.screen/1 (SPEC 9.2, frozen: kept beside /2 for v1 hosts)
void spV1Close (const void* plugin)
{
    if (plugin != nullptr)
        sp16CloseCommon (of (static_cast<const clap_plugin*> (plugin)));
}

bool spDraw (const void* plugin, const sixteen_screen_surface_v1_t* out, bool full)
{
    if (! plugin || ! out || ! out->pixels || out->width != SIXTEEN_SCREEN_V1_WIDTH
        || out->height != SIXTEEN_SCREEN_V1_HEIGHT || out->stride < out->width)
        return false;
    auto& p = of (static_cast<const clap_plugin*> (plugin));
    if (! p.sp16Editor)
    {
        p.sp16Editor.reset (new (std::nothrow) sp16::Editor {});
        if (! p.sp16Editor)
            return false;
        full = true;
    }
    const auto frame = p.feed.frames.load (std::memory_order_relaxed);
    const auto rate = (uint64_t) p.feed.rate.load (std::memory_order_relaxed);
    p.feed.watchAudioUntil.store (frame + rate, std::memory_order_relaxed);
    p.meterUntilFrame.store (frame + rate, std::memory_order_relaxed);
    const bool asked = p.paintAsked.exchange (false, std::memory_order_acq_rel);
    const bool input = p.inputSeen.exchange (false, std::memory_order_acq_rel);
    p.screen.useAudibleBlocks = true;
    const bool drew = p.sp16Editor->paint (*out, p.screen, p.values, asked || input, full);
    p.screen.useAudibleBlocks = false;
    return drew;
}

bool spTouch (const void* plugin, int32_t phase, int32_t x, int32_t y) { return spTouchCommon (plugin, phase, x, y, false); }
bool spTurn (const void* plugin, int32_t delta) { return spTurnCommon (plugin, delta, false); }
bool spPush (const void* plugin) { return spPushCommon (plugin, false); }

bool spKnobs (const void* plugin, uint32_t* ids, char* tab)
{
    if (plugin == nullptr || ids == nullptr || tab == nullptr)
        return false;
    auto& screen = of (static_cast<const clap_plugin*> (plugin)).screen;
    screen.sixKnobs (ids);
    std::snprintf (tab, SIXTEEN_SCREEN_V1_TAB_NAME_SIZE, "CORTEX - %s", screen.groupName (screen.groupIndex()));
    return true;
}

const sixteen_plugin_screen_v1_t spExtension { nullptr, spV1Close, spDraw, spTouch, spTurn, spPush, spKnobs };
#if ! CORTEX_SP16
const melodee_screen_t screenExtension { screenDraw, screenInput, screenControls };
#endif

const void* pluginExtension (const clap_plugin*, const char* id)
{
    if (std::strcmp (id, SIXTEEN_EXT_SCREEN) == 0) return &spV2Extension;
    if (std::strcmp (id, SIXTEEN_EXT_SCREEN_V1) == 0) return &spExtension;
#if ! CORTEX_SP16
    // The Sample Plugin SDK's ID for the same table, for a host that knows only that one.
    if (std::strcmp (id, MELODEE_SCREEN_CLAP) == 0 || std::strcmp (id, SAMPLE_SCREEN_CLAP) == 0) return &screenExtension;
#endif
    if (std::strcmp (id, CLAP_EXT_PARAMS) == 0) return &paramsExtension;
    if (std::strcmp (id, CLAP_EXT_REMOTE_CONTROLS) == 0 || std::strcmp (id, CLAP_EXT_REMOTE_CONTROLS_COMPAT) == 0)
        return &remoteControlsExtension;
    if (std::strcmp (id, CLAP_EXT_TIMER_SUPPORT) == 0) return &timerExtension;
    if (std::strcmp (id, CLAP_EXT_STATE) == 0) return &stateExtension;
    if (std::strcmp (id, CLAP_EXT_AUDIO_PORTS) == 0) return &audioExtension;
    if (std::strcmp (id, CLAP_EXT_LATENCY) == 0) return &latencyExtension;
    if (std::strcmp (id, CLAP_EXT_TAIL) == 0) return &tailExtension;
    if (std::strcmp (id, CLAP_EXT_PRESET_LOAD) == 0 || std::strcmp (id, CLAP_EXT_PRESET_LOAD_COMPAT) == 0) return &presetExtension;
    return nullptr;
}

void pluginMainThread (const clap_plugin*) {}

// Factory -----------------------------------------------------------------------------------------------------

uint32_t factoryCount (const clap_plugin_factory*) { return 1; }
const clap_plugin_descriptor* factoryDescriptor (const clap_plugin_factory*, uint32_t index) { return index == 0 ? &descriptor : nullptr; }

const clap_plugin* factoryCreate (const clap_plugin_factory*, const clap_host* host, const char* id)
{
    if (host == nullptr || id == nullptr || ! clap_version_is_compatible (host->clap_version) || std::strcmp (id, descriptor.id) != 0)
        return nullptr;
    void* memory = ::operator new (sizeof (Plugin), std::align_val_t (64), std::nothrow);
    if (memory == nullptr)
        return nullptr;
    auto* p = new (memory) Plugin();
    p->host = host;
    p->clap = { &descriptor, p, pluginInit, pluginDestroy, pluginActivate, pluginDeactivate, pluginStart, pluginStop,
                pluginReset, pluginProcess, pluginExtension, pluginMainThread };
    return &p->clap;
}

const clap_plugin_factory factory { factoryCount, factoryDescriptor, factoryCreate };

// Preset discovery: one provider, one location inside the plug-in, the presets of presets.h.
const clap_preset_discovery_provider_descriptor presetProviderDescriptor { CLAP_VERSION, "com.hdslave.cortex-filter.presets",
                                                                           "hdslave Cortex Filter presets", "hdslave" };

bool providerInit (const clap_preset_discovery_provider* provider)
{
    const auto* indexer = static_cast<const clap_preset_discovery_indexer*> (provider->provider_data);
    const clap_preset_discovery_location location { CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT, "Factory",
                                                    CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr };
    return indexer->declare_location (indexer, &location);
}

void providerDestroy (const clap_preset_discovery_provider* provider) { delete provider; }

bool providerMetadata (const clap_preset_discovery_provider*, uint32_t kind, const char*, const clap_preset_discovery_metadata_receiver* r)
{
    if (kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN)
        return false;
    const clap_universal_plugin_id plugin { "clap", descriptor.id };
    for (const auto& preset : presetTable)
    {
        if (! r->begin_preset (r, preset.name, preset.key))
            break;
        r->add_plugin_id (r, &plugin);
        r->set_flags (r, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
        r->add_creator (r, "hdslave");
    }
    return true;
}

const void* providerExtension (const clap_preset_discovery_provider*, const char*) { return nullptr; }

uint32_t presetFactoryCount (const clap_preset_discovery_factory*) { return 1; }
const clap_preset_discovery_provider_descriptor* presetFactoryDescriptor (const clap_preset_discovery_factory*, uint32_t index)
{
    return index == 0 ? &presetProviderDescriptor : nullptr;
}
const clap_preset_discovery_provider* presetFactoryCreate (const clap_preset_discovery_factory*, const clap_preset_discovery_indexer* indexer,
                                                           const char* id)
{
    if (indexer == nullptr || id == nullptr || std::strcmp (id, presetProviderDescriptor.id) != 0)
        return nullptr;
    return new (std::nothrow) clap_preset_discovery_provider { &presetProviderDescriptor, const_cast<clap_preset_discovery_indexer*> (indexer),
                                                               providerInit, providerDestroy, providerMetadata, providerExtension };
}

const clap_preset_discovery_factory presetFactory { presetFactoryCount, presetFactoryDescriptor, presetFactoryCreate };

bool entryInit (const char*) { return true; }
void entryDeinit() {}
const void* entryFactory (const char* id)
{
    if (std::strcmp (id, CLAP_PLUGIN_FACTORY_ID) == 0) return &factory;
    if (std::strcmp (id, CLAP_PRESET_DISCOVERY_FACTORY_ID) == 0 || std::strcmp (id, CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT) == 0)
        return &presetFactory;
    return nullptr;
}
} // namespace
} // namespace cortex

extern "C" CLAP_EXPORT const clap_plugin_entry clap_entry { CLAP_VERSION, cortex::entryInit, cortex::entryDeinit, cortex::entryFactory };
