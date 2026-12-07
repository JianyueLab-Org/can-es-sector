"""Restyle the lines of the JurinasSector map layers the way EuroScope sectors are usually drawn, instead
of the vatSys look build_es.py copies (its widths x1.25, its dashed APP/TWR boundaries, its one-sided
centreline ticks). Run after build_es.py and apply_theme.py:

    python -X utf8 tools/apply_linestyle.py

ES habits followed:
  - hairlines: every map line 1 px, except the FIR boundary (2 px) and the area seat boundaries (1.5 px);
    which line matters more is shown by brightness, not by width;
  - boundaries are solid; dashed only for the low sector splits (soft lines between sectors of one area);
  - procedures (SID / STAR / IAP) and MVA a little transparent, so they stay behind the traffic;
  - extended centrelines from the threshold, with ticks on both sides every NM and longer ones every 5 NM
    (instead of vatSys' one-sided tick every 2 NM and a cross at 10 NM).

Touches only Data/Plugins/JurinasSector/maps/*.txt. Running it twice changes nothing.
"""
import math
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MAPS = ROOT / "Data" / "Plugins" / "JurinasSector" / "maps"

# layer (menu path) -> (width, dashed, alpha or None to keep); first match wins, unmatched layers stay
RULES = [
    (r"ACC/FIR boundary", 2.0, 0, None),
    (r"ACC/Sectors high", 1.0, 0, None),
    (r"ACC/Sectors low", 1.0, 1, None),
    (r"ACC/.+ boundary", 1.5, 0, None),      # area seat outline
    (r"TMA/All APP sectors", 1.0, 0, None),
    (r"TMA/All TWR sectors", 1.0, 0, None),
    (r"TMA/.+ boundary", 1.0, 0, None),      # APP / TWR seat outline: vatSys draws it dashed, 1.38 px
    (r"ENR/.*", 1.0, 0, None),
    (r"Airports/[A-Z]{4}/(SID|STAR) .*", 1.0, 0, 0xD0),
    (r"Airports/[A-Z]{4}/IAP/.*", 1.0, 0, 0xD0),
    (r"Airports/[A-Z]{4}/APP MVA", 1.0, 0, 0xA0),
]
RULES = [(re.compile(p + r"$"), w, d, a) for p, w, d, a in RULES]
CENTRELINE = re.compile(r"Airports/[A-Z]{4}/APP centrelines$")
MVA = re.compile(r"Airports/[A-Z]{4}/APP MVA$")
RUNWAYS = "AD/Runways"

TICK_MINOR, TICK_MAJOR = 0.12, 0.3  # half length, NM
MAIN_MIN = 3.0                       # a centreline piece this long (NM) is the line; shorter ones are ticks
THR_MAX = 1.5                        # runway threshold label at most this far from the line's near end (NM)


def pts_of(s):
    return [tuple(map(float, q.split(","))) for q in s.split(";") if q]


def fmt(p):
    return ";".join(f"{a:.6f},{b:.6f}" for a, b in p)


class Local:
    """Store offsets (degrees from R) <-> a flat NM plane, good over one airport's 15 NM."""

    def __init__(self, rlat):
        self.rlat = rlat

    def nm(self, p, lat_at):
        return p[0] * 60.0, p[1] * 60.0 * math.cos(math.radians(self.rlat + lat_at))

    def dist(self, a, b):
        k = math.cos(math.radians(self.rlat + (a[0] + b[0]) / 2))
        return math.hypot((a[0] - b[0]) * 60, (a[1] - b[1]) * 60 * k)


def centrelines(lines, thresholds, geo):
    """The main lines of a vatSys centreline layer, from the threshold, with ES ticks."""
    # already drawn this way (whole-NM lines, one tick per NM): leave it, so a second run changes nothing
    mains = [geo.dist(*p) for _, _, _, p in lines if len(p) == 2 and geo.dist(*p) >= MAIN_MIN]
    if mains and all(abs(m - round(m)) < 0.01 for m in mains) and len(lines) == len(mains) + sum(map(round, mains)):
        return lines
    out = []
    for col, w, d, p in lines:
        if len(p) != 2 or geo.dist(p[0], p[1]) < MAIN_MIN:
            continue  # a tick of the old drawing
        a, b = p
        # the threshold: the runway number at the near end, if it lies on the line
        best = None
        for t in thresholds:
            for near, far in ((a, b), (b, a)):
                dn = geo.dist(t, near)
                if dn > THR_MAX:
                    continue
                k = math.cos(math.radians(geo.rlat + near[0]))
                ux, uy = (far[1] - near[1]) * k, far[0] - near[0]
                n = math.hypot(ux, uy)
                off = abs(((t[1] - near[1]) * k) * uy - (t[0] - near[0]) * ux) / n * 60
                if off < 0.15 and (best is None or dn < best[0]):
                    best = (dn, t, far)
        if best:
            start, far = best[1], best[2]
        else:  # no label: the end nearer to the others' ends is unknowable; keep vatSys' order
            start, far = a, b
        length = geo.dist(start, far)
        k = math.cos(math.radians(geo.rlat + start[0]))
        # unit vector along the line and across it, in degrees per NM
        dy, dx = (far[0] - start[0]) * 60, (far[1] - start[1]) * 60 * k
        n = math.hypot(dx, dy)
        ux, uy = dx / n, dy / n
        to_deg = lambda x, y: (y / 60.0, x / 60.0 / k)
        length = max(1, math.floor(length + 0.5))  # whole NM (10), so the last tick is at the end
        far = to_deg(ux * length, uy * length)
        out.append((col, 1.0, 0, [start, (start[0] + far[0], start[1] + far[1])]))
        for i in range(1, length + 1):
            h = TICK_MAJOR if i % 5 == 0 else TICK_MINOR
            cx, cy = ux * i, uy * i
            p1 = to_deg(cx - uy * h, cy + ux * h)
            p2 = to_deg(cx + uy * h, cy - ux * h)
            out.append((col, 1.0, 0, [(start[0] + p1[0], start[1] + p1[1]), (start[0] + p2[0], start[1] + p2[1])]))
    return out or lines


def restyle(path):
    raw = path.read_bytes().decode("utf-8")
    nl = "\r\n" if "\r\n" in raw else "\n"  # a git checkout may have made it CRLF; keep what it is
    src = raw.replace("\r\n", "\n").split("\n")
    rlat = 0.0
    # runway threshold labels, for the centrelines
    thresholds, layer = [], None
    for l in src:
        f = l.split("\t")
        if f[0] == "R":
            rlat = float(f[1])
        elif f[0] == "Y":
            layer = f[3] if len(f) > 3 else ""
        elif f[0] == "T" and layer == RUNWAYS:
            thresholds.append(pts_of(f[3])[0])
    geo = Local(rlat)

    out, layer, block = [], None, []

    def end_block():
        if block:
            body = centrelines(block, thresholds, geo)
            out.extend(f"L\t{c}\t{w:g}\t{d}\t{fmt(p)}" for c, w, d, p in body)
            block.clear()

    for l in src:
        f = l.split("\t")
        if f[0] == "Y":
            end_block()
            layer = f[3] if len(f) > 3 else ""
            out.append(l)
            continue
        if f[0] == "L" and layer and CENTRELINE.match(layer):
            block.append((f[1], float(f[2]), int(f[3]), pts_of(f[4])))
            continue
        if f[0] == "L" and layer:
            for rx, w, d, a in RULES:
                if rx.match(layer):
                    col = f[1] if a is None else f[1][:6] + f"{a:02X}"
                    l = "\t".join(["L", col, f"{w:g}", str(d)] + f[4:])
                    break
        elif f[0] == "T" and layer and MVA.match(layer):
            l = "\t".join(["T", f[1][:6] + "C0", "10"] + f[3:])
        out.append(l)
    end_block()
    text = nl.join(out)
    if text != raw:
        path.write_bytes(text.encode("utf-8"))
        return True
    return False


if __name__ == "__main__":
    for p in sorted(MAPS.glob("*.txt")):
        print(p.name, "restyled" if restyle(p) else "unchanged")
