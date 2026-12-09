# Reads what probe.c wrote for run.sh: the probe's own check, the table of scenes (one object, or a second compared
# with the first), and one scene's profile.
import bisect, collections, os, subprocess, sys

SKIP = 172  # the first quarter second of callbacks: the settings arriving, not the sound running


def rows(path):
    out = []
    for line in open(path):
        if line.startswith("BROKEN"):
            sys.exit(path + ": " + line.strip())
        if line.startswith("C "):
            out.append([int(v) for v in line.split()[2:]])
    return out


def check(o):
    count = {n: rows("%s/check-count-%d.txt" % (o, n)) for n in (100, 300)}
    model = {n: rows("%s/check-model-%d.txt" % (o, n)) for n in (100, 300)}
    ok = True

    def expect(what, got, want):
        nonlocal ok
        ok &= got == want
        print("%-64s %6d (expected %d)%s" % (what, got, want, "" if got == want else "   WRONG"))

    for name, r in (("count", count), ("model", model)):
        expect(name + ": 200 more turns of a two-instruction loop, instructions", r[300][0][0] - r[100][0][0], 400)
    for part in range(4):
        for n in (100, 300):
            expect("part %d at %d: count mode's instructions less model mode's" % (part, n), count[n][part][0] - model[n][part][0], 0)
    expect("model: 200 more lines read once, data lines", model[300][1][1] - model[100][1][1], 200)
    expect("model: 200 more rounds of five lines in one set, data misses", model[300][2][3] - model[100][2][3], 1000)
    expect("model: the same, data lines", model[300][2][1] - model[100][2][1], 0)
    expect("model: 200 more rounds of four lines in one set, data misses", model[300][3][3] - model[100][3][3], 0)
    sys.exit(0 if ok else "the probe does not count this code right")


def scene_of(o, label, layout, scene):
    base = "%s/%s/%s-%s" % (o, label, layout, scene)
    said = [l.split() for l in open(base + ".log") if l.startswith("SCENE ")]
    r = rows(base + ".txt")
    if len(said) != 1 or int(said[0][2]) != len(r) or len(r) <= SKIP:
        sys.exit("%s: the run is incomplete (%d callbacks counted)" % (base, len(r)))
    return said[0][3], r


def stats(r, column):
    v = [x[column] for x in r[SKIP:]]
    return sum(v) / len(v), max(v)


# How many of a callback's instructions (the mean over every callback) ran inside the C library's objects, from the
# model's count of each instruction and where the driver found everything mapped.
def library_share(o, label, scene):
    base = "%s/%s/short-%s" % (o, label, scene)
    spans = []
    for l in open(base + ".log"):
        p = l.split()
        if p and p[0] == "MAP" and len(p) > 6 and ".so" in p[6] and "CortexFilter" not in p[6]:
            lo, hi = (int(v, 16) for v in p[1].split("-"))
            spans.append((lo, hi))
    inside = calls = 0
    for l in open(base + ".txt"):
        p = l.split()
        if p[0] == "C":
            calls += 1
        elif p[0] == "P" and any(lo <= int(p[1], 16) < hi for lo, hi in spans):
            inside += int(p[2])
    return inside / max(calls, 1)


def table(mode, o, labels, scenes):
    model = mode == "table"
    layouts = ("short", "long") if model else ("short",)
    data, sound = {}, {}
    for label in labels:
        for scene in scenes:
            for layout in layouts:
                sound[label, scene, layout], data[label, scene, layout] = scene_of(o, label, layout, scene)
    ok = True
    for label in labels:
        for scene in scenes:
            if model and (data[label, scene, "short"] == data[label, scene, "long"]) is False:
                a, b = stats(data[label, scene, "short"], 0), stats(data[label, scene, "long"], 0)
                if a != b:
                    print("NOTE %s %s: the two layouts ran different instruction counts (%s, %s)" % (label, scene, a, b))
            for layout in layouts:
                if sound[label, scene, layout] != sound[labels[0], scene, "short"]:
                    ok = False
                    print("DIFFERENT SOUND %s %s %s: %s, not %s" % (label, scene, layout, sound[label, scene, layout], sound[labels[0], scene, "short"]))
    names = ("instructions", "data lines", "code lines", "data misses", "code misses")
    with open(o + "/table.tsv", "w") as tsv:
        tsv.write("object\tscene\tlayout\tcallbacks\tsound\t" + "\t".join(n.replace(" ", "_") + "_" + k for n in names for k in ("mean", "max")) + "\n")
        for (label, scene, layout), r in data.items():
            cells = []
            for column in range(5):
                mean, most = stats(r, column)
                cells += ["%.1f" % mean, str(most)]
            tsv.write("\t".join([label, scene, layout, str(len(r) - SKIP), sound[label, scene, layout]] + cells) + "\n")

    def cell(scene, layout, column, which):
        vals = [stats(data[label, scene, layout], column)[which] for label in labels]
        text = " > ".join("%d" % round(v) for v in vals)
        if len(vals) == 2 and vals[0]:
            text += " (%+.1f%%)" % (100.0 * (vals[1] - vals[0]) / vals[0])
        return text

    print("objects: " + ", then ".join(labels) + ("" if len(labels) < 2 else "   (first > second)"))
    print("callbacks counted per scene: %d (after the first %d)" % (len(data[labels[0], scenes[0], "short"]) - SKIP, SKIP))
    print("\n%-22s %-30s %-30s" % ("instructions", "mean", "most"))
    for scene in scenes:
        line = "%-22s %-30s %-30s" % (scene, cell(scene, "short", 0, 0), cell(scene, "short", 0, 1))
        if len(labels) == 2:
            a, b = data[labels[0], scene, "short"][SKIP:], data[labels[1], scene, "short"][SKIP:]
            line += " %d of %d callbacks longer" % (sum(y[0] > x[0] for x, y in zip(a, b)), len(a))
        print(line)
    if model:
        print("\n%-22s %-26s" % ("of them in the C library", "mean"))
        for scene in scenes:
            print("%-22s %-26s" % (scene, " > ".join("%d" % round(library_share(o, label, scene)) for label in labels)))
        for title, column in (("data lines a callback touches", 1), ("code lines a callback touches", 2)):
            print("\n%-22s %-26s %-26s" % (title, "mean", "most"))
            for scene in scenes:
                print("%-22s %-26s %-26s" % (scene, cell(scene, "short", column, 0), cell(scene, "short", column, 1)))
        for title, column in (("data misses, the plug-in alone in the cache", 3), ("code misses, the plug-in alone in the cache", 4)):
            print("\n%-22s %-24s %-24s %-24s %-24s" % (title, "mean, short layout", "most", "mean, long layout", "most"))
            for scene in scenes:
                print("%-22s %-24s %-24s %-24s %-24s" % (scene, cell(scene, "short", column, 0), cell(scene, "short", column, 1),
                                                     cell(scene, "long", column, 0), cell(scene, "long", column, 1)))
    if not ok:
        sys.exit("the objects do not sound alike")
    if len(labels) > 1:
        print("\nevery scene sounds the same from each object (the hash of every output sample)")


def profile(base, scene, clap, nm):
    log = open("%s/short-%s.log" % (base, scene)).read().splitlines()
    clap_base = [int(l.split()[2], 16) for l in log if l.startswith("BASE clap")][0]
    instance = [int(l.split()[2], 16) for l in log if l.startswith("DATA instance")][0]
    buffers = [(int(l.split()[2], 16), int(l.split()[3], 16)) for l in log if l.startswith("DATA buffers")][0]
    maps = []
    for l in log:
        if l.startswith("MAP "):
            p = l.split()
            lo, hi = (int(v, 16) for v in p[1].split("-"))
            maps.append((lo, hi, p[2], p[6] if len(p) > 6 else ""))
    insns, lines = {}, {"D": [], "I": []}
    for l in open("%s/short-%s.txt" % (base, scene)):
        p = l.split()
        if p[0] == "P":  # an address translated more than once has a line for each translation
            insns[int(p[1], 16)] = insns.get(int(p[1], 16), 0) + int(p[2])
        elif p[0] in lines:
            lines[p[0]].append((int(p[1], 16), int(p[2]), int(p[3], 16)))
    r = rows("%s/short-%s.txt" % (base, scene))
    calls = len(r)
    total = sum(insns.values())
    print("%s: %d callbacks, %.0f instructions each" % (scene, calls, total / calls))

    def region(a):
        for lo, hi, perms, path in maps:
            if lo <= a < hi:
                name = path.rsplit("/", 1)[-1] or "(anonymous)"
                return name, perms
        return "(unmapped)", ""

    inside = sorted(a for a in insns if region(a)[0] == "CortexFilter.clap")
    names, places = {}, {}
    if inside:
        out = subprocess.run(["arm-linux-gnueabi-addr2line", "-f", "-C", "-e", clap] + ["0x%x" % (a - clap_base) for a in inside],
                             capture_output=True, text=True).stdout.splitlines()
        for k, a in enumerate(inside):
            names[a] = out[2 * k].split("(")[0] if 2 * k < len(out) else "??"
            places[a] = out[2 * k + 1].rsplit("/", 1)[-1].split(" ")[0] if 2 * k + 1 < len(out) else "??"
    by, where = collections.Counter(), collections.Counter()
    for a, c in insns.items():
        by[names.get(a, region(a)[0])] += c
        if a in places:
            where[places[a]] += c
    print("\ninstructions a callback, by function (inlined ones under their own names)")
    for name, c in by.most_common(24):
        print("  %10.0f %5.1f%%  %s" % (c / calls, 100.0 * c / total, name))
    print("\nby source line")
    for name, c in where.most_common(int(os.environ.get("LINES", "40"))):
        print("  %10.0f %5.1f%%  %s" % (c / calls, 100.0 * c / total, name))

    # The lines of one callback, by where they lie.
    symbols = []
    for l in open(nm):
        p = l.rstrip("\n").split(" ", 3)
        if len(p) == 4 and len(p[1]) == 8 and p[2] in "bBdDrRvV":
            symbols.append((int(p[0], 16) + clap_base, int(p[1], 16), p[3]))
    symbols.sort()

    def data_name(a):
        if buffers[0] <= a < buffers[1]:
            return "the host's audio buffers"
        name, perms = region(a)
        if name == "CortexFilter.clap":
            i = bisect.bisect_right(symbols, (a + 31, 1 << 40, "")) - 1
            if i >= 0 and a + 32 > symbols[i][0] and a < symbols[i][0] + max(symbols[i][1], 1):
                return "plug-in: " + symbols[i][2]
            return "plug-in: (%s)" % perms
        if name == "[heap]" or name == "(anonymous)":
            if 0 <= a - (instance & ~31) < 1 << 20:
                return "heap: the instance"
            return "heap: other"
        return name

    for kind, title in (("D", "data"), ("I", "code")):
        got = lines[kind]
        if not got:
            continue
        groups = collections.defaultdict(lambda: [0, 0])
        for a, count, pc in got:
            g = groups[data_name(a) if kind == "D" else names.get(pc, region(pc)[0])]
            g[0] += 1
            g[1] += count
        print("\n%s lines of one callback: %d" % (title, len(got)))
        for name, (n, count) in sorted(groups.items(), key=lambda kv: -kv[1][0])[:30]:
            print("  %5d lines %9d accesses  %s" % (n, count, name))
        if kind == "D":
            inst = sorted((a - (instance & ~31), count) for a, count, pc in got if data_name(a) == "heap: the instance")
            print("\nthe instance's lines, as offsets from its start (accesses):")
            print("  " + " ".join("%x(%d)" % v for v in inst))


if __name__ == "__main__":
    if sys.argv[1] == "check":
        check(sys.argv[2])
    elif sys.argv[1] == "profile":
        profile(*sys.argv[2:6])
    else:
        split = sys.argv.index("--")
        table(sys.argv[1], sys.argv[2], sys.argv[3:split], sys.argv[split + 1:])
