# Turns the counter's windows into instructions per measured paint: by scenario, and with a second argument N each
# scenario's N costliest functions. The plug-in's are named by addr2line. The C library's are named by its exported
# symbols and their sizes; library code outside every exported symbol (libm's own arithmetic helpers, for one) is
# listed as "(not exported)".
import bisect, collections, subprocess, sys
O = sys.argv[1]
top = int(sys.argv[2]) if len(sys.argv) > 2 else 0
log = open(O + "/log.txt").read().splitlines()
marks = [l.split(" ", 2)[1:] for l in log if l.startswith("MARK ")]
bases = {l.split()[1]: int(l.split()[2], 16) for l in log if l.startswith("BASE ")}
spans = {l.split()[1]: (int(l.split()[2], 16), int(l.split()[3], 16)) for l in log if l.startswith("SPAN ")}
frames = collections.defaultdict(list)
for l in log:
    if l.startswith("FRAME "):
        p = l.split()
        frames[p[1]].append((int(p[2].split("=")[1]), int(p[3].split("=")[1])))
windows, cur = [], None
for l in open(O + "/prof.txt"):
    if l[0] == "M": cur = {}
    elif l[0] == "E": windows.append(cur)
    else:
        a, n = l.split()[:2]; cur[int(a, 16)] = cur.get(int(a, 16), 0) + int(n)
# window i holds what ran before mark i; the paint of a scenario is the window before its "end" mark
def table(path, base):
    out = []
    for l in open(path):
        p = l.rstrip("\n").split(" ")
        if len(p) >= 4 and len(p[1]) == 8 and p[2] in "TtWw":      # address size type name
            out.append((int(p[0], 16) + base, int(p[1], 16), " ".join(p[3:])))
        elif len(p) >= 3 and p[1] in "TtWw":                        # address type name
            out.append((int(p[0], 16) + base, 0, " ".join(p[2:])))
    out.sort(); return out
libs = {name: table(O + "/" + name + ".nm", bases[name]) for name in ("libm", "libc")}
sized = {name: any(s[1] for s in t) for name, t in libs.items()}
clap = table(O + "/clap.nm", bases["clap"])
exe = table(O + "/audit.nm", 0)
def nearest(t, a):
    i = bisect.bisect_right(t, (a, float("inf"), "")) - 1
    return t[i] if i >= 0 else None
def sym(addr):
    a = addr & ~1
    for name, t in libs.items():
        lo, hi = spans.get(name, (t[0][0], t[-1][0] + 0x4000))
        if lo <= a < hi:
            s = nearest(t, a)
            if s and (not sized[name] or a < s[0] + max(s[1], 1)):
                return name + ":" + s[2].split("@")[0]
            return name + ":(not exported)"
    if clap and clap[0][0] <= a < clap[-1][0] + 0x4000:
        return "clap:" + nearest(clap, a)[2]
    if exe and exe[0][0] <= a < exe[-1][0] + 0x4000:
        return "driver:" + nearest(exe, a)[2]
    return "other"
empty = 0
per = collections.OrderedDict(); prof = collections.defaultdict(collections.Counter)
for i, (kind, name) in enumerate(marks):
    if kind != "end": continue
    w = windows[i]; n = sum(w.values())
    if name == "empty": empty = n; continue
    per.setdefault(name, []).append(n - empty)
    if top:
        for a, c in w.items(): prof[name][a] += c
print("mark pair alone: %d instructions" % empty)
print("%-18s %7s %12s %12s %12s %10s" % ("scenario", "paints", "mean insns", "min", "max", "mean px"))
for name, v in per.items():
    px = [a for _, a in frames[name]]
    print("%-18s %7d %12d %12d %12d %10d" % (name, len(v), sum(v) / len(v), min(v), max(v), sum(px) / max(1, len(px))))
if top:
    for name in per:
        by = collections.Counter()
        inside = [a for a in prof[name] if sym(a).startswith("clap:")]
        names = {}
        if inside:   # the innermost source function of each block start inside the plug-in
            out = subprocess.run(["arm-linux-gnueabi-addr2line", "-f", "-C", "-e", O + "/CortexFilter.clap"] +
                                 ["0x%x" % ((a - bases["clap"]) & ~1) for a in inside], capture_output=True, text=True).stdout.splitlines()
            for k, a in enumerate(inside):
                f = out[2 * k] if 2 * k < len(out) else "??"
                names[a] = "clap:" + (f if f != "??" else sym(a)[5:])
        for a, c in prof[name].items():
            by[names.get(a, sym(a))] += c
        tot = sum(by.values()); n = len(per[name])
        print("\n== %s: %d insns/paint" % (name, tot / n))
        for f, c in by.most_common(top):
            print("  %9d %5.1f%%  %s" % (c / n, 100.0 * c / tot, f[:110]))
