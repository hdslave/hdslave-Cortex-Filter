// Draws what the documentation shows, from the built plug-in itself: every page and bank of the SP-16 editor and of the
// MPC's page with the test loop playing, and the frames of the SP-16 animations (a finger circling in the cube). Run by
// tools/docs-pictures.sh, which makes the guides and the README's animations from them.
// It borrows the test host's plug-in instance, events and PNG writer by including tests/host.cpp with its main renamed.
//   pages PLUGIN.clap OUT_FOLDER
#define main hostMain
#include "../../tests/host.cpp"
#undef main

namespace
{
std::string out;
const Stereo music = loop (48000.0, 8.0);

// The next `ms` of the loop through an instance.
struct Player
{
    Instance& a;
    size_t at = 0;
    void play (int ms)
    {
        const size_t n = (size_t) 48 * (size_t) ms;
        Stereo piece;
        piece.l.assign (music.l.begin() + (long) at, music.l.begin() + (long) (at + n));
        piece.r.assign (music.r.begin() + (long) at, music.r.begin() + (long) (at + n));
        at = (at + n) % music.l.size();
        a.run (piece, 128, {});
    }
};

using Values = std::vector<std::pair<std::string, double>>;

// A preset, then values on top of it.
void setUp (Instance& a, const char* preset, const Values& values)
{
    a.loadPreset (preset);
    if (! values.empty())
        a.setup (values, 0.01);
}

struct Sp16
{
    static constexpr int W = SIXTEEN_SCREEN_DEFAULT_WIDTH, H = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
    Instance a;
    Player player { a };
    const sixteen_plugin_screen_t* screen = nullptr;
    std::vector<uint32_t> pixels = std::vector<uint32_t> ((size_t) W * H, 0u);
    sixteen_screen_surface_t surface {};

    Sp16()
    {
        screen = static_cast<const sixteen_plugin_screen_t*> (a.plugin->get_extension (a.plugin, SIXTEEN_EXT_SCREEN));
        screen->on_open (a.plugin, W, H);
        surface.struct_size = sizeof (surface), surface.version = SIXTEEN_SCREEN_VERSION, surface.pixels = pixels.data();
        surface.width = W, surface.height = H, surface.stride = W, surface.now_ms = 10000;
        paint (true);
    }
    ~Sp16() { screen->on_close (a.plugin); }
    void paint (bool whole = false)
    {
        sixteen_screen_rect_t rects[SIXTEEN_SCREEN_MAX_DIRTY] = {};
        screen->render (a.plugin, &surface, whole, rects, SIXTEEN_SCREEN_MAX_DIRTY);
    }
    void frames (int count, int ms = 40)
    {
        for (int i = 0; i < count; ++i)
            player.play (ms), surface.now_ms += (uint32_t) ms, paint();
    }
    void touch (int phase, int x, int y) { screen->touch (a.plugin, phase, x, y); }
    void tab (int i) { touch (SIXTEEN_TOUCH_DOWN, 248 + i * 70, 24), touch (SIXTEEN_TOUCH_UP, 248 + i * 70, 24); }
    void row (int n)
    {
        for (int k = 0; k < 40; ++k)
            screen->selector_turn (a.plugin, -1);
        for (int k = 0; k < n; ++k)
            screen->selector_turn (a.plugin, 1);
    }
    void write (const std::string& name) { writePng ((out + "/" + name + ".png").c_str(), pixels.data(), W, H, W, 1); }
};

void sp16Pages()
{
    struct Page { const char* name; int tab, row; const char* preset; Values values; };
    const Page pages[] = {
        { "cube", 0, 0, "init", {} },
        { "filter", 1, 0, "init", { { "Filter", 41 } } },
        { "filter-2", 1, 6, "init", { { "Filter", 41 } } },
        { "filter-3", 1, 12, "init", { { "Filter", 41 } } },
        { "seq", 2, 0, "acid-sequence", {} },
        { "trig", 3, 0, "acid-sequence", {} },
        { "trig-2", 3, 6, "acid-sequence", {} },
        { "knobs", 4, 0, "init", {} },
        { "lfo", 5, 0, "talking-loop", {} },
        { "lfo-2", 5, 6, "talking-loop", {} },
        { "env", 6, 0, "envelope-wah", {} },
        { "out", 7, 0, "wide-space", {} },
    };
    for (const Page& p : pages)
    {
        Sp16 s;
        setUp (s.a, p.preset, p.values);
        s.tab (p.tab);
        if (p.tab != 0)
            s.row (p.row);
        s.frames (60); // the plot's history fills with this filter
        s.write (std::string ("sp16-") + p.name);
    }
}

// A finger circling in the cube: `count` frames of 50 ms that end where they began, the song a whole number of bars.
// The cube also sways while sound runs, over 9 and 14 seconds (Screen::yaw and pitch): the pictures are taken around
// 24.6 seconds in, where both turn back within a quarter of a second, so the last frame meets the first there too.
void sp16Circle (const char* name, int count, int filter)
{
    Sp16 s;
    setUp (s.a, "init", { { "Filter", filter }, { "Glide", 0.0 }, { "Transform", 0.35 }, { "Morph", 0.5 }, { "Freq", 0.55 } });
    const int before = 24600 / 50 - count / 2;
    const auto at = [&] (int i) {
        const double turn = 6.283185307179586 * (double) i / (double) count;
        return std::make_pair (100 + (int) std::lround (72.0 * std::cos (turn)), 185 + (int) std::lround (48.0 * std::sin (turn)));
    };
    s.touch (SIXTEEN_TOUCH_DOWN, 100, 185);
    for (int i = -before; i < count; ++i) // round before the first picture too, so it follows the last
    {
        const auto [x, y] = at (i);
        s.touch (SIXTEEN_TOUCH_MOVE, x, y);
        s.frames (1, 50);
        if (i >= 0)
        {
            char n[64];
            std::snprintf (n, sizeof n, "%s-%03d", name, i);
            s.write (n);
        }
    }
    s.touch (SIXTEEN_TOUCH_UP, at (0).first, at (0).second);
}

void mpcPages()
{
    // The group (Minus and Plus), and the row the wheel stands on: K1 to K3 turn that row and the two under it.
    struct Page { const char* name; int group, row; const char* preset; Values values; };
    const Values dirty = { { "Filter", 41 } };
    const Page pages[] = {
        { "cube", 0, 0, "init", {} },
        { "filter-1", 1, 0, "init", dirty }, { "filter-2", 1, 3, "init", dirty }, { "filter-3", 1, 6, "init", dirty },
        { "filter-4", 1, 9, "init", dirty }, { "filter-5", 1, 12, "init", dirty },
        { "seq", 2, 0, "acid-sequence", {} },
        { "trig-1", 3, 0, "acid-sequence", {} }, { "trig-2", 3, 3, "acid-sequence", {} },
        { "knobs-1", 4, 0, "init", {} }, { "knobs-2", 4, 2, "init", {} },
        { "lfo-1", 5, 0, "talking-loop", {} }, { "lfo-2", 5, 3, "talking-loop", {} }, { "lfo-3", 5, 4, "talking-loop", {} },
        { "env-1", 6, 0, "envelope-wah", {} }, { "env-2", 6, 3, "envelope-wah", {} }, { "env-3", 6, 4, "envelope-wah", {} },
        { "out-1", 7, 0, "wide-space", {} }, { "out-2", 7, 1, "wide-space", {} },
    };
    for (const Page& p : pages)
    {
        Instance a;
        Player player { a };
        setUp (a, p.preset, p.values);
        const auto* screen = static_cast<const melodee_screen_t*> (a.plugin->get_extension (a.plugin, MELODEE_SCREEN_CLAP));
        std::vector<uint32_t> pixels (MELODEE_SCREEN_WIDTH * MELODEE_SCREEN_PAGE_HEIGHT, 0);
        melodee_screen_frame_t canvas {};
        canvas.pixels = pixels.data();
        canvas.width = MELODEE_SCREEN_WIDTH, canvas.height = MELODEE_SCREEN_PAGE_HEIGHT, canvas.stride = MELODEE_SCREEN_WIDTH;
        canvas.colour = 0x009b96ff;
        for (int k = 0; k < 3; ++k)
            canvas.pots[k] = -1, canvas.pots_live[k] = 1;
        uint64_t now = 960;
        auto paint = [&] (bool whole) { canvas.redraw_all = whole, canvas.time_ms = now; screen->draw (a.plugin, &canvas); };
        auto in = [&] (uint32_t kind, int value) { melodee_screen_input_t e { kind, value, 0 }; screen->input (a.plugin, &e); };
        paint (true);
        for (int k = 0; k < p.group; ++k)
            in (MELODEE_SCREEN_STEP, 1);
        for (int k = 0; k < p.row; ++k)
            in (MELODEE_SCREEN_WHEEL, 1);
        for (int i = 0; i < 60; ++i)
            player.play (40), now += 40, paint (false);
        paint (true);
        writePng ((out + "/mpc-" + p.name + ".png").c_str(), pixels.data(), MELODEE_SCREEN_WIDTH, MELODEE_SCREEN_PAGE_HEIGHT, MELODEE_SCREEN_WIDTH, 1);
    }
}
} // namespace

int main (int argc, char** argv)
{
    setTestFpMode();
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
    out = argv[2];
    sp16Pages();
    sp16Circle ("sp16-long", 80, 10);
    sp16Circle ("sp16-short", 40, 10);
    mpcPages();
    std::printf ("pages: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
