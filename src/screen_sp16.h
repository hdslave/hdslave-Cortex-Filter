// SP-16 touchscreen editor. Draw directly from the filter and sequencer state at the host canvas size.
#pragma once

#include "screen.h"
#include <sixteen/screen.h>
#include <sixteen/screen-v1.h>
#include "ui/sp16_font.h"
#include <limits>

namespace cortex::sp16
{
using Ink = hdui::Ink;
constexpr Ink bg = 0xff060a13, face = 0xff080c16, tile = 0xff141e33, selected = 0xff25304b;
constexpr Ink border = 0xff354363, grid = 0xff243050, white = 0xffeff5ff, muted = 0xffa8b7d3;
constexpr Ink cyan = 0xff42ddff, violet = 0xffbfa4ff, magenta = 0xffd040ff;

struct Point
{
    float x, y;
};

// Rounding without the C library. In the ARMv7 build floor, ceil and lround are calls into libm, and a paint made
// thousands of them (in the toolchain's sysroot, whose libm does its arithmetic in software, each is hundreds of
// instructions). These give the same integer for every finite value within the range of an int that a float holds
// with its fraction (a screen coordinate is far inside it).
inline int floorInt(float v)
{
    const int i = (int)v;
    return i - (v < (float)i);
}
inline int ceilInt(float v)
{
    const int i = (int)v;
    return i + (v > (float)i);
}
inline int roundInt(float v) // halves away from zero, as lround
{
    const int i = (int)v;
    const float f = v - (float)i;
    return i + (f >= .5f) - (f <= -.5f);
}

// The height of the capitals at each baked text size. text() puts their top edge at y.
constexpr int capHeight[] = {9, 11, 16};
// The y that centres a line of capitals in a box.
constexpr int centred(int y, int height, int size)
{
    return y + (height - capHeight[size]) / 2;
}

struct Surface
{
    uint32_t *pixels;
    uint16_t width;
    uint16_t height;
    uint16_t stride;
};

struct Canvas
{
    Surface s;

    // hdui::mix with red and blue through one multiply. No channel's sum carries into its neighbour, so the result
    // is the same to the bit.
    static Ink blend(Ink a, Ink b, int weight)
    {
        const uint32_t keep = 256u - (uint32_t)weight, add = (uint32_t)weight;
        const uint32_t rb = (((a & 0x00ff00ffu) * keep + (b & 0x00ff00ffu) * add) >> 8) & 0x00ff00ffu;
        const uint32_t g = (((a & 0x0000ff00u) * keep + (b & 0x0000ff00u) * add) >> 8) & 0x0000ff00u;
        return 0xff000000u | rb | g;
    }

    void box(int x, int y, int w, int h, Ink colour) const
    {
        for (int j = y; j < y + h; ++j)
            std::fill_n(s.pixels + j * s.stride + x, w, colour);
    }
    void pixel(int x, int y, Ink color, int alpha) const
    {
        if ((unsigned)x >= (unsigned)s.width || (unsigned)y >= (unsigned)s.height || alpha <= 0)
            return;
        auto &dst = s.pixels[y * s.stride + x];
        dst = blend(dst, color, std::min(alpha, 256));
    }

    // Two covered pixels per column (or row) keep oblique traces smooth on the LCD.
    void line(Point a, Point b, Ink color) const
    {
        const bool steep = std::abs(b.y - a.y) > std::abs(b.x - a.x);
        if (steep)
        {
            std::swap(a.x, a.y);
            std::swap(b.x, b.y);
        }
        if (a.x > b.x)
            std::swap(a, b);
        const float slope = b.x - a.x > .001f ? (b.y - a.y) / (b.x - a.x) : 0.f;
        for (int x = roundInt(a.x), last = roundInt(b.x); x <= last; ++x)
        {
            const float y = a.y + (x - a.x) * slope;
            const int iy = floorInt(y), fraction = (int)((y - iy) * 256.f);
            if (steep)
            {
                pixel(iy, x, color, 256 - fraction);
                pixel(iy + 1, x, color, fraction);
            }
            else
            {
                pixel(x, iy, color, 256 - fraction);
                pixel(x, iy + 1, color, fraction);
            }
        }
    }

    void disc(Point at, int radius, Ink color) const
    {
        const int cx = roundInt(at.x), cy = roundInt(at.y);
        for (int y = -radius; y <= radius; ++y)
            for (int x = -radius; x <= radius; ++x)
                pixel(cx + x, cy + y, color,
                      (int)(256.f * std::clamp(radius + .5f - std::sqrt((float)(x * x + y * y)), 0.f, 1.f)));
    }

    // Fill a projected cube face with a scanline tint. Its four corners stay inside the scope.
    void faceGradient(const std::array<Point, 4> &points, Ink upper, Ink lower) const
    {
        float top = points[0].y, bottom = top;
        for (const auto p : points)
        {
            top = std::min(top, p.y);
            bottom = std::max(bottom, p.y);
        }
        for (int y = ceilInt(top); y < bottom; ++y)
        {
            float left = (float)s.width, right = 0.f;
            for (int i = 0; i < 4; ++i)
            {
                const auto a = points[i], b = points[(i + 1) % 4];
                if ((a.y <= y && b.y > y) || (b.y <= y && a.y > y))
                {
                    const float x = a.x + (b.x - a.x) * (y - a.y) / (b.y - a.y);
                    left = std::min(left, x);
                    right = std::max(right, x);
                }
            }
            const int x = ceilInt(left), w = ceilInt(right) - x;
            if (w > 0)
                box(x, y, w, 1, hdui::mix(upper, lower, (int)(256 * (y - top) / (bottom - top))));
        }
    }

    static int width(const char *str, int size)
    {
        int w = 0;
        for (; *str; ++str)
        {
            const auto ch = (unsigned char)*str;
            w += font::glyphs[size][(ch >= 32 && ch < 127 ? ch : '?') - 32].advance;
        }
        return w;
    }

    void text(int x, int y, int right, const char *str, Ink colour, int size) const
    {
        for (; *str; ++str)
        {
            const auto ch = (unsigned char)*str;
            const auto &g = font::glyphs[size][(ch >= 32 && ch < 127 ? ch : '?') - 32];
            if (x + g.advance > right)
                return;
            // Clip the glyph once; solid coverage is the ink itself.
            const int gx = x + g.x, gy = y + g.y;
            const int i0 = std::max(0, -gx), i1 = std::min((int)g.w, right - gx);
            for (int j = std::max(0, -gy), j1 = std::min((int)g.h, (int)s.height - gy); j < j1; ++j)
            {
                auto *row = s.pixels + (gy + j) * s.stride + gx;
                for (int i = i0, k = j * g.w + i0; i < i1; ++i, ++k)
                {
                    const auto byte = font::masks[g.offset + k / 2];
                    const int a = (k & 1) ? byte & 15 : byte >> 4;
                    if (a == 15)
                        row[i] = colour | 0xff000000u;
                    else if (a)
                        row[i] = blend(row[i], colour, a * 17);
                }
            }
            x += g.advance;
        }
    }

};

struct Editor final : Screen::ResponseSink
{
    static constexpr int navX = 218, tabW = 70, navH = 54;
    static constexpr sixteen_screen_rect_t logoRect{(navX - wordmark::width) / 2, (navH - wordmark::height) / 2,
                                                    wordmark::width, wordmark::height};
    static constexpr int scopeW = 500, cubeW = 216, controlsX = 506, colW = 137;
    static constexpr int top = 58, bottom = SIXTEEN_SCREEN_DEFAULT_HEIGHT;
    static constexpr int listTop = 101, listRowH = 43, visibleRows = 4;
    // A panel's heading and the small text beside it stand on one baseline.
    static constexpr int headingY = top + 10, smallY = headingY + capHeight[1] - capHeight[0];
    // The response plot has a sample for every LCD pixel across it: each column is the filter's own gain at that
    // column's frequency, 20 Hz at the left edge and 20 kHz at the right.
    static constexpr int plotX = cubeW + 15, plotFloor = 244, plotHeight = 78, depthX = 56, depthY = 59;
    static constexpr int plotWidth = scopeW - plotX - depthX - 10, plotCols = plotWidth + 1;
    static constexpr int maxRow = 81; // a response may rise 4 % of the plot's height above dbHigh
    // The page's own figures the plot is drawn to, for the tests.
    static constexpr float dbLow = Screen::dbLow, dbHigh = Screen::dbHigh;
    static constexpr int slices = Screen::slices, pageCols = Screen::cols;
    enum class Target
    {
        none,
        control,
        cube,
        plot,
        list
    };
    Target target = Target::none;
    int card = -1, downX = 0, downY = 0, listOrigin = 0, startRow = 0;
    uint32_t dragId = hdui::noParam;
    float initial = 0.f, initialMorph = 0.f, initialFreq = 0.f;
    bool moved = false, dirty = true;
    int lastGroup = -1, lastFrame = -1;
    std::array<uint32_t, 6> lastIds{};
    std::array<float, 6> lastValues{};
    wordmark::Plate logo{};

    // The responses as rows above each slice's base line, worked out once when the page makes a slice
    // (Screen::ResponseSink), so a paint only places them.
    const Screen *source = nullptr;
    float columnRate = 0.f;
    std::array<double, plotCols> columnT{};  // tan(pi f / rate) of each column
    std::array<double, maxRow> rowPower{};   // the power ratio at which a response reaches row 1, 2, ...
    float gainLevel[2] = {0.f, 0.f};         // the last level in dB of the left and the right channel,
    double gain[2] = {1., 1.};               // and each as a power ratio
    uint8_t timeRows[Screen::slices][plotCols]{}, rightRows[plotCols]{};
    uint8_t morphRows[Screen::morphSlices][plotCols]{};
    int ownHead = -1, ownCount = 0;          // the newest waterfall slice held here, and how many in a row
    uint32_t morphHave = 0;                  // MORPH view's slices held here, a bit each

    Editor()
    {
        // Row k is reached where the rounded height is k: at k - 1/2 rows above dbLow.
        for (int k = 1; k <= maxRow; ++k)
            rowPower[k - 1] =
                std::pow(10., (Screen::dbLow + (k - .5) * (Screen::dbHigh - Screen::dbLow) / plotHeight) / 10.);
    }

    // How many rows above its base line a power ratio is drawn: the thresholds it has reached.
    int rowOf(double power) const
    {
        int low = 0, high = maxRow;
        while (low < high)
        {
            const int mid = (low + high) / 2;
            if (power >= rowPower[mid])
                low = mid + 1;
            else
                high = mid;
        }
        return low;
    }

    void rowsOf(const Design &d, float level, int channel, uint8_t *rows)
    {
        if (source != nullptr && source->rate != columnRate)
        {
            columnRate = source->rate;
            for (int i = 0; i < plotCols; ++i)
                columnT[i] = tanOf(20.f * std::pow(1000.f, (float)i / plotWidth), columnRate);
        }
        if (level != gainLevel[channel])
        {
            gainLevel[channel] = level;
            gain[channel] = std::pow(10., (double)level / 10.);
        }
        for (int i = 0; i < plotCols; ++i)
            rows[i] = (uint8_t)rowOf(responsePowerAt(d, columnT[i]) * gain[channel]);
    }

    void timeSlice(int index, const Design &d, float level) override
    {
        ownCount = index == (ownHead + 1) % Screen::slices ? std::min(ownCount + 1, (int)Screen::slices) : 1;
        ownHead = index;
        rowsOf(d, level, 0, timeRows[index]);
    }
    void rightChannel(const Design &d, float level) override
    {
        rowsOf(d, level, 1, rightRows);
    }
    void morphSlice(int index, const Design &d, float level) override
    {
        rowsOf(d, level, 0, morphRows[index]);
        morphHave |= 1u << index;
    }

    void drawLogo(const Canvas &c, int frame)
    {
        logo = wordmark::fixed;
        wordmark::drawMotion(logo.data(), wordmark::width, frame);
        for (int y = 0; y < wordmark::height; ++y)
            std::copy_n(logo.data() + y * wordmark::width, wordmark::width,
                        c.s.pixels + (logoRect.y + y) * c.s.stride + logoRect.x);
    }

    void navigation(const Canvas &c, Screen &screen) const
    {
        c.box(0, 0, 780, navH, wordmark::background);
        c.box(0, navH - 1, 780, 1, border);
        for (int i = 0; i < 8; ++i)
        {
            const int x = navX + i * tabW;
            const bool active = i == screen.groupIndex();
            c.box(x, 6, tabW - 3, 42, active ? cyan : face);
            const char *name = screen.groupName(i);
            c.text(x + (tabW - 3 - Canvas::width(name, 1)) / 2, centred(6, 42, 1), x + tabW - 4, name,
                   active ? bg : muted, 1);
        }
    }

    void cube(const Canvas &c, const Screen &screen) const
    {
        const Camera camera(screen.yaw(), screen.pitch(), 4.9f, 195.f, 107.f, 168.f);
        auto project = [&](float x, float y, float z)
        {
            Point p;
            float depth;
            camera.at(x, y, z, p.x, p.y, depth);
            return p;
        };
        c.faceGradient({project(0, 0, 1), project(1, 0, 1), project(1, 1, 1), project(0, 1, 1)}, 0xff303954,
                       0xff182337);
        c.faceGradient({project(0, 0, 0), project(0, 0, 1), project(0, 1, 1), project(0, 1, 0)}, 0xff283a51,
                       0xff131c30);
        c.faceGradient({project(0, 0, 0), project(1, 0, 0), project(1, 0, 1), project(0, 0, 1)}, 0xff17233a,
                       0xff30314f);
        // Subdivisions on the floor and the two far planes establish scale through the cube.
        for (int i = 0; i <= 6; ++i)
        {
            const float t = i / 6.f;
            c.line(project(t, 0, 0), project(t, 0, 1), grid);
            c.line(project(0, 0, t), project(1, 0, t), grid);
            c.line(project(t, 0, 1), project(t, 1, 1), grid);
            c.line(project(0, t, 1), project(1, t, 1), grid);
            c.line(project(0, t, 0), project(0, t, 1), grid);
            c.line(project(0, 0, t), project(0, 1, t), grid);
        }
        for (int i = 0; i < 2; ++i)
            for (int j = 0; j < 2; ++j)
            {
                c.line(project(0, i, j), project(1, i, j), j ? border : Screen::edgeNear);
                c.line(project(i, 0, j), project(i, 1, j), j ? border : Screen::edgeNear);
                c.line(project(i, j, 0), project(i, j, 1), 0xff796c98);
            }
        const auto pos = screen.pointL;
        const auto p = project(pos.x, pos.y, pos.z);
        c.line(project(pos.x, 0, pos.z), p, 0xff3b788d);
        for (int i = screen.trailCount - 1; i > 0; --i)
        {
            const auto &a = screen.trail[(screen.trailHead - i + Screen::trailLength) % Screen::trailLength];
            const auto &b = screen.trail[(screen.trailHead - i + 1 + Screen::trailLength) % Screen::trailLength];
            c.line(project(a.x, a.y, a.z), project(b.x, b.y, b.z), hdui::mix(grid, cyan, 210 - i * 6));
        }
        if (screen.splitNow)
            c.disc(project(screen.pointR.x, screen.pointR.y, screen.pointR.z), 4, magenta);
        c.disc(p, 9, 0xff15435b);
        c.disc(p, 5, cyan);
        c.disc(p, 2, white);
        c.text(12, headingY, cubeW, "Morph space", white, 1);
        char sequence[32];
        screen.sequenceStatus(sequence, sizeof sequence, 14);
        c.text(std::max(105, cubeW - 9 - Canvas::width(sequence, 0)), smallY, cubeW - 5, sequence, muted, 0);
        const char *axes[] = {"M", "F", screen.drives ? "D" : "T"};
        for (int i = 0; i < 3; ++i)
        {
            const int x = 12 + i * 66, mid = x + 32, y = top + 39;
            const int delta = roundInt(17 * std::clamp(screen.controlNow[i], -1.f, 1.f));
            c.text(x, y - 4, x + 14, axes[i], muted, 0);
            c.box(mid - 18, y, 37, 2, border);
            c.box(std::min(mid, mid + delta), y, std::max(1, std::abs(delta)), 2, violet);
            c.box(mid, y - 2, 1, 6, muted);
        }
        auto axis = [&](Point pt, int dx, int dy, const char *name)
        { c.text((int)pt.x + dx, (int)pt.y + dy, cubeW, name, violet, 0); };
        axis(project(1, 0, 0), 6, -4, "X");
        axis(project(0, 1, 0), -13, -6, "Y");
        axis(project(1, 0, 1), 7, 0, "Z");
        char filter[64];
        std::snprintf(filter, sizeof filter, "F%02d   %s", screen.slotNow, screen.store.name(screen.slotNow));
        c.text(12, 259, cubeW - 5, filter, muted, 1);
    }

    void response(const Canvas &c, const Screen &screen) const
    {
        constexpr int x = plotX, floor = plotFloor, width = plotWidth;
        const bool landscape = screen.morphView() && screen.groupIndex() == Screen::cubeGroup;
        c.text(x, headingY, scopeW, "Filter response", white, 1);
        const char *mode = landscape ? "MORPH" : "TIME";
        const int chip = Canvas::width(mode, 0) + 14;
        c.box(scopeW - chip - 7, smallY - 6, chip, 21, selected);
        c.text(scopeW - chip, smallY, scopeW - 7, mode, violet, 0);
        const char *meterNames[] = {"IN", "DIST", "OUT"};
        for (int i = 0, left = x; i < 3; ++i)
        {
            // Each pair of bars follows its own name at one distance.
            const int w = 46, bar = left + Canvas::width(meterNames[i], 0) + 6;
            c.text(left, top + 31, bar, meterNames[i], muted, 0);
            for (int ch = 0; ch < 2; ++ch)
            {
                const float peak = screen.meter[2 * i + ch];
                const float scale = i == 1 ? peak / 3.f : (peak > 0.f ? (20.f * std::log10(peak) + 48.f) / 54.f : 0.f);
                const int active = roundInt(w * std::clamp(scale, 0.f, 1.f));
                const int y = top + 32 + ch * 5;
                c.box(bar, y, w, 3, border);
                const auto color =
                    i == 1 ? (peak > 1.f ? Screen::red : Screen::yellow)
                           : (peak > 1.f ? Screen::red : (scale > 42.f / 54.f ? Screen::yellow : Screen::green));
                c.box(bar, y, active, 3, color);
            }
            left = bar + w + 12;
        }
        for (float u : {.233f, .566f, .900f, 1.f})
            c.line({x + width * u, floor}, {x + width * u + depthX, floor - depthY}, grid);
        c.box(x + depthX, floor - depthY, width, 1, grid);

        // Front-to-back occlusion, depth colours and right-channel overlay follow Cortex's waterfall.
        // Before history fills, extend the oldest response back to the horizon at its held setting.
        std::array<int, scopeW> horizon;
        horizon.fill(floor + 1);
        auto slice = [&](const uint8_t *rows, float depth, Ink ink, Ink fill)
        {
            const int ox = x + roundInt(depth * depthX), base = floor - roundInt(depth * depthY);
            int prev = base - rows[0];
            for (int i = 0; i <= width; ++i)
            {
                const int col = ox + i, y = base - rows[i], limit = horizon[col];
                const int begin = std::min(y, prev), end = std::min(limit, std::max(y, prev) + 1);
                uint32_t *px = c.s.pixels + col;
                for (int row = y + 1, stop = std::min(limit, base + 1); row < stop; ++row)
                    px[row * c.s.stride] = fill;
                for (int row = begin; row < end; ++row)
                    px[row * c.s.stride] = ink;
                horizon[col] = std::min(limit, begin);
                prev = y;
            }
        };
        if (landscape)
        {
            bool drewCurrent = ownCount == 0;
            for (int i = 0; i < Screen::morphSlices; ++i)
            {
                const float t = (float)i / (Screen::morphSlices - 1);
                if (!drewCurrent && screen.pointL.x <= t)
                {
                    slice(timeRows[ownHead], screen.pointL.x, white, hdui::mix(bg, cyan, 70));
                    drewCurrent = true;
                }
                const auto ink = screen.sliceInk(.25f + .75f * t, hdui::mix(cyan, muted, 128));
                slice(morphRows[i], t, ink, hdui::mix(bg, ink, 22));
            }
        }
        else if (ownCount)
        {
            for (int age = 0; age < Screen::slices; ++age)
            {
                const float t = (float)age / (Screen::slices - 1);
                const int index = (ownHead - std::min(age, ownCount - 1) + Screen::slices) % Screen::slices;
                const auto ink = screen.sliceInk(t, cyan);
                slice(timeRows[index], t, ink, hdui::mix(bg, ink, age == 0 ? 40 : 22));
            }
            if (screen.splitNow)
                for (int i = 0; i <= width; i += 2)
                    c.pixel(x + i, floor - rightRows[i], magenta, 256);
        }
        for (int i = 0; i < 3; ++i)
        {
            constexpr const char *labels[] = {"100 Hz", "1k", "10k"};
            constexpr float decades[] = {.233f, .566f, .900f};
            const int tx = x + (int)(width * decades[i]);
            c.box(tx, floor + 1, 1, 5, border);
            c.text(tx - Canvas::width(labels[i], 0) / 2, 254, scopeW, labels[i], muted, 0);
        }
    }

    static int rowCount(const Screen &s)
    {
        if (s.groupIndex() != Screen::seqGroup)
            return s.group().count;
        const int q = s.sequenceNow();
        return q ? s.store.length(q) + 2 : 0;
    }
    static int cursor(const Screen &s)
    {
        return s.groupIndex() == Screen::seqGroup ? s.seqCursor : s.cursor[s.current];
    }
    static int firstRow(const Screen &s)
    {
        return std::clamp(cursor(s) - 1, 0, std::max(0, rowCount(s) - visibleRows));
    }
    static void selectRow(Screen &s, int row)
    {
        row = std::clamp(row, 0, std::max(0, rowCount(s) - 1));
        if (s.groupIndex() == Screen::seqGroup)
        {
            s.seqCursor = row;
            s.editingStep = false;
            s.seqRestoreArmed = false;
        }
        else
        {
            s.cursor[s.current] = row;
            s.editing = false;
            s.restoreArmed = false;
        }
    }

    // What a list page shows, gathered before it is drawn: a list that reads the same is not drawn again.
    struct Row
    {
        char label[16], value[64];
        bool here, editing, playing;
    };
    struct ListView
    {
        char heading[64], page[16];
        int count, shown;
        bool seq;
        Row row[visibleRows];
    };

    ListView shown{};       // what the list panel shows now,
    bool showsList = false; // if it shows a list at all

    static void gather(Screen &s, ListView &view)
    {
        std::memset(&view, 0, sizeof view); // the padding too: views are compared byte for byte
        view.seq = s.groupIndex() == Screen::seqGroup;
        const int q = s.sequenceNow(), count = rowCount(s), first = firstRow(s);
        view.count = count;
        std::snprintf(view.heading, sizeof view.heading, "%s",
                      view.seq ? (q ? sequenceChoices[q] : "Sequence") : s.groupName(s.current));
        if (!count)
            return;
        std::snprintf(view.page, sizeof view.page, "%d/%d", cursor(s) + 1, count);
        for (int i = 0; i < visibleRows && i + first < count; ++i)
        {
            auto &r = view.row[view.shown++];
            const int row = first + i;
            r.here = row == cursor(s);
            r.editing = r.here && (view.seq ? s.seqEditing() : s.isEditing());
            if (view.seq)
            {
                const int len = count - 2;
                if (row < len)
                {
                    s.choiceText(r.here && s.editingStep ? s.choices[s.choice] : s.store.step(q, row), r.value,
                                 sizeof r.value);
                    std::snprintf(r.label, sizeof r.label, "%02d", row + 1);
                }
                else
                    std::snprintf(r.value, sizeof r.value, "%s",
                                  row == len ? (len == maxSteps ? "Sequence full" : "+ Add step")
                                             : (s.seqRestoreArmed ? "Confirm restore" : "Restore"));
                r.playing = s.feed.sequence.load(std::memory_order_relaxed) == q &&
                            s.feed.step.load(std::memory_order_relaxed) == row;
            }
            else
            {
                const auto &f = s.group().fields[row];
                hdui::Value v;
                s.read(f.id, v);
                std::snprintf(r.label, sizeof r.label, "%s", f.label);
                std::snprintf(r.value, sizeof r.value, "%s", v.text);
            }
        }
    }

    void list(const Canvas &c, const ListView &view) const
    {
        c.text(12, headingY, cubeW - 44, view.heading, white, 1);
        if (!view.count)
        {
            c.text(12, 151, cubeW, "Sequence off", white, 2);
            c.text(12, 187, cubeW, "Encoder 1 selects sequence", muted, 1);
            return;
        }
        c.text(cubeW - 10 - Canvas::width(view.page, 0), smallY, cubeW, view.page, violet, 0);
        for (int i = 0; i < view.shown; ++i)
        {
            const auto &r = view.row[i];
            const int y = listTop + i * listRowH, h = listRowH - 3;
            c.box(5, y, cubeW - 10, h, r.here ? selected : face);
            if (r.here)
                c.box(5, y, 3, h, cyan);
            if (r.editing)
            {
                c.box(5, y, cubeW - 10, 2, violet);
                c.box(5, y + h - 2, cubeW - 10, 2, violet);
                c.box(cubeW - 7, y, 2, h, violet);
            }
            if (view.seq)
            {
                const int ty = centred(y, h, 1);
                c.text(14, ty, 42, r.label, r.playing ? cyan : muted, 1);
                c.text(42, ty, cubeW - 8, r.value, r.here ? white : muted, 1);
            }
            else
            {
                // A value too long to stand beside its label goes under it; either way the row is centred.
                const int left = 13, right = cubeW - 11;
                const int valueX = right - Canvas::width(r.value, 0);
                const bool stacked = valueX < left + Canvas::width(r.label, 0) + 6;
                const int ty = centred(y, h, 0), gap = 6;
                const int upper = y + (h - 2 * capHeight[0] - gap) / 2;
                c.text(left, stacked ? upper : ty, right, r.label, r.here ? white : muted, 0);
                c.text(std::max(left, valueX), stacked ? upper + capHeight[0] + gap : ty, right, r.value,
                       r.here ? cyan : muted, 0);
            }
        }
    }

    static int controlHeight(const uint32_t *ids)
    {
        int rows = 3;
        while (rows > 1 && paramIndex(ids[2 * rows - 1]) < 0 && paramIndex(ids[2 * rows - 2]) < 0)
            --rows;
        return (bottom - top + 1) / rows;
    }

    void cards(const Canvas &c, const std::array<uint32_t, 6> &ids, const std::array<float, 6> &v) const
    {
        const int h = controlHeight(ids.data());
        c.box(controlsX, top, SIXTEEN_SCREEN_DEFAULT_WIDTH - controlsX, bottom - top, bg);
        for (int i = 0; i < 6; ++i)
        {
            const int n = paramIndex(ids[i]);
            if (n < 0)
                continue;
            const int x = controlsX + i % 2 * colW, y = top + i / 2 * h, w = colW - 4;
            const bool held = target == Target::control && card == i;
            c.box(x, y, w, h - 4, held ? selected : tile);
            c.box(x + 1, y, w - 2, 1, held ? violet : 0xff263550);
            const auto &param = paramTable[n];
            const Ink accent = i < 3 ? cyan : violet;
            char value[64]{};
            formatParam(param, v[i], value, sizeof value);
            // The longest name fits at this size when it may run to two pixels from the card's edge.
            const int labelSize = Canvas::width(param.name, 1) <= w - 11 ? 1 : 0;
            c.text(x + 9, y + 8, x + w - 2, param.name, muted, labelSize);
            const int size = Canvas::width(value, 2) <= w - 16 ? 2 : 1;
            c.text(x + 9, y + h / 2 - 8, x + w - 4, value, white, size);
            const int length = w - 22;
            const float t = std::clamp((v[i] - param.min) / (param.max - param.min), 0.f, 1.f);
            const int thumb = x + 10 + roundInt(t * length), center = x + 10 + length / 2;
            const bool bipolar = param.min < 0 && param.max == -param.min;
            const int start = bipolar ? center : x + 10;
            c.box(x + 10, y + h - 15, length + 1, 2, border);
            c.box(std::min(start, thumb), y + h - 15, std::abs(thumb - start), 2, accent);
            c.box(thumb - 1, y + h - 18, 3, 7, accent);
            if (bipolar)
                c.box(center, y + h - 16, 1, 5, muted);
        }
    }

    void resetDrag()
    {
        target = Target::none;
        dragId = hdui::noParam;
        card = -1;
        moved = false;
        dirty = true;
    }

    int activeDragParams(uint32_t out[2]) const
    {
        if (target == Target::control && dragId != hdui::noParam
            && !(dragId >= ParamId::trigInc && dragId <= ParamId::trigReset))
        {
            out[0] = dragId;
            return 1;
        }
        if (target == Target::cube)
        {
            out[0] = ParamId::morph;
            out[1] = ParamId::freq;
            return 2;
        }
        return 0;
    }

    uint32_t paintV2(uint32_t *pixels, uint16_t width, uint16_t height, uint16_t stride, uint32_t nowMs,
                     Screen &s, const std::atomic<float> *values, bool asked, bool force,
                     sixteen_screen_rect_t *dirtyOut, uint32_t maxDirty, bool *stillMoving = nullptr)
    {
        if (pixels == nullptr || width < SIXTEEN_SCREEN_DEFAULT_WIDTH || height < SIXTEEN_SCREEN_DEFAULT_HEIGHT
            || stride < width)
            return 0;
        if (dirtyOut == nullptr || maxDirty == 0)
        {
            if (force)
            {
                dirty = true;
                lastGroup = -1;
            }
            return 0;
        }
        hdui::Host host;
        host.nowMs = nowMs;
        const int group = s.groupIndex();
        std::array<uint32_t, 6> ids;
        std::array<float, 6> v{};
        s.sixKnobs(ids.data());
        for (int i = 0; i < 6; ++i)
            if (const int n = paramIndex(ids[i]); n >= 0)
                v[i] = values[n].load(std::memory_order_relaxed);
        const bool layout = force || group != lastGroup;
        const bool controls = layout || dirty || ids != lastIds || v != lastValues;
        const bool news = s.newBlocks();
        if (layout || controls || asked || news)
            s.wake(host.nowMs);
        const bool graph = controls || asked || (s.due(host.nowMs) && (news || s.animating(host)));
        const int frame = s.titleFrame(host);
        if (stillMoving != nullptr)
            *stillMoving = s.moving(host);
        if (!layout && !graph && frame == lastFrame)
            return 0;
        Canvas c{Surface{pixels, width, height, stride}};
        if (layout)
        {
            c.box(0, 0, SIXTEEN_SCREEN_DEFAULT_WIDTH, SIXTEEN_SCREEN_DEFAULT_HEIGHT, bg);
            navigation(c, s);
        }
        const bool drewLogo = layout || frame != lastFrame;
        if (drewLogo)
            drawLogo(c, frame);
        bool drewLeft = false;
        if (graph)
        {
            // The page hands each new response to this editor while it is being brought up to date.
            source = &s;
            s.responseSink = this;
            s.update(host.nowMs);
            if (s.sequenceNow() != s.seqShown)
            {
                s.seqShown = s.sequenceNow();
                s.seqCursor = 0;
                s.editingStep = s.seqRestoreArmed = false;
            }
            s.seqCursor = std::clamp(s.seqCursor, 0, std::max(0, s.store.length(s.seqShown) + 1));
            if (s.morphView() && group == Screen::cubeGroup)
            {
                if (morphHave != (1u << Screen::morphSlices) - 1u)
                    s.morphCube = std::numeric_limits<int>::min(); // not all held here yet: work every one out
                s.updateMorphSlices();
            }
            s.responseSink = nullptr;

            // The cube moves with every frame of sound. A list is drawn again only when it reads differently.
            const bool listPage = group != Screen::cubeGroup;
            ListView view;
            if (listPage)
                gather(s, view);
            drewLeft = !listPage || controls || asked || !showsList || std::memcmp(&view, &shown, sizeof view) != 0;
            if (listPage)
                std::memcpy(&shown, &view, sizeof view);
            showsList = listPage;
            if (drewLeft)
            {
                c.box(0, top, cubeW + 1, bottom - top, face);
                c.box(cubeW, top + 7, 1, bottom - top - 14, border);
                if (listPage)
                    list(c, view);
                else
                    cube(c, s);
            }
            c.box(cubeW + 1, top, scopeW - cubeW - 1, bottom - top, face);
            response(c, s);
            s.drew(host);
        }
        const bool drewCards = controls || asked;
        if (drewCards)
            cards(c, ids, v);
        lastGroup = group;
        lastIds = ids;
        lastValues = v;
        lastFrame = frame;
        dirty = false;

        sixteen_screen_rect_t rects[3]{};
        uint32_t count = 0;
        if (layout)
            rects[count++] = {0, 0, SIXTEEN_SCREEN_DEFAULT_WIDTH, SIXTEEN_SCREEN_DEFAULT_HEIGHT};
        else
        {
            if (drewLogo)
                rects[count++] = logoRect;
            if (graph)
            {
                const int16_t x = drewLeft ? 0 : cubeW + 1;
                rects[count++] = {x, (int16_t)top, (uint16_t)(scopeW - x), (uint16_t)(bottom - top)};
            }
            if (drewCards)
                rects[count++] = {(int16_t)controlsX, (int16_t)top,
                                  (uint16_t)(SIXTEEN_SCREEN_DEFAULT_WIDTH - controlsX),
                                  (uint16_t)(SIXTEEN_SCREEN_DEFAULT_HEIGHT - top)};
        }
        if (dirtyOut != nullptr && maxDirty > 0 && count > 0)
        {
            if (count <= maxDirty)
            {
                for (uint32_t i = 0; i < count; ++i)
                    dirtyOut[i] = rects[i];
                return count;
            }
            int16_t x0 = rects[0].x, y0 = rects[0].y;
            int32_t x1 = (int32_t)rects[0].x + rects[0].width;
            int32_t y1 = (int32_t)rects[0].y + rects[0].height;
            for (uint32_t i = 1; i < count; ++i)
            {
                x0 = std::min(x0, rects[i].x);
                y0 = std::min(y0, rects[i].y);
                x1 = std::max(x1, (int32_t)rects[i].x + rects[i].width);
                y1 = std::max(y1, (int32_t)rects[i].y + rects[i].height);
            }
            dirtyOut[0] = {x0, y0, (uint16_t)(x1 - x0), (uint16_t)(y1 - y0)};
            return 1;
        }
        return count;
    }

    bool paint(const sixteen_screen_surface_v1_t &out, Screen &s, const std::atomic<float> *values, bool asked, bool force)
    {
        sixteen_screen_rect_t rect{};
        return paintV2(out.pixels, out.width, out.height, out.stride, out.now_ms, s, values, asked, force, &rect, 1) > 0;
    }

    static bool onTab(int x, int y) { return y < navH && x >= navX; }

    // The panel is resistive: a finger that taps drifts by up to 25 px or so. Where only a tap does something (the
    // plot, a trigger's card) or a drag moves by whole rows (a list), that much is still a tap. The cube and the
    // value cards follow the finger almost at once.
    bool drifted(int x, int y) const
    {
        const int dx = std::abs(x - downX), dy = std::abs(y - downY);
        const bool taps = target == Target::plot || target == Target::list
                          || (target == Target::control && dragId >= ParamId::trigInc && dragId <= ParamId::trigReset);
        return taps ? std::max(dx, dy) > 25 : dx + dy > 4;
    }

    bool touch(int phase, int x, int y, Screen &s, const std::atomic<float> *values, hdui::Edits &edits)
    {
        const int group = s.groupIndex();
        if (phase == SIXTEEN_TOUCH_DOWN)
        {
            target = Target::none;
            moved = false;
            downX = x;
            downY = y;
            if (onTab(x, y))
            {
                s.selectGroup(std::min(7, (x - navX) / tabW));
                dirty = true;
                return true;
            }
            if (y < top)
                return false;
            if (x >= controlsX)
            {
                uint32_t ids[6];
                s.sixKnobs(ids);
                card = (y - top) / controlHeight(ids) * 2 + (x - controlsX) / colW;
                if (card < 0 || card >= 6 || paramIndex(ids[card]) < 0)
                    return false;
                dragId = ids[card];
                initial = values[paramIndex(dragId)].load(std::memory_order_relaxed);
                target = Target::control;
            }
            else if (x >= scopeW)
                return false;
            else if (x >= cubeW)
                target = Target::plot;
            else if (group == Screen::cubeGroup)
            {
                initialMorph = s.value(ParamId::morph);
                initialFreq = s.value(ParamId::freq);
                target = Target::cube;
            }
            else if (y >= listTop && rowCount(s) > 0)
            {
                listOrigin = firstRow(s);
                startRow = cursor(s);
                target = Target::list;
            }
            else
                return false;
            dirty = true;
            return true;
        }
        if (target == Target::none)
            return false;
        moved |= drifted(x, y);
        if (phase == SIXTEEN_TOUCH_MOVE && moved)
        {
            if (target == Target::cube)
            {
                const float morph = std::clamp(initialMorph + (x - downX) / (cubeW - 24.f), 0.f, 1.f);
                const float freq = std::clamp(initialFreq + (downY - y) / (285 - top - 50.f), 0.f, 1.f);
                if (morph != s.value(ParamId::morph))
                    edits.set(ParamId::morph, morph);
                if (freq != s.value(ParamId::freq))
                    edits.set(ParamId::freq, freq);
            }
            else if (target == Target::control)
            {
                const auto &p = paramTable[paramIndex(dragId)];
                edits.set(dragId, clampParam(p, initial + (downY - y) / 130.f * (p.max - p.min)));
            }
            else if (target == Target::list)
                selectRow(s, startRow + (downY - y) / listRowH);
        }
        if (phase == SIXTEEN_TOUCH_UP)
        {
            if (!moved)
            {
                if (target == Target::cube || (target == Target::plot && group == Screen::cubeGroup))
                    s.input(hdui::Key::push, 1, false, edits);
                else if (target == Target::control && dragId >= ParamId::trigInc && dragId <= ParamId::trigReset)
                    edits.press(dragId);
                else if (target == Target::list)
                {
                    const int row = listOrigin + (downY - listTop) / listRowH;
                    if (row < rowCount(s))
                    {
                        if (row == cursor(s))
                            s.input(hdui::Key::push, 1, false, edits);
                        else
                            selectRow(s, row);
                    }
                }
            }
            dirty = true;
            target = Target::none;
        }
        return true;
    }
};
} // namespace cortex::sp16
