"""Build CAN-sector (EuroScope, VATSIM) from the vatSys sector.

Sources (paths overridable on the command line):
  --vatsys   G:/vatSys/my-sector                 vatSys profiles (maps, positions, labels, colours)
  --navdata  Documents/vatSys Files/NavData      public NavData 2612: resolves names to coordinates
  --ground   Downloads/ground.json               preferred ground layout (airports it covers)
  --style    Downloads/style.json                ground colours
  --charts   (optional) <ICAO>/*.pdf charts      procedure altitudes in the charted metres

Output (into --out, default: repository root):
  Data/Settings/Tag.txt, Symbology.txt, Profile.txt
  Data/Plugins/TopSky/TopSkySettings.txt, TopSkyAirspace.txt
  Data/Plugins/GRplugin/GRpluginSettings.txt, GRpluginStands.txt
  Data/Plugins/JurinasSector/ground/<ICAO>.xml, sectors.txt, handover.txt, procs.txt, apps.txt, alts.txt   (read by JurinasSector.dll)
  PRC/<FIR>/<FIR>.sct, <FIR>.ese and every prf; PRC/<FIR>/ACC, APP, TWR: the ASRs of that seat type

Not ported on purpose: vatSys plugins (the live ownership display is rewritten in JurinasSector).
"""
import argparse
import subprocess
import sys
import shutil
import collections
import functools
import hashlib
import json
import math
import os
import re
import xml.etree.ElementTree as ET
from pathlib import Path

HOME = Path(os.path.expanduser("~"))
HERE = Path(__file__).resolve().parent
ENC = "gbk"  # EuroScope reads sector files in the Windows ANSI code page

FIRS = ["ZBPE", "ZGZU", "ZHWH", "ZJSA", "ZLHW", "ZPKM", "ZSHA", "ZWUQ", "ZYSH"]
TAG_FAMILY = "CAN-sector"
FIRS_DIR = "PRC"  # the nine FIR folders sit in <out>/PRC (prfs reach Data\ and ipaddr.txt two levels up)
BOX = (0.0, 60.0, 60.0, 150.0)  # NavData entries kept: lat min/max, lon min/max


# ---------------------------------------------------------------- helpers
def dms(v, pos, neg, width):
    h = pos if v >= 0 else neg
    v = abs(v)
    d = int(v)
    m = int((v - d) * 60)
    s = round(((v - d) * 60 - m) * 60, 3)
    if s >= 60:
        s -= 60
        m += 1
    if m >= 60:
        m -= 60
        d += 1
    return f"{h}{d:0{width}d}.{m:02d}.{s:06.3f}"


def ll(p):
    return f"{dms(p[0], 'N', 'S', 3)} {dms(p[1], 'E', 'W', 3)}"


def ll_colon(p):
    return f"{dms(p[0], 'N', 'S', 3)}:{dms(p[1], 'E', 'W', 3)}"


PROC_LL = re.compile(r"^-?\d{1,3}\.\d{4,}$")
COORD = re.compile(r"^([+-])(\d+(?:\.\d+)?)([+-])(\d+(?:\.\d+)?)$")


def parse_coord(s):
    """vatSys '+400621.000+1131747.624' (DMS) or '+40.0725+116.5975' (decimal)."""
    m = COORD.match(s.strip())
    if not m:
        return None

    def part(sign, txt, degdigits):
        ip = txt.split(".")[0]
        if len(ip) > degdigits:  # DDMMSS[.sss]
            frac = txt[len(ip):]
            ip = ip.rjust(degdigits + 4, "0")
            d, mi, se = int(ip[:-4]), int(ip[-4:-2]), float(ip[-2:] + frac)
            v = d + mi / 60 + se / 3600
        else:
            v = float(txt)
        return -v if sign == "-" else v

    return (part(m.group(1), m.group(2), 2), part(m.group(3), m.group(4), 3))


def dist_km(a, b):
    la1, lo1, la2, lo2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    h = math.sin((la2 - la1) / 2) ** 2 + math.cos(la1) * math.cos(la2) * math.sin((lo2 - lo1) / 2) ** 2
    return 12742 * math.asin(min(1, math.sqrt(h)))


def bearing(a, b):
    la1, lo1, la2, lo2 = map(math.radians, (a[0], a[1], b[0], b[1]))
    y = math.sin(lo2 - lo1) * math.cos(la2)
    x = math.cos(la1) * math.sin(la2) - math.sin(la1) * math.cos(la2) * math.cos(lo2 - lo1)
    return math.degrees(math.atan2(y, x)) % 360


def es_colour(rgb):
    r, g, b = rgb[:3]
    return r + g * 256 + b * 65536


def blend(rgba, bg=(19, 21, 23)):
    if len(rgba) < 4:
        return tuple(rgba[:3])
    a = rgba[3] / 255
    return tuple(round(c * a + k * (1 - a)) for c, k in zip(rgba[:3], bg))


def ident(s):
    return re.sub(r"[^A-Za-z0-9_]", "_", s)


def clean_text(s):
    return s.replace(":", " ").replace("\\", "/").strip()


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode(ENC, errors="replace").replace(b"\n", b"\r\n"))


# ---------------------------------------------------------------- NavData
class NavData:
    def __init__(self, root: Path):
        self.root = root
        self.points = collections.defaultdict(list)  # name -> [(lat, lon, kind, freq)]
        self.airports = {}
        self.airways = collections.defaultdict(list)  # name -> [chain [(fix, lat, lon)]]
        self._load()

    @staticmethod
    def inbox(lat, lon):
        return BOX[0] <= lat <= BOX[1] and BOX[2] <= lon <= BOX[3]

    def _load(self):
        for line in open(self.root / "navs.txt", encoding="utf-8", errors="replace"):
            f = line.split()
            if len(f) < 6:
                continue
            try:
                lat, lon = float(f[2]), float(f[3])
            except ValueError:
                continue
            if self.inbox(lat, lon):
                self.points[f[0]].append((lat, lon, f[4], f[5]))
        for line in open(self.root / "ints.txt", encoding="utf-8", errors="replace"):
            f = line.split()
            if len(f) < 4:
                continue
            try:
                lat, lon = float(f[2]), float(f[3])
            except ValueError:
                continue
            if self.inbox(lat, lon):
                self.points[f[0]].append((lat, lon, "FIX", ""))
        for line in open(self.root / "apts.txt", encoding="utf-8", errors="replace"):
            f = line.split()
            if len(f) < 5:
                continue
            try:
                lat, lon = float(f[3]), float(f[4])
            except ValueError:
                continue
            if not self.inbox(lat, lon):
                continue
            rwys = []
            for r in f[5:]:
                p = r.split("_")
                if len(p) >= 5:
                    try:
                        rwys.append((p[0], float(p[2]), float(p[3]), int(p[4]), p[5] if len(p) > 5 else "---"))
                    except ValueError:
                        pass
            self.airports[f[0]] = dict(name=f[1].replace("_", " ").title(), elev=f[2], pos=(lat, lon), rwys=rwys)
        prev = None
        for line in open(self.root / "awys.txt", encoding="utf-8", errors="replace"):
            f = line.split()
            if len(f) < 5:
                continue
            name, seq = f[0], int(f[1])
            lat, lon = float(f[3]), float(f[4])
            if prev is None or prev[0] != name or seq <= prev[1]:
                self.airways[name].append([])
            self.airways[name][-1].append((f[2], lat, lon))
            prev = (name, seq)

    def resolve(self, name, ref, maxkm=900):
        cands = self.points.get(name)
        if not cands:
            if name in self.airports:
                p = self.airports[name]["pos"]
                return (p[0], p[1], "APT", "")
            return None
        best = min(cands, key=lambda c: dist_km(ref, c))
        return best if dist_km(ref, best) <= maxkm else None

    def conventional_stars(self):
        """{(icao, name)} of the STARs NavData marks "; Conventional" (stars.txt T lines)."""
        if not hasattr(self, "_conv"):
            self._conv, icao = set(), ""
            for line in open(self.root / "stars.txt", encoding="utf-8", errors="replace"):
                if line.startswith("["):
                    icao = line.strip()[1:-1]
                elif line.startswith("T ") and "; Conventional" in line:
                    self._conv.add((icao, line.split()[1]))
        return self._conv

    def airway_segment(self, a, awy, b, ref):
        best = None
        for chain in self.airways.get(awy, []):
            names = [c[0] for c in chain]
            if a in names and b in names:
                i, j = names.index(a), names.index(b)
                seg = chain[min(i, j):max(i, j) + 1]
                d = dist_km(ref, (seg[0][1], seg[0][2]))
                if best is None or d < best[0]:
                    best = (d, seg)
        return best[1] if best else None

    def procs(self, fname, icao):
        """{proc: {'rwys': [...], 'legs': [(fix, rwy, lat, lon)]}} for one airport."""
        out, cur = {}, False
        for line in open(self.root / fname, encoding="utf-8", errors="replace"):
            if line.startswith("["):
                if cur:
                    break
                cur = line.strip() == f"[{icao}]"
                continue
            if not cur or not line.strip():
                continue
            f = line.split()
            if f[0] == "T" and len(f) >= 3:
                out.setdefault(f[1], {"rwys": [], "legs": []})["rwys"] = f[3].split(",") if len(f) > 3 else []
            elif len(f) >= 6 and f[0] in out:
                # the first two adjacent decimals (32.500000 118.533333); a line may or may not have fields
                # after them, and the runway / altitude before them ("24") is a number too
                ll_ = next(((float(f[i]), float(f[i + 1])) for i in range(2, len(f) - 1)
                            if PROC_LL.match(f[i]) and PROC_LL.match(f[i + 1])), None)
                if ll_ is None:
                    continue
                lat, lon = ll_
                out[f[0]]["legs"].append((f[1], f[3], lat, lon))
        return out


# ---------------------------------------------------------------- sector model
class Sector:
    """Everything that goes into one FIR's .sct/.ese plus the ASR lines per vatSys map."""

    def __init__(self, fir):
        self.fir = fir
        self.colours = {}  # define name -> es colour
        self.vors, self.ndbs, self.fixes = {}, {}, {}
        self.same_name = set()  # (name, pos): other places of a name in fixes (MP1 of ZPPP and of ZUCK)
        self.airports, self.runways = {}, []
        self.artcc = collections.defaultdict(list)  # section -> [(name, a, b)]
        self.airways = {"HIGH": collections.defaultdict(list), "LOW": collections.defaultdict(list)}
        self.sids, self.stars = [], []  # (name, [(a, b)], colour)
        self.geo = collections.OrderedDict()  # name -> [(a, b, colour)]
        self.geostyle = {}  # name -> (width px, dashed) from the vatSys line (boundaries)
        self.regions = []  # (name, colour, [pts])
        self.freetext = collections.defaultdict(list)  # group -> [(p, text)]
        self.ftcol = {}  # free text group -> rgb of its vatSys map
        self.asr = collections.defaultdict(list)  # "folder/map name" -> ASR lines
        self.positions, self.sidsstars = [], []
        self.airspace = []  # ESE [AIRSPACE] lines: sector ownership as vatSys consolidates it

    def colour(self, name, rgb):
        key = "C_" + ident(name)
        self.colours[key] = es_colour(rgb)
        return key

    def add_point(self, name, r):
        lat, lon, kind, freq = r
        if kind == "VOR" or kind.startswith("VOR") or kind in ("DME", "TACAN", "VORTAC"):
            self.vors[name] = ((lat, lon), freq)
        elif kind == "NDB":
            self.ndbs[name] = ((lat, lon), freq)
        elif kind == "APT":
            pass
        else:
            old = self.fixes.get(name)
            if old and dist_km(old, (lat, lon)) > 1:
                self.same_name.add((name, old))
            self.fixes[name] = (lat, lon)

    def fix_points(self):
        """[(name, pos)] of every fix, each place of a name that several airports use"""
        return sorted(self.same_name | set(self.fixes.items()))


def lines_of(el):
    """Coordinates or names of a <Line>/<Infill>, as a list of tokens."""
    pts = [p.text.strip() for p in el.findall("Point") if p.text]
    if pts:
        return pts
    return [t for t in (el.text or "").replace("\n", "").split("/") if t.strip()]


class Builder:
    def __init__(self, args):
        self.a = args
        self.vs = Path(args.vatsys) / "Profiles"
        self.nav = NavData(Path(args.navdata))
        self.out = Path(args.out)
        self.style = json.load(open(args.style, encoding="utf-8"))
        self.ground = json.load(open(args.ground, encoding="utf-8"))["airports"]
        self.unresolved = collections.Counter()
        self.stands = []
        self.gnd, self.gbounds, self.live = {}, {}, []
        self.profiles = {}
        self.handover = []  # (icao, (lat, lon), text): arrival handover altitudes, drawn by the plugin
        self.procs = []  # (icao, name, runways, colour, polylines, labels): STARs, drawn by the plugin
        self.all_airports = set()
        self.report = []
        # public position list (callsign, frequency, English name) kept with the vatSys sector
        pub = sorted((Path(args.vatsys) / "sources").glob("vatprc-public-positions-*.json"))
        self.public_positions = {x["callsign"]: x for x in json.load(open(pub[-1], encoding="utf-8"))} if pub else {}

    # ------------------------------------------------------------ colours
    def vatsys_colours(self, fir):
        out = {}
        for c in ET.parse(self.vs / fir / "Colours.xml").getroot():
            name = c.findtext("Name") or c.get("id")
            out[name] = (int(c.findtext("R")), int(c.findtext("G")), int(c.findtext("B")))
        return out

    def style_rgb(self, sid, kind):
        lay = self.style["layers"].get(sid) or self.style["layers"].get("parking", {})  # e.g. pushback
        ref = lay.get(kind) or lay.get("fill") or lay.get("line") or lay.get("text")
        if ref is None:
            return None
        return blend(self.style["colors"][ref])

    def map_rgb(self, sec, cname, kind):
        if cname and cname.startswith("Ground_"):
            rgb = self.style_rgb(cname[7:], kind)
            if rgb:
                return rgb
        return sec.vcol.get(cname, (200, 200, 200))

    # ------------------------------------------------------------ resolve
    def pt(self, sec, tok, ref, maxkm=900):
        c = parse_coord(tok)
        if c:
            return c
        r = self.nav.resolve(tok.strip(), ref, maxkm)
        if r is None:
            self.unresolved[(sec.fir, tok.strip())] += 1
            return None
        sec.add_point(tok.strip(), r)
        return (r[0], r[1])

    # ------------------------------------------------------------ build one FIR
    def build_fir(self, fir):
        sec = Sector(fir)
        sec.vcol = self.vatsys_colours(fir)
        maps = self.vs / fir / "Maps"
        perim = ET.parse(maps / "ACC 区域" / "Base.xml").getroot().find("Map")
        pts = [parse_coord(t) for t in lines_of(perim.find("Line"))]
        sec.center = (sum(p[0] for p in pts) / len(pts), sum(p[1] for p in pts) / len(pts))

        self.do_acc(sec, maps)
        self.do_ad(sec, maps)
        self.do_boundaries(sec, maps)
        self.do_enr(sec, maps)
        self.do_live_sectors(sec)
        for d in sorted(p for p in maps.iterdir() if p.is_dir() and re.fullmatch(r"[A-Z]{4}", p.name)):
            self.do_airport_dir(sec, d)
        for d in sorted(p for p in maps.iterdir() if p.is_dir() and p.name.endswith(" PROC")):
            self.do_proc(sec, d)
        self.all_airports |= set(sec.airports)
        self.do_positions(sec)
        self.do_sidsstars(sec)
        self.write_sct(sec)
        self.write_ese(sec)
        self.write_map(sec)
        self.write_asr_prf(sec)
        return sec

    def do_acc(self, sec, maps):
        perim = ET.parse(maps / "ACC 区域" / "Base.xml").getroot()
        for m in perim:
            name = f"{sec.fir} FIR"
            key = f"ACC 区域/{m.get('Name')}"
            for ln in m.iter("Line"):
                self.add_poly(sec, "ARTCC", name, ln, sec.center)
            sec.asr[key].append(f"ARTCC boundary:{name}:")

    def do_boundaries(self, sec, maps):
        """Static sector lines and frequencies (ACC 区域 / TMA 终端 Boundaries.xml) as GEO and free text;
        the arrival handover altitudes (交接高度 · ICAO) go to handover.txt, for the COPX (apply_copx.py)."""
        for d in ("ACC 区域", "TMA 终端"):
            p = maps / d / "Boundaries.xml"
            if not p.exists():
                continue
            for m in ET.parse(p).getroot():
                n = m.get("Name") or ""
                key = f"{d}/{n}"
                if n.startswith("交接高度"):
                    if n.startswith(HANDOVER_ARR):
                        icao = n[len(HANDOVER_ARR):].strip()
                        ref = sec.airports.get(icao, {}).get("pos", sec.center)
                        for pnt in m.iter("Point"):
                            c = self.pt(sec, pnt.text or "", ref)
                            if c and pnt.get("Name"):
                                self.handover.append((icao, c, clean_text(pnt.get("Name"))))
                    continue
                name = BOUNDARY_NAMES.get(n) or n.replace(" 边界", " boundary")
                if m.find("Line") is not None:
                    col = sec.colour(name, sec.vcol.get(m.get("CustomColourName"), (150, 160, 170)))
                    # line style as in vatSys (APP/TWR and low sectors dashed); area boundaries always solid
                    ln0 = m.find("Line")
                    area = m.get("CustomColourName") in ("SectorBoundary", "AreaPerimeter", "SectorHigh")
                    dashed = ln0.get("Pattern") == "Dashed" and not area
                    sec.geostyle[name] = (round(max(1.0, float(ln0.get("Width") or 1) * 1.25), 2), dashed)
                    segs = sec.geo.setdefault(name, [])
                    for ln in m.iter("Line"):
                        pts = [self.pt(sec, t, sec.center) for t in lines_of(ln)]
                        segs += [(a, b, col) for a, b in zip(pts, pts[1:]) if a and b and a != b]
                    sec.asr[key].append(f"Geo:{name}:")
                # sector name / frequency labels (扇区频率 and those on the sector lines) are left out

    def add_poly(self, sec, section, name, el, ref):
        p = [self.pt(sec, t, ref) for t in lines_of(el)]
        for a, b in zip(p, p[1:]):
            if a and b:
                sec.artcc[section].append((name, a, b))

    def add_labels(self, sec, m, group, key, ref):
        sec.ftcol.setdefault(group, sec.vcol.get(m.get("CustomColourName") or "", sec.vcol.get("GenericText", (210, 210, 210))))
        n = 0
        for lab in m.iter("Label"):
            for p in lab.findall("Point"):
                txt = p.get("Name") or (p.text or "")
                c = self.pt(sec, p.text or "", ref)
                if c and txt.strip():
                    sec.freetext[group].append((c, clean_text(txt)))
                    n += 1
        if n:
            for t in sorted({t for _, t in sec.freetext[group]}):
                sec.asr[key].append(f"Free Text:{group}\\{t}:freetext")

    def do_ad(self, sec, maps):
        root = ET.parse(maps / "AD 机场" / "Base.xml").getroot()
        codes = {}
        for m in root:
            if m.get("Name") == "机场代码 · 全部":
                for p in m.iter("Point"):
                    codes[p.get("Name")] = parse_coord(p.text)
        main = set()
        for m in root:
            if m.get("Name") == "机场代码 · 主要":
                main = {p.get("Name") for p in m.iter("Point")}
        for icao, pos in sorted(codes.items()):
            apt = self.nav.airports.get(icao)
            sec.airports[icao] = dict(pos=apt["pos"] if apt else pos, name=apt["name"] if apt else icao)
            if not apt:
                continue
            for r, o in runway_pairs(icao, apt["rwys"]):
                sec.runways.append((r[0], o[0], r[3], o[3], (r[1], r[2]), (o[1], o[2]), icao, apt["name"]))
        sec.asr["AD 机场/机场"] += [f"Airports:{i}:symbol" for i in sorted(sec.airports)]
        sec.asr["AD 机场/机场代码 · 全部"] += [f"Airports:{i}:name" for i in sorted(sec.airports)]
        sec.asr["AD 机场/机场代码 · 主要"] += [f"Airports:{i}:name" for i in sorted(main)]
        sec.asr["AD 机场/跑道"] += [f"Runways:{r[6]} {r[0]}-{r[1]}:centerline" for r in sec.runways]
        # tower positions use these to show runway names
        for r in sec.runways:
            sec.asr[f"{r[6]}/塔台 · 跑道编号"].append(f"Runways:{r[6]} {r[0]}-{r[1]}:name")

    def do_enr(self, sec, maps):
        root = ET.parse(maps / "ENR 航路" / "Base.xml").getroot()
        for m in root:
            n = m.get("Name")
            key = f"ENR 航路/{n}"
            if n.startswith("航路 ·"):
                cat = "LOW" if "HJVW" in n else "HIGH"
                asrk = "Low airways" if cat == "LOW" else "High airways"
                names = set()
                for ln in m.iter("Line"):
                    for tok in lines_of(ln):
                        parts = tok.split(".")
                        if len(parts) != 3:
                            continue
                        seg = self.nav.airway_segment(parts[0], parts[1], parts[2], sec.center)
                        if not seg:
                            self.unresolved[(sec.fir, tok)] += 1
                            continue
                        for fx in seg:
                            r = self.nav.resolve(fx[0], (fx[1], fx[2]), 5)
                            if r:
                                sec.add_point(fx[0], r)
                        for a, b in zip(seg, seg[1:]):
                            sec.airways[cat][parts[1]].append(((a[1], a[2]), (b[1], b[2])))
                        names.add(parts[1])
                sec.asr[key] += [f"{asrk}:{x}:line" for x in sorted(names)]
            elif n in ("导航台", "航路点", "导航台识别码", "航路点名"):
                what = "symbol" if n in ("导航台", "航路点") else "name"
                for p in m.iter("Point"):
                    name = (p.get("Name") or p.text or "").strip()
                    r = self.nav.resolve(name, sec.center, 2500)
                    if not r:
                        self.unresolved[(sec.fir, name)] += 1
                        continue
                    sec.add_point(name, r)
                    kind = "VORs" if name in sec.vors else "NDBs" if name in sec.ndbs else "Fixes"
                    sec.asr[key].append(f"{kind}:{name}:{what}")
            elif n == "航路名":
                pass  # ES draws airway names itself: switch on "name" for an airway

    def do_airport_dir(self, sec, d):
        icao = d.name
        ref = sec.airports.get(icao, {}).get("pos", sec.center)
        if icao in self.ground:
            self.do_ground_json(sec, icao)
        for f in ("Tower.xml", "MVA.xml", "Ground.xml"):
            p = d / f
            if not p.exists():
                continue
            maps = list(ET.parse(p).getroot())
            maps.sort(key=lambda m: -int(m.get("Priority", "0")))
            if f == "Ground.xml":
                if icao not in self.ground:  # ground.json wins
                    self.ground_xml(sec, icao, maps, ref)
                    self.collect_stands(icao, maps)
                continue
            for m in maps:
                self.generic_map(sec, icao, m, ref)

    def generic_map(self, sec, icao, m, ref):
        n = m.get("Name")
        key = f"{icao}/{n}"
        short = short_name(n)
        name = f"{icao} {short}"
        cname = m.get("CustomColourName")
        has_infill = m.find("Infill") is not None
        if has_infill:
            col = sec.colour(f"{icao}_{short}_fill", self.map_rgb(sec, cname, "fill"))
            for inf in m.iter("Infill"):
                pts = [self.pt(sec, t, ref, 50) for t in lines_of(inf)]
                pts = [p for p in pts if p]
                if len(pts) >= 3:
                    sec.regions.append((name, col, pts))
            sec.asr[key].append(f"Regions:{name}:polygon")
        if m.find("Line") is not None:
            col = sec.colour(f"{icao}_{short}_line", self.map_rgb(sec, cname, "line"))
            segs = sec.geo.setdefault(name, [])
            for ln in m.iter("Line"):
                pts = [self.pt(sec, t, ref, 300) for t in lines_of(ln)]
                for a, b in zip(pts, pts[1:]):
                    if a and b:
                        segs.append((a, b, col))
            sec.asr[key].append(f"Geo:{name}:")
        if m.find("Label") is not None:
            self.add_labels(sec, m, name, key, ref)

    def collect_stands(self, icao, maps):
        for m in maps:
            if m.get("Name") == "地面 · 机位号":
                for p in m.iter("Point"):
                    c = parse_coord(p.text or "")
                    if c and p.get("Name"):
                        self.stands.append((icao, p.get("Name"), c))

    # ------------------------------------------------------------ ground map (drawn by JurinasSector.dll)
    def gstyle(self, sid):
        lay = self.style["layers"].get(sid) or self.style["layers"].get("parking", {})  # e.g. pushback
        col = {**self.style["colors"], **PALETTE}  # style.json colours as they are

        def c(ref):
            return hexcol(col[ref]) if ref in col else "-"
        text = "runway_ink" if sid == "border_runway" else lay.get("text")  # style.json: white on white
        return dict(fill=c(lay.get("fill")), line=c(lay.get("line")), text=c(text),
                    bg=c(lay.get("text-bg")), width=lay.get("line-width", 1.0), size=lay.get("font-size", 12.0),
                    dash=1 if lay.get("dash") else 0)

    def gadd(self, icao, kind, lod, sid, pts, text=""):
        if sid == "terminal":  # buildings show whenever the apron around them does
            lod = max(lod, LOD["apron"])
        g = self.gnd.setdefault(icao, [])
        st = self.gstyle(sid)
        line = ";".join(f"{p[0]:.6f},{p[1]:.6f}" for p in pts)
        if kind == "polygon" and st["fill"] != "-":
            outline = st["line"] if sid in OUTLINED else "-"
            g.append((ORDER.get(sid, 50), f"F\t{lod:g}\t{st['fill']}\t{outline}\t{line}"))
        elif kind == "line" and st["line"] != "-":
            g.append((60 + ORDER.get(sid, 0) / 100, f"L\t{lod:g}\t{st['line']}\t{st['width']:g}\t{st['dash']}\t{line}"))
        elif kind == "text" and st["text"] != "-":
            g.append((80 + ORDER.get(sid, 0) / 100, f"T\t{lod:g}\t{st['text']}\t{st['size']:g}\t{st['bg']}\t{line}\t{text}"))

    def do_ground_json(self, sec, icao):
        """ground.json: every airport entry carries all six airports, so clip by bounds."""
        a = self.ground[icao]
        b = a["bounds"]
        pad = 0.01

        def inside(p):
            return b[0] - pad <= p[0] <= b[2] + pad and b[1] - pad <= p[1] <= b[3] + pad
        for l in a["layers"]:
            sid, lod = l["style"], l["lod"][1]
            if l["kind"] in ("polygon", "line"):
                for g in l.get("geom", []):
                    if g and inside(g[0]) and (l["kind"] == "line" or len(g) >= 3):
                        self.gadd(icao, l["kind"], lod, sid, g)
            else:
                if not sid.startswith("text_") and sid != "border_runway":
                    sid = "text_" + sid  # holding_position / hot_spot names
                for i in l.get("items", []):
                    if inside(i["p"]) and i["t"].strip():
                        self.gadd(icao, "text", lod, sid, [i["p"]], clean_text(i["t"]))
                        if sid == "text_parking":
                            self.stands.append((icao, clean_text(i["t"]), tuple(i["p"])))
        self.gbounds[icao] = b

    def ground_xml(self, sec, icao, maps, ref):
        """vatSys Ground.xml: same styles, picked by the map's Ground_<style> colour name."""
        pts_all = []
        for m in maps:
            if "精选" in (m.get("Name") or ""):
                continue  # subset of the full taxiway-name map
            cname = m.get("CustomColourName") or ""
            sid = cname[7:] if cname.startswith("Ground_") else "ground"
            sid = {"holding": "holding_position", "hotspot": "hot_spot"}.get(sid, sid)
            lod = LOD.get(sid, 6)
            for inf in m.iter("Infill"):
                pts = [p for p in (parse_coord(t) for t in lines_of(inf)) if p]
                if len(pts) >= 3:
                    self.gadd(icao, "polygon", lod, sid, pts)
                    pts_all += pts
            for ln in m.iter("Line"):
                pts = [p for p in (parse_coord(t) for t in lines_of(ln)) if p]
                if len(pts) >= 2:
                    self.gadd(icao, "line", lod, sid, pts)
                    pts_all += pts
            for lab in m.iter("Label"):
                tsid = sid if sid.startswith("text_") else "text_" + sid
                for p in lab.findall("Point"):
                    c = parse_coord(p.text or "")
                    txt = (p.get("Name") or "").strip()
                    if c and txt:
                        self.gadd(icao, "text", LOD.get(tsid, 4), tsid if tsid in self.style["layers"] else "text_taxiway",
                                  [c], clean_text(txt))
                        pts_all.append(c)
        if pts_all:
            self.gbounds[icao] = [min(p[0] for p in pts_all), min(p[1] for p in pts_all),
                                  max(p[0] for p in pts_all), max(p[1] for p in pts_all)]

    def write_ground(self):
        o = []
        for icao in sorted(self.gnd):
            if icao not in self.gbounds:
                continue
            b = self.gbounds[icao]
            o.append(f"A\t{icao}\t{b[0]:.6f}\t{b[1]:.6f}\t{b[2]:.6f}\t{b[3]:.6f}")
            o += [l for _, l in sorted(self.gnd[icao], key=lambda x: x[0])]
        write_ground_xml(ground_extra(o), self.out / "Data" / "Plugins" / "JurinasSector")

    # ------------------------------------------------------------ live sectors (vatSys Sectors/Volumes)
    def do_live_sectors(self, sec):
        vroot = ET.parse(self.vs / sec.fir / "Volumes.xml").getroot()
        bounds = {b.get("Name"): [p for p in (parse_coord(t.strip()) for t in (b.text or "").split("/")) if p]
                  for b in vroot.iter("Boundary")}
        vols = {v.get("Name"): (v.findtext("Boundaries") or "").split(",") for v in vroot.iter("Volume")}
        limits = {v.get("Name"): (v.get("LowerLimit", "0"), v.get("UpperLimit", "99999")) for v in vroot.iter("Volume")}
        sroot = ET.parse(self.vs / sec.fir / "Sectors.xml").getroot()
        parent = {}
        for s in sroot:
            for child in (s.findtext("ResponsibleSectors") or "").split(","):
                if child and child != s.get("Name"):
                    parent.setdefault(child, s.get("Name"))
        volumes, holders = tower_volumes({
            s.get("Name"): (s.get("Callsign"), [v.strip() for v in (s.findtext("Volumes") or "").split(",")])
            for s in sroot})
        for tower, holder in holders.items():
            parent.setdefault(tower, holder)
        parent.update(approach_parents({s.get("Name"): (s.get("Callsign"), []) for s in sroot}, parent))
        for tower, split in split_towers({s.get("Name"): (s.get("Callsign"), []) for s in sroot}, volumes).items():
            parent.setdefault(tower, split)
        for s in sroot:
            name = s.get("Name")
            polys = []
            for v in volumes[name]:
                for bn in vols.get(v, []):
                    pts = bounds.get(bn.strip())
                    if pts and len(pts) >= 3 and pts not in polys:
                        polys.append(pts)
            fq = s.get("Frequency") or "0"
            par = f"{sec.fir}.{parent[name]}" if name in parent else "-"
            self.live.append(f"S\t{sec.fir}.{name}\t{s.get('Callsign') or '-'}\t{fq}\t{par}")
            self.live += ["B\t" + ";".join(f"{p[0]:.5f},{p[1]:.5f}" for p in poly) for poly in polys]
        # ESE ownership: a volume belongs to its sector, then to whoever lists that sector (vatSys
        # ResponsibleSectors), up the chain - so an unstaffed split falls to its parent like in vatSys
        staffed = {s.get("Name") for s in sroot if s.get("Callsign") and s.get("Frequency")}
        lines_done = set()
        for s in sroot:
            chain, cur = [], s.get("Name")
            while cur and cur not in chain:
                chain.append(cur)
                cur = parent.get(cur)
            owners = [c for c in chain if c in staffed]
            if not owners:
                continue
            for v in volumes[s.get("Name")]:
                if v not in vols:
                    continue
                borders = []
                for bn in vols[v]:
                    bn = bn.strip()
                    pts = bounds.get(bn)
                    if not pts or len(pts) < 3:
                        continue
                    ln = ident(bn)
                    if ln not in lines_done:
                        lines_done.add(ln)
                        ring = pts if pts[0] == pts[-1] else pts + pts[:1]
                        sec.airspace += [f"SECTORLINE:{ln}"] + [f"COORD:{ll_colon(q)}" for q in ring] + [""]
                    borders.append(ln)
                if borders:
                    lo, hi = limits[v]
                    sec.airspace += [f"SECTOR:{ident(v)}:{lo}:{hi}", "OWNER:" + ":".join(owners),
                                     "BORDER:" + ":".join(borders), ""]

    def do_proc(self, sec, d):
        icao = d.name.split()[0]
        ref = sec.airports.get(icao, {}).get("pos", sec.center)
        for m in ET.parse(d / "Procedures.xml").getroot():
            n = m.get("Name")
            kind, _, rest = n.partition(" · ")
            target = sec.sids if kind.startswith("SID") else sec.stars
            tag = kind.split()[0]
            name = f"{icao} {tag} {rest}"
            col = sec.colour(m.get("CustomColourName"), sec.vcol.get(m.get("CustomColourName"), (200, 200, 200)))
            segs, polys, toks = [], [], []
            for ln in m.iter("Line"):
                toks += lines_of(ln)
                pts = [self.pt(sec, t, ref, 400) for t in lines_of(ln)]
                segs += [(a, b) for a, b in zip(pts, pts[1:]) if a and b]
                polys += [[p for p in pts if p]] if all(pts) else [[a, b] for a, b in zip(pts, pts[1:]) if a and b]
            # vatSys sorts RNAV/CONV by the designator's shape, which misses e.g. ZSPD SASAN1 (RNAV
            # waypoints only); a "CONV" STAR without DME fixes (D202X) is taken as RNAV too
            rnav = kind == "STAR RNAV" or (kind == "STAR CONV" and not any(DME_FIX.fullmatch(t) for t in toks))
            # vatSys also files conventional STARs under RNAV (ZSNJ HFE21A): NavData's "; Conventional" wins
            if rnav and (icao, rest.split()[0] if rest.split() else rest) in self.nav.conventional_stars():
                rnav = False
            if segs and rnav:
                # RNAV STARs are drawn by the plugin for the active airports / arrival runways:
                # "STAR RNAV · AVBO6J 18L 18R 19"; conventional ones stay manual ([STAR] layers)
                words = rest.split()
                rwys = [w for w in words[1:] if re.fullmatch(r"\d{2}[LRC]?", w)]
                labels = []
                for lab in m.iter("Label"):
                    for p in lab.findall("Point"):
                        c = self.pt(sec, p.text or "", ref, 400)
                        if c and (p.get("Name") or "").strip():
                            labels.append((c, clean_text(p.get("Name"))))
                rgb = sec.vcol.get(m.get("CustomColourName"), (200, 200, 200))
                self.procs.append((icao, words[0] if words else rest, rwys, hexcol(rgb), polys, labels))
            if segs:
                target.append((name, segs, col))
                sec.asr[f"{d.name}/{n}"].append(f"{'Sids' if target is sec.sids else 'Stars'}:{name}:")

    # ------------------------------------------------------------ positions
    def do_positions(self, sec):
        sroot = ET.parse(self.vs / sec.fir / "Sectors.xml").getroot()
        proot = ET.parse(self.vs / sec.fir / "Positions.xml").getroot()
        vis = {}
        served = {}  # callsign -> the position serving it (ground window ZBAA serves ZBAA_GND, _DEL, _RMP...)
        sec.pos_groups = collections.defaultdict(list)
        # area seats: the vatSys auto-activation line becomes "Covering [NAME FREQ, ...]" with the
        # seat's own sector first and then every area split under it, as vatSys OnlineSectors writes it
        byname = {s.get("Name"): s for s in sroot}
        bycs = {}
        for s in sroot:
            bycs.setdefault(s.get("Callsign"), s)

        def covering(cs):
            top = bycs.get(cs)
            if top is None or not cs.endswith(("_CTR", "_FSS")):
                return ""
            out, todo = [], [top.get("Name")]
            while todo:
                n = todo.pop()
                s = byname.get(n)
                if s is None or n in out or not (s.get("Callsign") or "").endswith(("_CTR", "_FSS")):
                    continue
                out.append(n)
                todo += [x.strip() for x in (s.findtext("ResponsibleSectors") or "").split(",") if x.strip()]
            parts = []
            for n in [out[0]] + sorted(out[1:]):
                f = byname[n].get("Frequency")
                parts.append(f"{n} {float(f):.3f}" if f else n)
            return "Covering [" + ", ".join(parts) + "]"

        for g in proot:
            for p in g:
                mv = p.find("ManualVisibility")
                vis[p.get("Name")] = [parse_coord(x.text) for x in mv] if mv is not None else []
                # one ControllerInfo per logon callsign; one without a callsign is the position's own
                for ci in p.findall("ControllerInfo"):
                    cs = ci.get("Callsign") or p.get("Name")
                    # the vatSys auto-activation marker: the covered sectors on area seats, else dropped
                    cov = covering(cs)
                    info = [(cov if "DO NOT TOUCH" in (l.text or "") else l.text or "") for l in ci.findall("Line")]
                    info = [l for l in info if l][:1]  # only the first INFO line (the station name)
                    self.profiles.setdefault(cs, info)
                    served.setdefault(cs, p)
                sec.pos_groups[g.get("Name")].append(p)
        seen = set()
        for s in sroot:
            cs, fq = s.get("Callsign"), s.get("Frequency")
            if not cs or not fq or cs in seen:
                continue
            seen.add(cs)
            self.profiles.setdefault(cs, [])
            if not self.profiles[cs]:
                self.profiles[cs] = [s.get("FullName") or cs]
            parts = cs.split("_")
            prefix, suffix = parts[0], parts[-1]
            middle = "_".join(parts[1:-1]) or "-"
            v = "".join(f":{ll_colon(p)}" for p in (vis.get(cs) or [])[:4] if p)
            sec.positions.append(f"{cs}:{s.get('FullName')}:{fq}:{s.get('Name')}:{middle}:{prefix}:{suffix}:-:-:0101:6777{v}")
        # logon callsigns served from a position but without a sector of their own (ground, delivery,
        # apron, split towers): frequency and name from the public position list
        ids = {l.split(":")[3] for l in sec.positions}
        for cs, p in served.items():
            if "_" not in cs or cs in seen:
                continue
            pub = self.public_positions.get(cs)
            if not pub:
                self.report.append(f"{sec.fir}: {cs} has ControllerInfo but no frequency, not listed")
                continue
            seen.add(cs)
            parts = cs.split("_")
            prefix, suffix = parts[0], parts[-1]
            middle = "_".join(parts[1:-1]) or "-"
            ident = next(i for i in (prefix[2:] + middle.replace("-", "") + suffix[0], prefix + middle.replace("-", "") + suffix[0],
                                     cs.replace("_", "")) if i not in ids)
            ids.add(ident)
            pts = [x for x in (vis.get(p.get("Name")) or []) if x][:4]
            if not pts and prefix in sec.airports:
                pts = [sec.airports[prefix]["pos"]]
            v = "".join(f":{ll_colon(x)}" for x in pts)
            name = pub.get("callsign_en") or cs
            sec.positions.append(f"{cs}:{name}:{pub['frequency']:.3f}:{ident}:{middle}:{prefix}:{suffix}:-:-:0101:6777{v}")
            if not self.profiles.get(cs):
                self.profiles[cs] = [name]
        atis = ET.parse(self.vs / sec.fir / "ATIS.xml").getroot()
        for f in atis.iter("Frequency"):
            icao = f.get("Airport")
            name = sec.airports.get(icao, {}).get("name", icao)
            sec.positions.append(f"{icao}_ATIS:{name} ATIS:{f.get('Frequency')}:{icao}A:-:{icao}:ATIS:-:-::")
            self.profiles.setdefault(f"{icao}_ATIS", [f"{name} Information"])  # its INFO line: the station
            if icao in DEPARTURE_ATIS:
                sec.positions.append(f"{icao}_D_ATIS:{name} Departure ATIS:{DEPARTURE_ATIS[icao]}:{icao}D:D:{icao}:ATIS:-:-::")
                self.profiles.setdefault(f"{icao}_D_ATIS", [f"{name} Departure Information"])

    def do_sidsstars(self, sec):
        root = ET.parse(self.vs / sec.fir / "Airspace.xml").getroot()
        for apt in root.iter("Airport"):
            icao = apt.get("Name")
            ref = sec.airports.get(icao, {}).get("pos", sec.center)
            for kind, fname in (("SID", "sids.txt"), ("STAR", "stars.txt")):
                procs = self.nav.procs(fname, icao)
                for rw in apt.findall("Runway"):
                    rwy = rw.get("DataRunway") or rw.get("Name")
                    pats = [re.compile(e.get("Name")) for e in rw.findall(kind)]
                    for pname in sorted(procs):
                        if not any(p.match(pname) for p in pats):
                            continue
                        legs = [l for l in procs[pname]["legs"] if l[1] in (rwy, "---")]
                        route = []
                        for fx, _, lat, lon in legs:
                            if "/" in fx or fx.startswith("(") or not re.fullmatch(r"[A-Z0-9]{2,6}", fx):
                                continue
                            if fx.startswith(("RW", "DE")) and rwy in fx:
                                continue
                            r = self.nav.resolve(fx, (lat, lon), 2)
                            # procedure-only points (e.g. D001T DME fixes) take the leg's own coordinates
                            sec.add_point(fx, r or (lat, lon, "FIX", ""))
                            if not route or route[-1] != fx:
                                route.append(fx)
                        if route:
                            sec.sidsstars.append(f"{kind}:{icao}:{rw.get('Name')}:{pname}:{' '.join(route)}")

    # ------------------------------------------------------------ writers
    def magvar(self, sec):
        vals = []
        for r in sec.runways:
            tru = bearing(r[4], r[5])
            vals.append(((tru - r[2] + 180) % 360) - 180)
        return -sum(vals) / len(vals) if vals else 0.0

    def write_sct(self, sec):
        o = [";CAN-sector (CeruleanAvi, https://ceruleanavi.net/) - generated by tools/build_es.py",
             ";Navigation coordinates from public NavData AIRAC 2612. Simulator use only.", ""]
        for k, v in sorted(sec.colours.items()):
            o.append(f"#define {k} {v}")
        apt0 = next(iter(sorted(sec.airports)), "ZZZZ")
        c = sec.center
        o += ["", "[INFO]", f"CAN-sector {sec.fir} AIRAC 2612", f"{sec.fir}_CTR", apt0,
              dms(c[0], "N", "S", 3), dms(c[1], "E", "W", 3), "60", f"{60 * math.cos(math.radians(c[0])):.0f}",
              f"{self.magvar(sec):.1f}", "1", ""]
        o.append("[VOR]")
        o += [f"{n} {f} {ll(p)}" for n, (p, f) in sorted(sec.vors.items())]
        o += ["", "[NDB]"]
        o += [f"{n} {f} {ll(p)}" for n, (p, f) in sorted(sec.ndbs.items())]
        o += ["", "[FIXES]"]
        o += [f"{n} {ll(p)}" for n, p in sec.fix_points() if n not in sec.vors and n not in sec.ndbs]
        # every NavData airway in BOX: EuroScope expands a flight plan's airways only from the sector file,
        # and the vatSys maps draw just the FIR's own. The sector file draws nothing (JurinasSector does),
        # so these add no lines on screen
        have = {(n, ll(p)) for n, p in sec.fix_points()} | {(n, ll(p)) for n, (p, _) in
                                                             list(sec.vors.items()) + list(sec.ndbs.items())}
        route_fixes, route_awys = {}, collections.defaultdict(list)
        for n, chains in self.nav.airways.items():
            for chain in chains:
                for a, b in zip(chain, chain[1:]):
                    if not (NavData.inbox(a[1], a[2]) and NavData.inbox(b[1], b[2])):
                        continue
                    route_awys[n].append(((a[1], a[2]), (b[1], b[2])))
                    for f in (a, b):
                        k = (f[0], ll((f[1], f[2])))
                        if k not in have:
                            route_fixes[k] = None
        o += [f"{n} {p}" for n, p in sorted(route_fixes)]
        o += ["", "[AIRPORT]"]
        o += [f"{i} 000.000 {ll(a['pos'])} D" for i, a in sorted(sec.airports.items())]
        o += ["", "[RUNWAY]"]
        o += [f"{r[0]} {r[1]} {r[2]:03d} {r[3]:03d} {ll(r[4])} {ll(r[5])} {r[6]} {r[7]}" for r in sec.runways]
        for section in ("ARTCC", "ARTCC HIGH", "ARTCC LOW"):
            o += ["", f"[{section}]"]
            o += [f"{n} {ll(a)} {ll(b)}" for n, a, b in sec.artcc[section]]
        for cat in ("HIGH", "LOW"):
            o += ["", f"[{cat} AIRWAY]"]
            awys = {n: list(s) for n, s in sec.airways[cat].items()}
            if cat == "HIGH":
                for n, segs in route_awys.items():
                    awys.setdefault(n, []).extend(segs)
            for n, segs in sorted(awys.items()):
                seen = set()
                for a, b in segs:
                    k = (ll(a), ll(b))
                    if k in seen or k[::-1] in seen:
                        continue
                    seen.add(k)
                    o.append(f"{n} {k[0]} {k[1]}")
        # procedure drawings, GEO, regions and free text are drawn by JurinasSector (maps/<FIR>.txt):
        # EuroScope keeps only what it works with (fixes, navaids, airports, runways, airways)
        o += ["", "[SID]", "", "[STAR]", "", "[GEO]", "", "[REGIONS]", "", "[LABELS]", ""]
        write(self.out / FIRS_DIR / sec.fir / f"{sec.fir}.sct", "\n".join(o))

    def write_ese(self, sec):
        o = [";CAN-sector (CeruleanAvi, https://ceruleanavi.net/) - generated by tools/build_es.py", "", "[POSITIONS]"]
        o += sec.positions
        o += ["", "[SIDSSTARS]"] + sec.sidsstars
        o += ["", "[AIRSPACE]"] + sector_order(sec.airspace)  # free text is drawn by JurinasSector
        write(self.out / FIRS_DIR / sec.fir / f"{sec.fir}.ese", "\n".join(o) + "\n")

    # ------------------------------------------------------------ map layers drawn by the plugin
    def write_map(self, sec):
        """maps/<FIR>.txt: every vatSys map as a layer of the JurinasSector renderer (the ASR keeps only
        which layers a seat opens). Points are offsets from the R reference, so floats keep them exact.
          R lat lon | Y layer | L colour width dash pts | F colour pts | T colour size pt text | S sym colour pt"""
        v = sec.vcol
        ref = sec.center

        def hx(rgb, a=255):
            return "".join(f"{x:02X}" for x in (list(rgb[:3]) + [a]))

        def es_rgb(key):
            c = sec.colours.get(key, 0xC8C8C8)
            return (c & 255, (c >> 8) & 255, (c >> 16) & 255)

        def pts(seq):
            return ";".join(f"{p[0] - ref[0]:.6f},{p[1] - ref[1]:.6f}" for p in seq)

        def chains(segs):
            """segments to polylines, joining a segment that starts where the last one ended"""
            out = []
            for a, b in segs:
                if out and out[-1][-1] == a:
                    out[-1].append(b)
                else:
                    out.append([a, b])
            return out

        artcc = collections.defaultdict(list)
        for section, items in sec.artcc.items():
            for n, a, b in items:
                artcc[n].append((a, b))
        regions = collections.defaultdict(list)
        for n, col, p in sec.regions:
            regions[n].append((col, p))
        ftext = collections.defaultdict(list)
        for g, items in sec.freetext.items():
            for p, t in items:
                ftext[(g, t)].append(p)
        rwys = {f"{r[6]} {r[0]}-{r[1]}": r for r in sec.runways}
        procs = {n: (segs, col) for n, segs, col in sec.sids + sec.stars}
        LINE = {"High airways": ("HIGH", "AirwayMain"), "Low airways": ("LOW", "AirwayLine")}
        SYM = {"Fixes": ("f", "FixMark"), "VORs": ("v", "NavaidMark"), "NDBs": ("n", "NavaidMark"),
               "Airports": ("a", "AirportMark")}

        o = [f"R\t{ref[0]:.6f}\t{ref[1]:.6f}"]
        for key, lines in sec.asr.items():
            body = []
            for l in dict.fromkeys(lines):
                kind, _, rest = l.partition(":")
                name, _, attr = rest.rpartition(":")
                if kind == "ARTCC boundary":
                    body += [f"L\t{hx(v.get('AreaPerimeter', (150, 160, 170)))}\t1.6\t0\t{pts(c)}" for c in chains(artcc[name])]
                elif kind in LINE:
                    cat, cn = LINE[kind]
                    body += [f"L\t{hx(v.get(cn, (90, 100, 110)))}\t1\t0\t{pts(c)}" for c in chains(sec.airways[cat][name])]
                elif kind == "Geo":
                    by = collections.defaultdict(list)
                    for a, b, col in sec.geo.get(name, []):
                        by[col].append((a, b))
                    w, dashed = sec.geostyle.get(name, (1, False))
                    for col, segs in by.items():
                        body += [f"L\t{hx(es_rgb(col))}\t{w:g}\t{int(dashed)}\t{pts(c)}" for c in chains(segs)]
                elif kind == "Regions":
                    body += [f"F\t{hx(es_rgb(col))}\t{pts(p)}" for col, p in regions[name]]
                elif kind == "Free Text":
                    g, _, t = name.partition("\\")
                    body += [f"T\t{hx(sec.ftcol.get(g, (210, 210, 210)))}\t11\t{pts([p])}\t{t}" for p in ftext[(g, t)]]
                elif kind in SYM:
                    sym, cn = SYM[kind]
                    p = sec.fixes.get(name) or (sec.vors.get(name) or sec.ndbs.get(name) or (None,))[0] \
                        or sec.airports.get(name, {}).get("pos")
                    if not p:
                        continue
                    if attr == "symbol":
                        body.append(f"S\t{sym}\t{hx(v.get(cn, (110, 120, 130)))}\t{pts([p])}")
                    elif attr == "name":
                        body.append(f"T\t{hx(v.get(cn.replace('Mark', 'Text'), (150, 160, 170)))}\t10.5\t{pts([p])}\t{name}")
                elif kind == "Runways" and name in rwys:
                    r = rwys[name]
                    col = hx(v.get("RunwayMark", (230, 230, 236)))
                    body += [f"T\t{col}\t11\t{pts([r[4]])}\t{r[0]}", f"T\t{col}\t11\t{pts([r[5]])}\t{r[1]}"]
                elif kind in ("Sids", "Stars") and name in procs:
                    segs, col = procs[name]
                    body += [f"L\t{hx(es_rgb(col))}\t1.2\t0\t{pts(c)}" for c in chains(segs)]
            # one label per text and place: a runway number can come both from the vatSys tower map's
            # text and from the runway list (the two are within a few hundred metres)
            kept, seen_t = [], collections.defaultdict(list)
            for l in body:
                if l.startswith("T\t"):
                    f = l.split("\t")
                    la, lo = map(float, f[3].split(";")[0].split(","))
                    if any(abs(la - a) < 0.03 and abs(lo - b) < 0.03 for a, b in seen_t[f[4]]):
                        continue
                    seen_t[f[4]].append((la, lo))
                kept.append(l)
            body = kept
            if body:
                o.append(f"Y\t{layer_id(key)}\t{key}\t{menu_path(key)}")
                o += body
        p = self.out / "Data" / "Plugins" / "JurinasSector" / "maps" / f"{sec.fir}.txt"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text("\n".join(o) + "\n", encoding="utf-8")

    def asr_lines(self, sec, maps):
        out = []
        for m in maps:
            lines = sec.asr.get(m, [])
            for l in lines:
                if "/" in l and l in sec.asr:  # indirection (ground.json default set)
                    out += sec.asr[l]
                else:
                    out.append(l)
        return list(dict.fromkeys(out))

    # An ASR, and its copy in Data/Reset: reset.bat puts the copies back where EuroScope saved over them
    # (the release has no tools/ to build them again)
    def write_reset(self, fir, kind, fn, text):
        write(self.out / FIRS_DIR / fir / kind / fn, text)
        write(self.out / "Data" / "Reset" / FIRS_DIR / fir / kind / fn, text)

    def write_asr_prf(self, sec):
        fir = sec.fir
        # a screen is either radar (ACC, APP) or Ground Radar (GR); the TWR folder of the earlier layout goes
        for base in (self.out / FIRS_DIR / fir, self.out / "Data" / "Reset" / FIRS_DIR / fir):
            shutil.rmtree(base / "TWR", ignore_errors=True)
        groups = {"ACC": [], "APP": collections.defaultdict(list), "GR": collections.defaultdict(list)}
        for gname, plist in sec.pos_groups.items():
            for p in plist:
                maps = [x.get("Name") for x in p.iter("Map")]
                center = parse_coord(p.get("DefaultCenter")) or sec.center
                rng = float(p.get("DefaultRange", "100"))
                if p.get("Type") == "ASMGCS":
                    pass  # no ground windows: an airport's GR screen is its tower seat's (<ICAO>_GR)
                else:
                    # the map is drawn by JurinasSector: the ASR names the FIR and the layers to open
                    area = p.get("Name", "").endswith(("_CTR", "_FSS"))
                    # area seats also show every airport's runways (not the ground map with its taxiways)
                    rwys = [k for k in sec.asr if k.endswith(RUNWAY_SURFACE)] if area else []
                    layers = [m for m in dict.fromkeys(maps + [ALWAYS] + rwys) if sec.asr.get(m)]
                    lines = [f"PLUGIN:JurinasSector:JurinasFir:{fir}",
                             f"PLUGIN:JurinasSector:JurinasLayers:{' '.join(layer_id(m) for m in layers)}"]
                    # ground map on every screen, area seats too (the plugin draws it below 80 NM)
                    lines.append("PLUGIN:JurinasSector:JurinasGround:1")
                    cs = p.get("Name")
                    kind = "ACC" if cs.endswith(("_CTR", "_FSS")) else "APP" if cs.endswith(("_APP", "_DEP")) else "GR"
                    if kind == "GR":
                        # tower seats are GR screens, named without the facility (ZBAA_TWR -> ZBAA_GR,
                        # ZBAA_E_TWR -> ZBAA_E_GR): the GR plugin's labels on the ground, traffic within
                        # 10 NM, and JurinasSector's final approach inset (bottom right) for this airport
                        fn = f"{cs.rsplit('_', 1)[0]}_GR.asr"
                        icao = cs[:4]
                        # opens on the airport (its ground map), not on the vatSys tower range: the
                        # ground layers only draw below 30 NM of view
                        b = self.gbounds.get(icao)
                        if b:
                            center = ((b[0] + b[2]) / 2, (b[1] + b[3]) / 2)
                            rng = max((b[2] - b[0]) * 60, (b[3] - b[1]) * 60 * math.cos(math.radians(center[0])), 1.5) * 1.1
                        elif icao in sec.airports:
                            center, rng = sec.airports[icao]["pos"], 3
                        self.write_reset(fir, kind, fn, asr_text(
                            fn, lines + [f"PLUGIN:JurinasSector:JurinasFinal:{icao}"], center, rng, ground=icao,
                            radius=10, elev=self.nav.airports.get(icao, {}).get("elev", "0"),
                            rotation=gr_rotation(sec.runways, icao)))
                    else:
                        fn = f"{cs}.asr"
                        self.write_reset(fir, kind, fn, asr_text(fn, lines, center, rng))
                    if kind == "ACC":
                        groups["ACC"].append(fn)
                    else:
                        groups[kind][cs[:4]].append(fn)
        # only 9 fast keys: main sectors first, numbered splits after (all ASRs stay openable via File)
        acc = sorted(groups["ACC"], key=lambda f: (bool(re.search(r"\d", f)), f.count("_"), f))
        # one prf per FIR, <FIR>/<FIR>.prf; the ASRs in <FIR>/ACC, <FIR>/APP, <FIR>/GR by screen type.
        # The 9 fast keys: the main area seat, the main airport's APP and tower GR, then
        # the other main area seats (<ICAO>_CTR only) and APPs. Every other ASR opens with File > Open.
        app = {i: sorted(f, key=lambda f: (f != f"{i}_APP.asr", f)) for i, f in groups["APP"].items()}
        twr = {i: f for i, f in groups["GR"].items()}
        # "main" = the airport with the most seats (ZBAA, ZSPD...) and the area with the most splits
        main = max(set(app) | set(twr), key=lambda i: (len(app.get(i, [])) + len(twr.get(i, [])), i), default="")
        top = max(acc, key=lambda f: (sum(g.startswith(f[:4]) for g in acc), f[:4] == main[:4], -len(f)), default=None)
        acc = sorted(acc, key=lambda f: (f[:4] != (top or "")[:4], bool(re.search(r"\d", f)), f.count("_"), f))
        keys = [f"ACC\\{f}" for f in acc[:1]]
        keys += [f"APP\\{f}" for f in app.get(main, [])[:1]]
        keys += [f"GR\\{f}" for f in (f"{main}_GR.asr",) if f in twr.get(main, [])]
        keys += [f"ACC\\{f}" for f in acc[1:] if MAIN_AREA.fullmatch(f)]
        keys += [f"APP\\{f[0]}" for i, f in app.items() if i != main and f]
        f = self.out / FIRS_DIR / fir / f"{fir}.prf"
        # what EuroScope saved into the prfs of the earlier layouts (session, ATIS) is carried over
        olds = [f, self.out / fir / f"{fir}.prf", self.out / FIRS_DIR / fir / f"{fir}_ACC.prf",
                self.out / FIRS_DIR / fir / "ACC" / f"{fir}_ACC.prf"]
        old = next((t for t in map(read_old, olds) if t), "")
        weight = collections.Counter(c[:4] for c in self.profiles if "_" in c and not c.endswith("_ATIS"))
        recent = recent_asrs(groups["ACC"], app, twr, top, weight)
        write(f, prf_text(fir, list(dict.fromkeys(keys)), twr=True, old=old, recent=recent))
        write(self.out / "Data" / "Reset" / FIRS_DIR / fir / f.name,
              prf_text(fir, list(dict.fromkeys(keys)), twr=True, recent=recent))
        for p in list((self.out / FIRS_DIR / fir).glob("*.prf")) + list((self.out / FIRS_DIR / fir).glob("*/*.prf")):
            if p != f:
                p.unlink()
        shutil.rmtree(self.out / FIRS_DIR / fir / "ASRs", ignore_errors=True)  # the first layout

    # ------------------------------------------------------------ shared files
    def write_shared(self):
        col = self.vatsys_colours("ZBPE")
        # one background everywhere, pure black: EuroScope fills the area a drag uncovers with black
        # until it redraws, and the plugin marks the own airspace itself (no active-sector infill)
        col.update({k: (0, 0, 0) for k in BACKGROUNDS})
        (self.out / "Data" / "Plugins" / "JurinasSector" / "colours.txt").unlink(missing_ok=True)  # plugin defaults
        write(self.out / "Data" / "Settings" / "Tag.txt", build_tags())
        write(self.out / "Data" / "Settings" / "General.txt", (HERE / "templates" / "General.txt").read_text(encoding="utf-8"))
        for fir in self.a.fir:
            write(self.out / "Data" / "Settings" / "Voice" / f"{fir}.txt", voice_text(self.vs / fir / "Sectors.xml"))
        write(self.out / "Data" / "Settings" / "Symbology.txt", build_symbology(col))
        write(self.out / "Data" / "Plugins" / "TopSky" / "TopSkySettings.txt", topsky_settings(col))
        write(self.out / "Data" / "Plugins" / "GRplugin" / "GRpluginSettings.txt", GR_SETTINGS + gr_colours(col))
        st = [";Ground Radar plugin stands - CAN-sector"]
        for icao, name, p in sorted(set(self.stands)):
            nm = re.sub(r"[^A-Za-z0-9]", "", name)
            if nm:
                st += [f"STAND:{icao}:{nm}:{dms(p[0], 'N', 'S', 3)}:{dms(p[1], 'E', 'W', 3)}:30"]
        write(self.out / "Data" / "Plugins" / "GRplugin" / "GRpluginStands.txt", "\n".join(st) + "\n")
        write(self.out / "Data" / "Plugins" / "TopSky" / "TopSkyAirspace.txt", self.topsky_airspace())
        write(self.out / "Data" / "Settings" / "Profile.txt", self.profile_text())
        self.write_ground()
        hand = self.out / "Data" / "Plugins" / "JurinasSector" / "handover.txt"
        hand.write_text("# arrival handover altitudes (vatSys 交接高度; read by tools/apply_copx.py for the COPX): H icao lat,lon text\n"
                        + "".join(f"H\t{i}\t{c[0]:.6f},{c[1]:.6f}\t{t}\n" for i, c, t in dict.fromkeys(self.handover)),
                        encoding="utf-8")
        o = ["# JurinasSector STARs, shown for the runways active for arrival",
             "# P icao name runways colour | L lat,lon;... | X lat,lon text"]
        seen = set()
        for icao, name, rwys, col, polys, labels in self.procs:
            if (icao, name, tuple(rwys)) in seen:  # an airport listed in two FIRs
                continue
            seen.add((icao, name, tuple(rwys)))
            o.append(f"P\t{icao}\t{name}\t{' '.join(rwys) or '-'}\t{col}")
            o += ["L\t" + ";".join(f"{p[0]:.6f},{p[1]:.6f}" for p in pl) for pl in polys if len(pl) >= 2]
            o += [f"X\t{c[0]:.6f},{c[1]:.6f}\t{t}" for c, t in labels]
        (self.out / "Data" / "Plugins" / "JurinasSector" / "procs.txt").write_text("\n".join(o) + "\n", encoding="utf-8")
        (self.out / "Data" / "Plugins" / "JurinasSector" / "apps.txt").write_text(
            approaches_text(Path(self.a.navdata) / "apps.txt", {p[0] for p in self.procs}), encoding="utf-8")
        (self.out / "Data" / "Plugins" / "JurinasSector" / "alts.txt").write_text(
            star_alts_text(Path(self.a.navdata) / "stars.txt", {p[0] for p in self.procs}), encoding="utf-8")
        live = self.out / "Data" / "Plugins" / "JurinasSector" / "sectors.txt"
        live.write_text("# JurinasSector live sectors: S id callsign MHz parent | B lat,lon;...\n"
                        + "\n".join(self.live) + "\n", encoding="utf-8")
        # default windows (lists, controller and METAR lists) as in the reference ES package
        ref = Path(self.a.plugins_from) / "data" / "Settings"
        if (ref / "Lists.txt").exists():
            write(self.out / "Data" / "Settings" / "Lists.txt", lists_text(ref / "Lists.txt"))
        if (ref / "Layout.txt").exists():
            write(self.out / "Data" / "Settings" / "Layout.txt", (ref / "Layout.txt").read_text(encoding="utf-8", errors="replace")
                  .replace("m_ConnectSILtoTOP:0", "m_ConnectSILtoTOP:1"))  # as General.txt
        self.copy_binaries()
        # vATIS profiles of the vatSys sector (vATIS -> Profiles -> Import); vATIS runs beside any client
        vat = self.vs.parent / "vatis"
        if vat.is_dir():
            dst = self.out / "ATIS"
            dst.mkdir(exist_ok=True)
            for f in vat.iterdir():
                if f.is_file():
                    shutil.copy2(f, dst / f.name)

    def profile_text(self):
        """Connect-dialog callsign list; ATIS2-4 are the INFO lines (vatSys ControllerInfo)."""
        o = ["PROFILE", "PROFILE:****_OBS:300:0", "ATIS2:Observing"]
        for cs in sorted(c for c in self.profiles if "_" in c):  # ASMGCS windows are named by airport
            fac, rng = FACILITY.get(cs.rsplit("_", 1)[-1], (0, 300))
            o.append(f"PROFILE:{cs}:{rng}:{fac}")
            o += [f"ATIS{i}:{clean_text(t)}" for i, t in enumerate(self.profiles[cs], 2)]
        return "\n".join(o) + "\n"

    def topsky_airspace(self):
        """Metric RVSM level table plus a transition level for every airport of the nine FIRs."""
        src = Path(self.a.plugins_from)
        tl, levels = {}, None
        for f in sorted(src.glob("Z*/Plugins/TopSky/TopSkyAirspace.txt")):
            for l in f.read_text(encoding="utf-8", errors="replace").splitlines():
                if l.startswith("QNHTL:") and l.split(":")[2].strip() not in ("", "0"):  # 0 = not set upstream
                    tl.setdefault(l.split(":")[1], l.split(":")[2].strip())
                elif l.startswith("LEVELS:") and levels is None:
                    levels = l
        o = ["; TopSky airspace - generated by tools/build_es.py",
             levels or ("LEVELS:*:10,20,30,39,49,59,69,79,89,98,108,118,128,138,148,157,167,177,187,197,207,217,"
                        "226,236,246,256,266,276,291,301,311,321,331,341,351,361,371,381,391,401,411,430,449,469,489,509,528")]
        tl.update(CHARTED_TL)
        # shortcut: 11800 ft (TL 3600 m) where the reference package has no value; check high-altitude airports
        o += [f"QNHTL:{icao}:{tl.get(icao, '11800')}" for icao in sorted(self.all_airports)]
        return "\n".join(o) + "\n"

    def copy_binaries(self):
        """Plugin DLLs and their data files, ICAO tables and aircraft performance from the reference package."""
        src = Path(self.a.plugins_from)
        plan = {
            "Plugins/TopSky": ("ZBPE/Plugins/TopSky", ["TopSky.dll", "TopSkySymbols.txt", "TopSkySSRcodes.txt",
                                                        "ICAO_Aircraft.json", "*.cur", "*.wav"]),
            "Plugins/GRplugin": ("ZBPE/Plugins/GRplugin", ["GRplugin.dll", "GRpluginOperatorInfo.txt",
                                                           "ICAO_Aircraft.json", "ICAO_Airlines.txt"]),
            "Plugins/RDF": ("data/Plugins/RDF", ["RDFPlugin.dll"]),
            "ICAO": ("data/ICAO", ["ICAO_Aircraft.txt", "ICAO_Airlines.txt", "ICAO_Airports.txt"]),
            "Settings": ("data/Settings", ["AircraftPerformance.txt"]),
        }
        missing = []
        for dst, (sdir, pats) in plan.items():
            for pat in pats:
                files = sorted((src / sdir).glob(pat))
                if not files:
                    missing.append(f"{sdir}/{pat}")
                for f in files:
                    d = self.out / "Data" / dst / f.name
                    d.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(f, d)
        if missing:
            print("not found in --plugins-from:", ", ".join(missing))


# Ground colours: style.json as it is. Only runway_ink is added: style.json puts the runway-end
# signs (border_runway) white on white, so their text uses style.json "black" instead.
PALETTE = {"runway_ink": [49, 49, 49]}
ORDER = {"aerodrome": 0, "grass": 1, "ground": 2, "apron": 3, "shoulder": 4, "terminal": 6, "runway": 7,
         "white": 8, "blue": 9, "orange": 10, "hot_spot": 11, "closed": 12,
         "parking": 1, "pushback": 1, "taxiway": 2, "holding_position": 3,
         "text_parking": 1, "text_taxiway": 2, "text_holding_position": 3, "text_hot_spot": 4,
         "text_terminal": 5, "border_runway": 6, "text_runway": 7}
OUTLINED = {"terminal", "hot_spot", "closed"}
# largest view width (NM) a layer is drawn at, for vatSys Ground.xml maps (ground.json carries its own)
# view width (NM) below which each ground layer is drawn: taxiways and stands already from a view of
# the whole airport
LOD = {"aerodrome": 80, "grass": 30, "ground": 30, "apron": 30, "shoulder": 30, "terminal": 30, "runway": 80,
       "parking": 8, "taxiway": 30, "holding_position": 12, "hot_spot": 20, "closed": 20, "white": 12, "blue": 12,
       "orange": 12, "text_parking": 6, "text_taxiway": 12, "text_terminal": 12, "text_runway": 25,
       "text_holding_position": 8, "text_hot_spot": 25}


APP_PRIO = {"ILS": 0, "LOC": 1, "RNV": 2, "VDM": 3, "NDM": 4, "NDB": 5}


# Ground map, one XML a airport (Data/Plugins/JurinasSector/ground/<ICAO>.xml, read by JurinasSector.dll):
#   <Ground ICAO Bounds="lat0,lon0,lat1,lon1">
#     <Fill Lod Colour Outline>pts</Fill> <Line Lod Colour Width Dash>pts</Line>
#     <Text Lod Colour Size Background Point="lat,lon">text</Text>
# pts: lat,lon;lat,lon... Lod: the view width (NM) below which it is drawn. Colours RRGGBBAA, "-" none.
# Inside the builder ground items are tab lines (A icao bounds | F lod fill outline pts |
# L lod colour width dash pts | T lod colour size bg pt text); these two turn them into XML and back.
GROUND_ATTRS = {"F": ("Fill", ("Lod", "Colour", "Outline")), "L": ("Line", ("Lod", "Colour", "Width", "Dash")),
                "T": ("Text", ("Lod", "Colour", "Size", "Background", "Point"))}


def ground_lines_from_xml(root):
    """tab lines of every <Ground> under (or at) an XML element"""
    out = []
    grounds = [root] if root.tag == "Ground" else root.iter("Ground")
    tags = {v[0]: (k, v[1]) for k, v in GROUND_ATTRS.items()}
    for g in grounds:
        out.append("\t".join(["A", g.get("ICAO")] + (g.get("Bounds") or "").split(",")).rstrip("\t"))
        for el in g:
            if el.tag in tags:
                kind, attrs = tags[el.tag]
                out.append("\t".join([kind] + [el.get(a, "-") for a in attrs] + [(el.text or "").strip()]))
    return out


def write_ground_xml(lines, plugin_dir):
    """ground/<ICAO>.xml from the tab lines; the folder is rewritten, the old ground.txt removed"""
    d = plugin_dir / "ground"
    if d.exists():
        shutil.rmtree(d)
    d.mkdir(parents=True)
    (plugin_dir / "ground.txt").unlink(missing_ok=True)
    esc = lambda s: s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace('"', "&quot;")
    o, icao = None, None

    def flush():
        if o is not None:
            o.append("</Ground>")
            (d / f"{icao}.xml").write_text("\n".join(o) + "\n", encoding="utf-8")
    for l in lines:
        t = l.split("\t")
        if t[0] == "A":
            flush()
            icao = t[1]
            o = ['<?xml version="1.0" encoding="utf-8"?>',
                 f"<!-- JurinasSector ground map of {icao} - generated by tools/build_es.py -->",
                 f'<Ground ICAO="{icao}" Bounds="{",".join(t[2:6])}">']
        elif o is not None and t[0] in GROUND_ATTRS:
            tag, attrs = GROUND_ATTRS[t[0]]
            a = " ".join(f'{n}="{esc(v)}"' for n, v in zip(attrs, t[1:1 + len(attrs)]))
            o.append(f"  <{tag} {a}>{esc(t[1 + len(attrs)])}</{tag}>")
    flush()


def ground_extra(lines, path=HERE / "ground_extra.xml"):
    """ground lines with tools/ground_extra.xml merged in: what the ground sources lack (from the published aerodrome charts).
    Per airport its fills and lines go after the airport's own (under the labels), its labels last,
    and the airport's bounds grow to cover them."""
    if not path.exists():
        return lines
    add, icao = collections.defaultdict(list), ""
    for l in ground_lines_from_xml(ET.parse(path).getroot()):
        t = l.split("\t")
        if t[0] == "A":
            icao = t[1]
        elif icao and t[0] in ("F", "L", "T"):
            add[icao].append(l)
    out, i = [], 0
    while i < len(lines):
        t = lines[i].split("\t")
        if t[0] != "A" or t[1] not in add:
            out.append(lines[i])
            i += 1
            continue
        j = i + 1
        while j < len(lines) and not lines[j].startswith("A\t"):
            j += 1
        body, extra = lines[i + 1:j], add[t[1]]
        b = [float(v) for v in t[2:6]]
        for l in extra:
            for q in l.split("\t")[-1 if l[0] != "T" else 5].split(";"):
                if "," in q:
                    la, lo = map(float, q.split(","))
                    b = [min(b[0], la), min(b[1], lo), max(b[2], la), max(b[3], lo)]
        shapes = [l for l in extra if l[0] != "T"]
        k = max((n + 1 for n, l in enumerate(body) if l[0] in "FL"), default=0)
        body = body[:k] + shapes + body[k:] + [l for l in extra if l[0] == "T"]
        out.append(f"A\t{t[1]}\t{b[0]:.6f}\t{b[1]:.6f}\t{b[2]:.6f}\t{b[3]:.6f}")
        out += body
        i = j
    return out


CHARTS = None  # folder of the airports' chart PDFs, <ICAO>/*.pdf (--charts); None: not used


@functools.lru_cache(maxsize=None)
def chart_pairs(icao):
    """The altitudes printed on an airport's charts as metres/feet pairs ("1028/3370'"), each with
    the pages it is on: [(metres, feet, [(words, runways), ...])]. Heights in brackets
    ("(900)/(3000')") are not altitudes and are left out."""
    if not CHARTS or not icao:
        return ()
    try:
        import fitz
    except ImportError:
        return ()
    pat = re.compile(r"(?<![\d(.])(\d{3,5})\s*/\s*(\d{3,5})['’′]")
    out = collections.defaultdict(list)
    for f in sorted((Path(CHARTS) / icao).glob("*.pdf")):
        try:
            doc = fitz.open(f)
        except Exception:
            continue
        for pg in doc:
            text = pg.get_text()
            page = (frozenset(text.split()),
                    frozenset(r for g in re.findall(r"RWY\s*([\dLRC/]+)", text) for r in g.split("/") if r))
            for m in pat.finditer(text):
                mt, ft = int(m.group(1)), int(m.group(2))
                if abs(mt * 3.28084 - ft) <= 0.02 * ft + 20:  # a real m/ft pair, not two other numbers
                    out[(mt, ft)].append(page)
    return tuple((mt, ft, pages) for (mt, ft), pages in sorted(out.items()))


def alt_text(c, icao=None, fix=None, rwy=None):
    """NavData altitude constraint (feet: "2960+", "1810-", "1810", "---") as charted in China, in
    metres: on (within 100 ft of) a China metric level's flight level that level (13800 -> 4200,
    2960 -> 900); else the charted metres of an m/ft pair of the airport's charts within 60 ft
    (3380 -> 1028, charted 1028/3370'): from a page naming the fix, then one for the runway, then
    the nearest in feet, then the most printed; else to 50 m (whole hundreds of feet) or 10 m.
    "≥900", "≤550", "550"; "" for none."""
    m = re.fullmatch(r"(\d+)([+-]?)", c or "")
    if not m:
        return ""
    ft = int(m.group(1))
    v = next((mt for mt, fl in METRIC_LEVELS if abs(ft - fl * 100) <= 100), None)
    if v is None:
        near = sorted((not any(fix in w for w, _ in pages), not any(rwy in r for _, r in pages),
                       abs(f - ft), -len(pages), mt)
                      for mt, f, pages in chart_pairs(icao) if abs(f - ft) <= 60)
        if near:
            v = near[0][-1]
    if v is None:
        # a value in whole hundreds of feet carries the charted metres only to ±15 m: those to 50 m
        step = 50 if ft % 100 == 0 else 10
        v = int(round(ft * 0.3048 / step)) * step
    return {"+": "≥", "-": "≤"}.get(m.group(2), "") + str(v)


# China metric RVSM levels (m) and the flight levels flown for them (100 ft), as in the plugin's tags
METRIC_LEVELS = [(600, 20), (900, 30), (1200, 39), (1500, 49), (1800, 59), (2100, 69), (2400, 79), (2700, 89),
                 (3000, 98), (3300, 108), (3600, 118), (3900, 128), (4200, 138), (4500, 148), (4800, 157),
                 (5100, 167), (5400, 177), (5700, 187), (6000, 197), (6300, 207), (6600, 217), (6900, 226),
                 (7200, 236), (7500, 246), (7800, 256), (8100, 266), (8400, 276), (8900, 291), (9200, 301),
                 (9500, 311), (9800, 321), (10100, 331), (10400, 341), (10700, 351), (11000, 361), (11300, 371),
                 (11600, 381), (11900, 391), (12200, 401), (12500, 411), (13100, 430), (13700, 449), (14300, 469),
                 (14900, 489), (15500, 509), (16100, 528)]


def star_alts_text(stars_txt, icaos):
    """JurinasSector alts.txt: the altitude constraints of the STARs (NavData stars.txt) per fix and
    runway ("*" any) and STAR, so a fix shows what the STAR drawn through it says (GUVBA: ≥4200 on
    GUVB4E, ≥6000 on GUVB7X), at the STAR fixes of the runways active for arrival. Only where the STAR
    sets one: a fix repeating the restriction of the one before it on the same STAR is left out."""
    o = ["# JurinasSector STAR altitude constraints (NavData stars.txt, metres): C icao star rwy fix text"]
    seen, icao, last = set(), "", {}
    num = re.compile(r"-?\d+\.\d+")
    for line in open(stars_txt, encoding="utf-8", errors="replace"):
        if line.startswith("["):
            icao = line.strip()[1:-1]
            continue
        t = line.split()
        if icao not in icaos or len(t) < 6 or t[0] == "T" or not num.fullmatch(t[4]) or t[1][:1] == "/":
            continue
        a = alt_text(t[2], icao, t[1], t[3])
        seq = (icao, t[0], t[3])
        if not a or last.get(seq) == a:
            continue
        last[seq] = a
        k = (icao, t[0], "*" if t[3] == "---" else t[3], t[1], a)
        if k not in seen:
            seen.add(k)
            o.append("C\t" + "\t".join(k))
    return "\n".join(o) + "\n"


def approaches_text(apps_txt, icaos):
    """JurinasSector apps.txt from NavData apps.txt: every approach of the given airports, one line per
    transition: the transition legs, then the final segment up to the missed approach point (the
    missed approach is left out). Legs without a position (vectors, headings) are skipped."""
    rows = collections.defaultdict(list)  # (icao, rwy, app) -> [(fix, lat, lon, role, trans)]
    icao = ""
    num = re.compile(r"-?\d+\.\d+")
    for line in open(apps_txt, encoding="utf-8", errors="replace"):
        if line.startswith("["):
            icao = line.strip()[1:-1]
            continue
        if icao not in icaos:
            continue
        t = line.split()
        fl = [i for i in range(3, len(t) - 1) if num.fullmatch(t[i]) and num.fullmatch(t[i + 1])]
        fix = line[10:16].strip()
        if len(t) < 3 or not fl or not fix:
            continue
        i = fl[0]
        rows[(icao, t[0], t[1])].append((fix, float(t[i]), float(t[i + 1]), t[i - 2],
                                         t[i + 2] if i + 2 < len(t) else "----", t[i - 1]))
    o = ["# JurinasSector approaches (NavData apps.txt), joined to the STARs of the active arrival runways",
         "# A icao rwy approach prio fix:lat,lon;... alt;...  (one transition, then the final segment to the MAP;",
         "#   alt: each fix's altitude constraint in metres, the later leg's when a fix repeats, \"-\" none)"]
    for (icao, rwy, app), rs in sorted(rows.items()):
        prio = APP_PRIO.get(app[:3], 9)
        final, ended = [], False
        for r in rs:
            if r[4] == "----" and not ended:
                final.append(r)
                ended = r[3] == "MAP"
        if not ended:
            continue
        trans = {}
        for r in rs:
            if r[4] != "----":
                trans.setdefault(r[4], []).append(r)
        for path in [tr + final for tr in trans.values()] or [final]:
            pts = []
            for f, la, lo, role, _, c in path:
                a = "" if role == "MAP" else alt_text(c, icao, f, rwy)
                if not pts or pts[-1][0] != f:
                    pts.append([f, la, lo, a])
                elif a:
                    pts[-1][3] = a
            prev = ""   # a restriction repeating the one before it is not written again
            for q in pts:
                if q[3] == prev:
                    q[3] = ""
                elif q[3]:
                    prev = q[3]
            if len(pts) >= 2:
                o.append(f"A\t{icao}\t{rwy}\t{app}\t{prio}\t" + ";".join(f"{f}:{la:.6f},{lo:.6f}" for f, la, lo, _ in pts)
                         + "\t" + ";".join(a or "-" for *_, a in pts))
    return "\n".join(o) + "\n"


def hexcol(c):
    return "".join(f"{v:02X}" for v in (list(c) + [255])[:4])


# ES facility code and default visibility range (NM) by callsign suffix
FACILITY = {"FSS": (7, 1500), "CTR": (6, 600), "APP": (5, 150), "DEP": (5, 150), "TWR": (4, 50), "ATIS": (4, 50),
            "GND": (3, 20), "DEL": (2, 20), "RMP": (3, 20)}


def opposite(r):
    m = re.fullmatch(r"(\d{2})([LRC]?)", r)
    if not m:
        return None
    n = (int(m.group(1)) + 17) % 36 + 1
    return f"{n:02d}" + {"L": "R", "R": "L", "C": "C", "": ""}[m.group(2)]


# departure ATIS of the airports with a separate one (ATIS/*.json; ATIS.xml has one frequency each)
DEPARTURE_ATIS = {"ZGHA": "127.075", "ZGNN": "127.075", "ZHEC": "127.425", "ZHHH": "126.200", "ZJHK": "126.625",
                  "ZPPP": "126.275", "ZWWW": "126.700"}
# transition levels (ft) printed on the NAIP 2612 charts where the reference package has another value
CHARTED_TL = {"ZGOW": "10800", "ZGSD": "10800", "ZLLL": "17700", "ZPJH": "15700"}

# NavData lists only the usable end of a one-way runway; EuroScope needs both.
# (airport, usable end) -> (closed end, lat, lon, magnetic heading), from Little NavMap AIRAC 2612
CLOSED_ENDS = {("ZUTF", "11"): ("29", 30.302210, 104.496552, 295)}


def runway_pairs(icao, rwys):
    """[(end, opposite end)] of an airport's NavData runway ends (name, lat, lon, heading, ...)"""
    ends = {r[0]: r for r in rwys}
    pairs, done = [], set()
    for r in rwys:
        o = ends.get(opposite(r[0])) or CLOSED_ENDS.get((icao, r[0]))
        if o and r[0] not in done:
            done |= {r[0], o[0]}
            pairs.append((r, o))
    return pairs


def tower_volumes(sectors):
    """{sector: volumes}, {tower: former holder} from {sector: (callsign, volumes)}. A tower without volumes
    gets the one named after its callsign: vatSys files ZSCN_TWR under the approach."""
    volumes = {n: [v for v in vs if v] for n, (_, vs) in sectors.items()}
    holders = {}
    for tower, (callsign, _) in sectors.items():
        if volumes[tower] or not (callsign or "").endswith("_TWR"):
            continue
        for holder, vs in volumes.items():
            if callsign in vs:
                vs.remove(callsign)
                volumes[tower] = [callsign]
                holders[tower] = holder
                break
    return volumes, holders


def approach_parents(sectors, parent):
    """{split: main approach} for the approach splits vatSys gives no parent (ZUUU_V_APP)"""
    main = {cs: n for n, (cs, _) in sectors.items()}
    return {n: main[cs[:4] + "_APP"] for n, (cs, _) in sectors.items()
            if re.fullmatch(r"[A-Z]{4}_\w+_APP", cs or "") and n not in parent and cs[:4] + "_APP" in main}


def split_towers(sectors, volumes):
    """{tower: who takes over} for the towers split by runway (ZBAA_E_TWR): these have no volumes, so the
    airport's tower volume goes to the first of them while the main position is closed."""
    chain = {}
    for main, (callsign, _) in sectors.items():
        icao = (callsign or "")[:4]
        if callsign != f"{icao}_TWR" or not volumes[main]:
            continue
        cur = main
        for n, (cs, _) in sorted(sectors.items(), key=lambda s: s[1][0] or ""):
            if re.fullmatch(icao + r"_\w+_TWR", cs or "") and not volumes[n]:
                chain[cur] = n
                cur = n
    return chain


def sector_order(lines):
    """[AIRSPACE] lines with the SECTOR blocks last: towers, approaches, then area sectors, the smaller first.
    EuroScope takes the first sector of the file that holds the aircraft and does not look at the rest."""
    blocks = [[]]
    for l in lines:
        blocks[-1].append(l)
        if not l.strip():
            blocks.append([])
    rings, sectors, rest = {}, [], []
    for b in blocks:
        kind, _, name = (b[0] if b else "").partition(":")
        if kind == "SECTOR":
            sectors.append(b)
            continue
        rest += b
        if kind == "SECTORLINE":
            rings[name] = [[int(d) + int(m) / 60 + float(s) / 3600 for d, m, s in
                            (v[1:].split(".", 2) for v in l.split(":")[1:3])] for l in b if l.startswith("COORD:")]

    def size(b):
        names = next(l for l in b if l.startswith("BORDER:")).split(":")[1:]
        return sum(abs(sum(p[1] * q[0] - q[1] * p[0] for p, q in zip(r, r[1:] + r[:1]))) for r in map(rings.get, names))

    def rank(b):
        name = b[0].split(":")[1]
        return 0 if "_TWR" in name else 2 if "_CTR" in name or "_FSS" in name else 1  # ZUUU_CX6: an approach's

    return rest + [l for b in sorted(sectors, key=lambda b: (rank(b), size(b))) for l in b]


SHORT = {
    "地面 · 机坪": "GND apron", "地面 · 道肩": "GND shoulder", "地面 · 建筑": "GND building",
    "地面 · 跑道道面": "GND runway", "地面 · 滑行线": "GND taxiway", "地面 · 机位引导线": "GND parking",
    "地面 · 等待点": "GND holding", "地面 · 道面标线": "GND marking", "地面 · 引导标线": "GND guidance",
    "地面 · 热点": "GND hotspot", "地面 · 关闭区": "GND closed", "地面 · 跑道编号": "GND rwy names",
    "地面 · 机位号": "GND stands", "地面 · 滑行道名（全部）": "GND twy names", "地面 · 滑行道名（精选）": "GND twy names main",
    "地面 · 建筑名": "GND bld names", "塔台 · 跑道道面": "TWR runway", "塔台 · 跑道编号": "TWR rwy names",
    "进近 · 跑道延长线": "APP centrelines", "进近 · 最低监视引导高度": "APP MVA",
}


HANDOVER_ARR = "交接高度 · "
DME_FIX = re.compile(r"D\d{3}[A-Z]")


FOLDER_EN = {"ACC 区域": "ACC", "TMA 终端": "TMA", "ENR 航路": "ENR", "AD 机场": "AD"}
LEAF_EN = {
    "管制区外廓": "FIR boundary", "区域扇区 · 高空": "Sectors high", "区域扇区 · 低空": "Sectors low",
    "扇区频率": "Sector frequencies", "全部进近扇区": "All APP sectors", "全部塔台扇区": "All TWR sectors",
    "机场": "Airports", "机场代码 · 主要": "Airport codes (main)", "机场代码 · 全部": "Airport codes (all)",
    "跑道": "Runways", "导航台": "Navaids", "导航台识别码": "Navaid IDs", "航路点": "Waypoints",
    "航路点名": "Waypoint names", "航路 · ABGR 区域干线": "Airways ABGR", "航路 · RNAV": "Airways RNAV",
    "航路 · HJVW 及其他": "Airways HJVW and other",
}


def menu_path(key):
    """ASCII menu path of a layer (EuroScope menus cannot show Chinese): ENR/Waypoints,
    Airports/ZBAA/TWR runway, Airports/ZBAA/STAR RNAV/AVBO6J 18L 18R 19"""
    folder, _, leaf = key.partition("/")

    def en(s):
        if s in LEAF_EN:
            return LEAF_EN[s]
        if s in SHORT:
            return SHORT[s]
        if s.endswith(" 边界"):
            return s[:-3] + " boundary"
        a = re.sub(r"\s+", " ", s.replace("·", "-").encode("ascii", "ignore").decode()).strip(" -")
        return a or "map " + layer_id(s)
    if re.fullmatch(r"[A-Z]{4}", folder):
        return f"Airports/{folder}/{en(leaf).replace('/', '-')}"
    if re.fullmatch(r"[A-Z]{4} PROC", folder):
        kind, _, rest = leaf.partition(" · ")
        return f"Airports/{folder[:4]}/{kind}/{(rest or kind).replace('/', '-')}"
    return f"{FOLDER_EN.get(folder, en(folder))}/{en(leaf).replace('/', '-')}"


def layer_id(key):
    """ASCII id of a map layer (ASR files are not UTF-8)"""
    return hashlib.md5(key.encode("utf-8")).hexdigest()[:8]
BOUNDARY_NAMES = {"区域扇区 · 高空": "SECTORS high", "区域扇区 · 低空": "SECTORS low",
                  "全部进近扇区": "SECTORS APP", "全部塔台扇区": "SECTORS TWR", "扇区频率": "SECTORS freq"}
ALWAYS = "ACC 区域/区域扇区 · 高空"  # high sector lines on every radar screen
RUNWAY_SURFACE = "/塔台 · 跑道道面"  # airport runway surfaces, opened on area seats
BACKGROUNDS = ("ASDBackground", "GroundBackground", "Infill")  # radar/ground backgrounds -> black


def short_name(n):
    if n in SHORT:
        return SHORT[n]
    return "MAP " + ident(n.encode("ascii", "ignore").decode() or str(abs(hash(n)) % 10000))


def gr_rotation(runways, icao):
    """Display rotation for a Ground Radar screen of the airport: its longest runway across the
    screen, which then fills the (wide) window instead of standing north-up. EuroScope turns the
    map clockwise by the value (packages use +6 for magnetic-up at 7° W), so a runway of true bearing
    b lies across at 90 - b, kept within -90..90."""
    best = None
    for r in runways:
        if r[6] != icao:
            continue
        (la1, lo1), (la2, lo2) = r[4], r[5]
        k = math.cos(math.radians((la1 + la2) / 2))
        dx, dy = (lo2 - lo1) * k, la2 - la1
        if best is None or dx * dx + dy * dy > best[0]:
            best = (dx * dx + dy * dy, math.degrees(math.atan2(dx, dy)))
    if not best:
        return 0.0
    d = (90 - best[1]) % 180
    return round(d - 180 if d > 90 else d, 1)


def asr_text(fn, lines, center, rng, ground=None, elev="0", radius=3, rotation=0.0):
    """An ASR. Ground (Ground Radar display) screens show aircraft on the ground (SHOWSB: EuroScope
    takes slow aircraft on the ground as standby, m_AssumeSlowAcAsStandby); radar screens do not."""
    half = max(rng, 1) / 2
    dlat = half / 60
    dlon = half / (60 * max(0.2, math.cos(math.radians(center[0]))))
    h = [f"DisplayTypeName:{'Ground Radar display' if ground else 'Standard ES radar screen'}",
         f"DisplayTypeNeedRadarContent:{0 if ground else 1}", "DisplayTypeGeoReferenced:1",
         "SECTORFILE:", "SECTORTITLE:", "SHOWC:1", f"SHOWSB:{1 if ground else 0}", "BELOW:0", "ABOVE:0",
         f"LEADER:{-1 if ground else 3}", f"SHOWLEADER:{0 if ground else 1}", "TURNLEADER:0",
         f"HISTORY_DOTS:{0 if ground else 5}", f"SIMULATION_MODE:{4 if ground else 1}",
         "DISABLEPANNING:0", "DISABLEZOOMING:0", f"DisplayRotation:{rotation:g}", f"TAGFAMILY:{TAG_FAMILY}"]
    h += lines
    h.append(f"WINDOWAREA:{center[0] - dlat:.6f}:{center[1] - dlon:.6f}:{center[0] + dlat:.6f}:{center[1] + dlon:.6f}")
    if ground:
        h += [f"PLUGIN:Ground Radar plugin:AirportElevation:{elev}", f"PLUGIN:Ground Radar plugin:AirportRadius:{radius}",
              f"PLUGIN:Ground Radar plugin:GroundMode:{ground}"]
    return "\n".join(h) + "\n"


# (dll, draws on radar screens)
PLUGINS = [("JurinasSector\\JurinasSector.dll", True),  # own: ground map + live sectors
           ("TopSky\\TopSky.dll", True), ("GRplugin\\GRplugin.dll", True)]
TWR_PLUGINS = [("RDF\\RDFPlugin.dll", True)]  # transmitting-aircraft bearing line: tower/ground only
END_PLUGINS = [("VCH\\VCH.dll", False),  # VCH (Jan Fries, GPL v3): departure requests in order
               ("CANDiscord\\CANDiscord.dll", False)]  # Discord presence, every seat

SETTINGS_FILES = {
    "SettingsfileTAGS": "Settings\\Tag.txt", "SettingsfileSYMBOLOGY": "Settings\\Symbology.txt",
    "performance": "Settings\\AircraftPerformance.txt",
    "aircraft": "ICAO\\ICAO_Aircraft.txt", "airlines": "ICAO\\ICAO_Airlines.txt",
    "airports": "ICAO\\ICAO_Airports.txt", "SettingsfilePROFILE": "Settings\\Profile.txt",
    "SettingsfileSCREEN": "Settings\\Layout.txt",
    "Settingsfile": "Settings\\General.txt",  # general settings: zoom at the mouse, centrelines, vectors
    **{f"Settingsfile{k}": "Settings\\Lists.txt" for k in ("SIL", "SEL", "DEP", "ARR", "FP", "CONFLICT", "PILOTING",
                                                          "ORIGPLANE", "STUP", "TAXIOUT", "TAKEOFF", "ADCS", "TAXIIN")},
}
# list items/functions of plugins this package loads; columns of other plugins are dropped
LIST_PLUGINS = {"", "TopSky plugin", "Ground Radar plugin", "JurinasSector", "VCH"}


def lists_text(src):
    """The reference package's lists (SIL, SEL and DEP open, as in other ES sectors), without the
    columns and functions of plugins not loaded here (MTEPlugin, VCH, RouteCheck)."""
    out = []  # no comment line: EuroScope reads this file as list blocks only
    block = ""
    for l in src.read_text(encoding="utf-8", errors="replace").splitlines():
        if l.strip() and ":" not in l:
            block = l.strip()  # SIL, SEL, DEP ... END
        f = l.split(":")
        if f[0] == "m_Column" and len(f) >= 11:
            if f[4] == "233" and f[8] == "TopSky plugin":  # NPT: JurinasSector's, from the extracted route
                f[4], f[8] = "4", "JurinasSector"
            # entry / exit point: the list items; 126 and 44 are the tag's COPN/COPX, either one by the track's state
            if f[8] == "TopSky plugin" and (f[1], f[4]) in (("COPN", "126"), ("COPX", "44")):
                f[4] = {"COPN": "10004", "COPX": "10005"}[f[1]]
            if f[1] == "COM" and f[5] == "0":  # COM: EuroScope's voice / receive / text menu on a click
                f[5], f[9] = "32", ""
            if f[8] not in LIST_PLUGINS:
                continue  # the item itself comes from a missing plugin
            for fn, pl in ((5, 9), (6, 10)):
                if f[pl] not in LIST_PLUGINS:
                    f[fn], f[pl] = "0", ""
            l = ":".join(f)
        out.append(l)
    return departure_list(arrival_list("\n".join(out) + "\n"))


# VCH's departure request items (VCH.dll 0.8.4): the request with its queue number, its time, and
# the request menu on a click
VCH_COLUMNS = ["m_Column:REQ:6:1:540:548:0:1:VCH:VCH::1:0.0", "m_Column:RQT:5:1:544:548:0:1:VCH:VCH::1:0.0"]


def departure_list(text):
    """The departure list in the order the requests came in: VCH's REQ (request, click: request menu)
    and RQT (request time) after the callsign, the list sorted on RQT (m_OrderingColumn counts from 1)."""
    m = re.search(r"(?ms)^DEP\r?\n(.*?)^END\r?\n", text)
    if not m or "VCH" in m.group(1):
        return text
    lines = m.group(1).splitlines()
    out, done = [], False
    for l in lines:
        if l.startswith("m_OrderingColumn:"):
            l = "m_OrderingColumn:2"
        out.append(l)
        if not done and l.startswith("m_Column:ACID:"):
            out += VCH_COLUMNS
            done = True
    return text[:m.start(1)] + "\n".join(out) + "\n" + text[m.end(1):]


def arrival_list(text):
    """The arrival list (ARR) open by default: landing traffic in one place (the sector exit list holds
    every aircraft I control, arrivals included). SIL, SEL and DEP are chained top-down by EuroScope
    (General.txt m_ConnectSILtoTOP / SELtoSIL / DEPtoSEL: each sits under the one before and they move
    as they grow); ARR cannot be chained, so it stands on its own at the top, right of that stack.
    All of them as long as their contents (m_LineNumber 0d). Columns: callsign, COM, type,
    destination, STAR, runway (as in SIL), AFL, CFL (its own), ETA, ASSR."""
    blocks, name = {}, None
    for l in text.splitlines():
        if name is None and l.strip() and ":" not in l:
            name = l.strip()
            blocks[name] = []
        elif l.strip() == "END":
            name = None
        elif name:
            blocks[name].append(l)
    if "ARR" not in blocks or "SIL" not in blocks:
        return text
    col = lambda b, n: next((l for l in blocks[b] if l.startswith(f"m_Column:{n}:") or l.startswith(f"m_Column: {n}:")
                             or l.startswith(f"m_Column:  {n}:")), None)
    head = [l for l in blocks["ARR"] if not l.startswith("m_Column")]
    head = [{"m_Visible": "m_Visible:1", "m_X": "m_X:930", "m_Y": "m_Y:45", "m_LineNumber": "m_LineNumber:0d"}
            .get(l.split(":")[0], l) for l in head]
    cols = [col("SIL", n) for n in ("ACID", "COM", "ATYP", "ADES", "STAR", "ARWY")]
    cols += [col("ARR", "AFL"), col("ARR", "CFL"), col("SIL", "ETA"), col("ARR", "ASSR")]
    new = "ARR\n" + "\n".join(head + [c for c in cols if c]) + "\nEND\n"
    return re.sub(r"(?ms)^ARR\r?\n.*?^END\r?\n", lambda m: new, text, count=1)


# CAN FSD servers (https://api.ceruleanavi.net/api/v1/servers), written to ipaddr.txt; the connect
# dialog lists only these
CAN_SERVERS = [("fsd.ceruleanavi.net", "CAN-Tokyo"), ("hz.cn.fsd.ceruleanavi.net", "CAN-Hangzhou"),
               ("bj.cn.fsd.ceruleanavi.net", "CAN-Beijing"), ("hk.cn.fsd.ceruleanavi.net", "CAN-HongKong")]
CAN_NAMES = {n for _, n in CAN_SERVERS}


MAIN_AREA = re.compile(r"[A-Z]{4}_(CTR|FSS)\.asr")  # a main area sector, not a split (ZBAA_W_CTR)


def recent_asrs(acc, app, twr, top=None, weight=None):
    """EuroScope's recent ASR list (the sector selector in the top bar): the FIR's main area sectors
    (<ICAO>_CTR only, no splits such as ZBAA_W_CTR; up to four, the FIR's own first), then the tower GR
    screens (<ICAO>_GR) of the airports with the most seats (weight: positions per airport, from
    Profile.txt) up to nine entries, so they open without File > Open."""
    area = [f"ACC\\{f}" for f in sorted((f for f in acc if MAIN_AREA.fullmatch(f)),
                                           key=lambda f: (f[:4] != (top or "")[:4], f))][:4]
    seats = lambda i: (weight or {}).get(i, 0) * 100 + len(app.get(i, [])) + len(twr.get(i, []))
    gr = [f"GR\\{i}_GR.asr" for i in sorted(twr, key=lambda i: (-seats(i), i)) if f"{i}_GR.asr" in twr[i]]
    return (area + gr)[:9]


def prf_text(fir, asrs, twr=False, old="", recent=None):
    # every prf is in PRC\<FIR>; asrs are paths from there (ACC\ZBAA_CTR.asr), Data\ is two levels up
    up, root = "", "\\..\\.."
    o = [f"Settings\tsector\t{up}\\{fir}.sct"]
    for i, (p, draws) in enumerate(PLUGINS + (TWR_PLUGINS if twr else []) + END_PLUGINS):
        o.append(f"Plugins\tPlugin{i}\t{root}\\Data\\Plugins\\{p}")
        if draws:
            o += [f"Plugins\tPlugin{i}Display0\tStandard ES radar screen",
                  f"Plugins\tPlugin{i}Display1\tGround Radar display"]
    o += [f"Settings\t{k}\t{root}\\Data\\{v}" for k, v in SETTINGS_FILES.items()]
    o.append(f"Settings\tSettingsfileVOICE\t{root}\\Data\\Settings\\Voice\\{fir}.txt")  # voice channels
    o.append(f"Settings\tipaddr\t{root}\\ipaddr.txt")  # CAN servers only
    for i, a in enumerate(asrs[:9], 1):
        o.append(f"ASRFastKeys\t{i}\t\\{a}")
    for i, a in enumerate((recent or asrs[:1])[:9], 1):
        o.append(f"RecentFiles\tRecent{i}\t\\{a}")
    # keep what EuroScope saved into the profile (session, ATIS, keys), drop what we regenerate
    mine = {tuple(l.split("\t")[:2]) for l in o}
    kept = []
    for l in old.splitlines():
        k = tuple(l.split("\t")[:2])
        f = l.split("\t")
        empty = k[0] == "LastSession" and len(f) > 2 and not f[2].strip()
        # regenerated below; a saved server is kept only if it is one of the CAN servers
        stale = (k in (("LastSession", "tovatsim"), ("Settings", "myipaddr"))
                 or (k == ("LastSession", "server") and len(f) > 2 and f[2].strip() not in CAN_NAMES))
        # a recent file of the old layout, or of another sector package (an absolute path)
        moved = "\\ASRs\\" in l or (k[0] == "RecentFiles" and len(f) > 2 and re.match(r"[A-Za-z]:", f[2].strip()))
        if (l.strip() and k not in mine and k[0] not in ("Plugins", "ASRFastKeys") and not empty and not stale
                and not moved and not (recent and k[0] == "RecentFiles")):
            kept.append(l)
    # connect dialog defaults, only where EuroScope has not saved its own yet
    have = {tuple(l.split("\t")[:2]) for l in kept}
    stem = asrs[0].rsplit(chr(92), 1)[-1][:-4] if asrs else ""
    cs = re.sub(r"_GR$", "_TWR", stem) if stem else f"{fir}_OBS"
    fac = FACILITY.get(cs.rsplit("_", 1)[-1], (0, 300))[0]
    for k, v in (("callsign", cs), ("facility", str(fac))):
        if ("LastSession", k) not in have:
            o.append(f"LastSession\t{k}\t{v}")
    if ("LastSession", "server") not in have:
        o.append(f"LastSession\tserver\t{CAN_SERVERS[0][1]}")
    o.append("LastSession\ttovatsim\t0")  # CAN, not VATSIM
    o += kept
    return "\n".join(o) + "\n"


CLEAN = False  # --clean: forget what EuroScope saved (session, recent files, opened windows)


def read_old(path):
    if CLEAN:
        return ""
    return path.read_bytes().decode(ENC, errors="replace").replace("\r\n", "\n") if path.exists() else ""


# ---------------------------------------------------------------- voice
def voice_text(sectors_xml):
    """EuroScope voice channels (OTHER SET -> Voice communication setup) of one FIR: every vatSys sector
    callsign with its frequency, from Sectors.xml."""
    o, seen = ["VOICE"], set()
    for el in ET.parse(sectors_xml).getroot().iter("Sector"):
        cs, f = el.get("Callsign"), el.get("Frequency")
        if not cs or not f or cs in seen:
            continue
        seen.add(cs)
        o.append(f"AG:{cs}:{float(f):.3f}")
    return "\n".join(o) + "\n"


# ---------------------------------------------------------------- tags
SQERR, NOTE = -6, -7  # JurinasSector tag items 6 and 7 (NOTE: left click = its function 22)
ROWS = {
    # vatSys Limited -> untagged, Normal -> tagged, Extended -> detailed (TopSky item codes)
    # as the vatSys Labels.xml lines: ACID / LEVEL GS; ACID WTC / LEVEL VI CFL FRULES GS / RFL OPDATA;
    # Extended adds ADES ATYPE. (CALLSIGN 22, WTC 71/118, AFL 15, a 67, CFL 43/19, V 5, GS 40/114,
    # RFL 120/125, OP_TEXT 193, ADES 79, ATYP 69; the second code of a pair: unselected track)
    # COPN/COPX 75, AHDG 54/167, ASP 47/169, ARC 56/171: on the detailed tag a click opens the direct, heading,
    # speed and rate menus; the other tag shows what was assigned.
    # JurinasSector: SQERR the assigned code in yellow while the transponder shows another one (as the GR
    # labels' ASSR_E), NOTE the scratch pad (a click opens an edit box: a ground state word sets the
    # state, other text is the note; as the GR labels' RMK)
    "untagged": [[22, SQERR], [15, 114]],
    "tagged": [[22, 118, SQERR], [15, 67, 19, 5, 114], [125, 167, 169, 171, 193, NOTE]],
    "detailed": [[22, 71, SQERR], [15, 67, 43, 5, 40], [79, 69], [75, 54, 47, 56],
                 [120, 193, 194, 195, 278, NOTE]],
}
# TopSky items of the template's own lines that show what ROWS shows already: item in ROWS -> those items
# (flight rules in the alert line; the assigned code on a mismatch; OP_TEXT under the manual alerts)
SAME_AS = {5: {5, 199}, SQERR: {259}, 193: {193}, 194: {194}, 195: {195}, 278: {278}}
ROW1_EXTRA = {"tagged": [261], "detailed": [261]}
XFREQ = -5  # JurinasSector: frequency of the controller handed off to
# TopSky AFL, CFL, GS -> the JurinasSector items showing them in the units picked per aircraft
# (JurinasSector.dll built from the current source: build.bat or build_clang.bat)
JS_UNITS = True
JS_ITEMS = {15: (1, "JurinasSector"), 19: (2, "JurinasSector"), 43: (2, "JurinasSector"),
            40: (3, "JurinasSector"), 114: (3, "JurinasSector")}


def build_tags():
    src = (HERE / "templates" / "TopSky_SetupA_Tags.txt").read_text(encoding="utf-8").splitlines()
    funcs, widths = {}, {}
    for l in src:
        if l.startswith("TAGITEM:"):
            f = l.split(":")
            code = int(f[1])
            if f[7] == "TopSky plugin":
                widths.setdefault(code, f[8])
                if (f[5] != "0" or f[6] != "0") and code not in funcs:
                    funcs[code] = (f[5], f[6], f[10], f[11])
    for code in (19, 43):  # CFL: same click functions as TopSky's CFL/PEL item (open CFL menu)
        funcs.setdefault(code, funcs.get(51, ("0", "0", "", "")))
    for code in (71, 118):  # WTC (L/M/H): left click = Units menu (JurinasSector), else TopSky Toggle Units
        funcs[code] = ("1", "0", "JurinasSector", "") if JS_UNITS else ("3", "0", "TopSky plugin", "")
    types, cur = [], None
    for l in src[2:]:
        if l.startswith("TAGTYPE:"):
            cur = [l, []]
            types.append(cur)
        elif l.startswith("TAGITEM:"):
            cur[1].append(l)

    def item(code, first, bold=False):
        if code == XFREQ:  # JurinasSector item 5, left click = its function 21 (clear)
            return f"TAGITEM:5::0:{0 if first else 1}:21:0:JurinasSector:0:1:JurinasSector::1"
        if code == SQERR:  # JurinasSector item 6; on the detailed tag with the clicks of the TopSky item it replaces
            lf, rf, lp, rp = funcs[259] if level == "detailed" else ("0", "0", "", "")
            return f"TAGITEM:6::0:{0 if first else 1}:{lf}:{rf}:JurinasSector:0:1:{lp}:{rp}:1"
        if code == NOTE:  # JurinasSector item 7, left click = its function 22 (edit box)
            return f"TAGITEM:7::0:{0 if first else 1}:22:0:JurinasSector:0:1:JurinasSector::1"
        lf, rf, lp, rp = funcs.get(code, ("0", "0", "", ""))
        # AFL, CFL, GS come from JurinasSector (units per aircraft) and keep TopSky's click functions
        own, plugin = JS_ITEMS.get(code, (code, "TopSky plugin")) if JS_UNITS else (code, "TopSky plugin")
        return (f"TAGITEM:{own}::{1 if bold else 0}:{0 if first else 1}:{lf}:{rf}:{plugin}:"
                f"{widths.get(code, '0')}:1:{lp}:{rp}:1")

    out = ["TAGS", f"TAGFAMILY:{TAG_FAMILY}"]
    newline = "TAGITEM:0::0:0:0:0::0:1:::1"
    for head, items in types:
        codes = [int(i.split(":")[1]) for i in items]
        level = ("detailed" if 78 in codes else "tagged" if 72 in codes and len(items) > 50
                 else "untagged" if 72 in codes else None)
        if level is None:
            out += [head] + items
            continue
        shown = set().union(*(SAME_AS.get(c, ()) for row in ROWS[level] for c in row))
        row1 = [l for l, c in zip(items[:codes.index(0)], codes) if c not in shown]
        tail_at = next((i for i, l in enumerate(items) if l.split(":")[1] == "33" and l.split(":")[7] == ""), len(items))
        tail = [l for l, c in zip(items[tail_at:], codes[tail_at:]) if c not in shown]
        body = row1 + [item(c, False) for c in ROW1_EXTRA.get(level, [])]
        for row in ROWS[level]:
            body.append(newline)
            body += [item(c, i == 0, bold=(c == 22)) for i, c in enumerate(row)]
        # after a handoff: the receiving controller's frequency at the end of the last line, a click clears it
        body.append(item(XFREQ, False))
        out += [head] + body + tail
    return "\n".join(out) + "\n"


# FIR outline stands out, sector lines thin, airways solid hairlines (vatSys look)
WIDTH = {"ARTCC boundary:line": "2", "ARTCC high boundary:line": "1", "ARTCC low boundary:line": "1",
         "High airways:line": "1", "Low airways:line": "1", "Sids:line": "1", "Stars:line": "1",
         "Runways:centerline": "2"}


# JurinasSector's own colours, all from the vatSys palette: name -> (vatSys colour, alpha)
PLUGIN_COLOURS = {
    "Own": ("Announced", 255),                       # own airspace
    "Hue0": ("Preactive", 255), "Hue1": ("ApproachOther", 255), "Hue2": ("UserMap", 255),
    "Hue3": ("GroundDeparture", 255), "Hue4": ("Route", 255), "Hue5": ("DeparturePath", 255),
    "Hue6": ("PRDArea", 255), "Hue7": ("StaticTools", 255),   # other controllers' airspace
    "LabelText": ("InteractiveText", 255), "LabelPlate": ("WindowBackground", 215),
    "ButtonText": ("InteractiveText", 255), "ButtonPlate": ("WindowBackground", 230),
    "ButtonEdge": ("WindowButtonSelected", 255),
    "Halo": ("ASDBackground", 170),
    "ProcFix": ("AirportText", 255), "ProcName": ("ApproachPath", 255),
    "ProcAlt": ("SectorFreq", 255),
}


def plugin_colours(col):
    o = ["# JurinasSector colours from the vatSys palette (Colours.xml): name RRGGBBAA"]
    for name, (vc, a) in PLUGIN_COLOURS.items():
        if vc in col:
            o.append(f"{name}\t{''.join(f'{x:02X}' for x in col[vc][:3])}{a:02X}")
    return "\n".join(o) + "\n"


def build_symbology(col):
    base = (HERE / "templates" / "Symbology_base.txt").read_text(encoding="utf-8").splitlines()
    pick = {
        "Airports:symbol": "AirportMark", "Airports:name": "AirportText",
        "Low airways:line": "AirwayLine", "Low airways:name": "AirwayText",
        "High airways:line": "AirwayMain", "High airways:name": "AirwayText",
        "Fixes:symbol": "FixMark", "Fixes:name": "FixText",
        "VORs:symbol": "NavaidMark", "VORs:name": "NavaidText", "VORs:frequency": "NavaidText",
        "NDBs:symbol": "NavaidMark", "NDBs:name": "NavaidText", "NDBs:frequency": "NavaidText",
        "Sids:line": "DeparturePath", "Stars:line": "ArrivalPath",
        "ARTCC boundary:line": "AreaPerimeter", "ARTCC high boundary:line": "SectorHigh",
        "ARTCC low boundary:line": "SectorLow",
        "Runways:centerline": "RunwayMark", "Runways:extended centerline": "Centreline", "Runways:name": "RunwayMark",
        "Datablock:non concerned": "NonJurisdictionLabel", "Datablock:notified": "Announced",
        "Datablock:assumed": "Jurisdiction", "Datablock:transfer to me initiated": "Handover",
        "Datablock:redundant": "PostJurisdiction", "Datablock:emergency": "Emergency",
        "Datablock:information": "CFLHighlight", "Other:freetext": "GenericText",
        "Sector:active sector background": "Infill",
        "Sector:inactive sector background": "ASDBackground",
        # lists, menus, chat, controller and METAR lists: the vatSys window colours instead of ES grey
        "Datablock:AC list background": "WindowBackground", "Datablock:AC list selected background": "WindowButtonSelected",
        "Datablock:detailed background": "WindowBackground", "Datablock:active item background": "WindowButtonDepressed",
        "Other:list header": "NonInteractiveText", "Other:list title bar": "InteractiveText",
        "Other:normal menu item": "GenericText", "Other:disabled menu item": "GhostJurisdiction",
        "Chat:text": "GenericText", "Chat:background": "WindowBackground",
        "Chat:name normal": "NonInteractiveText", "Chat:name unread": "Handover",
        "Controller:normal": "GenericText", "Controller:breaking": "Warning", "Controller:timeout": "NonJurisdiction",
        "Metar:normal": "GenericText", "Metar:modified": "Handover", "Metar:timeout": "NonJurisdiction",
    }
    out = []
    for l in base:
        f = l.split(":")
        k = ":".join(f[:2])
        if len(f) >= 7 and k in pick and pick[k] in col:
            f[2] = str(es_colour(col[pick[k]]))
        if len(f) >= 7 and k in WIDTH:  # fields: colour:size:line width:line style:align
            f[4] = WIDTH[k]
        l = ":".join(f)
        out.append(l)
    return "\n".join(out) + "\n"


def topsky_settings(col):
    def c(n):
        return ",".join(map(str, col[n]))
    return f"""; TopSky settings - generated by tools/build_es.py
; Metric levels: 4-digit metres/10 (0890), ground speed in km/h
Setup_COOPANS=0
System_MetricUnits_Altitude=1
System_MetricFL=1
System_MetricPrimary=1
System_MetricUnits_Speed=1
System_MetricUnits_Distance=0
Label_MetricAlt_Digits=4
Airspace_RVSM_Max=41100

; display: Bahnschrift (built into Windows 10/11) for windows and maps, Consolas for fixed-width fields
System_GUI_Font_1=Bahnschrift
System_GUI_Font_1_Size=13
System_GUI_Font_2=Bahnschrift SemiBold
System_GUI_Font_2_Size=13
System_GUI_Font_Fixed_1=Consolas
System_GUI_Font_Fixed_1_Size=12
Maps_Font=Bahnschrift
Maps_FontSize=13
FlightLeg_Font=Bahnschrift
FlightLeg_FontSize=13
TextNotes_Font=Bahnschrift
Vector_QDM_Font=Bahnschrift
Vector_AHDG_Font=Bahnschrift
Vector_AHDG_Label_Dir=1
Vector_AHDG_Label_Dist=1
Vector_AHDG_Label_Time=1
System_GUI_Scale_Screen=1.1
System_GUI_Scale_Windows=1.1
System_TrueColorMode=1
RwyAppLines_Auto=0
Color_WM_Bg={c('WindowBackground')}
Color_WM_Fg={c('InteractiveText')}

Color_WM_Border={c('WindowButtonSelected')}
Color_WM_Active_Fg={c('HighlightedText')}

; label states: own white, inbound handover blue, handover orange, handed off grey
Color_Background={c('ASDBackground')}
Color_Foreground={c('GenericText')}
Color_Assumed={c('Jurisdiction')}
Color_Concerned={c('Announced')}
Color_Informed={c('Announced')}
Color_Coordination={c('Handover')}
Color_Redundant={c('PostJurisdiction')}
Color_Unconcerned={c('NonJurisdictionLabel')}
Color_Potential={c('Preactive')}
Color_Unknown={c('GhostJurisdiction')}
Color_Track_Default={c('NonJurisdiction')}
Color_Track_Highlight={c('IdentFlash')}
Color_Field_Highlight={c('CFLHighlight')}
Color_Information={c('CFLHighlight')}
Color_Selected={c('HighlightedText')}
Color_Flight_Leg={c('Route')}
Color_Heading_Vector={c('DynamicTools')}
Color_QDM={c('StaticTools')}
Color_Warning={c('Warning')}
Color_Warning_FL={c('Warning')}
Color_Urgency={c('Emergency')}
Color_Urgency_FL={c('Emergency')}
"""


GR_SETTINGS = """; Ground Radar plugin settings - generated by tools/build_es.py
GroundLabel_Font=Bahnschrift SemiBold
GroundLabel_FontSize=15
AppLabel_Font=Bahnschrift SemiBold
Maps_Font=Bahnschrift
Maps_FontSize=14
GroundLabel_Transparency_Bg=200
System_GroundMode_AltFilter_AAL=5000
RawVideo=1
RawVideo_Brightness=100
RawVideo_Afterglow=50
Track_PredictionLine_APP=1
Track_PredictionLine_TWR=1
Track_Heading_Line=1
System_State_OnFreq=STBY
System_State_StartUp=STUP
System_State_Push=PUSH
System_State_Taxi_In=TAXI
System_State_Taxi_Out=TAXI
System_State_LineUp=LUAW
System_State_Depa=DEPA
System_State_DeIce=DICE
System_State_Parked=ONB
Label=GND:DEP:0:DRWY,0,0:ALRT,0,1:ASSR_E,0,1
Label=GND:DEP:1:CALLSIGN,0,0
Label=GND:DEP:2:ATYP,0,0:WTC,0,1:RMK,0,1
Label=GND:ARR:0:ARWY,0,0:ALRT,0,1:ASSR_E,0,1
Label=GND:ARR:1:CALLSIGN,0,0
Label=GND:ARR:2:ATYP,0,0:WTC,0,1:RMK,0,1
Label=APP:DEP:0:DRWY,0,0:ALRT,0,1:ASSR_E,0,1
Label=APP:DEP:1:CALLSIGN,0,0
Label=APP:DEP:2:ATYP,0,0:WTC,0,1:RMK,0,1
Label=APP:DEP:3:AFL,0,0:GS,0,1
Label=APP:ARR:0:ARWY,0,0:ALRT,0,1:ASSR_E,0,1
Label=APP:ARR:1:CALLSIGN,0,0
Label=APP:ARR:2:ATYP,0,0:WTC,0,1:RMK,0,1
Label=APP:ARR:3:AFL,0,0:GS,0,1
"""


def gr_colours(col):
    """Ground label colours as the vatSys ground labels: departures green, arrivals blue, local amber."""
    pick = {"Color_Departure": "GroundDeparture", "Color_Arrival": "GroundArrival", "Color_Unknown": "GroundUnknown",
            "Color_Background": "GroundBackground", "Color_Warning": "Warning", "Color_Caution": "DynamicTools",
            "Color_Selected": "HighlightedText", "Color_RawVideo": "NonJurisdiction",
            "Color_RawVideoHistory": "GhostJurisdiction", "Color_Runway": "GroundRunway",
            "Color_WBackground": "WindowBackground", "Color_WForeground": "InteractiveText",
            "Color_WTitleBar": "WindowButtonSelected", "Color_WTitleText": "HighlightedText",
            "Color_SelectedLabelFill_Gnd": "WindowButtonSelected", "Color_SelectedLabelBorder_Gnd": "HighlightedText"}
    return "".join(f"{k}={','.join(map(str, col[v]))}\n" for k, v in pick.items() if v in col)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--vatsys", default="G:/vatSys/my-sector")
    ap.add_argument("--navdata", default=str(HOME / "Documents" / "vatSys Files" / "NavData"))
    ap.add_argument("--ground", default=str(HOME / "Documents" / "Downloads" / "ground.json"))
    ap.add_argument("--style", default=str(HOME / "Documents" / "Downloads" / "style.json"))
    ap.add_argument("--charts", help="folder of the airports' chart PDFs (<ICAO>/*.pdf): procedure altitudes "
                                     "in the charted metres (needs PyMuPDF)")
    ap.add_argument("--out", default=str(HERE.parent))
    ap.add_argument("--fir", nargs="*", default=FIRS)
    ap.add_argument("--plugins-from", default="J:/EuroScope/Sector-main",
                    help="package to copy plugin DLLs, ICAO tables and transition levels from")
    ap.add_argument("--clean", action="store_true",
                    help="start from scratch: drop what EuroScope saved into the prfs (session, ATIS, recent "
                         "files) and its runway selections (.rwy)")
    args = ap.parse_args()
    global CHARTS
    CHARTS = args.charts
    # EuroScope keeps the plugin DLLs and sector files open, and writes its prf back when it closes
    running = subprocess.run(["tasklist", "/FI", "IMAGENAME eq EuroScope.exe", "/NH"],
                             capture_output=True, text=True, errors="replace").stdout
    if "EuroScope.exe" in running:
        sys.exit("EuroScope is running: close it first")
    global CLEAN
    CLEAN = args.clean
    if CLEAN:
        for fir in args.fir:
            for f in (Path(args.out) / FIRS_DIR / fir).glob("*.rwy"):
                f.unlink()
    b = Builder(args)
    for fir in b.a.fir:
        s = b.build_fir(fir)
        print(f"{fir}: airports {len(s.airports)} runways {len(s.runways)} fixes {len(s.fixes)} "
              f"vor {len(s.vors)} ndb {len(s.ndbs)} sid {len(s.sids)} star/iap {len(s.stars)} "
              f"regions {len(s.regions)} geo {sum(map(len, s.geo.values()))} positions {len(s.positions)} "
              f"sidsstars {len(s.sidsstars)}")
    b.write_shared()
    if b.unresolved:
        lines = [f"{fir}\t{name}\t{n}" for (fir, name), n in sorted(b.unresolved.items())]
        (Path(b.a.out) / "tools" / "unresolved.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
        print(f"unresolved names: {len(b.unresolved)} (tools/unresolved.txt)")


if __name__ == "__main__":
    main()
