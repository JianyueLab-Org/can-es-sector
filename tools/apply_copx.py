"""Arrival coordination points (COPX) for the .ese files, from the arrival handover altitudes of the vatSys
maps (JurinasSector handover.txt: "ESBAG -10NM ARR 4500M"). Without COPX lines EuroScope and TopSky leave
the exit point, exit time, XFL and next-point columns of the lists empty. Run after build_es.py:

    python -X utf8 tools/apply_copx.py

For each handover point of an airport: the fix is the first word, the level the first metric level
(4500M -> 14800 ft). The "to" sector is the airport's APP sector at the fix (or just inside it, towards
the airport), the "from" sector the non-APP / TWR sector just outside it, both covering that level.
A handover between area sectors is taken when its text names both ("BJN>BJW1") and this FIR has them.
Old COPX / FIR_COPX lines are replaced, so running it twice changes nothing.
"""
import math
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FIRS = ["ZBPE", "ZGZU", "ZHWH", "ZJSA", "ZLHW", "ZPKM", "ZSHA", "ZWUQ", "ZYSH"]
ENC = "gbk"
COORD = re.compile(r"^COORD:([NS])(\d+)\.(\d+)\.([\d.]+):([EW])(\d+)\.(\d+)\.([\d.]+)")


def val(h, d, m, s):
    v = int(d) + int(m) / 60 + float(s) / 3600
    return -v if h in "SW" else v


def feet(metres):
    """metric level -> the flight level flown for it (China RVSM table), in feet"""
    if 8900 <= metres <= 12500:   # 300 m apart from FL291 on, 1000 ft each
        return 29100 + round((metres - 8900) / 300) * 1000
    return int(round(metres * 3.28084 / 100.0)) * 100


def inside(p, ring):
    lat, lon = p
    c = False
    for (a1, o1), (a2, o2) in zip(ring, ring[1:] + ring[:1]):
        if (a1 > lat) != (a2 > lat) and lon < (o2 - o1) * (lat - a1) / (a2 - a1) + o1:
            c = not c
    return c


def parse_ese(text):
    lines, sectors, cur = {}, [], None
    for l in text.splitlines():
        if l.startswith("SECTORLINE:"):
            cur = lines.setdefault(l.split(":", 1)[1].strip(), [])
        elif l.startswith("COORD:") and cur is not None:
            m = COORD.match(l)
            if m:
                cur.append((val(*m.group(1, 2, 3, 4)), val(*m.group(5, 6, 7, 8))))
        elif l.startswith("SECTOR:"):
            f = l.split(":")
            sectors.append({"name": f[1], "lo": int(f[2]), "hi": int(f[3]), "borders": []})
            cur = None
        elif l.startswith("OWNER:") and sectors:
            sectors[-1]["owner"] = l.split(":")[1].strip()
        elif l.startswith("BORDER:") and sectors:
            sectors[-1]["borders"] = [b for b in l.split(":")[1:] if b]
            cur = None
        elif not l.strip():
            cur = None
    for s in sectors:
        s["rings"] = [lines[b] for b in s["borders"] if len(lines.get(b, [])) >= 3]
    return sectors


def covering(sectors, p, level, want):
    hits = [s for s in sectors if want(s["name"]) and s["lo"] <= level <= s["hi"]
            and any(inside(p, r) for r in s["rings"])]
    return min(hits, key=lambda s: s["hi"] - s["lo"]) if hits else None  # the most specific


def toward(p, q, nm):
    """the point nm from p in the direction of q (flat, fine over a few NM)"""
    k = math.cos(math.radians(p[0]))
    dy, dx = (q[0] - p[0]) * 60, (q[1] - p[1]) * 60 * k
    n = math.hypot(dx, dy) or 1
    return (p[0] + dy / n * nm / 60, p[1] + dx / n * nm / 60 / k)


def named(sectors, p, ap, text):
    """[(from, to, level)] of the handovers that name their sectors ("ARR BJN>BJW1 8100/8900M"), when both are
    in this FIR: each one's part nearest to the fix, looked for outwards and towards the airport"""
    out = []
    for a, b, metres in re.findall(r"(\w+)>(\w+) (?:\d+/)?(\d{3,5})M\b", text):
        lvl = feet(int(metres))
        find = lambda who, sign: next((s for s in (
            covering([x for x in sectors if x["owner"] == who], toward(p, ap, sign * d) if d else p, lvl, lambda n: True)
            for d in (0, 3, 8, 15)) if s), None)
        frm, to = find(a, -1), find(b, 1)
        if frm and to and frm is not to:
            out.append((frm, to, lvl))
    return out


def main():
    hand = {}
    for l in (ROOT / "Data/Plugins/JurinasSector/handover.txt").read_text(encoding="utf-8").splitlines():
        f = l.split("\t")
        if len(f) >= 4 and f[0] == "H":
            lat, lon = map(float, f[2].split(","))
            hand.setdefault(f[1], []).append(((lat, lon), f[3]))
    apts = {}
    for l in (ROOT / "Data/Plugins/JurinasSector/points.txt").read_text(encoding="utf-8").splitlines():
        f = l.split("\t")
        if len(f) >= 5 and f[0] == "P" and f[1] == "A":
            apts[f[2]] = (float(f[3]), float(f[4]))
    total = 0
    for fir in FIRS:
        ese = ROOT / "PRC" / fir / f"{fir}.ese"
        raw = ese.read_bytes().decode(ENC)
        nl = "\r\n" if "\r\n" in raw else "\n"
        body = [l for l in raw.split(nl) if not l.startswith(("COPX:", "FIR_COPX:"))]
        sectors = parse_ese(raw.replace("\r\n", "\n"))
        out, seen = [], set()
        for icao, pts in sorted(hand.items()):
            if icao not in apts:
                continue
            # an airport may be served by another one's approach (ZBAD: ZBAA_APP, ZSPD: ZSSS_APP)
            app = lambda n: "_APP" in n
            for p, text in pts:
                fix = text.split()[0]
                m = re.search(r"(\d{3,5})M\b", text)
                if not m or not re.fullmatch(r"[A-Z0-9]{2,5}", fix):
                    continue
                lvl = feet(int(m.group(1)))
                # the APP sector at the fix or a little towards the airport; "from": a sector of another
                # unit a little outwards (an APP handing over to the next APP counts)
                ap = apts[icao]
                own = lambda n, i=icao: n.startswith(i + "_APP")
                to = next((t for want in (own, app) for t in (covering(sectors, toward(p, ap, d) if d else p, lvl, want)
                                                               for d in (0, 3, 8)) if t), None)
                if not to:   # between area sectors
                    for frm, to, lvl in named(sectors, p, ap, text):
                        if (fix, icao, frm["name"]) not in seen:
                            seen.add((fix, icao, frm["name"]))
                            out.append(f"COPX:*:*:{fix}:{icao}:*:{frm['name']}:{to['name']}:*:{lvl}:{fix}")
                    continue
                unit = to["name"].split("_APP")[0] + "_APP"
                other = lambda n, u=unit: not n.startswith(u) and "_TWR" not in n and "_GND" not in n
                frm = next((f for f in (covering(sectors, toward(p, ap, -d) if d else p, lvl, other) for d in (3, 8, 0)) if f), None)
                if not to or not frm or (fix, icao, frm["name"]) in seen:
                    continue
                seen.add((fix, icao, frm["name"]))
                out.append(f"COPX:*:*:{fix}:{icao}:*:{frm['name']}:{to['name']}:*:{lvl}:{fix}")
        # COPX lines go into [AIRSPACE], before the first SECTORLINE
        i = next(k for k, l in enumerate(body) if l.startswith("SECTORLINE:"))
        while i > 1 and not body[i - 1].strip() and not body[i - 2].strip():   # left by the lines replaced
            i -= 1
            del body[i]
        if out:
            body[i:i] = out + [""]
        ese.write_bytes(nl.join(body).encode(ENC))
        total += len(out)
        print(fir, len(out))
    print("COPX:", total)


if __name__ == "__main__":
    main()
