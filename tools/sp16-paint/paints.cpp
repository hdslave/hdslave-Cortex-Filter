// Draws the SP-16 editor through org.sixteen.screen/2 in the states a player meets, with sound running and a paint
// every 40 ms, writes a picture of each, and brackets every measured paint with audit_mark() so insncount.c can count
// its instructions. `shots` adds a picture of every list row. `verify` counts nothing: it plays and touches a second
// instance alike and paints that one whole on every frame, to check each partial paint against its rectangles and
// against the whole picture.
// It borrows the test host's plug-in instance, events and PNG writer by including tests/host.cpp with its main renamed.
// CORTEX_FP_MODE=ftz in the environment runs it all in the thread mode DriftOS gives its audio thread, in which the
// plug-in takes its NEON paths (the meters' peaks among them).
#define main hostMain
#include "../../tests/host.cpp"
#undef main
#include <functional>
#include <memory>

extern "C" __attribute__ ((noinline)) void audit_mark() { __asm__ volatile (""); }
static void label (const char* a, const char* b)
{
    std::printf ("MARK %s %s\n", a, b);
    std::fflush (stdout);
    audit_mark();
}

int main (int argc, char** argv)
{
    setTestFpMode(); // CORTEX_FP_MODE=ftz: the sound in the mode DriftOS's audio thread runs in (tests/fpmode.h)
    if (argc < 3)
        return 2;
    void* library = dlopen (argv[1], RTLD_NOW | RTLD_LOCAL);
    if (library == nullptr)
    {
        std::printf ("FAIL dlopen: %s\n", dlerror());
        return 1;
    }
    entry = static_cast<const clap_plugin_entry*> (dlsym (library, "clap_entry"));
    if (entry == nullptr || ! entry->init (argv[1]))
        return 1;
    factory = static_cast<const clap_plugin_factory*> (entry->get_factory (CLAP_PLUGIN_FACTORY_ID));
    const std::string folder = argv[2];
    const bool shots = argc > 3 && std::string (argv[3]) == "shots";
    const bool verify = argc > 3 && std::string (argv[3]) == "verify";
    Dl_info info {};
    dladdr ((void*) entry, &info);
    std::printf ("BASE clap %p\n", info.dli_fbase);
    {
        // Where the C libraries are loaded, for attributing counted instructions: BASE is the first mapping of each,
        // SPAN the whole range its mappings cover.
        FILE* maps = std::fopen ("/proc/self/maps", "r");
        char line[512];
        unsigned long first[2] = { 0, 0 }, last[2] = { 0, 0 };
        while (maps != nullptr && std::fgets (line, sizeof line, maps))
        {
            const char* path = std::strchr (line, '/');
            if (path == nullptr)
                continue;
            const char* file = std::strrchr (path, '/') + 1;
            const bool m = std::strncmp (file, "libm", 4) == 0 && (file[4] == '-' || file[4] == '.');
            const bool c = std::strncmp (file, "libc", 4) == 0 && (file[4] == '-' || file[4] == '.');
            if (! m && ! c)
                continue;
            char* dash = nullptr;
            const unsigned long from = std::strtoul (line, &dash, 16), to = std::strtoul (dash + 1, nullptr, 16);
            const int k = m ? 0 : 1;
            if (first[k] == 0)
            {
                first[k] = from;
                std::printf ("BASE %s 0x%lx %s", m ? "libm" : "libc", from, path);
            }
            last[k] = to;
        }
        if (maps != nullptr)
            std::fclose (maps);
        std::printf ("SPAN libm 0x%lx 0x%lx\nSPAN libc 0x%lx 0x%lx\n", first[0], last[0], first[1], last[1]);
    }

    const uint16_t W = SIXTEEN_SCREEN_DEFAULT_WIDTH, H = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
    const int markX = 100, markY = 280; // in the left panel, under a list's rows
    const uint32_t mark = 0xffff00ffu;
    // The instance that is measured and painted in parts and, for `verify`, its twin that is painted whole.
    struct Side
    {
        Instance instance;
        const sixteen_plugin_screen_t* screen = nullptr;
        std::vector<uint32_t> pixels;
        sixteen_screen_surface_t surf {};
    };
    std::vector<std::unique_ptr<Side>> sides;
    for (int i = 0; i < (verify ? 2 : 1); ++i)
    {
        sides.push_back (std::make_unique<Side>());
        Side& s = *sides.back();
        s.screen = static_cast<const sixteen_plugin_screen_t*> (s.instance.plugin->get_extension (s.instance.plugin, SIXTEEN_EXT_SCREEN));
        if (s.screen == nullptr)
            return 1;
        s.screen->on_open (s.instance.plugin, W, H);
        s.pixels.assign ((size_t) W * H, 0u);
        s.surf.struct_size = sizeof (s.surf), s.surf.version = SIXTEEN_SCREEN_VERSION, s.surf.pixels = s.pixels.data();
        s.surf.width = W, s.surf.height = H, s.surf.stride = W, s.surf.now_ms = 10000;
    }
    Side& a = *sides[0];
    std::vector<uint32_t>& pixels = a.pixels;
    sixteen_screen_rect_t rects[SIXTEEN_SCREEN_MAX_DIRTY] = {};
    int outside = 0, unequal = 0, verified = 0;

    const Stereo sound = loop (48000.0, 30.0, 3);
    size_t at = 0;
    std::vector<Change> pending; // parameter values the host sends with the next stretch of sound
    auto audio = [&] (int ms) {
        const size_t n = (size_t) 48 * ms;
        if (at + n > sound.l.size())
            at = 0;
        const Stereo part { std::vector<float> (sound.l.begin() + at, sound.l.begin() + at + n),
                            std::vector<float> (sound.r.begin() + at, sound.r.begin() + at + n) };
        at += n;
        for (auto& s : sides)
            s->instance.run (part, 128, pending);
        pending.clear();
    };
    auto hash = [&] {
        uint32_t h = 2166136261u;
        for (const uint32_t px : pixels)
            h = (h ^ px) * 16777619u;
        return h;
    };
    auto png = [&] (const std::string& name) {
        writePng ((folder + "/" + name + ".png").c_str(), pixels.data(), W, H, W, 1);
        std::printf ("PNG %s %08x\n", name.c_str(), hash());
    };
    auto draw = [&] (const char* name, bool measured, bool full = false) {
        if (measured && ! verify)
            label ("begin", name);
        uint32_t& scribbled = pixels[(size_t) markY * W + markX];
        const uint32_t under = scribbled;
        if (verify && ! full)
            scribbled = mark; // a repaint of a resting panel that goes unreported would wipe it
        const std::vector<uint32_t> before = verify ? pixels : std::vector<uint32_t>();
        const uint32_t n = a.screen->render (a.instance.plugin, &a.surf, full, rects, SIXTEEN_SCREEN_MAX_DIRTY);
        if (verify)
        {
            // Nothing changes outside the rectangles reported, and the parts add up to the twin's whole paint (the
            // wordmark's cell aside: a whole paint keeps it awake).
            ++verified;
            bool out = false;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x)
                    if (pixels[(size_t) y * W + x] != before[(size_t) y * W + x])
                    {
                        bool covered = false;
                        for (uint32_t i = 0; i < n; ++i)
                            covered |= x >= rects[i].x && x < rects[i].x + rects[i].width && y >= rects[i].y && y < rects[i].y + rects[i].height;
                        out |= ! covered;
                    }
            outside += out;
            if (scribbled == mark)
                scribbled = under;
            Side& b = *sides[1];
            sixteen_screen_rect_t whole[SIXTEEN_SCREEN_MAX_DIRTY] = {};
            b.screen->render (b.instance.plugin, &b.surf, true, whole, SIXTEEN_SCREEN_MAX_DIRTY);
            bool same = true;
            for (int y = 0; y < H; ++y)
                for (int x = y < 54 ? 218 : 0; x < W; ++x)
                    same &= pixels[(size_t) y * W + x] == b.pixels[(size_t) y * W + x];
            if (! same)
                std::printf ("UNEQUAL %s at %u ms\n", name, (unsigned) a.surf.now_ms), png (std::string ("unequal-") + name);
            unequal += ! same;
            if (out)
                std::printf ("OUTSIDE %s at %u ms\n", name, (unsigned) a.surf.now_ms);
        }
        else if (measured)
        {
            label ("end", name);
            long area = 0;
            for (uint32_t i = 0; i < n; ++i)
                area += (long) rects[i].width * rects[i].height;
            std::printf ("FRAME %s rects=%u area=%ld hash=%08x\n", name, n, area, hash());
        }
        return n;
    };
    auto tick = [&] {
        for (auto& s : sides)
            s->surf.now_ms += 40;
    };
    auto scenario = [&] (const char* name, int warm, int frames, bool withSound, const std::function<void (int)>& each = {}) {
        for (int i = 0; i < warm + frames; ++i)
        {
            if (withSound)
                audio (40);
            if (each && i >= warm)
                each (i - warm);
            tick();
            draw (name, verify || i >= warm);
        }
        png (std::string ("audit-") + name);
    };
    auto touch = [&] (int phase, int x, int y) {
        for (auto& s : sides)
            s->screen->touch (s->instance.plugin, phase, x, y);
    };
    auto turn = [&] (int delta) {
        for (auto& s : sides)
            s->screen->selector_turn (s->instance.plugin, delta);
    };
    auto push = [&] {
        for (auto& s : sides)
            s->screen->selector_push (s->instance.plugin);
    };
    auto preset = [&] (const char* key) {
        for (auto& s : sides)
            s->instance.loadPreset (key);
    };
    auto tab = [&] (int i) {
        touch (SIXTEEN_TOUCH_DOWN, 218 + i * 70 + 30, 24);
        touch (SIXTEEN_TOUCH_UP, 218 + i * 70 + 30, 24);
    };
    auto tapPlot = [&] {
        touch (SIXTEEN_TOUCH_DOWN, 350, 150);
        touch (SIXTEEN_TOUCH_UP, 350, 150);
    };

    // Calibrate: what a pair of marks costs by itself.
    label ("begin", "empty");
    label ("end", "empty");

    draw ("full", true, true);
    if (verify)
    {
        Side& b = *sides[1];
        sixteen_screen_rect_t whole[SIXTEEN_SCREEN_MAX_DIRTY] = {};
        b.screen->render (b.instance.plugin, &b.surf, true, whole, SIXTEEN_SCREEN_MAX_DIRTY);
    }
    png ("audit-full");
    // The twin is painted on every frame and the measured instance only when it has something to paint, so a rest
    // before a sounding scene would set their sway clocks apart: `verify` rests last.
    if (! verify)
        scenario ("idle-awake", 0, 6, false);
    scenario ("cube-live", 30, 8, true);
    tapPlot();
    scenario ("cube-morph-live", 30, 8, true);
    tapPlot();
    tab (1);
    scenario ("filter-live", 6, 8, true);
    tab (2);
    scenario ("seq-off-live", 6, 8, true);
    preset ("acid-sequence");
    scenario ("seq-on-live", 30, 8, true);
    tab (0);
    scenario ("cube-seq-live", 30, 8, true);
    preset ("wide-space");
    scenario ("cube-wide-live", 30, 8, true);
    touch (SIXTEEN_TOUCH_DOWN, 520, 70);
    scenario ("drag-card-live", 0, 8, true, [&] (int i) { touch (SIXTEEN_TOUCH_MOVE, 520, 70 - 6 - 3 * i); });
    touch (SIXTEEN_TOUCH_UP, 520, 40);
    touch (SIXTEEN_TOUCH_DOWN, 60, 200);
    scenario ("drag-cube-live", 0, 8, true, [&] (int i) { touch (SIXTEEN_TOUCH_MOVE, 60 + 6 + 4 * i, 200 - 6 - 3 * i); });
    touch (SIXTEEN_TOUCH_UP, 100, 170);
    // A value the host moves while its row is on the list but not among the six cards: LFO > Morph, with the cursor on
    // LFO's last row. Only the list's own reading of its rows can show it.
    tab (5);
    for (int k = 0; k < 6; ++k)
        turn (1);
    const clap_id automated = a.instance.id ("LFO > Morph");
    scenario ("list-automated", 2, 8, true, [&] (int i) { pending.push_back ({ 0, automated, 0.1 * (i + 1) - 0.5 }); });
    for (int k = 0; k < 40; ++k)
        turn (-1);
    scenario ("turn-list", 2, 6, false, [&] (int) { turn (1); });
    scenario ("tabs", 0, 8, false, [&] (int i) { tab (i); });
    if (verify)
        scenario ("idle-awake", 0, 6, false);

    if (shots)
    {
        // Every row of every list page, a row being edited, and the sequence's own rows.
        preset ("init");
        const int counts[8] = { 0, 17, 0, 9, 5, 7, 6, 4 };
        const char* names[8] = { "cube", "filter", "seq", "trig", "knobs", "lfo", "env", "out" };
        for (int t = 1; t < 8; ++t)
        {
            if (counts[t] == 0)
                continue;
            tab (t);
            for (int k = 0; k < 40; ++k)
                turn (-1);
            for (int row = 0; row < counts[t]; ++row)
            {
                tick();
                draw ("shot", false);
                char n[64];
                std::snprintf (n, sizeof n, "shot-%s-%02d", names[t], row);
                png (n);
                turn (1);
            }
        }
        tab (1);
        for (int k = 0; k < 40; ++k)
            turn (-1);
        push();
        tick(), draw ("shot", false), png ("shot-filter-editing");
        turn (3);
        tick(), draw ("shot", false), png ("shot-filter-edited");
        push();
        preset ("acid-sequence");
        tab (2);
        for (int row = 0; row < 12; ++row)
        {
            audio (40);
            tick(), draw ("shot", false);
            char n[64];
            std::snprintf (n, sizeof n, "shot-seq-%02d", row);
            png (n);
            turn (1);
        }
        push();
        tick(), draw ("shot", false), png ("shot-seq-pushed");
        for (const char* key : { "talking-loop", "bell-ringer", "vowel-walk", "hit-steps", "wander", "chord-glow" })
        {
            preset (key);
            tab (0);
            for (int i = 0; i < 40; ++i)
                audio (40), tick(), draw ("shot", false);
            png (std::string ("shot-cube-") + key);
            tab (2);
            for (int i = 0; i < 3; ++i)
                audio (40), tick(), draw ("shot", false);
            png (std::string ("shot-seq-") + key);
        }
        // The factory's filters from F33 (the cubes after the first sixteen as they are, then the ways of using
        // them), each on the Cube page with the loop playing through it. After every picture above, so those keep
        // their place in the list of hashes.
        preset ("init");
        tab (0);
        const clap_id filterId = a.instance.id ("Filter"), morphId = a.instance.id ("Morph");
        for (int f = 33; f <= 44; ++f)
        {
            pending.push_back ({ 0, filterId, (double) f });
            pending.push_back ({ 0, morphId, 0.3 });
            for (int i = 0; i < 40; ++i)
                audio (40), tick(), draw ("shot", false);
            char n[64];
            std::snprintf (n, sizeof n, "shot-cube-f%02d", f);
            png (n);
        }
    }
    for (auto& s : sides)
        s->screen->on_close (s->instance.plugin);
    if (verify)
        std::printf ("verify: %d paints, %d changed pixels outside their rectangles, %d differ from the whole paint\n", verified, outside, unequal);
    std::printf ("paints: %d checks, %d failed\n", checks, failures);
    return failures == 0 && outside == 0 && unequal == 0 ? 0 : 1;
}
