#!/usr/bin/env python3
"""Draws the annotated control guides (docs/control-guides) from the pictures pages.cpp made.

    sheets.py PICTURES_FOLDER

The words are the guides' own: each sheet's labels are read from the tables in that device's README.md ("Read the
image labels as text"), so the picture and the text cannot differ. Edit the tables, then run tools/docs-pictures.sh.
The version comes from src/params.h, into the pictures and the guides' "Interface version" line. Needs Chromium
(CHROMIUM) to lay the sheets out, Inter (GUIDE_FONT, SIL Open Font License; Blender carries it) and cwebp.
"""
import base64
import html
import math
import os
import re
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PICTURES = Path(sys.argv[1]).resolve()
CHROMIUM = os.environ.get("CHROMIUM", "/Applications/Chromium.app/Contents/MacOS/Chromium")
FONT = Path(os.environ.get("GUIDE_FONT", "/Applications/Blender.app/Contents/Resources/4.5/datafiles/fonts/Inter.woff2"))
VERSION = re.search(r'#define CORTEX_VERSION "([^"]+)"', (ROOT / "src/params.h").read_text()).group(1)
COLOURS = ("#a2bcff", "#86e3e2", "#c9a7ff")

# The overviews: each label's side, where it points on the picture (in the picture's own pixels), and the way there:
# straight, or over or under the picture so that no line crosses what it does not name.
OVERVIEW = {
    "sp16": {"picture": "sp16-cube", "size": (780, 285), "scale": 1, "box": 410, "labels": {
        "Cube": ("left", (50, 205), "straight"), "Current filter": ("left", (5, 266), "straight"),
        "Response history": ("left", (312, 226), "under"), "Page tabs": ("right", (741, 7), "over"),
        "Encoder cards": ("right", (768, 95), "straight"), "Glide": ("right", (768, 246), "straight")}},
    "mpc": {"picture": "mpc-cube", "size": (320, 218), "scale": 3, "box": 330, "labels": {
        "Page tabs": ("left", (3, 35), "straight"), "Morph space": ("left", (38, 142), "straight"), "Morph": ("left", (2, 207), "straight"),
        "Filter slot": ("right", (317, 8), "straight"), "Response plot": ("right", (292, 132), "straight"), "Transform": ("right", (317, 207), "straight")}},
}
# The guide's sections, by the name each has there, and the pictures of their banks in turn.
SECTIONS = {
    "sp16": {"Cube": "cube", "Filter": "filter", "Filter · bank 2": "filter-2", "Filter · bank 3": "filter-3", "Seq": "seq", "Trig": "trig",
             "Trig · bank 2": "trig-2", "Knobs": "knobs", "LFO": "lfo", "LFO · bank 2": "lfo-2", "Env": "env", "Out": "out"},
    "mpc": {"Cube": ["cube"], "Filter": [f"filter-{k}" for k in range(1, 6)], "Sequencer": ["seq"], "Triggers": ["trig-1", "trig-2"],
            "Knobs": ["knobs-1", "knobs-2"], "LFO": ["lfo-1", "lfo-2", "lfo-3"], "Envelope follower": ["env-1", "env-2", "env-3"], "Output": ["out-1", "out-2"]},
}
DEVICE = {"sp16": "SP-16", "mpc": "MPC SAMPLE"}

CSS = """
@font-face { font-family: Guide; src: url(data:font/woff2;base64,FONT) format('woff2'); font-weight: 100 900; }
* { box-sizing: border-box; margin: 0; }
html { background: #ff00ff; }
body { width: 1760px; background: #0d101a; color: #e9edf8; font: 400 21px/1.36 Guide; padding: 26px 24px 30px; }
header { position: relative; padding: 0 12px 22px; }
.where { color: #86e3e2; font-weight: 700; font-size: 22px; letter-spacing: .01em; }
.version { position: absolute; right: 16px; top: 2px; color: #8b93ab; }
h1 { font-size: 46px; line-height: 1.2; margin: 12px 0 10px; font-weight: 750; color: #f7f9ff; }
header p { color: #aab2c8; font-size: 22px; }
section { position: relative; background: #141925; border: 2px solid #2b3347; border-radius: 16px; padding: 22px 24px 26px; margin-bottom: 16px; }
h2 { font-size: 30px; line-height: 1.2; font-weight: 700; margin-bottom: 20px; color: #f7f9ff; }
img { display: block; image-rendering: pixelated; }
.screen { border: 2px solid #56617c; }
.note b { display: block; color: #86e3e2; font-weight: 700; font-size: 23px; margin-bottom: 6px; }
.note { color: #b9c1d6; }
.label { background: #1c2031; border: 2px solid #2f374c; border-left: 6px solid var(--c); border-radius: 10px; padding: 11px 16px 13px; }
.label b { display: block; color: var(--c); font-weight: 700; font-size: 23px; line-height: 1.25; margin-bottom: 4px; }
svg { position: absolute; left: 0; top: 0; pointer-events: none; }
"""


def picture(name):
    data = (PICTURES / f"{name}.png").read_bytes()
    return "data:image/png;base64," + base64.b64encode(data).decode(), struct.unpack(">II", data[16:24])


def crop(name, x, y, w, h, scale):
    uri, (full_w, full_h) = picture(name)
    return (f'<div style="width:{w * scale}px;height:{h * scale}px;overflow:hidden"><img src="{uri}" style="width:{full_w * scale}px;'
            f'height:{full_h * scale}px;margin:{-y * scale}px 0 0 {-x * scale}px"></div>')


def label(title, text, colour, style=""):
    return f'<div class="label" style="--c:{colour};{style}"><b>{html.escape(title)}</b>{html.escape(text)}</div>'


def line(points, colour):
    """A leader with a dark edge, so it reads over a picture, and a dot where it points."""
    path = " ".join(f"{x:.1f},{y:.1f}" for x, y in points)
    x, y = points[-1]
    return (f'<polyline points="{path}" fill="none" stroke="#0d101a" stroke-width="7"/><polyline points="{path}" fill="none" stroke="{colour}" stroke-width="3"/>'
            f'<circle cx="{x}" cy="{y}" r="8" fill="#0d101a"/><circle cx="{x}" cy="{y}" r="5.5" fill="{colour}"/>')


def header(device, title, text):
    return (f'<header><div class="where">CORTEX FILTER &nbsp;/&nbsp; {DEVICE[device]}</div><div class="version">v{VERSION}</div>'
            f"<h1>{title}</h1><p>{html.escape(text)}</p></header>")


def overview(device, intro, title, rows):
    spec = OVERVIEW[device]
    (w, h), scale, box = spec["size"], spec["scale"], spec["box"]
    assert [name for name, _ in rows] == list(spec["labels"]), (device, [name for name, _ in rows])
    wide, high, margin = w * scale + 4, h * scale + 4, 34
    left, top = (1712 - wide) // 2, 92
    uri, _ = picture(spec["picture"])
    parts, lines = [], []
    sides = {side: [row for row in rows if spec["labels"][row[0]][0] == side] for side in ("left", "right")}
    # A label's height from its words (11 pixels a letter is wider than Inter sets them at this size), so none overlap.
    heights = {name: 62 + 29 * math.ceil(len(text) * 11 / (box - 40)) for name, text in rows}
    column = max([high] + [sum(heights[name] for name, _ in mine) + 16 * (len(mine) - 1) for mine in sides.values()])
    for side, mine in sides.items():
        spare = (column - sum(heights[name] for name, _ in mine)) / max(1, len(mine) - 1)
        y = top - spare
        for n, (name, text) in enumerate(mine):
            _, (px, py), way = spec["labels"][name]
            colour = COLOURS[n % 3]
            y += spare + (heights[mine[n - 1][0]] if n else 0)
            x = 22 if side == "left" else 1712 - 4 - 22 - box
            parts.append(label(name, text, colour, f"position:absolute;left:{x}px;top:{y:.0f}px;width:{box}px"))
            edge, sx, sy = (x + box if side == "left" else x), left + 2 + (px + .5) * scale, top + 2 + (py + .5) * scale
            turn, at = (edge + left) / 2 if side == "left" else (edge + left + wide) / 2, y + 30
            turn += (n - 1) * 8 * (1 if side == "left" else -1)
            if way == "straight":
                lines.append(line([(edge, at), (turn, at), (turn, sy), (sx, sy)], colour))
            else:
                away = top - 20 if way == "over" else top + high + 20
                lines.append(line([(edge, at), (turn, at), (turn, away), (sx, away), (sx, sy)], colour))
    tall = int(top + column + margin)
    body = (f'<section style="height:{tall}px"><h2>{html.escape(title)}</h2><img class="screen" src="{uri}" style="position:absolute;left:{left}px;top:{top}px;'
            f'width:{wide}px;height:{high}px">{"".join(parts)}<svg width="1712" height="{tall}">{"".join(lines)}</svg></section>')
    return header(device, "Annotated control guide", intro) + body


def sp16_section(title, rows):
    (how, instruction), controls = rows[0], rows[1:]
    name = "sp16-" + SECTIONS["sp16"][title]
    uri, _ = picture(name)
    body = (f'<section><h2>{html.escape(title)}</h2><div style="display:flex;gap:34px"><img class="screen" src="{uri}" width="784" height="289">'
            f'<div class="note" style="padding-top:8px"><b>{html.escape(how)}</b>{html.escape(instruction)}</div></div>')
    lines = max(1, (max(int(re.match(r"Encoder (\d)", c[0]).group(1)) for c in controls) + 1) // 2)
    pitch = 228 // lines  # the editor's own card height (screen_sp16.h, controlHeight) and its 133-pixel cards
    scale = 1 if lines == 1 else 2
    cell_w, cell_h = 133 * scale, (pitch - 4) * scale
    for n in range(lines):
        both = {int(re.match(r"Encoder (\d)", c[0]).group(1)): c for c in controls}
        cells = []
        for side in (0, 1):
            k = 2 * n + side + 1
            if k not in both:
                cells.append(f'<div style="width:{cell_w + 540}px"></div>')
                continue
            card = crop(name, 506 + 137 * side, 58 + n * pitch, 133, pitch - 4, scale)
            text = label(*both[k], COLOURS[side], "width:470px")
            link = (f'<svg style="position:static" width="70" height="20"><line x1="{8 * side}" y1="10" x2="{62 + 8 * side}" y2="10" stroke="{COLOURS[side]}" stroke-width="3"/>'
                    f'<circle cx="{62 if side == 0 else 8}" cy="10" r="5.5" fill="{COLOURS[side]}"/></svg>')
            cells.append(f'<div style="display:flex;align-items:center">{text + link + card if side == 0 else card + link + text}</div>')
        body += (f'<div style="display:flex;justify-content:center;gap:{4 * scale}px;margin-top:24px;padding-top:24px;border-top:2px solid #262e41;min-height:{cell_h + 24}px">'
                 + "".join(cells) + "</div>")
    return body + "</section>"


def mpc_section(title, rows):
    (how, instruction), controls = rows[0], rows[1:]
    banks, last = [], 9
    for c in controls:
        k = int(re.match(r"K(\d)", c[0]).group(1))
        if k <= last:
            banks.append({})
        banks[-1][k] = c
        last = k
    names = ["mpc-" + n for n in SECTIONS["mpc"][title]]
    assert len(names) == len(banks), (title, len(names), len(banks))
    uri, _ = picture(names[0])
    right = ""
    for name, bank in zip(names, banks):
        slim = name in ("mpc-cube", "mpc-seq")  # these pages show K1 to K3 as a strip under the picture, the lists as cards
        y, h = (196, 21) if slim else (150, 66)
        # K1 to K3's cards: 101 wide from 4, four apart, as ui/page.h lays them out
        cells = "".join(label(*bank[k], COLOURS[k - 1]) if k in bank else "<div></div>" for k in (1, 2, 3))
        right += (f'<div style="margin-bottom:26px">{crop(name, 2, y, 316, h, 3)}<div style="display:grid;grid-template-columns:repeat(3,303px);gap:12px;margin:10px 0 0 6px">{cells}</div></div>')
    return (f'<section style="padding-bottom:2px"><h2>{html.escape(title)}</h2><div style="display:flex;justify-content:space-between"><div style="width:644px">'
            f'<img class="screen" src="{uri}" width="644" height="440"><div class="note" style="margin:18px 0 24px"><b>{html.escape(how)}</b>{html.escape(instruction)}</div></div>'
            f'<div style="width:948px">{right}</div></div></section>')


def rows_of(table):
    return [tuple(cell.strip() for cell in row.strip().strip("|").split(" | ")) for row in table.strip().splitlines()[2:]]


def draw(body, target):
    style = CSS.replace("FONT", base64.b64encode(FONT.read_bytes()).decode())
    page = f'<!doctype html><meta charset="utf-8"><style>{style}</style><body>{body}</body>'
    with tempfile.TemporaryDirectory() as tmp:
        source, shot, cut = Path(tmp) / "sheet.html", Path(tmp) / "sheet.png", Path(tmp) / "cut.png"
        source.write_text(page, encoding="utf-8")
        subprocess.run([CHROMIUM, "--headless=new", "--disable-gpu", "--hide-scrollbars", "--no-first-run", f"--user-data-dir={tmp}/profile",
                        "--force-device-scale-factor=1", "--window-size=1760,9000", f"--screenshot={shot}", source.as_uri()],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
        high = content_height(shot)
        subprocess.run(["cwebp", "-quiet", "-lossless", "-m", "6", "-crop", "0", "0", "1760", str(high), str(shot), "-o", str(target)], check=True)
    print(f"{target.relative_to(ROOT)}  1760 x {high}  {target.stat().st_size // 1024} KB")


def content_height(path):
    """The sheet ends where the page's own (magenta) ground begins in the first column of pixels."""
    data, at, packed = path.read_bytes(), 8, b""
    while at < len(data):
        size, kind = struct.unpack(">I4s", data[at:at + 8])
        if kind == b"IHDR":
            width, height, depth, colour = struct.unpack(">IIBB", data[at + 8:at + 18])
        elif kind == b"IDAT":
            packed += data[at + 8:at + 8 + size]
        at += 12 + size
    assert depth == 8 and colour in (2, 6)
    pixel = 3 if colour == 2 else 4
    raw, stride, above = zlib.decompress(packed), width * pixel + 1, (0, 0, 0)
    for y in range(height):
        # A row's first pixel has nothing to its left: filters 0 and 1 give it as it is, 2 and 4 add the one above,
        # 3 half of it.
        kind, first = raw[y * stride], raw[y * stride + 1:y * stride + 4]
        add = above if kind in (2, 4) else tuple(v // 2 for v in above) if kind == 3 else (0, 0, 0)
        above = tuple((a + b) & 255 for a, b in zip(first, add))
        if above == (255, 0, 255):
            return y
    raise SystemExit("a sheet is taller than the window it is drawn in")


def main():
    for device in ("sp16", "mpc"):
        folder = ROOT / "docs/control-guides" / device
        guide = folder / "README.md"
        text = guide.read_text(encoding="utf-8")
        text, found = re.subn(r"Interface version \*\*[^*]+\*\*", f"Interface version **{VERSION}**", text)
        assert found == 1
        guide.write_text(text, encoding="utf-8")
        top, *sheets = re.split(r'<a id="(?=controls-\d\d")', text)
        tables = re.findall(r"^\*\*(.+?)\*\*\n\n((?:\|.*\n)+)", top, re.M)
        assert len(tables) == 1
        intro = top.split("\n\n")[1]
        draw(overview(device, intro, tables[0][0], rows_of(tables[0][1])), folder / "overview.webp")
        seen = []
        for sheet in sheets:
            name, heading = sheet[:11], re.search(r"^## (.+)$", sheet, re.M).group(1)
            sections = re.findall(r"^\*\*(.+?)\*\*\n\n((?:\|.*\n)+)", sheet, re.M)
            seen += [title for title, _ in sections]
            section = sp16_section if device == "sp16" else mpc_section
            draw(header(device, "Control assignments", heading) + "".join(section(title, rows_of(table)) for title, table in sections), folder / f"{name}.webp")
        assert seen == list(SECTIONS[device]), (device, seen)


main()
