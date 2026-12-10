"""Two .ese fixes, run after build_es.py (running it twice changes nothing):

    python -X utf8 tools/apply_ese.py

1. RV (radar vectors) as a SID and a STAR for both ends of every runway of the FIR's .sct, so a
   vectored departure or arrival can be given "RV" from the SID / STAR lists.

2. Owners: vatSys does not hand an approach or tower sector to the area controller above it (its
   ResponsibleSectors chains stop at the approach), so with approach / tower offline that airspace
   belonged to nobody, and EuroScope listed an aircraft landing there in the area controller's exit
   list instead of keeping it. Each approach sector whose OWNER list has no area (_CTR / _FSS)
   position gets the chain of the area sector it lies in appended; each tower sector gets the chain
   of the approach sector it lies in, then that one's area chain. "Lies in": a point inside the
   sector's own position area (JurinasSector sectors.txt) inside the candidate's, the candidate
   reaching down furthest, then the smallest.
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FIRS = ["ZBPE", "ZGZU", "ZHWH", "ZJSA", "ZLHW", "ZPKM", "ZSHA", "ZWUQ", "ZYSH"]
ENC = "gbk"
AREA, APP, TWR = ("_CTR", "_FSS"), ("_APP", "_DEP"), ("_TWR",)


def load_polys():
    """sectors.txt: "FIR.id" -> polygons [(lat, lon), ...] (ids repeat across FIRs: SAS is Shanghai and Sanya)"""
    polys, cur = {}, None
    for l in (ROOT / "Data/Plugins/JurinasSector/sectors.txt").read_text(encoding="utf-8").splitlines():
        t = l.split("\t")
        if t[0] == "S":
            cur = t[1]
            polys.setdefault(cur, [])
        elif t[0] == "B" and cur:
            polys[cur].append([tuple(map(float, q.split(","))) for q in t[1].split(";") if "," in q])
    return polys


def inside(p, poly):
    y, x = p
    c = False
    for i in range(len(poly)):
        (y1, x1), (y2, x2) = poly[i], poly[i - 1]
        if (y1 > y) != (y2 > y) and x < (x2 - x1) * (y - y1) / (y2 - y1) + x1:
            c = not c
    return c


def area(poly):
    return abs(sum(poly[i - 1][1] * poly[i][0] - poly[i][1] * poly[i - 1][0] for i in range(len(poly)))) / 2


def interior(polys):
    """a point inside the largest polygon: its vertex mean, else a grid point"""
    if not polys:
        return None
    pl = max(polys, key=area)
    m = (sum(p[0] for p in pl) / len(pl), sum(p[1] for p in pl) / len(pl))
    if inside(m, pl):
        return m
    y0, y1 = min(p[0] for p in pl), max(p[0] for p in pl)
    x0, x1 = min(p[1] for p in pl), max(p[1] for p in pl)
    for i in range(1, 20):
        for j in range(1, 20):
            q = (y0 + (y1 - y0) * i / 20, x0 + (x1 - x0) * j / 20)
            if inside(q, pl):
                return q
    return None


def kind(cs):
    return "area" if cs.endswith(AREA) else "app" if cs.endswith(APP) else "twr" if cs.endswith(TWR) else ""


def fix_owners(lines, allpolys, fir):
    class Polys:   # the FIR's own position first, else the same id elsewhere
        def get(self, i, d=None):
            if f"{fir}.{i}" in allpolys:
                return allpolys[f"{fir}.{i}"]
            return next((v for k, v in allpolys.items() if k.split(".", 1)[1] == i), d)
    polys = Polys()
    pos = {}       # position id -> callsign
    sect = []      # [line index of OWNER, bottom, top, owners]
    part, cur = None, None
    for i, l in enumerate(lines):
        if l.startswith("["):
            part = l.strip()
        elif part == "[POSITIONS]" and l.count(":") > 4 and not l.startswith(";"):
            t = l.split(":")
            pos[t[3]] = t[0]
        elif part == "[AIRSPACE]":
            m = re.match(r"SECTOR:[^:]*:(\d+):(\d+)", l)
            if m:
                cur = [None, int(m.group(1)), int(m.group(2)), []]
                sect.append(cur)
            elif l.startswith("OWNER:") and cur:
                cur[0], cur[3] = i, l.strip().split(":")[1:]
    k = lambda s: kind(pos.get(s[3][0], "")) if s[3] else ""

    def lies_in(s, want):
        p = interior(polys.get(s[3][0], []))
        if not p:
            return None
        best = None
        for c in sect:
            if c is s or not c[3] or k(c) != want or not (c[1] <= s[2] and c[2] > s[1]):
                continue
            pl = [q for q in polys.get(c[3][0], []) if inside(p, q)]
            if pl:
                key = (c[1], min(area(q) for q in pl))
                if best is None or key < best[0]:
                    best = (key, c)
        return best and best[1]

    def append(s, chain):
        s[3] += [o for o in chain if o not in s[3]]

    has_area = lambda s: any(kind(pos.get(o, "")) == "area" for o in s[3])
    # approach sectors first (towers then take their completed chains)
    for want in ("app", "twr"):
        for s in sect:
            if s[0] is None or k(s) != want or has_area(s):
                continue
            if want == "twr":
                a = lies_in(s, "app")
                if a:
                    append(s, a[3])
            if not has_area(s):
                a = lies_in(s, "area")
                if a:
                    append(s, a[3])
    n = 0
    for s in sect:
        if s[0] is not None:
            new = "OWNER:" + ":".join(s[3])
            if lines[s[0]].strip() != new:
                lines[s[0]] = new
                n += 1
    return n


def add_rv(lines, sct):
    rwys = []
    part = None
    for l in sct.splitlines():
        if l.startswith("["):
            part = l.strip()
        elif part == "[RUNWAY]":
            t = l.split()
            if len(t) >= 9 and re.fullmatch(r"[A-Z]{4}", t[8]):
                rwys += [(t[8], t[0]), (t[8], t[1])]
    have = {l.strip() for l in lines}
    add = [f"{kd}:{icao}:{r}:RV:" for icao, r in dict.fromkeys(rwys) for kd in ("SID", "STAR")]
    add = [a for a in add if a not in have]
    if not add:
        return 0
    i = next(n for n, l in enumerate(lines) if l.strip() == "[SIDSSTARS]") + 1
    while i < len(lines) and not lines[i].startswith("["):
        i += 1
    while i > 0 and not lines[i - 1].strip():   # before the blank line ending the section
        i -= 1
    lines[i:i] = add
    return len(add)


def main():
    polys = load_polys()
    for fir in FIRS:
        p = ROOT / "PRC" / fir / f"{fir}.ese"
        raw = p.read_bytes().decode(ENC)
        nl = "\r\n" if "\r\n" in raw else "\n"
        lines = raw.split(nl)
        sct = (ROOT / "PRC" / fir / f"{fir}.sct").read_bytes().decode(ENC, errors="replace")
        rv = add_rv(lines, sct)
        ow = fix_owners(lines, polys, fir)
        p.write_bytes(nl.join(lines).encode(ENC))
        print(f"{fir}: {rv} RV SID/STAR lines, {ow} OWNER lines completed")


if __name__ == "__main__":
    main()
