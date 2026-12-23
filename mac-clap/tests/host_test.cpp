#include <clap/clap.h>
#include "state_rescan.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

extern "C"
{
typedef struct hdslave_desktop_debug_api
{
    uint32_t version;
    bool (*ui_open) (const clap_plugin_t* plugin);
    void (*ui_close) (const clap_plugin_t* plugin);
    const uint32_t* (*ui_render) (const clap_plugin_t* plugin, int w, int h, int scale, int* physW, int* physH);
    void (*ui_mouse) (const clap_plugin_t* plugin, int kind, float x, float y, int button, uint32_t mods, float delta, int clicks);
    int (*preset_count) (const clap_plugin_t* plugin);
    bool (*preset_load) (const clap_plugin_t* plugin, int index);
    double (*ms_per_full_render) (const clap_plugin_t* plugin, int w, int h, int scale);
    // Version 2.
    void (*panel_set) (const clap_plugin_t* plugin, clap_id id, double value);
    const char* (*preset_key) (const clap_plugin_t* plugin, int index);
    clap_id (*ui_hover_param) (const clap_plugin_t* plugin);
} hdslave_desktop_debug_api_t;
}

namespace
{
constexpr uint64_t kHostCanary = 0x4844534C5544494Full;

struct StrictHostCtx
{
    uint64_t canary = kHostCanary;
    const clap_host_t* expectedHost = nullptr;
    int badHostCalls = 0;
    int paramRescans = 0;
    int flushRequests = 0;
    int presetLoadedCalls = 0;
    int stateDirtyCalls = 0;
    int callbackRequests = 0;
    clap_id openGesture = CLAP_INVALID_ID;
    uint32_t lastOutTime = 0;
    int bareParamValues = 0;
    int outParamValues = 0;
};

void checkHostPtr (const clap_host_t* h, const char* fn)
{
    if (!h || !h->host_data)
    {
        std::fprintf (stderr, "FAIL: %s called with null host/host_data!\n", fn);
        std::abort();
    }
    auto* ctx = static_cast<StrictHostCtx*> (h->host_data);
    if (ctx->canary != kHostCanary || h != ctx->expectedHost)
    {
        std::fprintf (stderr, "FAIL: %s called with WRONG clap_host pointer (proxy leak — causes FL Studio crash)!\n", fn);
        std::abort();
    }
}

void CLAP_ABI hParamsRescan (const clap_host_t* h, clap_param_rescan_flags)
{
    checkHostPtr (h, "host_params.rescan");
    ++static_cast<StrictHostCtx*> (h->host_data)->paramRescans;
}
void CLAP_ABI hParamsClear (const clap_host_t* h, clap_id, clap_param_clear_flags)
{
    checkHostPtr (h, "host_params.clear");
}
void CLAP_ABI hParamsFlush (const clap_host_t* h)
{
    checkHostPtr (h, "host_params.request_flush");
    ++static_cast<StrictHostCtx*> (h->host_data)->flushRequests;
}
const clap_host_params_t kHostParams { hParamsRescan, hParamsClear, hParamsFlush };

void CLAP_ABI hPresetError (const clap_host_t* h, uint32_t, const char* loc, const char* key, int32_t, const char*)
{
    checkHostPtr (h, "host_preset_load.on_error");
    if (!loc || !key)
    {
        std::fprintf (stderr, "FAIL: host_preset_load.on_error received NULL string!\n");
        std::abort();
    }
}
void CLAP_ABI hPresetLoaded (const clap_host_t* h, uint32_t, const char* loc, const char* key)
{
    checkHostPtr (h, "host_preset_load.loaded");
    if (!loc || !key)
    {
        std::fprintf (stderr, "FAIL: host_preset_load.loaded received NULL location/key (crashes FL Studio)!\n");
        std::abort();
    }
    ++static_cast<StrictHostCtx*> (h->host_data)->presetLoadedCalls;
}
const clap_host_preset_load_t kHostPresetLoad { hPresetError, hPresetLoaded };

void CLAP_ABI hStateDirty (const clap_host_t* h)
{
    checkHostPtr (h, "host_state.mark_dirty");
    ++static_cast<StrictHostCtx*> (h->host_data)->stateDirtyCalls;
}
const clap_host_state_t kHostState { hStateDirty };

const void* CLAP_ABI hostGetExtension (const clap_host_t* h, const char* id)
{
    checkHostPtr (h, "host.get_extension");
    if (!id) return nullptr;
    if (std::strcmp (id, CLAP_EXT_PARAMS) == 0) return &kHostParams;
    if (std::strcmp (id, CLAP_EXT_PRESET_LOAD) == 0 || std::strcmp (id, CLAP_EXT_PRESET_LOAD_COMPAT) == 0) return &kHostPresetLoad;
    if (std::strcmp (id, CLAP_EXT_STATE) == 0) return &kHostState;
    return nullptr;
}
void CLAP_ABI hostRequestRestart (const clap_host_t* h) { checkHostPtr (h, "host.request_restart"); }
void CLAP_ABI hostRequestProcess (const clap_host_t* h) { checkHostPtr (h, "host.request_process"); }
void CLAP_ABI hostRequestCallback (const clap_host_t* h)
{
    checkHostPtr (h, "host.request_callback");
    ++static_cast<StrictHostCtx*> (h->host_data)->callbackRequests;
}

uint32_t CLAP_ABI emptyInSize (const clap_input_events_t*) { return 0; }
const clap_event_header_t* CLAP_ABI emptyInGet (const clap_input_events_t*, uint32_t) { return nullptr; }
bool CLAP_ABI strictOutPush (const clap_output_events_t* list, const clap_event_header_t* h)
{
    auto* ctx = static_cast<StrictHostCtx*> (list->ctx);
    if (!ctx || !h) return false;
    if (h->time < ctx->lastOutTime)
    {
        std::fprintf (stderr, "FAIL: out_events non-monotonic time (%u < %u)!\n", h->time, ctx->lastOutTime);
        std::abort();
    }
    ctx->lastOutTime = h->time;
    if (h->space_id == CLAP_CORE_EVENT_SPACE_ID)
    {
        if (h->type == CLAP_EVENT_PARAM_GESTURE_BEGIN)
            ctx->openGesture = reinterpret_cast<const clap_event_param_gesture_t*> (h)->param_id;
        else if (h->type == CLAP_EVENT_PARAM_GESTURE_END)
            ctx->openGesture = CLAP_INVALID_ID;
        else if (h->type == CLAP_EVENT_PARAM_VALUE)
        {
            ++ctx->outParamValues;
            const auto* pv = reinterpret_cast<const clap_event_param_value_t*> (h);
            if (ctx->openGesture != pv->param_id)
            {
                ++ctx->bareParamValues;
                std::fprintf (stderr, "FAIL: bare CLAP_EVENT_PARAM_VALUE without gesture (id=%u)!\n", pv->param_id);
                std::abort();
            }
        }
    }
    return true;
}

struct MemStream
{
    std::vector<uint8_t> data;
    size_t readPos = 0;

    static int64_t CLAP_ABI write (const clap_ostream_t* s, const void* buf, uint64_t size)
    {
        auto* self = static_cast<MemStream*> (s->ctx);
        const auto* b = static_cast<const uint8_t*> (buf);
        self->data.insert (self->data.end(), b, b + size);
        return int64_t (size);
    }

    static int64_t CLAP_ABI read (const clap_istream_t* s, void* buf, uint64_t size)
    {
        auto* self = static_cast<MemStream*> (s->ctx);
        size_t avail = (self->readPos < self->data.size()) ? (self->data.size() - self->readPos) : 0;
        size_t n = avail < size ? avail : size_t (size);
        if (n > 0)
        {
            std::memcpy (buf, self->data.data() + self->readPos, n);
            self->readPos += n;
        }
        return int64_t (n);
    }
};

void writePpm (const std::string& path, const uint32_t* argb, int w, int h)
{
    FILE* f = std::fopen (path.c_str(), "wb");
    if (!f) return;
    std::fprintf (f, "P6\n%d %d\n255\n", w, h);
    std::vector<uint8_t> row (size_t (w) * 3);
    for (int y = 0; y < h; ++y)
    {
        const uint32_t* src = argb + size_t (y) * size_t (w);
        for (int x = 0; x < w; ++x)
        {
            const uint32_t p = src[x];
            row[size_t (x) * 3 + 0] = uint8_t ((p >> 16) & 0xFFu);
            row[size_t (x) * 3 + 1] = uint8_t ((p >> 8) & 0xFFu);
            row[size_t (x) * 3 + 2] = uint8_t (p & 0xFFu);
        }
        std::fwrite (row.data(), 1, row.size(), f);
    }
    std::fclose (f);
}

std::string resolveBinaryPath (const std::string& clapPath, std::string& baseOut)
{
    size_t slash = clapPath.find_last_of ("/\\");
    std::string base = (slash == std::string::npos) ? clapPath : clapPath.substr (slash + 1);
    if (base.size() > 5 && base.substr (base.size() - 5) == ".clap")
        base = base.substr (0, base.size() - 5);
    baseOut = base;
#ifdef __APPLE__
    return clapPath + "/Contents/MacOS/" + base;
#else
    return clapPath;
#endif
}

// What a test block told the host, passed on to the strict host's checks: its values, and its gestures, each
// begun once and ended once.
struct ToldHost
{
    StrictHostCtx* ctx;
    std::vector<std::pair<clap_id, double>> values;
    std::set<clap_id> open;
    bool unpaired = false;
    static bool CLAP_ABI push (const clap_output_events_t* list, const clap_event_header_t* h)
    {
        auto* self = static_cast<ToldHost*> (list->ctx);
        if (h && h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE)
        {
            const auto* pv = reinterpret_cast<const clap_event_param_value_t*> (h);
            self->values.emplace_back (pv->param_id, pv->value);
        }
        if (h && h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_GESTURE_BEGIN)
            self->unpaired |= !self->open.insert (reinterpret_cast<const clap_event_param_gesture_t*> (h)->param_id).second;
        if (h && h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_GESTURE_END)
            self->unpaired |= self->open.erase (reinterpret_cast<const clap_event_param_gesture_t*> (h)->param_id) == 0;
        const clap_output_events_t strict { self->ctx, strictOutPush };
        return strictOutPush (&strict, h);
    }
};

// A panel edit still queued (no block or flush has taken it yet) when a state or a preset loads is dropped: neither
// applied over the load nor told to the host. That holds for a state with or without the desktop header, the panel's
// preset pick, the host's preset load, and a flush while inactive. An edit made after the load lands, and so does one
// queued before a load that fails. A drag held across a load does not write its old value back, and every gesture
// the host was told of ends.
bool testQueuedPanelEdits (const clap_plugin_t* plug, const hdslave_desktop_debug_api_t* dbg, StrictHostCtx& ctx,
                           uint32_t gw, uint32_t gh)
{
    const auto* params = static_cast<const clap_plugin_params_t*> (plug->get_extension (plug, CLAP_EXT_PARAMS));
    const auto* state = static_cast<const clap_plugin_state_t*> (plug->get_extension (plug, CLAP_EXT_STATE));
    const auto* presetLoad = static_cast<const clap_plugin_preset_load_t*> (plug->get_extension (plug, CLAP_EXT_PRESET_LOAD));
    if (!params || !state || dbg->version < 2 || !dbg->panel_set || !dbg->preset_key || !dbg->ui_hover_param)
    {
        std::fprintf (stderr, "FAIL: no panel_set test hook\n");
        return false;
    }
    // Parameters the panel can set to either end of their range.
    std::vector<clap_param_info_t> usable;
    for (uint32_t i = 0; i < params->count (plug); ++i)
    {
        clap_param_info_t info {};
        if (params->get_info (plug, i, &info) && (info.flags & CLAP_PARAM_IS_AUTOMATABLE) != 0
            && (info.flags & (CLAP_PARAM_IS_READONLY | CLAP_PARAM_IS_HIDDEN)) == 0 && info.max_value > info.min_value)
            usable.push_back (info);
    }
    if (usable.empty())
    {
        std::fprintf (stderr, "FAIL: no parameter for the queued-edit test\n");
        return false;
    }
    auto value = [&] (const clap_param_info_t& p) { double v = 0.0; params->get_value (plug, p.id, &v); return v; };
    auto other = [] (const clap_param_info_t& p, double v) { return v - p.min_value < p.max_value - v ? p.max_value : p.min_value; };
    auto same = [] (const clap_param_info_t& p, double a, double b) { return std::fabs (a - b) <= 1.0e-6 * (p.max_value - p.min_value); };
    float inL[256] {}, inR[256] {}, outL[256] {}, outR[256] {};
    float* inPtrs[2] = { inL, inR };
    float* outPtrs[2] = { outL, outR };
    clap_audio_buffer_t inBuf { inPtrs, nullptr, 2, 0, 0 };
    clap_audio_buffer_t outBuf { outPtrs, nullptr, 2, 0, 0 };
    clap_input_events_t none { nullptr, emptyInSize, emptyInGet };
    ToldHost told { &ctx, {} };
    clap_output_events_t out { &told, ToldHost::push };
    int64_t steady = 1 << 20;
    auto block = [&] {
        ctx.lastOutTime = 0;
        told.values.clear();
        clap_process_t proc {};
        proc.steady_time = steady;
        steady += 256;
        proc.frames_count = 256;
        proc.audio_inputs = &inBuf;
        proc.audio_inputs_count = 1;
        proc.audio_outputs = &outBuf;
        proc.audio_outputs_count = 1;
        proc.in_events = &none;
        proc.out_events = &out;
        plug->process (plug, &proc);
        if (plug->on_main_thread) plug->on_main_thread (plug);
    };
    auto flush = [&] {
        ctx.lastOutTime = 0;
        told.values.clear();
        params->flush (plug, &none, &out);
    };
    auto save = [&] { MemStream m; clap_ostream_t os { &m, MemStream::write }; state->save (plug, &os); return m; };
    auto load = [&] (MemStream m) { m.readPos = 0; clap_istream_t is { &m, MemStream::read }; return state->load (plug, &is); };
    // The plug-in's own state inside the desktop one (an MPC state): after "HDSD", a version and its size.
    auto innerOf = [] (const MemStream& m) {
        MemStream inner;
        uint32_t size = 0;
        if (m.data.size() >= 12 && std::memcmp (m.data.data(), "HDSD", 4) == 0)
        {
            std::memcpy (&size, m.data.data() + 8, 4);
            if (m.data.size() >= size_t (12) + size)
                inner.data.assign (m.data.begin() + 12, m.data.begin() + 12 + long (size));
        }
        return inner;
    };
    auto toldHost = [&] (const clap_param_info_t& p, double v) {
        for (const auto& [id, told] : told.values)
            if (id == p.id && std::fabs (told - v) <= 1.0e-6 * (p.max_value - p.min_value)) return true;
        return false;
    };
    bool ok = true;
    auto check = [&] (bool c, const char* what, const clap_param_info_t& p) {
        if (!c) std::fprintf (stderr, "FAIL: %s (%s)\n", what, p.name);
        ok = ok && c;
    };
    // Dropped: the value is the loaded one, and the host was not told the edit.
    auto dropped = [&] (const clap_param_info_t& p, double loaded, double edit, const char* what) {
        check (same (p, value (p), loaded) && !toldHost (p, edit), what, p);
        check (told.open.empty() && !told.unpaired, "a gesture left open", p);
    };
    // Landed: the value is the edit's, and the host was told it.
    auto landed = [&] (const clap_param_info_t& p, double edit, const char* what) {
        check (same (p, value (p), edit) && toldHost (p, edit), what, p);
        check (told.open.empty() && !told.unpaired, "a gesture left open", p);
    };

    // States, with and without the desktop header, and one that fails to load.
    const auto& info = usable.front();
    block();
    const double kept = value (info);
    const MemStream saved = save();
    dbg->panel_set (plug, info.id, other (info, kept));
    check (load (saved), "state load", info);
    block();
    dropped (info, kept, other (info, kept), "a panel edit queued before a state load was not dropped");
    dbg->panel_set (plug, info.id, other (info, kept));
    block();
    landed (info, other (info, kept), "a panel edit made after a state load did not land");
    const MemStream inner = innerOf (saved);
    check (!inner.data.empty(), "no plug-in state inside the desktop state", info);
    dbg->panel_set (plug, info.id, other (info, kept));
    check (load (inner), "state load without the desktop header", info);
    block();
    dropped (info, kept, other (info, kept), "a panel edit queued before a state load without the desktop header was not dropped");
    MemStream junk;
    junk.data.assign (64, 0x5a);
    dbg->panel_set (plug, info.id, other (info, kept));
    check (!load (junk), "a state of junk loaded", info);
    block();
    landed (info, other (info, kept), "a panel edit queued before a state load that failed was dropped");

    // Presets: the panel's pick, the host's load, and a host load that fails.
    if (dbg->preset_count (plug) > 0)
    {
        // A parameter the preset sets: a sound may keep some as they are (Reverie's keeps its chord section).
        const clap_param_info_t* set = nullptr;
        double preset = 0.0;
        for (const auto& p : usable)
        {
            check (dbg->preset_load (plug, 0), "preset load", p);
            block();
            preset = value (p);
            dbg->panel_set (plug, p.id, other (p, preset));
            block();
            check (dbg->preset_load (plug, 0), "preset load", p);
            block();
            if (same (p, value (p), preset))
            {
                set = &p;
                break;
            }
        }
        if (!set)
            check (false, "no parameter the first preset sets", info);
        else
        {
            dbg->panel_set (plug, set->id, other (*set, preset));
            check (dbg->preset_load (plug, 0), "preset load", *set);
            block();
            dropped (*set, preset, other (*set, preset), "a panel edit queued before a panel preset pick was not dropped");
            dbg->panel_set (plug, set->id, other (*set, preset));
            block();
            landed (*set, other (*set, preset), "a panel edit made after a preset pick did not land");
            const char* key = dbg->preset_key (plug, 0);
            check (presetLoad != nullptr && key != nullptr, "no preset-load extension or key", *set);
            if (presetLoad && key)
            {
                dbg->panel_set (plug, set->id, other (*set, preset));
                check (presetLoad->from_location (plug, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key), "host preset load", *set);
                block();
                dropped (*set, preset, other (*set, preset), "a panel edit queued before a host preset load was not dropped");
                dbg->panel_set (plug, set->id, other (*set, preset));
                check (!presetLoad->from_location (plug, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, "no such preset"),
                       "an unknown preset loaded", *set);
                block();
                landed (*set, other (*set, preset), "a panel edit queued before a preset load that failed was dropped");
            }
        }
    }

    // A drag held across a load (each kind): its next move does not write a value worked out from before the load.
    int dragged = 0;
    if (gw > 0 && gh > 0 && dbg->ui_open (plug))
    {
        int pw = 0, ph = 0;
        dbg->ui_render (plug, int (gw), int (gh), 1, &pw, &ph);
        const clap_param_info_t* knob = nullptr;
        float kx = 0.0f, ky = 0.0f;
        for (int y = 40; y < int (gh) && !knob; y += 6)
            for (int x = 4; x < int (gw) && !knob; x += 6)
            {
                dbg->ui_mouse (plug, 1, float (x), float (y), 0, 0, 0.0f, 0);
                const clap_id id = dbg->ui_hover_param (plug);
                for (const auto& p : usable)
                    if (id != CLAP_INVALID_ID && p.id == id && (p.flags & CLAP_PARAM_IS_STEPPED) == 0)
                        knob = &p, kx = float (x), ky = float (y);
            }
        const char* key = dbg->preset_key (plug, 0);
        const char* kinds[4] = { "a state load", "a state load without the desktop header", "a panel preset pick",
                                 "a host preset load" };
        for (int kind = 0; knob && kind < 4; ++kind)
        {
            if (kind >= 2 && (dbg->preset_count (plug) == 0 || (kind == 3 && (!presetLoad || !key))))
                continue;
            dbg->panel_set (plug, knob->id, 0.5 * (knob->min_value + knob->max_value));
            block();
            const double mid = value (*knob);
            const MemStream before = save();
            dbg->ui_mouse (plug, 0, kx, ky, 0, 0, 0.0f, 1);
            dbg->ui_mouse (plug, 1, kx, ky - 30.0f, 0, 0, 0.0f, 1);
            block();
            dragged += !same (*knob, value (*knob), mid);
            bool loadedOk = false;
            if (kind == 0) loadedOk = load (before);
            else if (kind == 1) loadedOk = load (innerOf (before));
            else if (kind == 2) loadedOk = dbg->preset_load (plug, 0);
            else loadedOk = presetLoad->from_location (plug, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, key);
            check (loadedOk, kinds[kind], *knob);
            block();
            const double loaded = value (*knob);
            dbg->ui_mouse (plug, 1, kx, ky - 60.0f, 0, 0, 0.0f, 1);
            block();
            if (!same (*knob, value (*knob), loaded))
                std::fprintf (stderr, "FAIL: a drag held across %s wrote over it (%s)\n", kinds[kind], knob->name), ok = false;
            dbg->ui_mouse (plug, 2, kx, ky - 60.0f, 0, 0, 0.0f, 1);
            block();
            if (!same (*knob, value (*knob), loaded))
                std::fprintf (stderr, "FAIL: a drag let go after %s wrote over it (%s)\n", kinds[kind], knob->name), ok = false;
            check (told.open.empty() && !told.unpaired, "a drag's gesture left open or ended twice", *knob);
        }
        dbg->ui_close (plug);
    }
    check (dragged >= 2, "no panel control the test could drag", info);

    // Inactive: a flush takes the queue.
    plug->stop_processing (plug);
    plug->deactivate (plug);
    const double before = value (info);
    const MemStream saved2 = save();
    dbg->panel_set (plug, info.id, other (info, before));
    check (load (saved2), "state load", info);
    flush();
    dropped (info, before, other (info, before), "a panel edit queued before a state load was not dropped by a flush");
    dbg->panel_set (plug, info.id, other (info, before));
    flush();
    landed (info, other (info, before), "a panel edit made after a state load did not land at a flush");
    check (plug->activate (plug, 48000.0, 1, 512) && plug->start_processing (plug), "activate again", info);
    if (ok)
        std::printf ("ok    a panel edit queued before a state or preset load is dropped; one after it, or before a "
                     "failed load, lands; a drag held across a load stops\n");
    return ok;
}

// A panel edit, or a value from a mapped MIDI controller, and the host's own value for the same parameter in one block
// or flush. The panel's goes in at frame 0 and the controller's at its own frame, each after the host's events of that
// frame: a host value later in the call is the last the filter takes, so the older one is not told to the host. The
// panel's gestures still go in pairs.
bool testPanelEditWithHostValue (const clap_plugin_t* plug, const hdslave_desktop_debug_api_t* dbg, StrictHostCtx& ctx)
{
    const auto* params = static_cast<const clap_plugin_params_t*> (plug->get_extension (plug, CLAP_EXT_PARAMS));
    const auto* state = static_cast<const clap_plugin_state_t*> (plug->get_extension (plug, CLAP_EXT_STATE));
    union Event
    {
        clap_event_header_t header;
        clap_event_param_value_t param;
        clap_event_midi_t midi;
    };
    struct List
    {
        Event events[2] {};
        uint32_t count = 0;
        static uint32_t CLAP_ABI size (const clap_input_events_t* l) { return static_cast<const List*> (l->ctx)->count; }
        static const clap_event_header_t* CLAP_ABI get (const clap_input_events_t* l, uint32_t i) { return &static_cast<const List*> (l->ctx)->events[i].header; }
    };
    auto call = [&] (bool process, const List& list) {
        ToldHost told { &ctx, {} };
        const clap_input_events_t in { const_cast<List*> (&list), List::size, List::get };
        const clap_output_events_t out { &told, ToldHost::push };
        float inL[256] {}, inR[256] {}, outL[256] {}, outR[256] {};
        float* inPtrs[2] = { inL, inR };
        float* outPtrs[2] = { outL, outR };
        clap_audio_buffer_t inBuf { inPtrs, nullptr, 2, 0, 0 }, outBuf { outPtrs, nullptr, 2, 0, 0 };
        clap_process_t proc {};
        proc.frames_count = 256;
        proc.audio_inputs = &inBuf;
        proc.audio_inputs_count = 1;
        proc.audio_outputs = &outBuf;
        proc.audio_outputs_count = 1;
        proc.in_events = &in;
        proc.out_events = &out;
        ctx.lastOutTime = 0;
        if (process) plug->process (plug, &proc);
        else params->flush (plug, &in, &out);
        if (plug->on_main_thread) plug->on_main_thread (plug);
        return told;
    };
    auto hosts = [] (List& list, uint32_t time, clap_id id, double value) {
        auto& e = list.events[list.count++].param;
        e = {};
        e.header = { sizeof (e), time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0 };
        e.param_id = id;
        e.note_id = e.port_index = e.channel = e.key = -1;
        e.value = value;
    };
    int checks = 0, failed = 0;
    auto check = [&] (bool c, const char* what, const char* name) {
        ++checks;
        if (c) return;
        ++failed;
        std::fprintf (stderr, "FAIL: %s (%s)\n", what, name);
    };
    clap_param_info_t mapped {};
    for (uint32_t i = 0; i < params->count (plug); ++i)
    {
        clap_param_info_t info {};
        if (!params->get_info (plug, i, &info) || (info.flags & CLAP_PARAM_IS_STEPPED) != 0) continue;
        if (mapped.max_value == mapped.min_value) mapped = info;
        const double span = info.max_value - info.min_value, own = info.min_value + 0.25 * span, panels = info.min_value + 0.75 * span;
        auto now = [&] { double v = 0.0; params->get_value (plug, info.id, &v); return v; };
        auto same = [&] (double a, double b) { return std::fabs (a - b) <= 1.0e-6 * span; };
        for (const bool process : { true, false })
            for (const uint32_t at : { 0u, 50u })
            {
                List list;
                hosts (list, at, info.id, own);
                dbg->panel_set (plug, info.id, panels);
                const ToldHost told = call (process, list);
                double shown = own; // the host applies its own as it sends it, then what it is told
                for (const auto& [id, v] : told.values) if (id == info.id) shown = v;
                check (same (now(), at == 0 ? panels : own), "the later of the panel's edit and the host's value stands", info.name);
                check (same (shown, now()), "the panel's edit left the host showing another value", info.name);
                check (told.open.empty() && !told.unpaired, "a gesture left open", info.name);
                dbg->panel_set (plug, info.id, panels); // on its own, told as ever
                const ToldHost next = call (process, List {});
                check (!next.values.empty() && next.values.back().first == info.id && same (next.values.back().second, panels) && same (now(), panels),
                       "a panel edit on its own was not told", info.name);
            }
    }
    // CC 20 on the first of them: the state's last 128 words are the controllers' parameters.
    MemStream saved;
    const clap_ostream_t os { &saved, MemStream::write };
    check (state->save (plug, &os) && saved.data.size() > 512, "state save", mapped.name);
    if (saved.data.size() > 512)
    {
        const uint32_t id = mapped.id;
        std::memcpy (saved.data.data() + saved.data.size() - 512 + 20 * 4, &id, 4);
        const clap_istream_t is { &saved, MemStream::read };
        check (state->load (plug, &is), "state load", mapped.name);
        const double own = mapped.min_value + 0.25 * (mapped.max_value - mapped.min_value);
        for (const uint32_t at : { 10u, 30u, 50u }) // the host's value; the controller (at full) at 30
        {
            List list;
            auto cc = [&] {
                auto& e = list.events[list.count++].midi;
                e = {};
                e.header = { sizeof (e), 30, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0 };
                e.data[0] = 0xb0, e.data[1] = 20, e.data[2] = 127;
            };
            if (at > 30) cc();
            hosts (list, at, id, own);
            if (at <= 30) cc();
            const ToldHost told = call (true, list);
            double shown = own, now = 0.0;
            for (const auto& [told_, v] : told.values) if (told_ == id) shown = v;
            params->get_value (plug, id, &now);
            check (std::fabs (now - (at > 30 ? own : mapped.max_value)) < 1.0e-6, "the later of the controller and the host's value stands", mapped.name);
            check (std::fabs (shown - now) < 1.0e-6, "the controller left the host showing another value", mapped.name);
        }
    }
    std::printf ("%s  edits against the host's values: %d checks, %d failed\n", failed ? "FAIL" : "PASS", checks, failed);
    return failed == 0;
}

bool testOnePlugin (const std::string& clapPath, const std::string& snapDir)
{
    std::string baseName;
    const std::string binPath = resolveBinaryPath (clapPath, baseName);

#ifdef _WIN32
    HMODULE lib = LoadLibraryA (binPath.c_str());
    if (!lib)
    {
        std::fprintf (stderr, "FAIL: LoadLibrary(%s) failed\n", binPath.c_str());
        return false;
    }
    const auto* entry = reinterpret_cast<const clap_plugin_entry_t*> (GetProcAddress (lib, "clap_entry"));
#else
    void* lib = dlopen (binPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib)
    {
        std::fprintf (stderr, "FAIL: dlopen(%s): %s\n", binPath.c_str(), dlerror());
        return false;
    }
    const auto* entry = reinterpret_cast<const clap_plugin_entry_t*> (dlsym (lib, "clap_entry"));
#endif

    if (!entry || !entry->init (clapPath.c_str()))
    {
        std::fprintf (stderr, "FAIL: entry missing or init failed for %s\n", binPath.c_str());
        return false;
    }

    const auto* factory = static_cast<const clap_plugin_factory_t*> (entry->get_factory (CLAP_PLUGIN_FACTORY_ID));
    if (!factory || factory->get_plugin_count (factory) == 0)
    {
        std::fprintf (stderr, "FAIL: no plugins in factory for %s\n", clapPath.c_str());
        return false;
    }

    const auto* desc = factory->get_plugin_descriptor (factory, 0);
    if (!staterescan::stateLoadRescanCheck (factory, desc->id))
    {
        std::fprintf (stderr, "FAIL: %s: the state-load checks above failed\n", desc->id);
        return false;
    }
    StrictHostCtx ctx {};
    clap_host_t host { CLAP_VERSION, &ctx, "hdslave-strict-host", "hdslave", "", "1.0.0",
                       hostGetExtension, hostRequestRestart, hostRequestProcess, hostRequestCallback };
    ctx.expectedHost = &host;

    const clap_plugin_t* plug = factory->create_plugin (factory, &host, desc->id);
    if (!plug || !plug->init (plug))
    {
        std::fprintf (stderr, "FAIL: create/init failed for %s\n", desc->id);
        return false;
    }

    // 1. Verify CLAP_EXT_GUI
    const auto* gui = static_cast<const clap_plugin_gui_t*> (plug->get_extension (plug, CLAP_EXT_GUI));
    const char* api = nullptr;
    bool floating = true;
    uint32_t gw = 0, gh = 0;
    if (!gui || !gui->get_preferred_api (plug, &api, &floating) || floating || !api || !gui->get_size (plug, &gw, &gh) || gw < 1000 || gh < 640)
    {
        std::fprintf (stderr, "FAIL: invalid GUI config for %s (%ux%u)\n", desc->id, gw, gh);
        return false;
    }

    // 2. Verify CLAP_EXT_PARAMS
    const auto* params = static_cast<const clap_plugin_params_t*> (plug->get_extension (plug, CLAP_EXT_PARAMS));
    if (!params) return false;
    const uint32_t pCount = params->count (plug);
    std::set<std::string> modules;
    for (uint32_t i = 0; i < pCount; ++i)
    {
        clap_param_info_t info {};
        if (params->get_info (plug, i, &info))
            modules.insert (info.module);
    }

    // 3. Verify CLAP_EXT_STATE round-trip
    const auto* state = static_cast<const clap_plugin_state_t*> (plug->get_extension (plug, CLAP_EXT_STATE));
    MemStream ms;
    clap_ostream_t os { &ms, MemStream::write };
    if (!state || !state->save (plug, &os) || ms.data.size() < 12 || std::memcmp (ms.data.data(), "HDSD", 4) != 0)
    {
        std::fprintf (stderr, "FAIL: state save envelope invalid for %s\n", desc->id);
        return false;
    }
    clap_istream_t is { &ms, MemStream::read };
    if (!state->load (plug, &is))
    {
        std::fprintf (stderr, "FAIL: state load failed for %s\n", desc->id);
        return false;
    }

    // 4. Audio processing
    if (!plug->activate (plug, 48000.0, 32, 512) || !plug->start_processing (plug))
        return false;

    float inL[256] {}, inR[256] {}, outL[256] {}, outR[256] {};
    float* inPtrs[2] = { inL, inR };
    float* outPtrs[2] = { outL, outR };
    clap_audio_buffer_t inBuf { inPtrs, nullptr, 2, 0, 0 };
    clap_audio_buffer_t outBuf { outPtrs, nullptr, 2, 0, 0 };
    clap_input_events_t inEv { nullptr, emptyInSize, emptyInGet };
    clap_output_events_t outEv { &ctx, strictOutPush };

    for (int blk = 0; blk < 4; ++blk)
    {
        ctx.lastOutTime = 0;
        clap_process_t proc {};
        proc.steady_time = blk * 256;
        proc.frames_count = 256;
        proc.audio_inputs = &inBuf;
        proc.audio_inputs_count = 1;
        proc.audio_outputs = &outBuf;
        proc.audio_outputs_count = 1;
        proc.in_events = &inEv;
        proc.out_events = &outEv;
        plug->process (plug, &proc);
        for (int i = 0; i < 256; ++i)
        {
            if (!std::isfinite (outL[i]) || !std::isfinite (outR[i]))
                return false;
        }
    }

    // 5. Strict Preset Load stress test (exercises proxy host trampolines + deferred on_main_thread!) + UI render
    const auto* dbg = static_cast<const hdslave_desktop_debug_api_t*> (plug->get_extension (plug, "com.hdslave.desktop.debug/1"));
    int pPresets = 0;
    double renderMs = 0.0;
    if (dbg)
    {
        if (!dbg->ui_open (plug)) return false;
        pPresets = dbg->preset_count (plug);
        clap_event_note_t testNote {};
        testNote.header = { sizeof (testNote), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_ON, 0 };
        testNote.note_id = -1;
        testNote.port_index = 0;
        testNote.channel = 0;
        testNote.key = 48;
        testNote.velocity = 0.85;
        auto oneNoteSize = [] (const clap_input_events_t*) -> uint32_t { return 1; };
        auto oneNoteGet = [] (const clap_input_events_t* l, uint32_t) -> const clap_event_header_t* {
            return static_cast<const clap_event_header_t*> (l->ctx);
        };
        clap_input_events_t noteIn { &testNote.header, oneNoteSize, oneNoteGet };

        for (int pi = 0; pi < pPresets; ++pi)
        {
            if (!dbg->preset_load (plug, pi))
            {
                std::fprintf (stderr, "FAIL: preset_load(%d) failed for %s\n", pi, desc->id);
                return false;
            }
            if (plug->on_main_thread) plug->on_main_thread (plug);

            // Render 6 blocks with a note-on + subtle audio input to catch any NaN/Inf in every single preset!
            for (int blk = 0; blk < 6; ++blk)
            {
                for (int i = 0; i < 256; ++i) inL[i] = inR[i] = 0.1f * std::sin (float (i) * 0.05f);
                ctx.lastOutTime = 0;
                clap_process_t proc {};
                proc.steady_time = (pi * 6 + blk) * 256;
                proc.frames_count = 256;
                proc.audio_inputs = &inBuf;
                proc.audio_inputs_count = 1;
                proc.audio_outputs = &outBuf;
                proc.audio_outputs_count = 1;
                proc.in_events = (blk == 0) ? &noteIn : &inEv;
                proc.out_events = &outEv;
                plug->process (plug, &proc);
                for (int i = 0; i < 256; ++i)
                {
                    if (!std::isfinite (outL[i]) || !std::isfinite (outR[i]))
                    {
                        std::fprintf (stderr, "FAIL: non-finite audio on preset %d in %s\n", pi, desc->id);
                        return false;
                    }
                }
            }
        }
        if (pPresets > 0)
        {
            dbg->preset_load (plug, 0);
            if (plug->on_main_thread) plug->on_main_thread (plug);
        }

        // Exercise live screen click/drag + process block to prove SafeOutputEvents brackets every tellHost push
        dbg->ui_mouse (plug, 0, 200, 200, 0, 0, 0, 1);
        dbg->ui_mouse (plug, 1, 260, 200, 0, 0, 0, 1);
        dbg->ui_mouse (plug, 2, 260, 200, 0, 0, 0, 1);
        dbg->ui_mouse (plug, 0, 200, 200, 0, 0, 0, 1);
        dbg->ui_mouse (plug, 2, 200, 200, 0, 0, 0, 1);
        ctx.lastOutTime = 0;
        clap_process_t proc {};
        proc.steady_time = 1024;
        proc.frames_count = 256;
        proc.audio_inputs = &inBuf;
        proc.audio_inputs_count = 1;
        proc.audio_outputs = &outBuf;
        proc.audio_outputs_count = 1;
        proc.in_events = &inEv;
        proc.out_events = &outEv;
        plug->process (plug, &proc);
        if (plug->on_main_thread) plug->on_main_thread (plug);

        int pw = 0, ph = 0;
        const uint32_t* px = dbg->ui_render (plug, int (gw), int (gh), 1, &pw, &ph);
        if (!px || pw != int (gw) || ph != int (gh))
        {
            std::fprintf (stderr, "FAIL: ui_render failed for %s\n", desc->id);
            return false;
        }
        renderMs = dbg->ms_per_full_render (plug, int (gw), int (gh), 1);

        if (!snapDir.empty())
            writePpm (snapDir + "/" + baseName + ".ppm", px, pw, ph);

        dbg->ui_close (plug);
        if (!testQueuedPanelEdits (plug, dbg, ctx, gw, gh) || !testPanelEditWithHostValue (plug, dbg, ctx))
            return false;
    }

    std::printf ("PASS  %-22s  gui=%s (%ux%u)  params=%3u  mods=%2zu  presets=%2d  render=%.1fms  rescans=%d\n",
                 desc->name, api, gw, gh, pCount, modules.size(), pPresets, renderMs, ctx.paramRescans);

    plug->stop_processing (plug);
    plug->deactivate (plug);
    plug->destroy (plug);
    entry->deinit();

#ifdef _WIN32
    FreeLibrary (lib);
#else
    dlclose (lib);
#endif
    return true;
}
} // namespace

int main (int argc, char** argv)
{
    std::string snapDir;
    std::vector<std::string> plugins;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp (argv[i], "--snap") == 0 && i + 1 < argc)
            snapDir = argv[++i];
        else
            plugins.push_back (argv[i]);
    }
    if (plugins.empty())
    {
        std::fprintf (stderr, "Usage: %s [--snap <dir>] <plugin1.clap> ...\n", argv[0]);
        return 1;
    }
    int failures = 0;
    for (const auto& p : plugins)
    {
        if (!testOnePlugin (p, snapDir))
            ++failures;
    }
    if (failures > 0)
    {
        std::fprintf (stderr, "%d plugin(s) failed.\n", failures);
        return 1;
    }
    std::printf ("All %zu plugins passed strict host, preset & UI tests!\n", plugins.size());
    return 0;
}
