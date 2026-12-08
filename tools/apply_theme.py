"""Apply the CAN-sector colour theme (grey, built from style.json's ground colours; dark grey radar background) to the generated
files. build_es.py writes the vatSys colours; run this afterwards:

    python -X utf8 tools/apply_theme.py

Touches: JurinasSector maps/*.txt and procs.txt, JurinasSector colours.txt, Data/Settings/Symbology.txt,
TopSkySettings.txt, GRpluginSettings.txt. Colours not listed here (EuroScope's functional red /
yellow / green, white) are left as they are. Running it twice changes nothing.
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DATA = ROOT / "Data"

# ---- palette: style.json greys and accents
P = {
    "panel": "262626", "black": "313131", "apron": "3A3A3A", "g4": "4A4A4A", "ground": "555555",
    "g5": "5A5A5A", "g6": "6A6A6A", "aerodrome": "737373", "taxi": "7F7F7F", "g9": "A0A0A0",
    "g10": "B4B4B4", "g11": "C8C8C8", "text": "EAEAEA", "white": "F5F5F7",
    "orange": "FDBF6F", "orange_dim": "C89A5C", "sand": "FACD89",
    "blue": "9ED2FD", "blue_dim": "7FA8CC",
    # STARs: mint green, clear of the blue sector boundaries (APP / TWR seats, all APP sectors)
    "star": "7CCB9E", "star_dim": "5FA07D", "blue_dark": "6E8FA8", "blue_deep": "4F6578",
    "mva": "8A7050", "red": "FF4040", "warn": "FF9632",
    # radar background mid-dark grey (between style.json apron and ground); map lines above it, runway
    # surfaces = style.json runway, darker than the background
    "bg": "3C3C3C",
    # labels and tracks: light enough to read on bg (unconcerned ~8:1, handed off ~5:1, unknown ~4:1)
    "lbl_un": "C8C8C8", "lbl_red": "A8A8A8", "lbl_unk": "989898", "trk": "BEBEBE", "pot": "A8C8E6", "rwy_map": "313131", "l4": "5C5C5C", "l5": "666666", "l6": "707070", "l66": "787878",
    "l7": "848484", "l8": "999999", "app_area": "6A88A6",
}

# ---- plugin map layers and STARs: old vatSys colour -> theme
MAP = {
    "9A7FB8": P["orange_dim"],  # SIDs
    "4D8AA8": P["star"],        # STARs (also procs.txt)
    "7FA8CC": P["star"],        # STARs of the earlier blue theme
    "56C2D6": P["blue"],        # ILS approaches
    "C9A861": P["orange"],      # VOR / NDB approaches
    "8F7352": P["mva"],         # MVA
    "5D646B": P["l6"],          # extended centrelines
    "737B82": P["l8"],        # waypoint names
    "4F565C": P["l6"],          # waypoints
    "A3AAB9": P["g10"],         # navaid IDs
    "8D95A8": P["g9"],          # navaids
    "30353A": P["l4"],       # airways (other)
    "4B5157": P["l5"],          # airways RNAV
    "ECEEF0": P["white"],       # runway numbers
    "A8AFB5": P["g9"],          # airport codes
    "D0D4D8": P["text"],        # airport symbols
    "5A6168": P["rwy_map"],     # TWR runway surfaces: darker than the background
    "8A9198": P["g9"],          # FIR boundary
    "B4BBC2": P["g11"],         # area seat boundaries
    "5F6B77": P["l7"],          # sectors high
    "7D6C4E": P["l66"],      # sectors low
    "6FA8A0": P["blue_dark"],   # APP / TWR seat boundaries
    "5A948D": P["app_area"],   # all APP sectors
    "33383E": P["l4"],       # all TWR sectors
}

# ---- JurinasSector's own colours (colours.txt): name RRGGBBAA
PLUGIN = {
    "Own": P["orange"] + "FF",
    "Hue0": P["blue"] + "FF", "Hue1": "E0B4B4FF", "Hue2": "B4A0C8FF", "Hue3": "8FA07AFF",
    "Hue4": "A0B4E0FF", "Hue5": "7FB5B0FF", "Hue6": "C8B46EFF", "Hue7": P["g9"] + "FF",
    "LabelText": P["text"] + "FF", "LabelPlate": P["panel"] + "D7",
    "ButtonText": P["text"] + "FF", "ButtonPlate": P["black"] + "E6", "ButtonEdge": P["taxi"] + "FF",
    "Halo": "1C1C1CB4", "Hover": P["white"] + "FF",
    "ProcFix": P["g9"] + "FF", "ProcName": P["star"] + "FF", "Handover": P["sand"] + "FF",
    "Centreline": P["l6"] + "FF",  # extended centrelines of the active runways
}

# ---- EuroScope Symbology.txt: item -> colour
SYM = {
    "Airports:symbol": "text", "Airports:name": "g9",
    "Low airways:line": "l4", "Low airways:name": "l8",
    "High airways:line": "l5", "High airways:name": "l8",
    "Fixes:symbol": "l6", "Fixes:name": "l8",
    "Sids:line": "orange_dim", "Stars:line": "star_dim",
    "ARTCC high boundary:line": "l7", "ARTCC boundary:line": "g9", "ARTCC low boundary:line": "l66",
    "VORs:symbol": "g9", "VORs:name": "g10", "VORs:frequency": "g10",
    "NDBs:symbol": "g9", "NDBs:name": "g10", "NDBs:frequency": "g10",
    "Runways:centerline": "white", "Runways:extended centerline": "g9", "Runways:name": "white",
    "Datablock:non concerned": "lbl_un", "Datablock:notified": "blue", "Datablock:assumed": "white",
    "Datablock:transfer to me initiated": "orange", "Datablock:redundant": "lbl_red",
    "Datablock:information": "sand", "Datablock:arrivals": "blue", "Datablock:departures": "orange",
    "Datablock:user 6": "orange", "Datablock:emergency": "red",
    "Datablock:detailed background": "black", "Datablock:active item background": "apron",
    "Datablock:arrival background": "2A3540", "Datablock:departure background": "40352A",
    "Datablock:AC list background": "panel", "Datablock:AC list selected background": "g4",
    "Datablock:dimmed at conflict detection": "lbl_unk",
    "Controller:normal": "text", "Controller:breaking": "orange", "Controller:timeout": "taxi",
    "Metar:normal": "text", "Metar:modified": "orange", "Metar:timeout": "taxi",
    "Other:distance line": "sand", "Other:distance values": "sand", "Other:freetext": "text",
    "Other:range rings": "l4", "Other:plane range rings": "l5",
    "Other:list title bar": "white", "Other:list header": "g9",
    "Other:normal menu item": "text", "Other:disabled menu item": "aerodrome",
    "Transitions:transition grid": "ground",
    "Chat:text": "text", "Chat:background": "panel", "Chat:name normal": "g9", "Chat:name unread": "orange",
    "Sector:line": "l66",
    "Sector:active sector background": "bg", "Sector:inactive sector background": "bg",
}

# ---- TopSky / Ground Radar: setting -> colour
TOPSKY = {
    "Color_Background": "bg", "Color_WM_Bg": "black", "Color_WM_Fg": "text", "Color_WM_Border": "ground",
    "Color_Foreground": "g11", "Color_Assumed": "white",
    "Color_Concerned": "blue", "Color_Informed": "blue", "Color_Coordination": "orange",
    "Color_Redundant": "lbl_red", "Color_Unconcerned": "lbl_un", "Color_Potential": "pot",
    "Color_Unknown": "lbl_unk", "Color_Track_Default": "trk",
    "Color_Field_Highlight": "sand", "Color_Information": "sand",
    "Color_Flight_Leg": "blue", "Color_Heading_Vector": "orange", "Color_QDM": "g9",
    "Color_Warning": "warn", "Color_Warning_FL": "warn", "Color_Urgency": "red", "Color_Urgency_FL": "red",
}
GR = {
    "Color_Departure": "orange", "Color_Arrival": "blue", "Color_Unknown": "g10",
    "Color_Warning": "warn", "Color_Caution": "sand",
    "Color_RawVideo": "trk", "Color_RawVideoHistory": "lbl_unk", "Color_Runway": "black",
    "Color_Background": "bg", "Color_WBackground": "black", "Color_WForeground": "text", "Color_WTitleBar": "apron",
    "Color_SelectedLabelFill_Gnd": "apron",
}


def hexof(v):
    return P.get(v, v)


def rgb(v):
    h = hexof(v)
    return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)


def recolour_maps():
    pat = re.compile(r"(?<![0-9A-F])(" + "|".join(MAP) + r")([0-9A-F]{2})(?![0-9A-F])")
    n = 0
    files = sorted((DATA / "Plugins/JurinasSector/maps").glob("*.txt")) + [DATA / "Plugins/JurinasSector/procs.txt"]
    for f in files:
        t = f.read_bytes().decode("utf-8")
        t2, k = pat.subn(lambda m: MAP[m.group(1)] + m.group(2), t)
        if k:
            f.write_bytes(t2.encode("utf-8"))
            n += k
    return n


def write_plugin_colours():
    o = ["# JurinasSector colours (CAN-sector theme, tools/apply_theme.py): name RRGGBBAA"]
    o += [f"{k}\t{v}" for k, v in PLUGIN.items()]
    (DATA / "Plugins/JurinasSector/colours.txt").write_bytes(("\r\n".join(o) + "\r\n").encode("utf-8"))


def recolour_symbology():
    f = DATA / "Settings/Symbology.txt"
    t = f.read_bytes().decode("gbk")
    n = 0

    def fix(m):
        nonlocal n
        key = m.group(1)
        if key not in SYM:
            return m.group(0)
        r, g, b = rgb(SYM[key])
        n += 1
        return f"{key}:{r | g << 8 | b << 16}:"
    t = re.sub(r"^([A-Za-z ]+:[A-Za-z0-9 ]+):(\d+):", fix, t, flags=re.M)
    f.write_bytes(t.encode("gbk"))
    return n


def recolour_settings(f, table):
    t = f.read_bytes().decode("gbk")
    n = 0

    def fix(m):
        nonlocal n
        if m.group(1) not in table:
            return m.group(0)
        n += 1
        return "{}={},{},{}".format(m.group(1), *rgb(table[m.group(1)]))
    t = re.sub(r"^(Color_[A-Za-z_]+)=\d+,\d+,\d+", fix, t, flags=re.M)
    f.write_bytes(t.encode("gbk"))
    return n


if __name__ == "__main__":
    print("map / STAR colours:", recolour_maps())
    write_plugin_colours()
    print("plugin colours.txt:", len(PLUGIN))
    print("Symbology items:", recolour_symbology())
    print("TopSky:", recolour_settings(DATA / "Plugins/TopSky/TopSkySettings.txt", TOPSKY))
    print("Ground Radar:", recolour_settings(DATA / "Plugins/GRplugin/GRpluginSettings.txt", GR))
