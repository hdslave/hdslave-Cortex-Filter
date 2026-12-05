# Calls per measured paint into each exported libm / libc function: runs of the block at its entry address, with the
# calls the marks themselves make (their printf and flush, the "empty" pair) taken off.
import collections, sys
O = sys.argv[1]; want = sys.argv[2:]
log = open(O + "/log.txt").read().splitlines()
marks = [l.split(" ", 2)[1:] for l in log if l.startswith("MARK ")]
bases = {l.split()[1]: int(l.split()[2], 16) for l in log if l.startswith("BASE ")}
entry = {}
for lib in ("libm", "libc"):
    for l in open(O + "/" + lib + ".nm"):
        p = l.split()
        if len(p) >= 3 and p[-2] in "TtWw":
            entry.setdefault((int(p[0], 16) & ~1) + bases[lib], lib + ":" + p[-1].split("@")[0])
windows = []; cur = None
for l in open(O + "/prof.txt"):
    if l[0] == "M": cur = {}
    elif l[0] == "E": windows.append(cur)
    else:
        a, d, n = l.split(); a = int(a, 16) & ~1
        if a in entry: cur[a] = cur.get(a, 0) + int(d) // int(n)
per = collections.OrderedDict(); empty = collections.Counter()
for i, (k, name) in enumerate(marks):
    if k != "end": continue
    if name == "empty":
        for a, n in windows[i].items(): empty[entry[a]] += n
        continue
    if want and name not in want: continue
    c = per.setdefault(name, [collections.Counter(), 0]); c[1] += 1
    for a, n in windows[i].items(): c[0][entry[a]] += n
for name, (c, n) in per.items():
    rows = [(f, v / n - empty[f]) for f, v in c.items()]
    rows = sorted((r for r in rows if r[1] > 0.05), key=lambda r: -r[1])
    print("%-16s" % name, "  ".join("%s %.1f" % (f.split(":")[1], v) for f, v in rows[:14]) or "none")
