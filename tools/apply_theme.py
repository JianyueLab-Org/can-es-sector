"""Apply the CAN-sector colour theme (grey, built from style.json's ground colours; mid-grey radar background,
style.json's aerodrome grey) to the generated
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
# The radar background is style.json's aerodrome grey (737373), as in the VATPRC vatSys profiles (mid-grey
# ASD): map lines and secondary text sit darker than it, what matters (own seat boundaries, STARs,
# approaches, SIDs, assumed / incoming / outgoing tags) lighter, so either stands off the background.
P = {
    "panel": "262626", "black": "313131", "apron": "3A3A3A", "g4": "4A4A4A", "ground": "555555",
    "g5": "5A5A5A", "g6": "6A6A6A", "aerodrome": "737373", "taxi": "7F7F7F",
    # map greys, darkest = most important (FIR boundary, navaids); g11: area seat boundaries, light
    "g9": "2B2B2B", "g10": "242424", "g11": "EDEDED", "text": "F0F0F0", "white": "F5F5F7",
    "l4": "595959", "l5": "525252", "l6": "545454", "l66": "B0B0B0", "l7": "BEBEBE", "l8": "3A3A3A",
    "rwy_map": "313131",
    # accents, light enough to read on the mid-grey background
    "orange": "FFD08A", "orange_dim": "F5C98A", "sand": "FFE0A8",
    "blue": "BFE3FF", "blue_dim": "A9CDEB",
    "star": "A6EBC4", "star_dim": "8FD6AE", "blue_dark": "EDEDED", "blue_deep": "1F3D57",
    "app_area": "E6E6E6", "twr_area": "D2D2D2", "mva": "4A3520", "red": "6E0000", "warn": "FFE24A",
    "bg": "737373",
    "fir": "A3A3A3",  # FIR boundary: a soft light grey, 2 px, drawn over every other line
    "assumed": "C8FFC8", "concerned": "0000BC", "handover": "FFCD69",
    # tags and tracks: dark when not mine (as vatSys non-jurisdiction), light when mine / coming / going
    "lbl_un": "1E1E1E", "lbl_red": "363636", "lbl_unk": "404040", "trk": "1E1E1E", "pot": "D2E6F5",
    # window and list text, on EuroScope's dark panels
    "ui_dim": "A0A0A0", "ui_light": "DCDCDC", "ui_track": "C8C8C8",
}

# the dark theme before (radar background 3C3C3C): its map colours are moved to the ones above
# airways stay in the background: their lines at about half opacity
LAYER_ALPHA = {"ENR/Airways": "70"}
# navaid idents in the background grey: hidden on the plain background, they show over the lit own
# airspace once a sector is open (the plugin draws no halo for text in the background colour)
LAYER_TEXT = {"ENR/VOR IDs": "bg", "ENR/NDB IDs": "bg"}

PREVIOUS_TINTED = {
    "g11": "DADADA", "l66": "404040", "l7": "333333", "blue_dark": "D4ECFF", "app_area": "A8D0EE",
    "twr_area": "E8D8B0",
}
PREVIOUS_MIDGREY = {
    "l4": "626262", "l5": "5D5D5D", "l66": "5A5A5A", "l7": "4B4B4B", "blue_dark": "183A57", "app_area": "4C6D8B",
}
# a colour two layers shared before (airways and all TWR sectors were both l4): moved per layer
LAYER_PREVIOUS = {"TMA/All TWR sectors": {"626262": "twr_area", "5C5C5C": "twr_area"},
                  "ACC/FIR boundary": {"2B2B2B": "fir", "A0A0A0": "fir", "F2F2F2": "fir"}}  # FIR shared g9 with navaids

PREVIOUS = {
    "l4": "5C5C5C", "l5": "666666", "l6": "707070", "l66": "787878", "l7": "848484", "l8": "999999",
    "g9": "A0A0A0", "g10": "B4B4B4", "g11": "C8C8C8", "text": "EAEAEA",
    "orange_dim": "C89A5C", "star": "7CCB9E", "blue": "9ED2FD", "orange": "FDBF6F", "mva": "8A7050",
    "blue_dark": "6E8FA8", "app_area": "6A88A6",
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
    "8A9198": P["fir"],         # FIR boundary
    "B4BBC2": P["g11"],         # area seat boundaries
    "5F6B77": P["l7"],          # sectors high
    "7D6C4E": P["l66"],      # sectors low
    "6FA8A0": P["blue_dark"],   # APP / TWR seat boundaries
    "5A948D": P["app_area"],   # all APP sectors
    "33383E": P["twr_area"],    # all TWR sectors
}

# ---- JurinasSector's own colours (colours.txt): name RRGGBBAA
PLUGIN = {
    # live sectors: only the own airspace, lit with a neutral light infill like vatSys jurisdiction
    # (white at low alpha over the mid-grey background); nothing for the other controllers
    "OwnFill": "FFFFFF16",
    "LabelText": P["text"] + "FF", "LabelPlate": P["panel"] + "D7",
    "ButtonText": P["text"] + "FF", "ButtonPlate": P["black"] + "E6", "ButtonEdge": P["taxi"] + "FF",
    "Halo": P["bg"] + "C8", "Hover": P["white"] + "FF",  # halo in the background grey: suits dark and light text
    "Background": P["bg"] + "FF",  # strips a drag uncovers, before EuroScope redraws
    "ProcFix": P["l8"] + "FF", "ProcName": P["star"] + "FF", "ProcApp": P["blue"] + "FF", "ProcAlt": P["sand"] + "FF",  # STAR altitude constraints
    "Centreline": P["l6"] + "FF",  # extended centrelines of the active runways
}

# ---- EuroScope Symbology.txt: item -> colour
SYM = {
    "Airports:symbol": "text", "Airports:name": "g9",
    "Low airways:line": "l4", "Low airways:name": "l8",
    "High airways:line": "l5", "High airways:name": "l8",
    "Fixes:symbol": "l6", "Fixes:name": "l8",
    "Sids:line": "orange_dim", "Stars:line": "star_dim",
    "ARTCC high boundary:line": "l7", "ARTCC boundary:line": "fir", "ARTCC low boundary:line": "l66",
    "VORs:symbol": "g9", "VORs:name": "g10", "VORs:frequency": "g10",
    "NDBs:symbol": "g9", "NDBs:name": "g10", "NDBs:frequency": "g10",
    "Runways:centerline": "white", "Runways:extended centerline": "g9", "Runways:name": "white",
    "Datablock:non concerned": "lbl_un", "Datablock:notified": "concerned", "Datablock:assumed": "assumed",
    "Datablock:transfer to me initiated": "handover", "Datablock:redundant": "lbl_red",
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
    "Other:list title bar": "white", "Other:list header": "white",  # list background is transparent: header over the mid-grey map
    "Other:normal menu item": "text", "Other:disabled menu item": "aerodrome",
    "Transitions:transition grid": "ground",
    "Chat:text": "text", "Chat:background": "panel", "Chat:name normal": "ui_dim", "Chat:name unread": "orange",
    "Sector:line": "l66",
    "Sector:active sector background": "bg", "Sector:inactive sector background": "bg",
    # EuroScope's own items left at its defaults (white, pure yellow / red / green, dark red): on the
    # mid-grey background white stays, the others move to the theme's accents
    "Geo:line": "l6", "Sector:msaw": "warn",
    "Datablock:even flight level": "lbl_un", "Datablock:odd flight level": "lbl_un",
    "Datablock:ongoing requested by me": "orange", "Datablock:ongoing requested by other": "blue",
    "Datablock:ongoing accepted": "star", "Datablock:ongoing refused": "red",
    "Datablock:SCTA warning rectangle": "red", "Datablock:SCTA warning leader": "red",
    "Datablock:SCTA CFL used warning rectangle": "warn", "Datablock:SCTA CFL used warning leader": "warn",
    "Other:distance annotation": "sand", "Other:separation leader": "sand", "Other:separation leader2": "orange",
    "Other:valid airway": "star", "Other:bad direction airway": "red", "Other:unconnected airway": "red",
    "Other:direct no airway": "sand", "Other:free of conflict": "star", "Other:conflict warning": "warn",
    "Other:conflict detected": "red", "Other:route annotation": "text", "Other:off antenna range rings": "red",
    "Other:manual taxi line": "white", "Other:manual taxi line ends at predefined point": "warn",
    "Other:predefined taxi line": "star", "Other:terminal taxi line": "red",
    "Ground Network:exit": "blue", "Ground Network:taxiway": "star", "Ground Network:terminal taxiway": "red",
}

# ---- TopSky / Ground Radar: setting -> colour
TOPSKY = {
    "Color_Background": "bg", "Color_WM_Bg": "black", "Color_WM_Fg": "text", "Color_WM_Border": "ground",
    "Color_Foreground": "g11", "Color_Assumed": "assumed",
    "Color_Concerned": "concerned", "Color_Informed": "concerned", "Color_Coordination": "handover",
    "Color_Redundant": "lbl_red", "Color_Unconcerned": "lbl_un", "Color_Potential": "pot",
    "Color_Unknown": "lbl_unk", "Color_Track_Default": "trk",
    "Color_Field_Highlight": "sand", "Color_Information": "sand",
    "Color_Flight_Leg": "blue", "Color_Heading_Vector": "orange", "Color_QDM": "g9",
    "Color_Warning": "warn", "Color_Warning_FL": "warn", "Color_Urgency": "red", "Color_Urgency_FL": "red",
    # everything else TopSky draws (TopSky_Developer_Guide_Settings.xlsx): its defaults are made for light
    # grey windows, ours are dark; settings missing from TopSkySettings.txt are added
    # windows and menus (dark panels)
    "Color_WM_Active_Fg": "white", "Color_WM_Frame": "g4", "Color_Border": "panel",
    "Color_TopShadow": "g5", "Color_BottomShadow": "1A1A1A", "Color_Select": "g4", "Color_Arm": "g4",
    "Color_Trough": "panel", "Color_Deselected": "taxi", "Color_Global_Menu_Highlight": "g4",
    "Color_Radar_Win_Bg": "bg", "Color_Freq_Indicator": "sand", "Color_Suite_Highlight": "sand",
    # tracks and labels
    "Color_Track_Highlight": "white", "Color_Selected": "white", "Color_Selected_Group": "text",
    "Color_Selected_Period": "orange", "Color_Flight_Highlight": "ui_light",
    "Color_Informed_2": "concerned", "Color_Informed_3": "concerned", "Color_Information_FL": "sand",
    "Color_Potential_FL": "pot", "Color_Overflown": "lbl_red", "Color_VFR": "pot",
    "Color_Info_Coord": "orange", "Color_Proposition_In": "concerned", "Color_Proposition_Out": "orange",
    "Color_Proposition_Accepted": "star", "Color_Datalink_Logged_On": "pot",
    "Color_Sid_Star_Allocation": "orange_dim", "Color_Sid_Star_No_Allocation": "lbl_red",
    "Color_System_Calculated_TOC": "star", "Color_System_Calculated_TOD": "star",
    "Color_LatLong_Info": "text", "Color_Text_Notes": "panel", "Color_AIW_Intrusion": "warn",
    # TopSky maps and runways (the plugin draws the maps; these cover what TopSky still draws)
    "Color_Active_Map": "l7", "Color_Active_Text_Map": "l8", "Color_Preactive_Map": "l5",
    "Color_Preactive_Text_Map": "l8", "Color_Predisplay_Map": "l4",
    "Color_Map_1": "l7", "Color_Map_2": "l6", "Color_Map_3": "star", "Color_Map_4": "l4",
    "Color_Map_Auto_Label": "l8", "Color_Map_Auto_Symbol": "l6", "Color_Map_Border": "fir",
    "Color_Map_Bright": "g11", "Color_Map_Info": "text", "Color_Map_Land": "bg", "Color_Map_Symbol": "l6",
    "Color_Map_Hotspot": "red", "Color_Weather_Map": "l5",
    "Color_Active_RD_Map": "mva", "Color_Active_RD_Infill_Map": "6B6464",
    "Color_TSA_Active": "sand", "Color_TSA_Preactive": "l4", "Color_TSA_Border_Highlight": "white",
    "Color_TSA_Filter": "white",
    "Color_Runway": "rwy_map", "Color_Rwy_App_Line_Inuse": "l6", "Color_Rwy_App_Line_Not_Inuse": "l4",
    "Color_Rwy_Locked": "red",
    # conflict and separation tools
    "Color_CARD_Conflict_Number": "lbl_un", "Color_CARD_Mark_All": "warn", "Color_CARD_Mark_Own": "warn",
    "Color_CARD_Min_Sep": "panel", "Color_CARD_Time_Vector": "l8",
    "Color_SMW_Level_Band": "star", "Color_SMW_Overflight": "warn", "Color_SMW_Overlap": "red",
    "Color_SMW_Overlap_Box": "panel", "Color_SMW_Overshoot": "warn",
    "Color_SEP_Vert": "blue_deep", "Color_SEP_Tool_7": "C2B2F0",
    "Color_VAW_Profile": "blue", "Color_VAW_Sector_Limits": "ui_light", "Color_VAW_Track_Position": "ui_light",
    # CPDLC (in the dark windows)
    "Color_CPDLC_UM_Clearance": "text", "Color_CPDLC_Failed": "FF7A7A", "Color_CPDLC_Discarded": "taxi",
    "Color_CPDLC_DM_Request": "blue", "Color_CPDLC_Standby": "star", "Color_CPDLC_Urgency": "warn",
    "Color_CPDLC_Controller_Late": "warn", "Color_CPDLC_Pilot_Late": "orange", "Color_CPDLC_Unable": "orange",
}
GR = {
    "Color_Departure": "orange", "Color_Arrival": "blue", "Color_Unknown": "ui_light",
    "Color_Warning": "warn", "Color_Caution": "sand",
    "Color_RawVideo": "ui_track", "Color_RawVideoHistory": "ui_dim", "Color_Runway": "black",
    "Color_Background": "bg", "Color_WBackground": "black", "Color_WForeground": "text", "Color_WTitleBar": "apron",
    "Color_SelectedLabelFill_Gnd": "apron",
    "Color_Selected": "white", "Color_WTitleText": "white", "Color_SelectedLabelBorder_Gnd": "white",
}


def hexof(v):
    return P.get(v, v)


def rgb(v):
    h = hexof(v)
    return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)


def recolour_maps():
    # vatSys colours of a fresh build, and the previous theme's colours, to this theme
    table = dict(MAP)
    for old in (PREVIOUS, PREVIOUS_MIDGREY, PREVIOUS_TINTED):
        table.update({v: P[k] for k, v in old.items() if v != P[k]})
    n = 0
    files = sorted((DATA / "Plugins/JurinasSector/maps").glob("*.txt")) + [DATA / "Plugins/JurinasSector/procs.txt"]
    for f in files:
        t = f.read_bytes().decode("utf-8")
        out, menu, k = [], "", 0
        for line in t.split("\n"):
            if line.startswith("Y\t"):
                f4 = line.split("\t")
                menu = f4[3].rstrip("\r") if len(f4) > 3 else ""
            else:
                tab = {**table, **{o: P[v] for o, v in LAYER_PREVIOUS.get(menu, {}).items()}}
                pat = re.compile(r"(?<=\t)(" + "|".join(tab) + r")([0-9A-F]{2})(?![0-9A-F])")  # colours are tab fields
                line, c = pat.subn(lambda m: tab[m.group(1)] + m.group(2), line)
                k += c
                # see-through layers: the alpha of their lines (L colour ...) is set outright
                a = next((v for m, v in LAYER_ALPHA.items() if menu.startswith(m)), None)
                if a and line.startswith("L\t") and line[8:10] != a:
                    line = line[:8] + a + line[10:]
                    k += 1
                tc = next((P[v] for m, v in LAYER_TEXT.items() if menu == m), None)
                if tc and line.startswith("T\t") and line[2:8] != tc:
                    line = line[:2] + tc + line[8:]
                    k += 1
            out.append(line)
        if k:
            f.write_bytes("\n".join(out).encode("utf-8"))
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
    t = re.sub(r"^(Color_[A-Za-z_0-9]+)=\d+,\d+,\d+", fix, t, flags=re.M)
    # what the file does not set yet would stay at the plugin's own default: add it
    have = set(re.findall(r"^(Color_[A-Za-z_0-9]+)=", t, flags=re.M))
    nl = "\r\n" if "\r\n" in t else "\n"
    missing = [k for k in table if k not in have]
    if missing:
        if not t.endswith(nl):
            t += nl
        t += "; theme colours (tools/apply_theme.py)" + nl
        t += "".join("{}={},{},{}".format(k, *rgb(table[k])) + nl for k in missing)
        n += len(missing)
    f.write_bytes(t.encode("gbk"))
    return n


if __name__ == "__main__":
    print("map / STAR colours:", recolour_maps())
    write_plugin_colours()
    print("plugin colours.txt:", len(PLUGIN))
    print("Symbology items:", recolour_symbology())
    print("TopSky:", recolour_settings(DATA / "Plugins/TopSky/TopSkySettings.txt", TOPSKY))
    print("Ground Radar:", recolour_settings(DATA / "Plugins/GRplugin/GRpluginSettings.txt", GR))
