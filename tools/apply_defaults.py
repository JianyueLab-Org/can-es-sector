"""Default map layers of every seat, the EuroScope way. Run after build_es.py (and the theme scripts):

    python -X utf8 tools/apply_defaults.py

1. maps/<FIR>.txt: the navaid layers are split into VOR and NDB (symbols and idents each), so a seat
   can show the VORs alone. The old combined layers (ENR/Navaids, ENR/Navaid IDs) are replaced.
2. Every radar ASR (ACC, APP, TWR; not the ground windows), and its copy in Data/Reset:
   - on:  VORs and their idents, airport symbols, main airport codes, area sector lines (high),
          all APP sector boundaries;
   - off: the extended centrelines - JurinasSector draws those itself for the runways ticked in
     EuroScope's runway dialog (the layers stay in the MAPS menu).
Running it twice changes nothing.
"""
import hashlib
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MAPS = ROOT / "Data" / "Plugins" / "JurinasSector" / "maps"
FIRS = ["ZBPE", "ZGZU", "ZHWH", "ZJSA", "ZLHW", "ZPKM", "ZSHA", "ZWUQ", "ZYSH"]


def layer_id(key):  # as build_es.py
    return hashlib.md5(key.encode("utf-8")).hexdigest()[:8]


OLD_SYM, OLD_TXT = "ENR 航路/导航台", "ENR 航路/导航台识别码"
NEW = {  # (old layer, kind) -> (key, menu)
    ("S", "v"): ("ENR 航路/VOR", "ENR/VOR"),
    ("S", "n"): ("ENR 航路/NDB", "ENR/NDB"),
    ("T", "v"): ("ENR 航路/VOR 识别码", "ENR/VOR IDs"),
    ("T", "n"): ("ENR 航路/NDB 识别码", "ENR/NDB IDs"),
}
# plus the area sector lines (high) and every APP sector boundary, on every radar seat (towers too)
ON = [layer_id(k) for k in ("ENR 航路/VOR", "ENR 航路/VOR 识别码", "AD 机场/机场", "AD 机场/机场代码 · 主要",
                            "ACC 区域/区域扇区 · 高空", "TMA 终端/全部进近扇区")]
OFF = {layer_id(OLD_SYM), layer_id(OLD_TXT)}


def read(p, enc):
    raw = p.read_bytes().decode(enc)
    return raw, ("\r\n" if "\r\n" in raw else "\n"), raw.replace("\r\n", "\n").split("\n")


def split_navaids(p):
    raw, nl, src = read(p, "utf-8")
    blocks, cur = [], None  # [(key, lines)]
    head = []
    for l in src:
        if l.startswith("Y\t"):
            cur = (l.split("\t")[2], [l])
            blocks.append(cur)
        elif cur is None:
            head.append(l)
        else:
            cur[1].append(l)
    keys = [b[0] for b in blocks]
    if OLD_SYM not in keys:
        return False, set()
    kind_at = {}  # point -> v / n, from the symbols
    for k, lines in blocks:
        if k == OLD_SYM:
            for l in lines[1:]:
                f = l.split("\t")
                if f[0] == "S":
                    kind_at[f[3]] = f[1]
    out = list(head)
    for k, lines in blocks:
        if k not in (OLD_SYM, OLD_TXT):
            out += lines
            continue
        t = "S" if k == OLD_SYM else "T"
        for kind in ("v", "n"):
            body = []
            for l in lines[1:]:
                f = l.split("\t")
                if f[0] == "S" and f[1] == kind:
                    body.append(l)
                elif f[0] == "T" and kind_at.get(f[3]) == kind:
                    body.append(l)
            if body:
                key, menu = NEW[(t, kind)]
                out += [f"Y\t{layer_id(key)}\t{key}\t{menu}"] + body
    # trailing empty line of the file stays last
    if out and out[-1] != "" and src[-1] == "":
        out = [l for l in out if l != ""] + [""]
    p.write_bytes(nl.join(out).encode("utf-8"))
    return True, None


def centreline_ids():
    ids = set()
    for p in MAPS.glob("*.txt"):
        for l in p.read_bytes().decode("utf-8").splitlines():
            f = l.split("\t")
            if f[0] == "Y" and len(f) > 3 and f[3].endswith("/APP centrelines"):
                ids.add(f[1])
    return ids


def fix_asr(p, drop):
    if p.stem.endswith("_GND"):
        return False
    raw, nl, src = read(p, "gbk")
    out, changed = [], False
    for l in src:
        m = re.match(r"(PLUGIN:JurinasSector:JurinasLayers:)(.*)$", l)
        if m:
            ids = [i for i in m.group(2).split() if i not in drop and i not in OFF]
            ids += [i for i in ON if i not in ids]
            n = m.group(1) + " ".join(ids)
            changed |= n != l
            l = n
        out.append(l)
    if changed:
        p.write_bytes(nl.join(out).encode("gbk"))
    return changed


if __name__ == "__main__":
    for p in sorted(MAPS.glob("*.txt")):
        done, _ = split_navaids(p)
        print(p.name, "navaids split into VOR / NDB" if done else "unchanged")
    drop = centreline_ids()
    n = 0
    for fir in FIRS:
        for base in (ROOT / "PRC" / fir, ROOT / "Data" / "Reset" / "PRC" / fir):
            for p in sorted(base.glob("*/*.asr")):
                n += fix_asr(p, drop)
    print("ASRs changed:", n)
