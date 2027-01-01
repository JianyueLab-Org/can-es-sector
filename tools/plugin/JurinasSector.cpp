// JurinasSector - EuroScope plugin for CAN-sector.
//
//  * Ground map: draws ground/<ICAO>.xml (built by tools/build_es.py from ground.json/style.json and
//    vatSys Ground.xml) with real alpha and anti-aliasing, below the targets.
//  * Live sectors: finds who holds each vatSys sector, the way vatSys
//    OnlineSectors does: a controller sits on the sector whose frequency they use; an unstaffed
//    sector falls to whoever holds the sector listing it (ResponsibleSectors), up the chain.
//    Only the own airspace is lit, like vatSys jurisdiction, minus what others hold inside it;
//    no fills or labels for the other controllers.
//
//  * Set active for arrival in EuroScope's runway dialog: the STARs of the airport's active arrival
//    runways (procs.txt), each running on into the runway's approach from the fix it ends at
//    (apps.txt, to the MAP). STARs show up to a 600 NM view, their fix names up to 450 NM; STAR
//    names are not drawn. Under each fix name its altitude constraint in metres as charted (line
//    under: at or above, over: at or below, both: at; NavData alts.txt for STARs, apps.txt for
//    approaches); the ALT button (top right) or .jalt turns them off.
//
//  * Map layers: every vatSys map (maps/<FIR>.txt: lines, fills, texts, fix/navaid symbols) is drawn
//    here instead of by EuroScope, into its cached background bitmap. The ASR names the FIR and the
//    open layers; the MAPS button (top right) or .jmap opens the Display Settings window: a filter
//    and a tree of the layers with checkboxes, like EuroScope's own, and the plugin's switches.
//
//  * Hold left ALT over a fix, navaid or airport: it is ringed and named, with its Chinese name
//    and frequency (points.txt). EuroScope's own ALT name label is suppressed (msgHook).
//
//  * Tower screens (Ground Radar display, ASR "JurinasFinal:ICAO"): a final approach view in the
//    bottom right corner: the airport's arrival runways from the runway dialog, 15 NM of final with
//    NM ticks, the aircraft on it with callsign, altitude (tens of metres) and ground speed (km/h).
//    Opposite ends fit in together; right drag pans it, the wheel zooms it (EuroScope's own view
//    stays), a middle click fits it again. Scale bar bottom left.
//
//  * Tag items ALT / CFL / GS in units chosen per aircraft; click L/M/H for the Units menu.
//  * Tag items: squawk mismatch (the assigned code in yellow while the transponder shows another),
//    note (scratch pad; a click opens an edit box: STUP / PUSH / TAXI / LUAW / DEPA / DICE / ONB / STBY
//    set the ground state, any other text is the note). Ground state words typed into the GR
//    plugin's scratch pad the same way are turned into the words EuroScope takes.
//
// Commands (per radar screen, saved in the ASR):  .jsec  live sectors on/off   .jgnd  ground map on/off
//                                                 .jstar  STARs   .jalt  STAR altitudes   .jmap  display settings
//
// Data files sit next to the DLL. Build: tools/plugin/build.bat (x86, MSVC).

#define NOMINMAX
#include <windows.h>
#include <algorithm>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>
#include <functional>
#include <commctrl.h>
#include "EuroScopePlugIn.h"

using namespace EuroScopePlugIn;
namespace G = Gdiplus;

static const char* NAME = "JurinasSector";

// ------------------------------------------------------------------ data
struct LL { double lat, lon; };

// Compact drawing store, shared by the ground map and the map layers: points are float offsets
// from the store's reference (exact to centimetres), colours packed ARGB, texts pooled; an item
// owns no allocation, so a quarter of a million ground items stay in a few MB.
struct Item {
    char kind;              // F polygon, L line, T text, S symbol
    char flag;              // F, T: has c2 | L: dashed | S: f fix, v VOR, n NDB, a airport
    float lod;              // largest view width (NM) it is drawn at; 0 = any
    float size;             // L: width, T: font size
    G::ARGB c1, c2;         // F: fill, outline | L, S: colour | T: colour, plate
    uint32_t p0, np;        // points pts[2*p0 .. 2*(p0+np))
    int32_t text;           // texts index, or -1
    float box[4];           // offsets: lat0, lon0, lat1, lon1
};
struct Store {
    double rlat = 0, rlon = 0;
    std::vector<float> pts;
    std::vector<std::wstring> texts;
    std::vector<Item> items;

    // p are absolute unless `offsets`
    void add(Item it, const std::vector<struct LL>& p, bool offsets, const std::string* text = nullptr) {
        if (p.empty()) return;
        it.p0 = (uint32_t)(pts.size() / 2);
        it.np = (uint32_t)p.size();
        it.box[0] = it.box[1] = 1e9f;
        it.box[2] = it.box[3] = -1e9f;
        for (auto& q : p) {
            float a = (float)(offsets ? q.lat : q.lat - rlat), o = (float)(offsets ? q.lon : q.lon - rlon);
            pts.push_back(a);
            pts.push_back(o);
            it.box[0] = std::min(it.box[0], a); it.box[1] = std::min(it.box[1], o);
            it.box[2] = std::max(it.box[2], a); it.box[3] = std::max(it.box[3], o);
        }
        it.text = -1;
        if (text) { it.text = (int32_t)texts.size(); texts.push_back(widenUtf8(*text)); }
        items.push_back(it);
    }
    static std::wstring widenUtf8(const std::string& s) {
        int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
        std::wstring w(n, 0);
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
        return w;
    }
    void shrink() { pts.shrink_to_fit(); texts.shrink_to_fit(); items.shrink_to_fit(); }
};
struct GAirport { std::string icao; double lat0, lon0, lat1, lon1; Store s; };

// map layers of one FIR (maps/<FIR>.txt), loaded when a screen first asks for that FIR
struct Layer { std::string id, name, menu; uint32_t i0 = 0, i1 = 0; };  // menu: ASCII path, "ENR/Waypoints"
struct FirMap { Store s; std::vector<Layer> layers; std::map<std::string, int> byId; };

struct Sector {
    std::string id, callsign, key, prefix;
    int khz = 0;
    int parent = -1;
    int layer = 0;      // 0 area, 1 approach, 2 tower: drawn in this order
    std::vector<std::vector<LL>> polys;
};

struct Proc {
    std::string icao, name;
    std::vector<std::string> rwys;  // empty: any runway
    G::Color col;
    std::vector<std::vector<LL>> lines;
    std::vector<std::pair<LL, std::wstring>> labels;
    std::vector<LL> ends;           // where the STAR ends (its last fix per runway): an approach joins there
};
// one approach transition and its final segment to the MAP (apps.txt, from NavData)
struct App { std::string icao, rwy, name; int prio; std::vector<std::pair<std::string, LL>> fixes; std::vector<std::wstring> alts; };

static std::vector<GAirport> g_ground;
static std::vector<Sector> g_sectors;
static std::vector<Proc> g_procs;
static std::vector<App> g_apps;
// STAR altitude constraints (alts.txt, metres): "ICAO STAR FIX" -> (runway or "*", text); the STARs
// listed there ("ICAO STAR"); and per fix over all STARs ("ICAO FIX"), for a STAR NavData names otherwise
static std::map<std::string, std::vector<std::pair<std::string, std::wstring>>> g_alts, g_altsFix;
static std::set<std::string> g_altStars;
static std::map<std::string, std::unique_ptr<FirMap>> g_maps;
class Type;
static std::unique_ptr<Type> g_type;  // released before GDI+ shuts down
static std::string g_dir;
static ULONG_PTR g_gdip = 0;

static std::vector<std::string> split(const std::string& s, char d) {
    std::vector<std::string> out;
    size_t a = 0, b;
    while ((b = s.find(d, a)) != std::string::npos) { out.push_back(s.substr(a, b - a)); a = b + 1; }
    out.push_back(s.substr(a));
    return out;
}

static std::vector<LL> parsePts(const std::string& s) {
    std::vector<LL> v;
    const char* p = s.c_str();
    while (*p) {
        char* e;
        double la = strtod(p, &e);
        if (e == p || *e != ',') break;
        double lo = strtod(e + 1, &e);
        v.push_back({ la, lo });
        p = (*e == ';') ? e + 1 : e;
        if (*e != ';') break;
    }
    return v;
}

static bool parseCol(const std::string& s, G::Color& c) {
    if (s.size() < 8 || s == "-") return false;
    unsigned v = strtoul(s.c_str(), nullptr, 16);
    c = G::Color((BYTE)(v & 255), (BYTE)(v >> 24), (BYTE)((v >> 16) & 255), (BYTE)((v >> 8) & 255));
    return true;
}

static std::wstring widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

// ------------------------------------------------------------------ type
// Labels are drawn as glyph outlines: Segoe UI Variable Text Semibold (Windows 11, cut for small
// sizes; Segoe UI Semibold before that), a soft dark halo when there is no plate, and rounded
// plates with a hairline edge for sign-style labels. One instance for the plugin (g_type), so the
// font is looked up once and rendered labels are shared by every screen.
class Type {
public:
    Type() {
        for (const wchar_t* n : { L"Segoe UI Variable Text Semibold", L"Segoe UI Semibold", L"Segoe UI" }) {
            fam_.reset(new G::FontFamily(n));
            if (fam_->IsAvailable()) break;
            fam_.reset();
        }
        if (!fam_) fam_.reset(G::FontFamily::GenericSansSerif()->Clone());
        fmt_.reset(G::StringFormat::GenericTypographic()->Clone());
        fmt_->SetAlignment(G::StringAlignmentCenter);
        fmt_->SetLineAlignment(G::StringAlignmentCenter);
        fmt_->SetFormatFlags(fmt_->GetFormatFlags() | G::StringFormatFlagsNoClip);
    }

    // text centred on `at`; a plate when `plate` has alpha, otherwise a halo
    // with left, `at` is the left end of the text instead of its centre.
    // Each label is rendered once into a small bitmap and then only copied, 1:1 on whole pixels.
    void draw(G::Graphics& g, const std::wstring& text, G::PointF at, float size, G::Color fg, G::Color plate,
              bool left = false) {
        if (text.empty()) return;
        const Sprite* s = sprite(text, size, fg, plate);
        if (!s) return;
        float cx = left ? at.X + s->halfW : at.X;
        g.DrawImage(s->bmp.get(), (INT)lroundf(cx - s->ox), (INT)lroundf(at.Y - s->oy), s->w, s->h);
    }

    // the drawn width of a label (its rendered sprite, so it is cached for the draw that follows)
    float width(const std::wstring& text, float size, G::Color fg) {
        const Sprite* s = text.empty() ? nullptr : sprite(text, size, fg, G::Color(0, 0, 0, 0));
        return s ? s->halfW * 2 : 0;
    }
    G::Color halo() const { return halo_; }

    void clear() { sprites_.clear(); }
    void setHalo(G::Color c) { halo_ = c; sprites_.clear(); }

private:
    struct Sprite { std::unique_ptr<G::Bitmap> bmp; float ox, oy, halfW; INT w, h; };

    const Sprite* sprite(const std::wstring& text, float size, G::Color fg, G::Color plate) {
        wchar_t k[48];
        swprintf(k, 48, L"\x1f%d %08X %08X", (int)lroundf(size * 4), (unsigned)fg.GetValue(), (unsigned)plate.GetValue());
        std::wstring key = text + k;
        auto it = sprites_.find(key);
        if (it != sprites_.end()) return &it->second;
        if (sprites_.size() > 2500) sprites_.clear();   // keeps the cache to a few MB

        G::GraphicsPath path;
        path.AddString(text.c_str(), -1, fam_.get(), G::FontStyleRegular, size, G::PointF(0, 0), fmt_.get());
        G::RectF b;
        path.GetBounds(&b);
        if (b.Width <= 0) return nullptr;
        // vertical placement by the cap height, so every plate of one size has the same height
        bool oneLine = text.find(L'\n') == std::wstring::npos;
        float top = b.Y, bot = b.Y + b.Height;
        if (oneLine) { const Cap& c = cap(size); top = c.top; bot = c.bot; }
        G::Matrix m;   // the label's centre to (0, 0)
        m.Translate(-(b.X + b.Width / 2), -(top + bot) / 2);
        path.Transform(&m);
        float w = b.Width, h = bot - top;

        G::RectF ext;
        std::unique_ptr<G::GraphicsPath> rr;
        G::Pen halo(halo_, std::max(2.2f, size * 0.24f));
        halo.SetLineJoin(G::LineJoinRound);
        if (plate.GetA() > 0) {
            float px = size * 0.38f, py = size * 0.26f;
            G::RectF r(-w / 2 - px, -h / 2 - py, w + 2 * px, h + 2 * py);
            rr.reset(new G::GraphicsPath);
            rounded(*rr, r, std::min(size * 0.22f, r.Height / 2));
            ext = r;
            G::RectF pb;
            path.GetBounds(&pb);
            G::RectF::Union(ext, ext, pb);
        } else {
            path.GetBounds(&ext, nullptr, &halo);
        }
        ext.Inflate(2, 2);
        Sprite s;
        s.w = (INT)ceilf(ext.Width);
        s.h = (INT)ceilf(ext.Height);
        s.ox = -ext.X;
        s.oy = -ext.Y;
        s.halfW = w / 2;
        s.bmp.reset(new G::Bitmap(s.w, s.h, PixelFormat32bppPARGB));
        {
            G::Graphics bg(s.bmp.get());
            bg.SetSmoothingMode(G::SmoothingModeAntiAlias);
            bg.SetPixelOffsetMode(G::PixelOffsetModeHighQuality);
            bg.TranslateTransform(s.ox, s.oy);
            if (rr) {
                G::SolidBrush pb(plate);
                bg.FillPath(&pb, rr.get());
                bool lightPlate = plate.GetR() + plate.GetG() + plate.GetB() > 3 * 150;
                if (!lightPlate) {
                    G::Pen edge(G::Color(72, fg.GetR(), fg.GetG(), fg.GetB()), 1.0f);
                    bg.DrawPath(&edge, rr.get());
                }
            } else if ((fg.GetValue() & 0xFFFFFF) != (halo_.GetValue() & 0xFFFFFF)) {
                // no halo for text in the halo's own colour (navaid idents in the background grey,
                // which show only over the lit own airspace): it would just smear the letters
                bg.DrawPath(&halo, &path);
            }
            G::SolidBrush fb(fg);
            bg.FillPath(&fb, &path);
        }
        return &(sprites_[key] = std::move(s));
    }

    std::unordered_map<std::wstring, Sprite> sprites_;
    G::Color halo_ = G::Color(150, 8, 10, 12);
    struct Cap { float top, bot; };
    const Cap& cap(float size) {
        int k = (int)lround(size * 4);
        auto it = caps_.find(k);
        if (it != caps_.end()) return it->second;
        G::GraphicsPath p;
        p.AddString(L"H", -1, fam_.get(), G::FontStyleRegular, size, G::PointF(0, 0), fmt_.get());
        G::RectF b;
        p.GetBounds(&b);
        return caps_[k] = { b.Y, b.Y + b.Height };
    }
    static void rounded(G::GraphicsPath& p, const G::RectF& r, float rad) {
        float d = rad * 2;
        p.AddArc(r.X, r.Y, d, d, 180, 90);
        p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
        p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
        p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
        p.CloseFigure();
    }
    std::unique_ptr<G::FontFamily> fam_;
    std::unique_ptr<G::StringFormat> fmt_;
    std::map<int, Cap> caps_;
};

// VATSIM callsigns compared without relief underscores: ZBAA_E__CTR = ZBAA_E_CTR
static std::string keyOf(const std::string& cs) {
    std::string k;
    for (char ch : cs) {
        char u = (char)toupper((unsigned char)ch);
        if (u == '_' && (k.empty() || k.back() == '_')) continue;
        k += u;
    }
    while (!k.empty() && k.back() == '_') k.pop_back();
    return k;
}

static void parseItem(Store& s, const std::vector<std::string>& t, bool lod, bool offsets);

// ground/<ICAO>.xml (written by tools/build_es.py), one airport a file:
//   <Ground ICAO="ZBAA" Bounds="lat0,lon0,lat1,lon1">
//     <Fill Lod Colour Outline>pts</Fill>  <Line Lod Colour Width Dash>pts</Line>
//     <Text Lod Colour Size Background Point="lat,lon">text</Text>
// Only this fixed shape is read: elements, attributes in double quotes, the five predefined entities.
static std::string xmlUnescape(const std::string& s) {
    if (s.find('&') == std::string::npos) return s;
    static const std::pair<const char*, char> ents[] = { {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'},
                                                         {"&quot;", '"'}, {"&apos;", '\''} };
    std::string o;
    for (size_t i = 0; i < s.size();) {
        bool hit = false;
        if (s[i] == '&')
            for (auto& e : ents) {
                size_t n = strlen(e.first);
                if (s.compare(i, n, e.first) == 0) { o += e.second; i += n; hit = true; break; }
            }
        if (!hit) o += s[i++];
    }
    return o;
}

static void loadGroundXml(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::string x((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    GAirport* ap = nullptr;
    size_t i = 0;
    while ((i = x.find('<', i)) != std::string::npos) {
        if (x.compare(i, 4, "<!--") == 0) { i = x.find("-->", i); if (i == std::string::npos) break; continue; }
        if (x[i + 1] == '?' || x[i + 1] == '/' || x[i + 1] == '!') { ++i; continue; }
        size_t e = x.find('>', i);
        if (e == std::string::npos) break;
        bool empty = x[e - 1] == '/';
        std::string head = x.substr(i + 1, e - i - (empty ? 2 : 1));
        size_t sp = head.find_first_of(" \t\r\n");
        std::string tag = head.substr(0, sp);
        std::map<std::string, std::string> at;
        for (size_t p = sp; p != std::string::npos && p < head.size();) {
            size_t eq = head.find('=', p);
            if (eq == std::string::npos) break;
            size_t q0 = head.find('"', eq), q1 = q0 == std::string::npos ? q0 : head.find('"', q0 + 1);
            if (q1 == std::string::npos) break;
            size_t k0 = head.find_first_not_of(" \t\r\n", p);
            at[head.substr(k0, head.find_last_not_of(" \t\r\n=", eq) + 1 - k0)] = xmlUnescape(head.substr(q0 + 1, q1 - q0 - 1));
            p = q1 + 1;
        }
        std::string body;
        if (!empty && tag != "Ground") {
            size_t c = x.find('<', e + 1);
            if (c == std::string::npos) break;
            body = xmlUnescape(x.substr(e + 1, c - e - 1));
            i = c;
        } else {
            i = e + 1;
        }
        if (tag == "Ground") {
            auto b = split(at["Bounds"], ',');
            if (b.size() < 4) { ap = nullptr; continue; }
            g_ground.push_back({ at["ICAO"], atof(b[0].c_str()), atof(b[1].c_str()), atof(b[2].c_str()), atof(b[3].c_str()), {} });
            ap = &g_ground.back();
            ap->s.rlat = ap->lat0; ap->s.rlon = ap->lon0;
            continue;
        }
        if (!ap) continue;
        // into the F / L / T token lines parseItem reads (lod lines: the view width after the kind)
        std::vector<std::string> t;
        if (tag == "Fill") t = { "F", at["Lod"], at["Colour"], at.count("Outline") ? at["Outline"] : "-", body };
        else if (tag == "Line") t = { "L", at["Lod"], at["Colour"], at["Width"], at["Dash"], body };
        else if (tag == "Text") t = { "T", at["Lod"], at["Colour"], at["Size"], at.count("Background") ? at["Background"] : "-",
                                      at["Point"], body };
        else continue;
        parseItem(ap->s, t, true, false);
    }
}

static void loadGround(const std::string& dir) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "*.xml").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::string> files;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) files.push_back(fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(files.begin(), files.end());
    g_ground.reserve(g_ground.size() + files.size());  // ap pointers stay valid while one file loads
    for (auto& fn : files) loadGroundXml(dir + fn);
    for (auto& a : g_ground) a.s.shrink();
}

// one F / L / T / S line into a store; `lod` lines (ground/<ICAO>.xml) carry the view width after the kind
static void parseItem(Store& s, const std::vector<std::string>& t, bool lod, bool offsets) {
    Item it{};
    it.kind = t[0][0];
    size_t k = 1;
    if (lod) { if (t.size() < 2) return; it.lod = (float)atof(t[k++].c_str()); }
    G::Color c1, c2;
    auto has = [&](size_t n) { return t.size() >= k + n; };
    if (it.kind == 'F' && has(3)) {
        parseCol(t[k], c1);
        it.flag = parseCol(t[k + 1], c2) ? 1 : 0;
        it.c1 = c1.GetValue(); it.c2 = c2.GetValue();
        s.add(it, parsePts(t[k + 2]), offsets);
    } else if (it.kind == 'F' && has(2)) {      // map layers: F colour pts
        parseCol(t[k], c1);
        it.c1 = c1.GetValue();
        s.add(it, parsePts(t[k + 1]), offsets);
    } else if (it.kind == 'L' && has(4)) {
        parseCol(t[k], c1);
        it.c1 = c1.GetValue();
        it.size = (float)atof(t[k + 1].c_str());
        it.flag = t[k + 2] == "1";
        s.add(it, parsePts(t[k + 3]), offsets);
    } else if (it.kind == 'T' && lod && has(5)) {   // ground: T lod colour size bg pt text
        parseCol(t[k], c1);
        it.size = (float)atof(t[k + 1].c_str());
        it.flag = parseCol(t[k + 2], c2) ? 1 : 0;
        it.c1 = c1.GetValue(); it.c2 = c2.GetValue();
        s.add(it, parsePts(t[k + 3]), offsets, &t[k + 4]);
    } else if (it.kind == 'T' && !lod && has(4)) {  // map: T colour size pt text
        parseCol(t[k], c1);
        it.size = (float)atof(t[k + 1].c_str());
        it.c1 = c1.GetValue();
        s.add(it, parsePts(t[k + 2]), offsets, &t[k + 3]);
    } else if (it.kind == 'S' && has(3)) {
        it.flag = t[k][0];
        parseCol(t[k + 1], c1);
        it.c1 = c1.GetValue();
        s.add(it, parsePts(t[k + 2]), offsets);
    }
}

static FirMap* loadMap(const std::string& fir) {
    auto it = g_maps.find(fir);
    if (it != g_maps.end()) return it->second.get();
    std::unique_ptr<FirMap> m(new FirMap);
    std::ifstream f(g_dir + "maps\\" + fir + ".txt", std::ios::binary);
    std::string l;
    while (std::getline(f, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.empty() || l[0] == '#') continue;
        auto t = split(l, '\t');
        if (t[0] == "R" && t.size() >= 3) {
            m->s.rlat = atof(t[1].c_str());
            m->s.rlon = atof(t[2].c_str());
        } else if (t[0] == "Y" && t.size() >= 3) {
            if (!m->layers.empty()) m->layers.back().i1 = (uint32_t)m->s.items.size();
            Layer y;
            y.id = t[1];
            y.name = t[2];
            y.menu = t.size() >= 4 ? t[3] : t[1];
            y.i0 = y.i1 = (uint32_t)m->s.items.size();
            m->byId[y.id] = (int)m->layers.size();
            m->layers.push_back(y);
        } else if (!m->layers.empty()) {
            parseItem(m->s, t, false, true);
        }
    }
    if (!m->layers.empty()) m->layers.back().i1 = (uint32_t)m->s.items.size();
    m->s.shrink();
    FirMap* p = m.get();
    g_maps[fir] = std::move(m);
    return p;
}

// 0 area, 1 approach, 2 tower; -1 a position that has no airspace (ground, delivery, apron...)
static int layerOf(const std::string& key) {
    std::string type = key.substr(key.rfind('_') + 1);
    return type == "CTR" || type == "FSS" ? 0 : type == "APP" || type == "DEP" ? 1 : type == "TWR" ? 2 : -1;
}

static void loadSectors(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::string l;
    std::vector<std::string> parents;
    while (std::getline(f, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.empty() || l[0] == '#') continue;
        auto t = split(l, '\t');
        if (t[0] == "S" && t.size() >= 5) {
            Sector s;
            s.id = t[1];
            s.callsign = t[2] == "-" ? "" : t[2];
            s.key = keyOf(s.callsign);
            s.prefix = s.key.substr(0, s.key.find('_'));
            s.khz = (int)lround(atof(t[3].c_str()) * 1000);
            s.layer = layerOf(s.key);
            g_sectors.push_back(s);
            parents.push_back(t[4]);
        } else if (t[0] == "B" && t.size() >= 2 && !g_sectors.empty()) {
            auto p = parsePts(t[1]);
            if (p.size() >= 3) g_sectors.back().polys.push_back(p);
        }
    }
    std::map<std::string, int> idx;
    for (int i = 0; i < (int)g_sectors.size(); i++) idx[g_sectors[i].id] = i;
    for (int i = 0; i < (int)g_sectors.size(); i++) {
        auto it = idx.find(parents[i]);
        if (it != idx.end() && it->second != i) g_sectors[i].parent = it->second;
    }
}

// STARs: P icao name runways colour | L lat,lon;... | X lat,lon text
static void loadProcs(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::string l;
    while (std::getline(f, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        auto t = split(l, '\t');
        if (t[0] == "P" && t.size() >= 5) {
            Proc p;
            p.icao = t[1];
            p.name = t[2];
            if (t[3] != "-") p.rwys = split(t[3], ' ');
            if (!parseCol(t[4], p.col)) p.col = G::Color(255, 200, 200, 200);
            g_procs.push_back(std::move(p));
        } else if (g_procs.empty()) {
            continue;
        } else if (t[0] == "L" && t.size() >= 2) {
            auto pts = parsePts(t[1]);
            if (pts.size() >= 2) g_procs.back().lines.push_back(std::move(pts));
        } else if (t[0] == "X" && t.size() >= 3) {
            auto pts = parsePts(t[1]);
            if (!pts.empty()) g_procs.back().labels.push_back({ pts[0], widen(t[2]) });
        }
    }
    // a STAR's ends: the last points of its lines that no line of it continues from
    auto same = [](const LL& a, const LL& b) { return fabs(a.lat - b.lat) < 1e-4 && fabs(a.lon - b.lon) < 1e-4; };
    for (auto& p : g_procs)
        for (auto& l : p.lines) {
            const LL& e = l.back();
            bool cont = false, dup = false;
            for (auto& m : p.lines) cont = cont || same(m.front(), e);
            for (auto& x : p.ends) dup = dup || same(x, e);
            if (!cont && !dup) p.ends.push_back(e);
        }
}

// approaches: A icao rwy approach prio fix:lat,lon;...
static void loadApps(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::string l;
    while (std::getline(f, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        auto t = split(l, '\t');
        if (t.size() < 6 || t[0] != "A") continue;
        App a{ t[1], t[2], t[3], atoi(t[4].c_str()), {} };
        for (auto& w : split(t[5], ';')) {
            size_t c = w.find(':');
            if (c == std::string::npos) continue;
            auto pt = parsePts(w.substr(c + 1));
            if (!pt.empty()) a.fixes.push_back({ w.substr(0, c), pt[0] });
        }
        auto al = t.size() > 6 ? split(t[6], ';') : std::vector<std::string>();
        if (al.size() != a.fixes.size()) al.assign(a.fixes.size(), "-");
        for (auto& x : al) a.alts.push_back(x == "-" ? L"" : widen(x));
        if (a.fixes.size() >= 2) g_apps.push_back(std::move(a));
    }
}

// STAR altitude constraints: C icao star rwy fix text
static void loadAlts(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::string l;
    while (std::getline(f, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        auto t = split(l, '\t');
        if (t.size() < 6 || t[0] != "C") continue;
        for (auto& rwy : split(t[3], ',')) {   // "10L,10R": the limit of either
            g_alts[t[1] + " " + t[2] + " " + t[4]].push_back({ rwy, widen(t[5]) });
            g_altsFix[t[1] + " " + t[4]].push_back({ rwy, widen(t[5]) });
        }
        g_altStars.insert(t[1] + " " + t[2]);
    }
}

// ALT-hover points: P kind ident lat lon chinese-name frequency  (kind V VOR, N NDB, F fix, A airport;
// written by the build from the sector files, Chinese names from the Chinese AIP; "-" = none)
struct NamedPoint { double lat, lon; char kind; std::wstring text; };
static std::vector<NamedPoint> g_points;
static void loadPoints(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::string l;
    while (std::getline(f, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        auto t = split(l, '\t');
        if (t[0] != "P" || t.size() < 7) continue;
        NamedPoint p;
        p.kind = t[1].empty() ? 'F' : t[1][0];
        p.lat = atof(t[3].c_str());
        p.lon = atof(t[4].c_str());
        std::string s = t[2];
        if (t[5] != "-") s += "  " + t[5];
        if (t[6] != "-") s += "\n" + t[6];
        p.text = widen(s);
        g_points.push_back(std::move(p));
    }
}

// ------------------------------------------------------------------ live coverage
struct Holder { std::string key, callsign; int khz; bool me; };

// ------------------------------------------------------------------ colours
// colours.txt (from the vatSys palette, written by the build): name RRGGBBAA; defaults if missing
static std::map<std::string, G::ARGB> g_col;
static void loadColours(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::string l;
    while (std::getline(f, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        auto t = split(l, '\t');
        G::Color c;
        if (t.size() >= 2 && l[0] != '#' && parseCol(t[1], c)) g_col[t[0]] = c.GetValue();
    }
}
static G::Color col(const char* name, G::Color def) {
    auto it = g_col.find(name);
    return it == g_col.end() ? def : G::Color(it->second);
}
// own airspace: a flat light infill over the background (OwnFill, alpha used as is), like vatSys
// shows its jurisdiction
static G::Color ownFill() { return col("OwnFill", G::Color(56, 255, 255, 255)); }

// one orientation, so overlapping polygons do not cancel in a winding fill
static void oneWay(std::vector<G::PointF>& poly) {
    double a = 0;
    for (size_t k = 0; k < poly.size(); k++) {
        const auto& p = poly[k]; const auto& r = poly[(k + 1) % poly.size()];
        a += (double)p.X * r.Y - (double)r.X * p.Y;
    }
    if (a < 0) std::reverse(poly.begin(), poly.end());
}

static bool usableKhz(int k) { return k >= 118000 && k < 137000 && k != 199998; }

// sector index -> holder index (or -1)
static std::vector<int> owners(const std::vector<Holder>& hs) {
    std::vector<int> seated(g_sectors.size(), -1);
    for (int h = 0; h < (int)hs.size(); h++) {
        std::vector<int> same, pref;
        for (int i = 0; i < (int)g_sectors.size(); i++)
            if (g_sectors[i].khz == hs[h].khz) same.push_back(i);
        // a frequency shared by several sectors: prefer the controller's own callsign, then prefix
        for (int i : same) if (g_sectors[i].key == hs[h].key) pref.push_back(i);
        if (pref.empty()) {
            std::string pre = hs[h].key.substr(0, hs[h].key.find('_'));
            for (int i : same) if (g_sectors[i].prefix == pre) pref.push_back(i);
        }
        // a callsign of another prefix: only a sector of its own kind
        if (pref.empty())
            for (int i : same) if (g_sectors[i].layer == layerOf(hs[h].key)) pref.push_back(i);
        for (int i : pref) if (seated[i] < 0 || hs[h].me) seated[i] = h;
    }
    std::vector<int> own(g_sectors.size(), -1);
    for (int i = 0; i < (int)g_sectors.size(); i++) {
        int cur = i, guard = 0;
        while (cur >= 0 && guard++ < 32) {
            if (seated[cur] >= 0) { own[i] = seated[cur]; break; }
            cur = g_sectors[cur].parent;
        }
    }
    return own;
}

// China metric RVSM levels (m) and the flight levels flown for them (100 ft), as in TopSkyAirspace LEVELS
static const int METRIC_LEVELS[][2] = {
    {600, 20}, {900, 30}, {1200, 39}, {1500, 49}, {1800, 59}, {2100, 69}, {2400, 79}, {2700, 89},
    {3000, 98}, {3300, 108}, {3600, 118}, {3900, 128}, {4200, 138}, {4500, 148}, {4800, 157},
    {5100, 167}, {5400, 177}, {5700, 187}, {6000, 197}, {6300, 207}, {6600, 217}, {6900, 226},
    {7200, 236}, {7500, 246}, {7800, 256}, {8100, 266}, {8400, 276}, {8900, 291}, {9200, 301},
    {9500, 311}, {9800, 321}, {10100, 331}, {10400, 341}, {10700, 351}, {11000, 361}, {11300, 371},
    {11600, 381}, {11900, 391}, {12200, 401}, {12500, 411}, {13100, 430}, {13700, 449}, {14300, 469},
    {14900, 489}, {15500, 509}, {16100, 528}};

// feet -> tens of metres; on (within 100 ft of) a metric level's flight level, that level's metres
static int tensOfMetres(int ft) {
    for (auto& l : METRIC_LEVELS)
        if (abs(ft - l[1] * 100) <= 100) return l[0] / 10;
    return (int)lround(ft * 0.3048 / 10);
}
// level: a flight level, else an altitude on QNH
static void fmtAlt(char* out, int ft, bool feet, bool level) {
    if (feet) snprintf(out, 16, "%c%03d", level ? 'F' : 'A', (int)lround(ft / 100.0));
    else snprintf(out, 16, "%04d", tensOfMetres(ft));
}
// assigned: the controller's value, where 1 = cleared for approach, 2 = cleared for visual approach, 0 = none.
// cleared: the flight plan's, which has neither clearance and is the final (cruise) altitude instead
static void cflText(char* out, int assigned, int cleared, bool feet, int ta) {
    if (assigned == 1 || assigned == 2) snprintf(out, 16, "%s", assigned == 1 ? "ILS" : "VA");
    else if (cleared > 2) fmtAlt(out, cleared, feet, cleared >= ta);
}

#ifndef JS_TEST
// ------------------------------------------------------------------ CAN server list
// (zoom at the mouse: EuroScope's own m_ZoomCenterUnderMouse, Data/Settings/General.txt)
static HHOOK g_cbtHook = nullptr;

// The connect dialog's server list: EuroScope adds AUTOMATIC, localhost, loopback and the SweatBox
// servers itself, before the ipaddr.txt ones. A list that holds CAN servers keeps only those.
static bool isCanServer(const char* s) { return strncmp(s, "CAN-", 4) == 0; }
static BOOL CALLBACK pruneCombo(HWND w, LPARAM) {
    char cls[32] = { 0 };
    GetClassNameA(w, cls, sizeof cls);
    if (_stricmp(cls, "ComboBox") != 0) return TRUE;
    int n = (int)SendMessageA(w, CB_GETCOUNT, 0, 0);
    if (n <= 0 || n > 500) return TRUE;
    std::vector<std::string> items(n);
    bool can = false, builtin = false;
    for (int i = 0; i < n; i++) {
        int len = (int)SendMessageA(w, CB_GETLBTEXTLEN, i, 0);
        if (len < 0 || len > 250) continue;
        char b[256] = { 0 };
        SendMessageA(w, CB_GETLBTEXT, i, (LPARAM)b);
        items[i] = b;
        can |= isCanServer(b);
        builtin |= items[i] == "AUTOMATIC" || items[i] == "localhost" || items[i] == "loopback";
    }
    if (!can || !builtin) return TRUE;
    char cur[256] = { 0 };
    GetWindowTextA(w, cur, sizeof cur);
    for (int i = n - 1; i >= 0; i--)
        if (!isCanServer(items[i].c_str())) SendMessageA(w, CB_DELETESTRING, i, 0);
    int sel = (int)SendMessageA(w, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)cur);
    SendMessageA(w, CB_SETCURSEL, sel >= 0 ? sel : 0, 0);
    return TRUE;
}
static void pruneServerLists(HWND dlg) {
    char cls[32] = { 0 };
    if (!dlg || !GetClassNameA(dlg, cls, sizeof cls) || strcmp(cls, "#32770") != 0) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(dlg, &pid);
    if (pid == GetCurrentProcessId()) EnumChildWindows(dlg, pruneCombo, 0);
}
static LRESULT CALLBACK cbtHook(int code, WPARAM w, LPARAM l) {
    if (code == HCBT_ACTIVATE) pruneServerLists((HWND)w);
    return CallNextHookEx(g_cbtHook, code, w, l);
}

// Left ALT is the plugin's hover key (drawHover, read with GetAsyncKeyState). EuroScope names the
// point under the mouse on ALT too, which put a second name next to ours: it learns of ALT only
// from the key messages (it never reads the key state), so the bare left-ALT messages are dropped
// before it sees them. Right ALT, and ALT+key combinations (Alt+F4: the other key's message keeps
// its ALT bit), are untouched.
static HHOOK g_msgHook = nullptr;
static bool finalMouse(MSG* m);   // the final approach view's own pan and zoom (after the Screen class)
static LRESULT CALLBACK msgHook(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION) {
        MSG* m = (MSG*)l;
        bool key = m->message == WM_SYSKEYDOWN || m->message == WM_SYSKEYUP ||
                   m->message == WM_KEYDOWN || m->message == WM_KEYUP;
        if (key && m->wParam == VK_MENU && !(m->lParam & (1 << 24))) m->message = WM_NULL;
        else if (w == PM_REMOVE && finalMouse(m)) m->message = WM_NULL;
    }
    return CallNextHookEx(g_msgHook, code, w, l);
}

// ------------------------------------------------------------------ screen
class Screen;
static Screen* g_shown = nullptr;        // the screen drawn last: an ASR left open behind it is not on the display
static Screen* g_finDrag = nullptr;      // the screen whose final view is being dragged (right button)
static bool g_finMiddle = false;         // the final view took the middle button down: it takes the up too
static void dlgOpen(Screen* s);       // the Display Settings window (after the Screen class)
static void dlgUpdate(Screen* s, bool rebuild);
static void dlgClosed(Screen* s);

class Screen : public CRadarScreen {
public:
    bool sectors, ground, stars, alts = true;
    std::string fir;                 // whose maps/<FIR>.txt this screen draws
    std::string finalIcao;           // tower screens: the airport of the final approach view
    std::set<std::string> on;        // ids of the open map layers
    const bool isGround;
    explicit Screen(bool g) : sectors(!g), ground(true), stars(!g), isGround(g) {}

    void OnAsrContentLoaded(bool) override {
        // defaults first: what an ASR does not say must not come over from the one shown before
        sectors = stars = !isGround;
        alts = true;
        ground = true;
        fir.clear();
        finalIcao.clear();
        on.clear();
        const char* v;
        if ((v = GetDataFromAsr("JurinasStars")) && *v) stars = *v == '1';
        if ((v = GetDataFromAsr("JurinasStarAlts")) && *v) alts = *v == '1';
        if ((v = GetDataFromAsr("JurinasSectors")) && *v) sectors = *v == '1';
        if ((v = GetDataFromAsr("JurinasGround")) && *v) ground = *v == '1';
        if ((v = GetDataFromAsr("JurinasFir")) && *v) fir = v;
        if ((v = GetDataFromAsr("JurinasFinal")) && *v) finalIcao = v;
        if ((v = GetDataFromAsr("JurinasLayers"))) {
            on.clear();
            for (auto& id : split(v, ' ')) if (!id.empty()) on.insert(id);
        }
        dlgUpdate(this, true);
    }
    void OnAsrContentToBeSaved() override {
        SaveDataToAsr("JurinasSectors", "Live sectors", sectors ? "1" : "0");
        SaveDataToAsr("JurinasGround", "Ground map", ground ? "1" : "0");
        SaveDataToAsr("JurinasStars", "STARs of active arrival runways", stars ? "1" : "0");
        if (!finalIcao.empty()) SaveDataToAsr("JurinasFinal", "Final approach view airport", finalIcao.c_str());
        SaveDataToAsr("JurinasStarAlts", "STAR altitude constraints", alts ? "1" : "0");
        if (!fir.empty()) {
            std::string ids;
            for (auto& id : on) ids += (ids.empty() ? "" : " ") + id;
            SaveDataToAsr("JurinasFir", "Map FIR", fir.c_str());
            SaveDataToAsr("JurinasLayers", "Open map layers", ids.c_str());
        }
    }
    void OnAsrContentToBeClosed() override {
        dlgClosed(this);
        if (g_shown == this) g_shown = nullptr;
        if (g_finDrag == this) { g_finDrag = nullptr; ReleaseCapture(); }
        delete this;
    }

    bool OnCompileCommand(const char* cmd) override {
        std::string c = cmd;
        for (auto& ch : c) ch = (char)tolower((unsigned char)ch);
        bool* opt = c == ".jsec" ? &sectors : c == ".jgnd" ? &ground : c == ".jstar" ? &stars : c == ".jalt" ? &alts : nullptr;
        if (opt) { *opt = !*opt; RefreshMapContent(); dlgUpdate(this, false); return true; }
        if (c == ".jmap") { dlgOpen(this); return true; }
        return false;
    }

    // the plugin's switches, as the Display Settings window shows them
    static const int OPTIONS = 4;
    bool& option(int i) { return i == 0 ? sectors : i == 1 ? ground : i == 2 ? stars : alts; }

    static const int OBJ_MAPS = 7301, OBJ_ALTS = 7303;
    void OnClickScreenObject(int type, const char*, POINT, RECT, int) override {
        if (type == OBJ_ALTS) { alts = !alts; RefreshMapContent(); dlgUpdate(this, false); }
        else if (type == OBJ_MAPS) dlgOpen(this);
    }

    // top right: MAPS (Display Settings window) and, left of it, ALT (STAR altitude constraints on/off; dimmed when off)
    void drawMenuButton(G::Graphics& g, Type& type, const RECT& r) {
        const G::Color TXT = col("ButtonText", G::Color(255, 200, 214, 222)), PLATE = col("ButtonPlate", G::Color(215, 22, 26, 30));
        G::PointF at((float)r.right - 46, (float)r.top + 16);
        type.draw(g, L"MAPS", at, 11.5f, TXT, PLATE);
        RECT mb = { (LONG)at.X - 26, (LONG)at.Y - 11, (LONG)at.X + 26, (LONG)at.Y + 11 };
        AddScreenObject(OBJ_MAPS, "MAPS", mb, false, "Display settings");
        if (!stars) return;
        G::PointF ab(at.X - 52, at.Y);
        type.draw(g, L"ALT", ab, 11.5f, alts ? TXT : G::Color(110, TXT.GetR(), TXT.GetG(), TXT.GetB()), PLATE);
        RECT b = { (LONG)ab.X - 18, (LONG)ab.Y - 11, (LONG)ab.X + 18, (LONG)ab.Y + 11 };
        AddScreenObject(OBJ_ALTS, "ALT", b, false, "STAR altitude constraints on/off");
    }

    // what is set active in EuroScope's runway dialog: airports (for arrival or departure), the
    // "ICAO RWY" runways active for arrival, and the airports having any of those
    struct Arrivals { std::set<std::string> airports, runways, withRunways; };
    static std::string firstWord(const char* s) {
        std::string n = s ? s : "";
        return n.substr(0, n.find(' '));
    }
    Arrivals arrivals() {
        Arrivals a;
        CPlugIn* pl = GetPlugIn();
        for (CSectorElement e = pl->SectorFileElementSelectFirst(SECTOR_ELEMENT_AIRPORT); e.IsValid();
             e = pl->SectorFileElementSelectNext(e, SECTOR_ELEMENT_AIRPORT))
            if (e.IsElementActive(false) || e.IsElementActive(true)) a.airports.insert(firstWord(e.GetName()));
        for (CSectorElement e = pl->SectorFileElementSelectFirst(SECTOR_ELEMENT_RUNWAY); e.IsValid();
             e = pl->SectorFileElementSelectNext(e, SECTOR_ELEMENT_RUNWAY)) {
            std::string icao = firstWord(e.GetAirportName());
            for (int i = 0; i < 2; i++) {
                if (e.IsElementActive(false, i)) {
                    a.runways.insert(icao + " " + firstWord(e.GetRunwayName(i)));
                    a.withRunways.insert(icao);
                    a.airports.insert(icao);
                }
                if (e.IsElementActive(true, i)) a.airports.insert(icao);
            }
        }
        return a;
    }

    // runway ends ticked in EuroScope's runway dialog (for arrival or departure): the threshold and the
    // other end, for the extended centrelines
    struct RwyEnd { std::string name; CPosition thr, other; };
    std::vector<RwyEnd> activeEnds() {
        std::vector<RwyEnd> v;
        CPlugIn* pl = GetPlugIn();
        for (CSectorElement e = pl->SectorFileElementSelectFirst(SECTOR_ELEMENT_RUNWAY); e.IsValid();
             e = pl->SectorFileElementSelectNext(e, SECTOR_ELEMENT_RUNWAY)) {
            CPosition p0, p1;
            if (!e.GetPosition(&p0, 0) || !e.GetPosition(&p1, 1)) continue;
            for (int i = 0; i < 2; i++)
                if (e.IsElementActive(false, i) || e.IsElementActive(true, i))
                    v.push_back({ firstWord(e.GetAirportName()) + " " + firstWord(e.GetRunwayName(i)),
                                  i ? p1 : p0, i ? p0 : p1 });
        }
        return v;
    }

    // extended centrelines of the active runway ends, as EuroScope draws them: 10 NM out from the
    // threshold, ticks on both sides every NM and longer ones every 5 NM
    // Final approach view, bottom right of a tower screen: every arrival runway end of finalIcao ticked
    // in the runway dialog with 15 NM of its final, all fitted into the view (opposite ends too: the
    // runway in the middle, a final on each side). Frame: the first end, its approach coming in from
    // the left. The view pans (right drag) and zooms (wheel) on its own, without moving EuroScope's;
    // a middle click fits it again, as does a change of the runways. Scale bar bottom left.
    float finPanX = 0, finPanY = 0, finZoom = 1;   // the view's own pan (px) and zoom over the fit
    std::string finSig;                             // the runway ends shown: a change refits the view
    G::RectF finBox;                                // where the view was drawn last (client pixels)
    RECT finArea{};                                 // the radar area it was drawn in
    bool finDrawn = false;
    G::PointF finCentre() const { return G::PointF(finBox.X + finBox.Width / 2, finBox.Y + finBox.Height / 2 + 8); }

    bool finHit(HWND w, POINT c) const {
        // finDrawn is cleared whenever the view is not drawn (EuroScope redraws this layer only when
        // something changes, so a quiet screen may go long without a redraw: no time limit here)
        if (!finDrawn) return false;
        RECT cr;
        if (!GetClientRect(w, &cr) || cr.right < finArea.right || cr.bottom < finArea.bottom) return false;
        return finBox.Contains((float)c.x, (float)c.y) != 0;
    }
    void finPan(float dx, float dy) { finPanX += dx; finPanY += dy; RequestRefresh(); }
    void finWheel(POINT c, double steps) {
        // zoom about the mouse: the point under it stays put
        float z = (float)std::min(20.0, std::max(0.25, finZoom * pow(1.25, steps)));
        float f = z / finZoom;
        G::PointF o = finCentre();
        float px_ = c.x - o.X, py_ = c.y - o.Y;
        finPanX = px_ - (px_ - finPanX) * f;
        finPanY = py_ - (py_ - finPanY) * f;
        finZoom = z;
        RequestRefresh();
    }
    void finReset() { finPanX = finPanY = 0; finZoom = 1; RequestRefresh(); }

    void drawFinal(G::Graphics& g, Type& type, const RECT& r) {
        finDrawn = false;
        if (finalIcao.empty()) return;
        const float W = 380, H = 210, M = 10;
        if (r.right - r.left < W * 2 || r.bottom - r.top < H * 2) return;   // a small window: no room
        G::RectF box(r.right - W - M, r.bottom - H - M, W, H);
        finBox = box;
        finArea = r;
        finDrawn = true;
        const G::Color INK = col("LabelText", G::Color(255, 240, 240, 240)), DIM(255, 150, 150, 150);
        G::SolidBrush bg(col("LabelPlate", G::Color(215, 38, 38, 38)));
        G::Pen edge(col("ButtonEdge", G::Color(255, 127, 127, 127)), 1.0f);
        g.FillRectangle(&bg, box);
        g.DrawRectangle(&edge, box);

        std::vector<RwyEnd> ends;
        std::string names;
        CPlugIn* pl = GetPlugIn();
        for (CSectorElement e = pl->SectorFileElementSelectFirst(SECTOR_ELEMENT_RUNWAY); e.IsValid();
             e = pl->SectorFileElementSelectNext(e, SECTOR_ELEMENT_RUNWAY)) {
            if (firstWord(e.GetAirportName()) != finalIcao) continue;
            CPosition p0, p1;
            if (!e.GetPosition(&p0, 0) || !e.GetPosition(&p1, 1)) continue;
            for (int i = 0; i < 2; i++)
                if (e.IsElementActive(false, i)) {
                    std::string n = firstWord(e.GetRunwayName(i));
                    ends.push_back({ n, i ? p1 : p0, i ? p0 : p1 });
                    names += " " + n;
                }
        }
        if (names != finSig) { finSig = names; finPanX = finPanY = 0; finZoom = 1; }
        type.draw(g, widen("FINAL " + finalIcao + names), G::PointF(box.X + 8, box.Y + 11), 10.5f, INK,
                  G::Color(0, 0, 0, 0), true);
        if (ends.empty()) {
            type.draw(g, L"no arrival runway set", G::PointF(box.X + W / 2, box.Y + H / 2), 10.5f, DIM, G::Color(0, 0, 0, 0));
            return;
        }
        // flat NM plane at the first threshold: east x, north y; (ux, uy) points out along its final
        const RwyEnd& e0 = ends[0];
        double lat0 = e0.thr.m_Latitude, lon0 = e0.thr.m_Longitude, k = cos(lat0 * 3.14159265358979 / 180);
        typedef std::pair<double, double> V;
        auto plane = [&](const CPosition& q) { return V((q.m_Longitude - lon0) * 60 * k, (q.m_Latitude - lat0) * 60); };
        V ov = plane(e0.other);
        double n = sqrt(ov.first * ov.first + ov.second * ov.second);
        if (n < 0.05) return;
        double ux = -ov.first / n, uy = -ov.second / n;
        const double RANGE = 15;   // NM of final shown
        // along the first final (NM out from its threshold) and across it (NM right of its approach course)
        auto frame = [&](V v) { return V(v.first * ux + v.second * uy, v.first * -uy + v.second * ux); };
        // each end: threshold, other end, the point RANGE NM out on its final (plane)
        struct End { V thr, other, dir; };
        std::vector<End> es;
        for (auto& e : ends) {
            V tv = plane(e.thr), xv = plane(e.other);
            double dx = tv.first - xv.first, dy = tv.second - xv.second, m = sqrt(dx * dx + dy * dy);
            if (m < 0.05) continue;
            es.push_back({ tv, xv, V(dx / m, dy / m) });
        }
        // fit everything (runways and finals) into the view, then the view's own zoom and pan
        double a0 = 1e9, a1 = -1e9, r0 = 1e9, r1 = -1e9;
        for (auto& e : es)
            for (V q : { e.thr, e.other, V(e.thr.first + e.dir.first * RANGE, e.thr.second + e.dir.second * RANGE) }) {
                V f = frame(q);
                a0 = std::min(a0, f.first); a1 = std::max(a1, f.first);
                r0 = std::min(r0, f.second); r1 = std::max(r1, f.second);
            }
        double fit = std::min((W - 40) / std::max(a1 - a0, 1.0), (H - 70) / std::max(r1 - r0, 0.5));
        const float S = (float)(fit * finZoom);   // px per NM
        const double ca = (a0 + a1) / 2, cr = (r0 + r1) / 2;
        const G::PointF o = finCentre();
        auto screen = [&](V v) {
            V f = frame(v);
            return G::PointF(o.X + finPanX - (float)((f.first - ca) * S), o.Y + finPanY + (float)((f.second - cr) * S));
        };
        g.SetClip(box);
        G::Pen cl(col("Centreline", G::Color(255, 112, 112, 112)), 1.0f), rw(G::Color(255, 200, 200, 200), 3.0f);
        for (auto& e : es) {
            g.DrawLine(&rw, screen(e.thr), screen(e.other));
            auto out = [&](double d) { return screen(V(e.thr.first + e.dir.first * d, e.thr.second + e.dir.second * d)); };
            g.DrawLine(&cl, screen(e.thr), out(RANGE));
            // ticks across this final, every NM, longer every 5 NM
            G::PointF a = out(0), b = out(1);
            float tx = b.X - a.X, ty = b.Y - a.Y, tl = sqrt(tx * tx + ty * ty);
            if (tl < 0.01f) continue;
            float nx = -ty / tl, ny = tx / tl;
            for (int i = 1; i <= RANGE; i++) {
                G::PointF q = out(i);
                float h = i % 5 ? 3.0f : 6.0f;
                g.DrawLine(&cl, q.X - nx * h, q.Y - ny * h, q.X + nx * h, q.Y + ny * h);
                if (i % 5 == 0)
                    type.draw(g, std::to_wstring(i), G::PointF(q.X + fabs(nx) * 14, q.Y + fabs(ny) * 14),
                              9.5f, DIM, G::Color(0, 0, 0, 0));
            }
        }
        // aircraft: airborne or rolling, inside the view
        for (CRadarTarget rt = pl->RadarTargetSelectFirst(); rt.IsValid(); rt = pl->RadarTargetSelectNext(rt)) {
            CRadarTargetPositionData pos = rt.GetPosition();
            if (!pos.IsValid() || rt.GetGS() < 40) continue;
            G::PointF a = screen(plane(pos.GetPosition()));
            if (a.X < box.X + 4 || a.X > box.X + W - 4 || a.Y < box.Y + 20 || a.Y > box.Y + H - 4) continue;
            CFlightPlan fp = rt.GetCorrelatedFlightPlan();
            bool mine = fp.IsValid() && finalIcao == fp.GetFlightPlanData().GetDestination();
            G::Color c = mine ? INK : DIM;
            G::SolidBrush dot(c);
            g.FillRectangle(&dot, a.X - 2.5f, a.Y - 2.5f, 5.0f, 5.0f);
            int ft = pos.GetPressureAltitude();
            wchar_t lb[64];
            swprintf(lb, 64, L"%S\n%04d %d", rt.GetCallsign(), (int)lround(ft * 0.3048 / 10),
                     (int)lround(rt.GetGS() * 1.852 / 10) * 10);
            type.draw(g, lb, G::PointF(a.X + 6, a.Y - 14), 9.5f, c, G::Color(0, 0, 0, 0), true);
        }
        // scale bar, bottom left: the longest round length up to 90 px
        static const double NICE[] = { 0.1, 0.2, 0.5, 1, 2, 5, 10, 20, 50 };
        double len = NICE[0];
        for (double v : NICE) if (v * S <= 90) len = v;
        float x0 = box.X + 12, y0 = box.Y + H - 12, x1 = x0 + (float)(len * S);
        G::Pen sb(INK, 1.0f);
        g.DrawLine(&sb, x0, y0, x1, y0);
        g.DrawLine(&sb, x0, y0 - 4, x0, y0 + 1);
        g.DrawLine(&sb, x1, y0 - 4, x1, y0 + 1);
        wchar_t sl[16];
        swprintf(sl, 16, len < 1 ? L"%.1f NM" : L"%.0f NM", len);
        type.draw(g, sl, G::PointF(x1 + 6, y0 - 2), 9.5f, INK, G::Color(0, 0, 0, 0), true);
        RECT rr = r;
        g.SetClip(G::Rect(rr.left, rr.top, rr.right - rr.left, rr.bottom - rr.top));
    }

    void drawCentrelines(G::Graphics& g, const std::vector<RwyEnd>& ends) {
        if (ends.empty()) return;
        G::Pen pen(col("Centreline", G::Color(255, 112, 112, 112)), 1.0f);
        for (auto& e : ends) {
            double lat = e.thr.m_Latitude, lon = e.thr.m_Longitude;
            double k = cos(lat * 3.14159265358979 / 180);
            // flat NM plane around the threshold: x east, y north; (ux, uy) points away from the runway
            double dx = (lon - e.other.m_Longitude) * 60 * k, dy = (lat - e.other.m_Latitude) * 60;
            double n = sqrt(dx * dx + dy * dy);
            if (n < 0.05 || k < 0.01) continue;
            double ux = dx / n, uy = dy / n;
            auto at = [&](double x, double y) { return px(lat + y / 60, lon + x / 60 / k); };
            g.DrawLine(&pen, at(0, 0), at(ux * 10, uy * 10));
            for (int i = 1; i <= 10; i++) {
                double h = i % 5 ? 0.12 : 0.3, cx = ux * i, cy = uy * i;
                g.DrawLine(&pen, at(cx - uy * h, cy + ux * h), at(cx + uy * h, cy - ux * h));
            }
        }
    }

    // STARs and their approaches are drawn only up to this view width (NM), their fix names up to the
    // second; wider, the names of a busy airport pile up into one block
    static constexpr double STAR_MAX_NM = 600, STAR_FIX_NAMES_NM = 450;

    // STARs of the runways active for arrival, with their fix names (`names`); the STARs' own names
    // are not drawn
    // Altitude constraints as on the charts, under the fix name: a line under the level is at or
    // above it, a line over it at or below, both lines at. Several ("≥900/≤1500": a window, or
    // different STARs) stack, the highest on top. `at`: left end of the first row's centre line.
    void drawAlts(G::Graphics& g, Type& type, const std::wstring& alts, G::PointF at, G::Color ink) {
        struct Row { int v; std::wstring t; bool over, under; };
        std::vector<Row> rows;
        for (size_t i = 0, j; i <= alts.size(); i = j + 1) {
            j = alts.find(L'/', i);
            if (j == std::wstring::npos) j = alts.size();
            std::wstring w = alts.substr(i, j - i);
            if (w.empty()) continue;
            bool ge = w[0] == L'\u2265', le = w[0] == L'\u2264';
            std::wstring t = (ge || le) ? w.substr(1) : w;
            Row r{ _wtoi(t.c_str()), t, !ge, !le };
            if (std::none_of(rows.begin(), rows.end(), [&](const Row& x) { return x.t == r.t && x.over == r.over && x.under == r.under; }))
                rows.push_back(r);
        }
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.v > b.v; });
        const float SIZE = 10.0f, ROW = 15.0f, GAP = 6.5f;   // GAP: centre to line
        G::Pen halo(type.halo(), 3.2f), pen(ink, 1.3f);
        for (size_t k = 0; k < rows.size(); k++) {
            G::PointF c(at.X, at.Y + ROW * k);
            float w = type.width(rows[k].t, SIZE, ink);
            for (int pass = 0; pass < 2; pass++)
                for (int side = 0; side < 2; side++) {
                    if (!(side ? rows[k].under : rows[k].over)) continue;
                    float y = std::round(c.Y + (side ? GAP : -GAP)) + 0.5f;
                    g.DrawLine(pass ? &pen : &halo, c.X - 1, y, c.X + w + 1, y);
                }
            type.draw(g, rows[k].t, c, SIZE, ink, G::Color(0, 0, 0, 0), true);
        }
    }

    void drawStars(G::Graphics& g, Type& type, const Arrivals& act, bool names) {
        struct Fix { LL at; std::wstring name, alt; };
        std::map<std::pair<long, long>, Fix> fixes;
        // a STAR fix's constraints for the runways in use (all of the airport's when none is ticked)
        // what the STAR drawn says at a fix (GUVBA: >=4200 on GUVB4E, >=6000 on GUVB7X)
        auto starAlt = [&](const Proc& p, const std::wstring& name) {
            std::wstring o;
            const std::string& icao = p.icao;
            std::string fix(name.begin(), name.end());
            bool own = g_altStars.count(icao + " " + p.name) > 0;
            auto& m = own ? g_alts : g_altsFix;
            auto it = m.find(own ? icao + " " + p.name + " " + fix : icao + " " + fix);
            if (it == m.end()) return o;
            std::set<std::wstring> seen;
            for (auto& c : it->second) {
                if (c.first != "*" && act.withRunways.count(icao) && !act.runways.count(icao + " " + c.first)) continue;
                if (seen.insert(c.second).second) o += (o.empty() ? L"" : L"/") + c.second;
            }
            return o;
        };
        auto cell = [](const LL& p) { return std::make_pair(lround(p.lat * 1e4), lround(p.lon * 1e4)); };
        std::set<std::pair<const App*, size_t>> joined;
        for (auto& p : g_procs) {
            // every RNAV STAR of an active airport; only those of its arrival runways when some are ticked
            bool on = act.airports.count(p.icao) > 0;
            if (on && !p.rwys.empty() && act.withRunways.count(p.icao)) {
                on = false;
                for (auto& r : p.rwys) on = on || act.runways.count(p.icao + " " + r) > 0;
            }
            if (!on) continue;
            G::Pen pen(G::Color(215, p.col.GetR(), p.col.GetG(), p.col.GetB()), 1.3f);
            pen.SetLineJoin(G::LineJoinRound);
            std::vector<G::PointF> buf;
            for (auto& line : p.lines) {
                buf.clear();
                for (auto& q : line) buf.push_back(px(q.lat, q.lon));
                g.DrawLines(&pen, buf.data(), (INT)buf.size());
            }
            for (auto& lb : p.labels) {
                std::wstring a = alts ? starAlt(p, lb.second) : L"";
                auto it = fixes.find(cell(lb.first));
                if (it == fixes.end()) fixes[cell(lb.first)] = { lb.first, lb.second, a };
                // two STARs drawn through one fix: both their restrictions (drawAlts drops repeats)
                else if (!a.empty()) it->second.alt += (it->second.alt.empty() ? L"" : L"/") + a;
            }
            // runways ticked for arrival: the STAR runs on into that runway's approach from the fix it
            // ends at (the IAF, or wherever it meets the approach), ILS before LOC, RNP, VOR, NDB
            if (act.withRunways.count(p.icao))
                for (auto& r : act.runways) {
                    if (r.compare(0, p.icao.size() + 1, p.icao + " ") != 0) continue;
                    std::string rwy = r.substr(p.icao.size() + 1);
                    if (!p.rwys.empty() && std::find(p.rwys.begin(), p.rwys.end(), rwy) == p.rwys.end()) continue;
                    for (auto& e : p.ends) {
                        const App* best = nullptr;
                        size_t from = 0;
                        for (auto& a : g_apps) {
                            if (a.icao != p.icao || a.rwy != rwy) continue;
                            for (size_t k = 0; k + 1 < a.fixes.size(); k++)
                                if (cell(a.fixes[k].second) == cell(e)) {
                                    // the higher priority type, then the longer remaining path
                                    if (!best || a.prio < best->prio ||
                                        (a.prio == best->prio && a.fixes.size() - k > best->fixes.size() - from))
                                        best = &a, from = k;
                                    break;
                                }
                        }
                        if (best) joined.insert({ best, from });
                    }
                }
        }
        {
            G::Color c = col("ProcApp", G::Color(255, 158, 210, 253));
            G::Pen pen(G::Color(215, c.GetR(), c.GetG(), c.GetB()), 1.3f);
            pen.SetLineJoin(G::LineJoinRound);
            std::vector<G::PointF> buf;
            for (auto& j : joined) {
                buf.clear();
                for (size_t k = j.second; k < j.first->fixes.size(); k++) {
                    const auto& f = j.first->fixes[k];
                    buf.push_back(px(f.second.lat, f.second.lon));
                    // fix names along the way; the runway threshold is not named
                    if (k > j.second && f.first.compare(0, 2, "RW") != 0) {
                        auto it = fixes.find(cell(f.second));
                        if (it == fixes.end()) fixes[cell(f.second)] = { f.second, widen(f.first), alts ? j.first->alts[k] : L"" };
                        else if (alts && it->second.alt.empty()) it->second.alt = j.first->alts[k];
                    }
                }
                g.DrawLines(&pen, buf.data(), (INT)buf.size());
            }
        }
        const G::Color FIX = col("ProcFix", G::Color(255, 196, 204, 212));
        G::SolidBrush dot(G::Color(230, FIX.GetR(), FIX.GetG(), FIX.GetB()));
        const G::Color ALT = col("ProcAlt", G::Color(255, 255, 214, 150));
        for (auto& f : fixes) {
            G::PointF p = px(f.second.at.lat, f.second.at.lon);
            g.FillEllipse(&dot, p.X - 2.0f, p.Y - 2.0f, 4.0f, 4.0f);
            if (!names) continue;
            type.draw(g, f.second.name, G::PointF(p.X + 6, p.Y - 7), 10.5f, FIX, G::Color(0, 0, 0, 0), true);
            if (!f.second.alt.empty()) drawAlts(g, type, f.second.alt, G::PointF(p.X + 6, p.Y + 7), ALT);
        }
    }

    // the view in NM across, measured on the radar area itself. GetDisplayArea's corners can be far
    // wider than what is on screen (seen on a tower screen: 119 NM reported for a 13 NM view, so the
    // ground map, drawn below 80 NM, never showed); they are still used for culling, which is safe
    double viewNm(CPosition& ld, CPosition& ru) {
        GetDisplayArea(&ld, &ru);
        RECT r = GetRadarArea();
        POINT pl = { r.left, (r.top + r.bottom) / 2 }, pr = { r.right, (r.top + r.bottom) / 2 };
        CPosition a = ConvertCoordFromPixelToPosition(pl), b = ConvertCoordFromPixelToPosition(pr);
        double d = a.DistanceTo(b);
        if (d > 0) {
            // corners of the screen, so culling never cuts what is visible
            POINT c[4] = { { r.left, r.top }, { r.right, r.top }, { r.left, r.bottom }, { r.right, r.bottom } };
            double la0 = 90, la1 = -90, lo0 = 180, lo1 = -180;
            for (auto& q : c) {
                CPosition p = ConvertCoordFromPixelToPosition(q);
                la0 = std::min(la0, p.m_Latitude); la1 = std::max(la1, p.m_Latitude);
                lo0 = std::min(lo0, p.m_Longitude); lo1 = std::max(lo1, p.m_Longitude);
            }
            ld.m_Latitude = la0; ld.m_Longitude = lo0; ru.m_Latitude = la1; ru.m_Longitude = lo1;
            return d;
        }
        CPosition m, n;
        m.m_Latitude = n.m_Latitude = (ld.m_Latitude + ru.m_Latitude) / 2;
        m.m_Longitude = ld.m_Longitude;
        n.m_Longitude = ru.m_Longitude;
        return m.DistanceTo(n);
    }

    // Left ALT held: the point (fix, navaid, airport) nearest the mouse within 14 px is ringed and
    // named, with its Chinese name and frequency. Redrawn every frame while ALT is held.
    bool hoverShown = false;
    void drawHover(G::Graphics& g, Type& type, const RECT& r) {
        bool alt = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0;
        if (!alt) {
            if (hoverShown) { hoverShown = false; RequestRefresh(); }   // clears the ring
            return;
        }
        RequestRefresh();
        POINT sc;
        GetCursorPos(&sc);
        HWND w = WindowFromPoint(sc);
        DWORD pid = 0;
        if (!w || (GetWindowThreadProcessId(w, &pid), pid != GetCurrentProcessId())) return;
        POINT c = sc;
        ScreenToClient(w, &c);
        if (!PtInRect(&r, c)) return;
        const int R = 14;
        CPosition cp = ConvertCoordFromPixelToPosition(c);
        CPosition ex = ConvertCoordFromPixelToPosition(POINT{ c.x + R, c.y });
        CPosition ey = ConvertCoordFromPixelToPosition(POINT{ c.x, c.y + R });
        double dlat = std::max(fabs(ey.m_Latitude - cp.m_Latitude), fabs(ex.m_Latitude - cp.m_Latitude)) * 1.5;
        double dlon = std::max(fabs(ex.m_Longitude - cp.m_Longitude), fabs(ey.m_Longitude - cp.m_Longitude)) * 1.5;
        const NamedPoint* best = nullptr;
        G::PointF bestAt;
        double bestD = R * R;
        for (auto& p : g_points) {
            if (fabs(p.lat - cp.m_Latitude) > dlat || fabs(p.lon - cp.m_Longitude) > dlon) continue;
            G::PointF q = px(p.lat, p.lon);
            double d = (q.X - c.x) * (q.X - c.x) + (q.Y - c.y) * (q.Y - c.y);
            // a navaid or airport wins over a fix on the same spot
            if (d < bestD || (best && d <= bestD + 1 && best->kind == 'F' && p.kind != 'F')) { best = &p; bestD = d; bestAt = q; }
        }
        hoverShown = best != nullptr;
        if (!best) return;
        G::Color hi = col("Hover", G::Color(255, 245, 220, 110));
        G::Pen halo(G::Color(170, 0, 0, 0), 4.5f), ring(hi, 2.2f);
        g.DrawEllipse(&halo, bestAt.X - 9, bestAt.Y - 9, 18.0f, 18.0f);
        g.DrawEllipse(&ring, bestAt.X - 9, bestAt.Y - 9, 18.0f, 18.0f);
        type.draw(g, best->text, G::PointF(bestAt.X + 16, bestAt.Y - 16), 14, hi, G::Color(225, 12, 14, 16), true);
    }

    G::PointF px(double lat, double lon) {
        CPosition p;
        p.m_Latitude = lat;
        p.m_Longitude = lon;
        POINT q = ConvertCoordFromPositionToPixel(p);
        return G::PointF((float)q.x, (float)q.y);
    }

    void OnRefresh(HDC hdc, int phase) override {
        g_shown = this;
        // Everything is drawn into EuroScope's background bitmap, which it keeps until the view or the
        // map content changes. The other phases only look (once a second) whether the live content
        // shown there - who holds which sector, the active airports and runways - has changed.
        if (phase == REFRESH_PHASE_BEFORE_TAGS) {
            DWORD now = GetTickCount();
            if (now - lastCheck >= 1000) {
                lastCheck = now;
                if (liveSignature() != lastSig) RefreshMapContent();
            }
            drawPanStrips(hdc);
            return;
        }
        if (phase != REFRESH_PHASE_BACK_BITMAP && phase != REFRESH_PHASE_AFTER_LISTS) return;
        if (!g_type) { g_type.reset(new Type); g_type->setHalo(col("Halo", G::Color(150, 8, 10, 12))); }
        Type& type = *g_type;
        CPosition ld, ru;
        double nm = viewNm(ld, ru);
        G::Graphics g(hdc);
        g.SetSmoothingMode(G::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(G::PixelOffsetModeHalf);
        g.SetInterpolationMode(G::InterpolationModeNearestNeighbor);  // labels are copied 1:1
        RECT r = GetRadarArea();
        g.SetClip(G::Rect(r.left, r.top, r.right - r.left, r.bottom - r.top));
        if (phase == REFRESH_PHASE_AFTER_LISTS) {
            drawFinal(g, type, r);
            drawMenuButton(g, type, r);
            drawHover(g, type, r);
            return;
        }
        // where the background was drawn: a pan moves this point, see drawPanStrips
        bbAnchor = ConvertCoordFromPixelToPosition(POINT{ (r.left + r.right) / 2, (r.top + r.bottom) / 2 });
        bbAt = px(bbAnchor.m_Latitude, bbAnchor.m_Longitude);
        bbNm = nm;
        bbValid = true;
        // timing of each part, written to perf.log when a file perf.on is next to the DLL
        LARGE_INTEGER f0, t[7];
        QueryPerformanceFrequency(&f0);
        QueryPerformanceCounter(&t[0]);
        lastSig = liveSignature();
        QueryPerformanceCounter(&t[1]);
        drawBackground(g, type, nm, ld, ru, r, true, t + 1);
        if (perfOn()) {
            auto d = [&](int a, int b) { return (t[b].QuadPart - t[a].QuadPart) * 1000.0 / f0.QuadPart; };
            FILE* lf = fopen((g_dir + "perf.log").c_str(), "a");
            if (lf) {
                fprintf(lf, "%lu %dx%d nm %.1f sig %.1f ground %.1f sectors %.1f map %.1f arr %.1f total %.1f ms%s\n",
                        GetTickCount(), (int)(r.right - r.left), (int)(r.bottom - r.top), nm, d(0, 1), d(1, 2), d(2, 3),
                        d(3, 4), d(4, 5), d(0, 5), tileNote.c_str());
                fclose(lf);
            }
        }
    }

    // While the view is dragged EuroScope only moves its old background bitmap with the mouse and draws
    // it again after the button is let go; the strip that comes into view stays empty until then. The
    // tag phase does run on every move, with the new view, so the strips are drawn there: the ground
    // tiles mostly exist already and the rest is clipped to the strips.
    CPosition bbAnchor;
    G::PointF bbAt;
    double bbNm = 0;
    bool bbValid = false;
    void drawPanStrips(HDC hdc) {
        if (!bbValid || !g_type) return;
        G::PointF q = px(bbAnchor.m_Latitude, bbAnchor.m_Longitude);
        int dx = (int)lroundf(q.X - bbAt.X), dy = (int)lroundf(q.Y - bbAt.Y);
        if (!dx && !dy) return;
        CPosition ld, ru;
        double nm = viewNm(ld, ru);
        if (fabs(nm - bbNm) > 0.002 * bbNm) return;   // a zoom: EuroScope draws the background again
        RECT r = GetRadarArea();
        int w = r.right - r.left, h = r.bottom - r.top;
        if (abs(dx) >= w || abs(dy) >= h) return;
        std::vector<G::Rect> strips;
        if (dx > 0) strips.push_back(G::Rect(r.left, r.top, dx, h));
        if (dx < 0) strips.push_back(G::Rect(r.right + dx, r.top, -dx, h));
        int x0 = std::max(r.left, r.left + dx), x1 = std::min(r.right, r.right + dx);
        if (dy > 0) strips.push_back(G::Rect(x0, r.top, x1 - x0, dy));
        if (dy < 0) strips.push_back(G::Rect(x0, r.bottom + dy, x1 - x0, -dy));
        G::Graphics g(hdc);
        g.SetSmoothingMode(G::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(G::PixelOffsetModeHalf);
        g.SetInterpolationMode(G::InterpolationModeNearestNeighbor);
        LARGE_INTEGER f0, t0, t1;
        QueryPerformanceFrequency(&f0);
        QueryPerformanceCounter(&t0);
        // EuroScope leaves the uncovered strips black: the background grey goes in first
        G::SolidBrush bg(col("Background", G::Color(255, 115, 115, 115)));
        for (auto& c : strips) {
            if (c.Width <= 0 || c.Height <= 0) continue;
            g.SetClip(c);
            g.FillRectangle(&bg, c);
            drawBackground(g, *g_type, nm, ld, ru, r, false);
        }
        QueryPerformanceCounter(&t1);
        if (perfOn()) {
            FILE* lf = fopen((g_dir + "perf.log").c_str(), "a");
            if (lf) {
                fprintf(lf, "%lu pan %d,%d strips %.1f ms%s\n", GetTickCount(), dx, dy,
                        (t1.QuadPart - t0.QuadPart) * 1000.0 / f0.QuadPart, tileNote.c_str());
                fclose(lf);
            }
        }
    }

    static bool perfOn() {
        static int perf = -1;
        if (perf < 0) perf = GetFileAttributesA((g_dir + "perf.on").c_str()) != INVALID_FILE_ATTRIBUTES;
        return perf > 0;
    }

    // ground, map layers, sectors and arrivals; t (optional) gets a time stamp after each part
    void drawBackground(G::Graphics& g, Type& type, double nm, const CPosition& ld, const CPosition& ru,
                        const RECT& r, bool full, LARGE_INTEGER* t = nullptr) {
        auto mark = [&](int i) { if (t) QueryPerformanceCounter(&t[i]); };
        if (ground && nm < 80) drawGround(g, type, nm, ld, ru, full);
        mark(1);
        // the own-airspace infill goes under the map, so sector lines and fixes stay crisp on it
        if (sectors && nm > 8) drawSectors(g, type);
        mark(2);
        drawMap(g, type, nm, ld, ru);
        drawCentrelines(g, activeEnds());
        mark(3);
        if (stars && nm > 8 && nm <= STAR_MAX_NM) drawStars(g, type, arrivals(), nm <= STAR_FIX_NAMES_NM);
        mark(4);
    }

    // what the live part of the background depends on
    std::string lastSig;
    DWORD lastCheck = 0;
    std::string liveSignature() {
        std::string s;
        if (sectors)
            for (auto& h : holders()) s += h.key + ":" + std::to_string(h.khz) + (h.me ? "*" : "") + ";";
        if (stars) {
            Arrivals a = arrivals();
            s += "|";
            for (auto& x : a.airports) s += x + ";";
            s += "|";
            for (auto& x : a.runways) s += x + ";";
        }
        s += "|";
        for (auto& e : activeEnds()) s += e.name + ";";
        return s;
    }

    // ---- projection
    // Store offsets to pixels. Over the view an affine fit from three corners is used when it stays
    // within half a pixel of EuroScope's own projection at the fourth corner and the centre; else
    // every point goes through EuroScope (wide views of a curved projection).
    struct Proj {
        bool affine = false;
        double rlat = 0, rlon = 0, ox = 0, oy = 0, axx = 0, axy = 0, ayx = 0, ayy = 0, lat0 = 0, lon0 = 0;
        Screen* scr = nullptr;
        G::PointF operator()(float dlat, float dlon) const {
            double lat = rlat + dlat, lon = rlon + dlon;
            if (!affine) return scr->px(lat, lon);
            double x = lon - lon0, y = lat - lat0;
            return G::PointF((float)(ox + axx * x + ayx * y), (float)(oy + axy * x + ayy * y));
        }
    };
    Proj fit(double rlat, double rlon, double lat0, double lon0, double lat1, double lon1) {
        Proj p;
        p.scr = this; p.rlat = rlat; p.rlon = rlon; p.lat0 = lat0; p.lon0 = lon0;
        G::PointF o = px(lat0, lon0), ex = px(lat0, lon1), ey = px(lat1, lon0);
        double dlon = lon1 - lon0, dlat = lat1 - lat0;
        if (dlon <= 0 || dlat <= 0) return p;
        p.ox = o.X; p.oy = o.Y;
        p.axx = (ex.X - o.X) / dlon; p.axy = (ex.Y - o.Y) / dlon;
        p.ayx = (ey.X - o.X) / dlat; p.ayy = (ey.Y - o.Y) / dlat;
        p.affine = true;
        for (auto c : { std::make_pair(lat1, lon1), std::make_pair((lat0 + lat1) / 2, (lon0 + lon1) / 2) }) {
            G::PointF e = px(c.first, c.second), a = p((float)(c.first - rlat), (float)(c.second - rlon));
            if (fabs(e.X - a.X) > 0.75f || fabs(e.Y - a.Y) > 0.75f) { p.affine = false; break; }
        }
        return p;
    }

    // ---- clipping to what can be seen: GDI+ is slow with lines and polygons running far off screen
    // (an airway at a 1 NM view is hundreds of thousands of pixels long)
    static void clipPolygon(std::vector<G::PointF>& p, const G::RectF& r) {
        std::vector<G::PointF> out;
        for (int e = 0; e < 4 && !p.empty(); e++) {
            out.clear();
            auto inside = [&](const G::PointF& q) {
                return e == 0 ? q.X >= r.X : e == 1 ? q.X <= r.X + r.Width : e == 2 ? q.Y >= r.Y : q.Y <= r.Y + r.Height;
            };
            auto cut = [&](const G::PointF& a, const G::PointF& b) {
                float t = e == 0 ? (r.X - a.X) / (b.X - a.X) : e == 1 ? (r.X + r.Width - a.X) / (b.X - a.X)
                        : e == 2 ? (r.Y - a.Y) / (b.Y - a.Y) : (r.Y + r.Height - a.Y) / (b.Y - a.Y);
                return G::PointF(a.X + t * (b.X - a.X), a.Y + t * (b.Y - a.Y));
            };
            for (size_t i = 0; i < p.size(); i++) {
                const G::PointF& a = p[i];
                const G::PointF& b = p[(i + 1) % p.size()];
                bool ia = inside(a), ib = inside(b);
                if (ia) out.push_back(a);
                if (ia != ib) out.push_back(cut(a, b));
            }
            p.swap(out);
        }
    }
    // a polyline into the runs of it that cross r, each clipped to r (Liang-Barsky per segment)
    static void clipLines(const std::vector<G::PointF>& p, const G::RectF& r, G::GraphicsPath& path) {
        std::vector<G::PointF> run;
        auto end = [&]() { if (run.size() >= 2) { path.StartFigure(); path.AddLines(run.data(), (INT)run.size()); } run.clear(); };
        for (size_t i = 0; i + 1 < p.size(); i++) {
            G::PointF a = p[i], b = p[i + 1];
            float t0 = 0, t1 = 1, dx = b.X - a.X, dy = b.Y - a.Y;
            float pp[4] = { -dx, dx, -dy, dy }, qq[4] = { a.X - r.X, r.X + r.Width - a.X, a.Y - r.Y, r.Y + r.Height - a.Y };
            bool vis = true;
            for (int k = 0; k < 4 && vis; k++) {
                if (pp[k] == 0) { if (qq[k] < 0) vis = false; continue; }
                float t = qq[k] / pp[k];
                if (pp[k] < 0) { if (t > t1) vis = false; else if (t > t0) t0 = t; }
                else { if (t < t0) vis = false; else if (t < t1) t1 = t; }
            }
            if (!vis) { end(); continue; }
            G::PointF c(a.X + t0 * dx, a.Y + t0 * dy), d(a.X + t1 * dx, a.Y + t1 * dy);
            if (t0 > 0) end();
            if (run.empty()) run.push_back(c);
            run.push_back(d);
            if (t1 < 1) end();
        }
        end();
    }

    // ---- drawing a store: one kind per pass, so fills stay under lines, lines under symbols and text
    void drawItems(G::Graphics& g, Type& type, const Store& s, uint32_t i0, uint32_t i1, char pass, const Proj& P,
                   const float vbox[4], double nm, float lineScale,
                   const std::function<bool(const Item&)>& hideText = nullptr) {
        std::vector<G::PointF> buf;
        G::RectF clip;
        g.GetVisibleClipBounds(&clip);
        clip.Inflate(64, 64);
        // Fills and lines of one style in a row go into one path and are drawn with one call: a ground
        // map is thousands of small triangles, and one GDI+ call each made panning slow.
        G::GraphicsPath batch(G::FillModeWinding);
        bool open = false;
        G::ARGB bc1 = 0, bc2 = 0;
        char bflag = 0, bkind = 0;
        float bsize = 0;
        auto flush = [&]() {
            if (!open) return;
            if (bkind == 'F') {
                G::SolidBrush b{ G::Color(bc1) };
                g.FillPath(&b, &batch);
                if (bflag) { G::Pen pen(G::Color(bc2), 1.2f); g.DrawPath(&pen, &batch); }
            } else {
                G::Pen pen(G::Color(bc1), bsize * lineScale);
                pen.SetLineJoin(G::LineJoinRound);
                if (bflag) pen.SetDashStyle(G::DashStyleDash);
                g.DrawPath(&pen, &batch);
            }
            batch.Reset();
            batch.SetFillMode(G::FillModeWinding);
            open = false;
        };
        for (uint32_t i = i0; i < i1; i++) {
            const Item& it = s.items[i];
            if (it.kind != pass || (it.lod > 0 && nm > it.lod)) continue;
            if (it.box[2] < vbox[0] || it.box[0] > vbox[2] || it.box[3] < vbox[1] || it.box[1] > vbox[3]) continue;
            if (it.kind == 'T' && hideText && hideText(it)) continue;
            const float* q = &s.pts[2 * (size_t)it.p0];
            buf.resize(it.np);
            for (uint32_t k = 0; k < it.np; k++) buf[k] = P(q[2 * k], q[2 * k + 1]);
            if (it.kind == 'F' || it.kind == 'L') {
                if (open && (it.kind != bkind || it.c1 != bc1 || it.flag != bflag || (it.kind == 'F' ? it.c2 != bc2 : it.size != bsize)))
                    flush();
                bkind = it.kind; bc1 = it.c1; bc2 = it.c2; bflag = it.flag; bsize = it.size;
                open = true;
                if (it.kind == 'F') {
                    clipPolygon(buf, clip);
                    if (buf.size() < 3) continue;
                    oneWay(buf);
                    batch.AddPolygon(buf.data(), (INT)buf.size());
                } else {
                    clipLines(buf, clip, batch);
                }
                continue;
            }
            flush();
            if (it.kind == 'S') {
                symbol(g, it.flag, buf[0], G::Color(it.c1));
            } else if (it.text >= 0) {
                type.draw(g, s.texts[it.text], buf[0], it.size, G::Color(it.c1), it.flag ? G::Color(it.c2) : G::Color(0, 0, 0, 0));
            }
        }
        flush();
    }

    static void symbol(G::Graphics& g, char kind, G::PointF p, G::Color c) {
        G::Pen pen(c, 1.0f);
        if (kind == 'f') {          // fix: small triangle
            G::PointF t[3] = { { p.X, p.Y - 3.6f }, { p.X + 3.2f, p.Y + 2.0f }, { p.X - 3.2f, p.Y + 2.0f } };
            g.DrawPolygon(&pen, t, 3);
        } else if (kind == 'v') {   // VOR: hexagon with a centre dot
            G::PointF h[6];
            for (int k = 0; k < 6; k++)
                h[k] = G::PointF(p.X + 4.5f * (float)cos(k * 1.0471976), p.Y + 4.5f * (float)sin(k * 1.0471976));
            g.DrawPolygon(&pen, h, 6);
            G::SolidBrush b(c);
            g.FillEllipse(&b, p.X - 1.0f, p.Y - 1.0f, 2.0f, 2.0f);
        } else if (kind == 'n') {   // NDB: dotted circle
            pen.SetDashStyle(G::DashStyleDot);
            g.DrawEllipse(&pen, p.X - 4.0f, p.Y - 4.0f, 8.0f, 8.0f);
        } else {                    // airport
            g.DrawEllipse(&pen, p.X - 3.5f, p.Y - 3.5f, 7.0f, 7.0f);
        }
    }

    // ---- ground
    // A ground map is thousands of polygons: tens of ms to draw. It is rendered in 256 px tiles, once per
    // zoom, and the tiles are only copied while the view pans; a tile that pans into view is rendered
    // then. Only the tiles on screen are kept, so the memory follows the screen size (about 4 bytes a
    // pixel of airport on screen), at any resolution.
    static constexpr int TILE = 256;
    struct GTiles {
        double axx = 0, axy = 0, ayx = 0, ayy = 0;   // the projection the tiles were drawn with
        float lineScale = 0;
        // a tile keeps its bitmap and a device copy for the fast blit; a tile with nothing in it is not drawn
        struct Tile { std::unique_ptr<G::Bitmap> bmp; std::unique_ptr<G::CachedBitmap> cb; bool empty = false; };
        std::map<std::pair<int, int>, Tile> tiles;
        bool used = false;
    };
    std::map<const GAirport*, GTiles> gtiles;
    std::string tileNote;   // for perf.log: tiles drawn / reused and why the grid was dropped

    static bool isEmpty(G::Bitmap& b) {
        G::Rect r(0, 0, (INT)b.GetWidth(), (INT)b.GetHeight());
        G::BitmapData d;
        if (b.LockBits(&r, G::ImageLockModeRead, PixelFormat32bppPARGB, &d) != G::Ok) return false;
        bool empty = true;
        for (UINT y = 0; y < d.Height && empty; y++) {
            const UINT32* row = (const UINT32*)((const BYTE*)d.Scan0 + (size_t)y * d.Stride);
            for (UINT x = 0; x < d.Width; x++) if (row[x]) { empty = false; break; }
        }
        b.UnlockBits(&d);
        return empty;
    }

    // full: the whole radar area (tiles off it are dropped); otherwise only the clip, e.g. a pan strip
    void drawGround(G::Graphics& g, Type& type, double nm, const CPosition& ld, const CPosition& ru, bool full) {
        float scale = (float)std::max(1.0, std::min(3.0, 1.2 / std::max(nm, 0.05)));
        RECT ra = GetRadarArea();
        if (!full) {
            G::Rect c;
            g.GetClipBounds(&c);
            ra = RECT{ c.X, c.Y, c.X + c.Width, c.Y + c.Height };
        }
        for (auto& c : gtiles) c.second.used = false;
        tileNote.clear();
        int drawn = 0, reused = 0;
        for (auto& a : g_ground) {
            if (a.lat1 < ld.m_Latitude || a.lat0 > ru.m_Latitude || a.lon1 < ld.m_Longitude || a.lon0 > ru.m_Longitude) continue;
            // the airport is small: an affine fit from its corners is exact
            Proj P = fit(a.s.rlat, a.s.rlon, a.lat0, a.lon0, a.lat1, a.lon1);
            double det = P.axx * P.ayy - P.ayx * P.axy;
            if (fabs(det) < 1e-9) {
                float vb[4] = { (float)(ld.m_Latitude - a.s.rlat - 0.002), (float)(ld.m_Longitude - a.s.rlon - 0.002),
                                (float)(ru.m_Latitude - a.s.rlat + 0.002), (float)(ru.m_Longitude - a.s.rlon + 0.002) };
                for (char pass : { 'F', 'L', 'T' })
                    drawItems(g, type, a.s, 0, (uint32_t)a.s.items.size(), pass, P, vb, nm, pass == 'L' ? scale : 1.0f);
                continue;
            }
            P.affine = true;
            GTiles& T = gtiles[&a];
            T.used = true;
            // same zoom and rotation: the tiles' projection puts no point of the airport more than a pixel
            // from where the current one does (a pan changes the scale a little with the latitude)
            double elon = a.lon1 - a.lon0, elat = a.lat1 - a.lat0;
            double drift = std::max(fabs(T.axx - P.axx) * elon + fabs(T.ayx - P.ayx) * elat,
                                    fabs(T.axy - P.axy) * elon + fabs(T.ayy - P.ayy) * elat);
            if (!(drift <= 1.0) || T.lineScale != scale) {
                char nb[200];
                snprintf(nb, sizeof nb, " reset[%s %.6g/%.6g %.6g/%.6g %.6g/%.6g %.6g/%.6g ls %.3g/%.3g]", a.icao.c_str(),
                         T.axx, P.axx, T.axy, P.axy, T.ayx, P.ayx, T.ayy, P.ayy, T.lineScale, scale);
                tileNote += nb;
                T.tiles.clear();
                T.axx = P.axx; T.axy = P.axy; T.ayx = P.ayx; T.ayy = P.ayy; T.lineScale = scale;
            }
            // tile grid anchored at the airport corner's pixel; the projection the tiles were drawn with
            Proj R = P;
            R.axx = T.axx; R.axy = T.axy; R.ayx = T.ayx; R.ayy = T.ayy;
            long bx = lround(P.ox), by = lround(P.oy);
            // airport footprint in grid pixels, with room for labels
            double dlat = a.lat1 - a.lat0, dlon = a.lon1 - a.lon0;
            double xs[4] = { 0, R.axx * dlon, R.ayx * dlat, R.axx * dlon + R.ayx * dlat };
            double ys[4] = { 0, R.axy * dlon, R.ayy * dlat, R.axy * dlon + R.ayy * dlat };
            double fx0 = *std::min_element(xs, xs + 4) - 80, fx1 = *std::max_element(xs, xs + 4) + 80;
            double fy0 = *std::min_element(ys, ys + 4) - 40, fy1 = *std::max_element(ys, ys + 4) + 40;
            // the part of the grid on screen
            double vx0 = std::max(fx0, (double)ra.left - bx), vx1 = std::min(fx1, (double)ra.right - bx);
            double vy0 = std::max(fy0, (double)ra.top - by), vy1 = std::min(fy1, (double)ra.bottom - by);
            if (vx0 >= vx1 || vy0 >= vy1) continue;
            int tx0 = (int)floor(vx0 / TILE), tx1 = (int)floor(vx1 / TILE), ty0 = (int)floor(vy0 / TILE), ty1 = (int)floor(vy1 / TILE);
            // grid pixel -> offsets from the store origin (inverse of the affine), for culling a tile
            double rdet = R.axx * R.ayy - R.ayx * R.axy;
            auto back = [&](double x, double y, double& dla, double& dlo) {
                dlo = (R.ayy * x - R.ayx * y) / rdet;
                dla = (-R.axy * x + R.axx * y) / rdet;
                dla += a.lat0 - a.s.rlat; dlo += a.lon0 - a.s.rlon;
            };
            std::set<std::pair<int, int>> keep;
            for (int ty = ty0; ty <= ty1; ty++)
                for (int tx = tx0; tx <= tx1; tx++) {
                    auto key = std::make_pair(tx, ty);
                    keep.insert(key);
                    GTiles::Tile& tl = T.tiles[key];
                    auto& bmp = tl.bmp;
                    if (bmp) reused++;
                    if (!bmp) {
                        drawn++;
                        bmp.reset(new G::Bitmap(TILE, TILE, PixelFormat32bppPARGB));
                        G::Graphics bg(bmp.get());
                        bg.SetSmoothingMode(G::SmoothingModeAntiAlias);
                        bg.SetPixelOffsetMode(G::PixelOffsetModeHalf);
                        bg.SetInterpolationMode(G::InterpolationModeNearestNeighbor);
                        Proj Q = R;
                        Q.ox = (P.ox - bx) - (double)tx * TILE;
                        Q.oy = (P.oy - by) - (double)ty * TILE;
                        // what can reach into this tile: its rectangle grown by the largest label
                        float vb[4] = { 1e9f, 1e9f, -1e9f, -1e9f };
                        for (auto c : { std::make_pair(-80.0, -40.0), std::make_pair(TILE + 80.0, -40.0),
                                        std::make_pair(-80.0, TILE + 40.0), std::make_pair(TILE + 80.0, TILE + 40.0) }) {
                            double dla, dlo;
                            back(tx * (double)TILE + c.first, ty * (double)TILE + c.second, dla, dlo);
                            vb[0] = std::min(vb[0], (float)dla); vb[1] = std::min(vb[1], (float)dlo);
                            vb[2] = std::max(vb[2], (float)dla); vb[3] = std::max(vb[3], (float)dlo);
                        }
                        for (char pass : { 'F', 'L', 'T' })
                            drawItems(bg, type, a.s, 0, (uint32_t)a.s.items.size(), pass, Q, vb, nm, pass == 'L' ? scale : 1.0f);
                        tl.empty = isEmpty(*bmp);
                    }
                    if (tl.empty) continue;
                    INT px = (INT)(bx + (long)tx * TILE), py = (INT)(by + (long)ty * TILE);
                    if (!tl.cb) tl.cb.reset(new G::CachedBitmap(bmp.get(), &g));
                    if (g.DrawCachedBitmap(tl.cb.get(), px, py) != G::Ok) {
                        // the target changed (another device or format): copy again next time
                        tl.cb.reset();
                        g.DrawImage(bmp.get(), px, py, TILE, TILE);
                    }
                }
            if (full)
                for (auto it = T.tiles.begin(); it != T.tiles.end();) it = keep.count(it->first) ? std::next(it) : T.tiles.erase(it);
        }
        if (full)
            for (auto it = gtiles.begin(); it != gtiles.end();) it = it->second.used ? std::next(it) : gtiles.erase(it);
        char nb[64];
        snprintf(nb, sizeof nb, " tiles new %d kept %d", drawn, reused);
        tileNote = nb + tileNote;
    }

    // ---- map layers
    void drawMap(G::Graphics& g, Type& type, double nm, const CPosition& ld, const CPosition& ru) {
        FirMap* m = fir.empty() ? nullptr : loadMap(fir);
        if (!m || on.empty()) return;
        Proj P = fit(m->s.rlat, m->s.rlon, ld.m_Latitude, ld.m_Longitude, ru.m_Latitude, ru.m_Longitude);
        double padLat = (ru.m_Latitude - ld.m_Latitude) * 0.05, padLon = (ru.m_Longitude - ld.m_Longitude) * 0.05;
        float vb[4] = { (float)(ld.m_Latitude - m->s.rlat - padLat), (float)(ld.m_Longitude - m->s.rlon - padLon),
                        (float)(ru.m_Latitude - m->s.rlat + padLat), (float)(ru.m_Longitude - m->s.rlon + padLon) };
        // runway numbers of the map layers give way to the ground map's own where that is drawn
        std::vector<const GAirport*> shown;
        if (ground && nm < 25)
            for (auto& a : g_ground)
                if (!(a.lat1 < ld.m_Latitude || a.lat0 > ru.m_Latitude || a.lon1 < ld.m_Longitude || a.lon0 > ru.m_Longitude))
                    shown.push_back(&a);
        auto hide = [&](const Item& it) {
            if (shown.empty() || it.text < 0) return false;
            const std::wstring& t = m->s.texts[it.text];
            if (t.size() < 2 || t.size() > 3 || !iswdigit(t[0]) || !iswdigit(t[1])) return false;
            double lat = m->s.rlat + m->s.pts[2 * (size_t)it.p0], lon = m->s.rlon + m->s.pts[2 * (size_t)it.p0 + 1];
            for (auto* a : shown)
                if (lat > a->lat0 - 0.02 && lat < a->lat1 + 0.02 && lon > a->lon0 - 0.02 && lon < a->lon1 + 0.02) return true;
            return false;
        };
        // the FIR boundary last: sector lines run along the same edge, and a thin line drawn over it
        // half-covers it (light over dark, it averaged out to the background grey and vanished)
        auto isFir = [](const Layer& y) { return y.menu == "ACC/FIR boundary"; };
        for (char pass : { 'F', 'L', 'S', 'T' })
            for (int last = 0; last < 2; last++)
                for (auto& y : m->layers)
                    if (on.count(y.id) && isFir(y) == (last == 1))
                        drawItems(g, type, m->s, y.i0, y.i1, pass, P, vb, nm, 1.0f, hide);
    }

    // ---- live sectors
    // online controllers on a usable frequency, myself first, the others sorted
    std::vector<Holder> holders() {
        std::vector<Holder> hs;
        if (g_sectors.empty()) return hs;
        CPlugIn* pl = GetPlugIn();
        std::set<std::string> seen;
        auto add = [&](CController c, bool me) {
            if (!c.IsValid() || !c.IsController()) return;
            Holder h{ keyOf(c.GetCallsign()), c.GetCallsign(), (int)lround(c.GetPrimaryFrequency() * 1000), me };
            if (!usableKhz(h.khz) || !seen.insert(h.key).second) return;
            hs.push_back(h);
        };
        add(pl->ControllerMyself(), true);
        for (CController c = pl->ControllerSelectFirst(); c.IsValid(); c = pl->ControllerSelectNext(c)) add(c, false);
        if (!hs.empty())
            std::sort(hs.begin() + (hs[0].me ? 1 : 0), hs.end(), [](const Holder& a, const Holder& b) { return a.key < b.key; });
        return hs;
    }

    void drawSectors(G::Graphics& g, Type&) {
        // vatSys jurisdiction: only my own airspace is lit, with a flat light infill - no outline,
        // no callsign or frequency, nothing for the other controllers. A sector someone else holds is
        // not lit even where it lies inside my airspace:
        //  * a sector that would fall to me if they logged off (a split of mine they opened), on any
        //    level - it is theirs now;
        //  * an approach or tower sector inside my area sector (area < approach < tower); an area
        //    sector above my approach does not take my approach away.
        std::vector<Holder> hs = holders();
        if (hs.empty() || !hs[0].me) return;
        auto own = owners(hs);
        // sectors taken from me: held by someone else, with a sector of mine up their chain
        std::vector<char> taken(g_sectors.size(), 0);
        for (int i = 0; i < (int)g_sectors.size(); i++) {
            if (own[i] <= 0) continue;
            int cur = g_sectors[i].parent, guard = 0;
            while (cur >= 0 && guard++ < 32 && !taken[i]) {
                if (own[cur] == 0) taken[i] = 1;
                cur = g_sectors[cur].parent;
            }
        }
        G::RectF view;
        g.GetVisibleClipBounds(&view);
        view.Inflate(8, 8);
        auto addPolys = [&](G::GraphicsPath& path, int i) {
            bool any = false;
            for (auto& poly : g_sectors[i].polys) {
                std::vector<G::PointF> pts;
                for (auto& q : poly) pts.push_back(px(q.lat, q.lon));
                clipPolygon(pts, view);   // big areas stay cheap
                if (pts.size() < 3) continue;
                oneWay(pts);
                path.StartFigure();
                path.AddPolygon(pts.data(), (INT)pts.size());
                any = true;
            }
            return any;
        };
        std::unique_ptr<G::Region> lit;
        for (int layer = 0; layer < 3; layer++) {
            G::GraphicsPath mine(G::FillModeWinding), cut(G::FillModeWinding);
            bool any = false, cuts = false;
            for (int i = 0; i < (int)g_sectors.size(); i++) {
                if (own[i] == 0 && g_sectors[i].layer == layer) any = addPolys(mine, i) || any;
                else if (own[i] > 0 && (taken[i] || g_sectors[i].layer > layer)) cuts = addPolys(cut, i) || cuts;
            }
            if (!any) continue;
            G::Region r(&mine);
            if (cuts) r.Exclude(&cut);
            if (!lit) lit.reset(r.Clone());
            else lit->Union(&r);
        }
        if (!lit) return;
        G::SolidBrush fill(ownFill());
        g.FillRegion(&fill, lit.get());
    }
};

// The final approach view's own mouse: right drag pans it, the wheel zooms it, a middle click fits it
// again. Read from the thread's messages (msgHook) before EuroScope sees them, so its own view stays.
static POINT g_finLast;
static bool finalMouse(MSG* m) {
    UINT k = m->message;
    if (k != WM_RBUTTONDOWN && k != WM_RBUTTONUP && k != WM_RBUTTONDBLCLK && k != WM_MOUSEMOVE &&
        k != WM_MOUSEWHEEL && k != WM_MBUTTONDOWN && k != WM_MBUTTONUP && k != WM_MBUTTONDBLCLK) return false;
    POINT sp = { (short)LOWORD(m->lParam), (short)HIWORD(m->lParam) };
    if (k != WM_MOUSEWHEEL) ClientToScreen(m->hwnd, &sp);   // the wheel comes in screen pixels
    if (g_finDrag && k == WM_MOUSEMOVE && !(m->wParam & MK_RBUTTON)) {   // released where no message came from
        g_finDrag = nullptr;
        ReleaseCapture();
    }
    if (g_finDrag) {
        if (k == WM_MOUSEMOVE) {
            g_finDrag->finPan((float)(sp.x - g_finLast.x), (float)(sp.y - g_finLast.y));
            g_finLast = sp;
            return true;
        }
        if (k == WM_RBUTTONUP) { g_finDrag = nullptr; ReleaseCapture(); return true; }
    }
    if (k == WM_MBUTTONUP) return std::exchange(g_finMiddle, false);
    if (k == WM_MOUSEMOVE || k == WM_RBUTTONUP) return false;   // a button pressed elsewhere is EuroScope's to release
    HWND w = WindowFromPoint(sp);
    DWORD pid = 0;
    if (!w || (GetWindowThreadProcessId(w, &pid), pid != GetCurrentProcessId())) return false;
    POINT c = sp;
    ScreenToClient(w, &c);
    Screen* s = g_shown;
    if (!s || !s->finHit(w, c)) return false;
    if (k == WM_RBUTTONDOWN || k == WM_RBUTTONDBLCLK) { g_finDrag = s; g_finLast = sp; SetCapture(w); }
    else if (k == WM_MOUSEWHEEL) s->finWheel(c, GET_WHEEL_DELTA_WPARAM(m->wParam) / (double)WHEEL_DELTA);
    else { g_finMiddle = true; s->finReset(); }   // middle button down, or its double click
    return true;   // EuroScope does not see it (its own pan, zoom and right-click menus stay put)
}

// ------------------------------------------------------------------ Display Settings window
// MAPS / .jmap: a window like EuroScope's own display settings dialog, for what the plugin draws.
// A filter on top (matches the English path and the vatSys Chinese name: "ZSSS", "STAR", "跑道"),
// then a tree with checkboxes: the plugin's switches, then the FIR's map layers by group
// (ACC / TMA / ENR / AD / Airports > ICAO > ...). A group's box sets everything under it; it shows
// ticked when all of it is on. Changes show at once on the screen the window was opened from.
static HMODULE g_hmod = nullptr;
static HWND g_dlg = nullptr, g_dlgTree = nullptr, g_dlgFilter = nullptr;
static HFONT g_dlgFont = nullptr;
static Screen* g_dlgScreen = nullptr;
static const wchar_t* DLG_CLASS = L"JurinasSectorDisplaySettings";
enum { DLG_FILTER = 101, DLG_TREE = 102, WM_DLG_TOGGLE = WM_APP + 1 };
struct DNode { int kind; std::string id; int opt; std::vector<int> leaves; };  // kind 0 group, 1 layer, 2 switch
static std::vector<DNode> g_dnodes;   // tree item lParam = index

static std::wstring lowerW(std::wstring w) { CharLowerBuffW(&w[0], (DWORD)w.size()); return w; }

static bool dlgGet(const DNode& n) {
    return n.kind == 1 ? g_dlgScreen->on.count(n.id) > 0 : g_dlgScreen->option(n.opt);
}
static void dlgSet(const DNode& n, bool v) {
    if (n.kind == 2) g_dlgScreen->option(n.opt) = v;
    else if (v) g_dlgScreen->on.insert(n.id);
    else g_dlgScreen->on.erase(n.id);
}
static bool dlgOn(int idx) {
    const DNode& n = g_dnodes[idx];
    if (n.kind != 0) return dlgGet(n);
    if (n.leaves.empty()) return false;
    for (int l : n.leaves) if (!dlgGet(g_dnodes[l])) return false;
    return true;
}
static void dlgChecks(HTREEITEM h) {
    for (; h; h = TreeView_GetNextSibling(g_dlgTree, h)) {
        TVITEMW it{};
        it.mask = TVIF_PARAM | TVIF_HANDLE;
        it.hItem = h;
        TreeView_GetItem(g_dlgTree, &it);
        TreeView_SetItemState(g_dlgTree, h, INDEXTOSTATEIMAGEMASK(dlgOn((int)it.lParam) ? 2 : 1), TVIS_STATEIMAGEMASK);
        dlgChecks(TreeView_GetChild(g_dlgTree, h));
    }
}

static void dlgBuild() {
    Screen* s = g_dlgScreen;
    FirMap* m = s->fir.empty() ? nullptr : loadMap(s->fir);
    std::wstring title = L"JurinasSector Display Settings" + (s->fir.empty() ? L"" : L" · " + widen(s->fir));
    SetWindowTextW(g_dlg, title.c_str());
    wchar_t fb[128] = { 0 };
    GetWindowTextW(g_dlgFilter, fb, 128);
    std::wstring f = lowerW(fb);
    SendMessageW(g_dlgTree, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(g_dlgTree);
    g_dnodes.clear();
    auto add = [&](HTREEITEM parent, const std::wstring& text, DNode n, bool sorted) {
        g_dnodes.push_back(std::move(n));
        TVINSERTSTRUCTW is{};
        is.hParent = parent;
        is.hInsertAfter = sorted ? TVI_SORT : TVI_LAST;
        is.item.mask = TVIF_TEXT | TVIF_PARAM;
        is.item.pszText = (LPWSTR)text.c_str();
        is.item.lParam = (LPARAM)(g_dnodes.size() - 1);
        return (HTREEITEM)SendMessageW(g_dlgTree, TVM_INSERTITEMW, 0, (LPARAM)&is);
    };
    std::vector<HTREEITEM> groups;
    // the plugin's switches
    static const wchar_t* OPT[Screen::OPTIONS] = { L"Live sectors (own airspace lit)  实时扇区",
        L"Ground map  地面图", L"STARs of active runways  进场程序",
        L"STAR altitude constraints  进场限制高度" };
    int og = -1;
    HTREEITEM oh = nullptr;
    for (int i = 0; i < Screen::OPTIONS; i++) {
        if (!f.empty() && lowerW(OPT[i]).find(f) == std::wstring::npos) continue;
        if (!oh) { oh = add(TVI_ROOT, L"Plugin  插件", DNode{ 0, "", 0, {} }, false); og = (int)g_dnodes.size() - 1; groups.push_back(oh); }
        add(oh, OPT[i], DNode{ 2, "", i, {} }, false);
        g_dnodes[og].leaves.push_back((int)g_dnodes.size() - 1);
    }
    // map layers: menu path "AD/Runways", vatSys name "AD 机场/跑道"
    std::map<std::string, std::pair<HTREEITEM, int>> node;   // group path -> item, node index
    if (m)
        for (auto& y : m->layers) {
            std::wstring name = widen(y.name), path = widen(y.menu);
            if (!f.empty() && lowerW(path + L" " + name).find(f) == std::wstring::npos) continue;
            auto parts = split(y.menu, '/');
            if (parts.empty()) continue;
            HTREEITEM parent = TVI_ROOT;
            std::vector<int> chain;
            std::string key;
            for (size_t k = 0; k + 1 < parts.size(); k++) {
                key += (k ? "/" : "") + parts[k];
                auto it = node.find(key);
                if (it == node.end()) {
                    HTREEITEM h = add(parent, widen(parts[k]), DNode{ 0, "", 0, {} }, key.rfind("Airports/", 0) == 0);
                    it = node.emplace(key, std::make_pair(h, (int)g_dnodes.size() - 1)).first;
                    groups.push_back(h);
                }
                parent = it->second.first;
                chain.push_back(it->second.second);
            }
            // the vatSys name's last part beside the English one, when it says something else
            std::wstring text = widen(parts.back());
            size_t sl = name.find_last_of(L'/');
            std::wstring zh = sl == std::wstring::npos ? name : name.substr(sl + 1);
            bool ascii = std::all_of(zh.begin(), zh.end(), [](wchar_t c) { return c < 128; });
            if (!zh.empty() && !ascii) text += L"  " + zh;
            add(parent, text, DNode{ 1, y.id, 0, {} }, false);
            for (int c : chain) g_dnodes[c].leaves.push_back((int)g_dnodes.size() - 1);
        }
    dlgChecks(TreeView_GetRoot(g_dlgTree));
    // filtering: everything found is shown; otherwise the plugin's switches open, the rest closed
    if (!f.empty()) for (HTREEITEM h : groups) TreeView_Expand(g_dlgTree, h, TVE_EXPAND);
    else if (oh) TreeView_Expand(g_dlgTree, oh, TVE_EXPAND);
    SendMessageW(g_dlgTree, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_dlgTree, nullptr, TRUE);
}

static void dlgToggle(HTREEITEM h) {
    if (!h || !g_dlgScreen) return;
    TVITEMW it{};
    it.mask = TVIF_PARAM | TVIF_HANDLE;
    it.hItem = h;
    if (!TreeView_GetItem(g_dlgTree, &it) || it.lParam < 0 || it.lParam >= (LPARAM)g_dnodes.size()) return;
    const DNode& n = g_dnodes[it.lParam];
    bool v = !dlgOn((int)it.lParam);
    if (n.kind == 0) for (int l : n.leaves) dlgSet(g_dnodes[l], v);
    else dlgSet(n, v);
    dlgChecks(TreeView_GetRoot(g_dlgTree));
    g_dlgScreen->RefreshMapContent();
}

static void dlgLayout(HWND w) {
    RECT c;
    GetClientRect(w, &c);
    MoveWindow(g_dlgFilter, 8, 8, c.right - 16, 24, TRUE);
    MoveWindow(g_dlgTree, 8, 40, c.right - 16, c.bottom - 48, TRUE);
}

static LRESULT CALLBACK dlgProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        HDC dc = GetDC(w);
        g_dlgFont = CreateFontW(-MulDiv(9, GetDeviceCaps(dc, LOGPIXELSY), 72), 0, 0, 0, FW_NORMAL, 0, 0, 0,
                                DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
        ReleaseDC(w, dc);
        g_dlgFilter = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                      0, 0, 0, 0, w, (HMENU)DLG_FILTER, g_hmod, nullptr);
        SendMessageW(g_dlgFilter, EM_SETCUEBANNER, TRUE, (LPARAM)L"Filter  筛选 (ZSSS, STAR, 跑道 ...)");
        g_dlgTree = CreateWindowExW(WS_EX_CLIENTEDGE, WC_TREEVIEWW, L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS,
                                    0, 0, 0, 0, w, (HMENU)DLG_TREE, g_hmod, nullptr);
        // checkboxes set after creation, before the items: the documented way to get their images
        SetWindowLongW(g_dlgTree, GWL_STYLE, GetWindowLongW(g_dlgTree, GWL_STYLE) | TVS_CHECKBOXES);
        SendMessageW(g_dlgFilter, WM_SETFONT, (WPARAM)g_dlgFont, FALSE);
        SendMessageW(g_dlgTree, WM_SETFONT, (WPARAM)g_dlgFont, FALSE);
        dlgLayout(w);
        return 0;
    }
    case WM_SIZE: dlgLayout(w); return 0;
    case WM_GETMINMAXINFO: ((MINMAXINFO*)lp)->ptMinTrackSize = POINT{ 280, 240 }; return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == DLG_FILTER && HIWORD(wp) == EN_CHANGE && g_dlgScreen) dlgBuild();
        return 0;
    case WM_NOTIFY: {
        NMHDR* h = (NMHDR*)lp;
        if (h->idFrom != DLG_TREE) break;
        // the tree flips the box itself after these: the model is updated afterwards (posted) and
        // sets every box, groups included
        if (h->code == NM_CLICK) {
            TVHITTESTINFO ht{};
            DWORD pos = GetMessagePos();
            ht.pt = POINT{ (short)LOWORD(pos), (short)HIWORD(pos) };
            ScreenToClient(g_dlgTree, &ht.pt);
            HTREEITEM it = TreeView_HitTest(g_dlgTree, &ht);
            if (it && (ht.flags & TVHT_ONITEMSTATEICON)) PostMessageW(w, WM_DLG_TOGGLE, 0, (LPARAM)it);
        } else if (h->code == NM_DBLCLK) {
            // a double click on a layer's name toggles it too (on a group it opens the group)
            HTREEITEM it = TreeView_GetSelection(g_dlgTree);
            TVITEMW ti{};
            ti.mask = TVIF_PARAM | TVIF_HANDLE;
            ti.hItem = it;
            if (it && TreeView_GetItem(g_dlgTree, &ti) && ti.lParam < (LPARAM)g_dnodes.size() && g_dnodes[ti.lParam].kind != 0)
                PostMessageW(w, WM_DLG_TOGGLE, 0, (LPARAM)it);
        } else if (h->code == TVN_KEYDOWN) {
            WORD k = ((NMTVKEYDOWN*)lp)->wVKey;
            if (k == VK_SPACE) PostMessageW(w, WM_DLG_TOGGLE, 0, (LPARAM)TreeView_GetSelection(g_dlgTree));
            else if (k == VK_ESCAPE) PostMessageW(w, WM_CLOSE, 0, 0);
        }
        return 0;
    }
    case WM_DLG_TOGGLE: dlgToggle((HTREEITEM)lp); return 0;
    case WM_CLOSE: DestroyWindow(w); return 0;
    case WM_DESTROY:
        // the checkbox images: the tree view leaves them to its owner
        if (HIMAGELIST boxes = TreeView_SetImageList(g_dlgTree, nullptr, TVSIL_STATE)) ImageList_Destroy(boxes);
        g_dlg = g_dlgTree = g_dlgFilter = nullptr;
        g_dlgScreen = nullptr;
        g_dnodes.clear();
        if (g_dlgFont) DeleteObject(g_dlgFont);
        g_dlgFont = nullptr;
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void dlgOpen(Screen* s) {
    if (g_dlg && g_dlgScreen == s) {   // open already: to the front
        ShowWindow(g_dlg, SW_SHOWNORMAL);
        SetForegroundWindow(g_dlg);
        return;
    }
    if (!g_dlg) {
        static bool registered = false;
        if (!registered) {
            INITCOMMONCONTROLSEX ic{ sizeof ic, ICC_TREEVIEW_CLASSES };
            InitCommonControlsEx(&ic);
            WNDCLASSEXW wc{ sizeof wc };
            wc.lpfnWndProc = dlgProc;
            wc.hInstance = g_hmod;
            wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
            wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
            wc.lpszClassName = DLG_CLASS;
            registered = RegisterClassExW(&wc) != 0;
        }
        // beside the MAPS button (the mouse), inside the monitor
        const int W = 380, H = 600;
        POINT c;
        GetCursorPos(&c);
        MONITORINFO mi{ sizeof mi };
        GetMonitorInfoW(MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST), &mi);
        int x = std::max<int>(mi.rcWork.left, std::min<int>(c.x - W, mi.rcWork.right - W));
        int y = std::max<int>(mi.rcWork.top, std::min<int>(c.y + 16, mi.rcWork.bottom - H));
        HWND owner = GetActiveWindow();
        if (owner) owner = GetAncestor(owner, GA_ROOTOWNER);
        g_dlg = CreateWindowExW(WS_EX_TOOLWINDOW, DLG_CLASS, L"JurinasSector Display Settings",
                                WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN,
                                x, y, W, H, owner, nullptr, g_hmod, nullptr);
        if (!g_dlg) return;
    }
    g_dlgScreen = s;
    dlgBuild();
    ShowWindow(g_dlg, SW_SHOWNORMAL);
    SetForegroundWindow(g_dlg);
    SetFocus(g_dlgFilter);
}
// the screen's switches or layers changed elsewhere (commands, ALT button, another ASR loaded)
static void dlgUpdate(Screen* s, bool rebuild) {
    if (!g_dlg || g_dlgScreen != s) return;
    if (rebuild) dlgBuild();
    else dlgChecks(TreeView_GetRoot(g_dlgTree));
}
static void dlgClosed(Screen* s) {
    if (g_dlg && g_dlgScreen == s) DestroyWindow(g_dlg);
}

// ------------------------------------------------------------------ tag units
// Altitude, CFL and ground speed tag items in units chosen per aircraft: a click on the wake
// category (L/M/H) opens the Units menu, altitude and speed picked separately. Default metric, as
// TopSky shows them here (vatSys LevelTools): altitude 4-digit tens of metres (0980), GS km/h.
// Imperial: F321 / A045 (hundreds of feet, A below the transition altitude), GS N450 (knots).
enum { TI_ALT = 1, TI_CFL = 2, TI_GS = 3, TI_NPT = 4, TI_XFREQ = 5, TI_SQERR = 6, TI_NOTE = 7,
       FN_UNITS = 1, FN_XFREQ = 21, FN_NOTE = 22, FN_NOTE_SET = 23,
       FN_ALT_M = 11, FN_ALT_FT = 12, FN_SPD_KMH = 13, FN_SPD_KT = 14 };

// Ground states go through the scratch pad (EuroScope and the GR plugin read these words from it).
// What a controller types, upper-cased, as the GR plugin shows it or as EuroScope spells it -> the
// word EuroScope takes; nullptr: not a ground state, the text is a note.
static const char* groundWord(const std::string& in) {
    static const std::pair<const char*, const char*> words[] = {
        {"STBY", "ONFREQ"}, {"ONFREQ", "ONFREQ"}, {"STUP", "ST-UP"}, {"ST-UP", "ST-UP"},
        {"PUSH", "PUSH"}, {"TAXI", "TAXI"}, {"TXIN", "TXIN"}, {"LUAW", "LINEUP"}, {"LINEUP", "LINEUP"},
        {"DEPA", "DEPA"}, {"DICE", "DE-ICE"}, {"DE-ICE", "DE-ICE"}, {"ONB", "PARK"}, {"PARK", "PARK"},
        {"NSTS", "NSTS"}};
    std::string u;
    for (char ch : in) if (ch != ' ') u += (char)toupper((unsigned char)ch);
    for (auto& w : words) if (u == w.first) return w.second;
    return nullptr;
}
struct Units { bool altFt = false, spdKt = false; };

// ------------------------------------------------------------------ plugin
class Plugin : public CPlugIn {
public:
    void OnTimer(int) override {
        // the connect dialog may fill its server list after it opened
        HWND a = GetActiveWindow();
        if (a) pruneServerLists(a);
    }

    std::map<std::string, Units> units;   // by callsign, this session only
    std::string unitsFor;                 // aircraft whose Units menu is open

    // handed off: aircraft I tracked, now tracked by another controller; their frequency shows on the
    // tag until clicked away
    std::set<std::string> mine, dismissed;

    void OnGetTagItem(CFlightPlan fp, CRadarTarget rt, int code, int, char s[16], int* colourCode, COLORREF* rgb, double*) override {
        s[0] = 0;
        const char* cs = fp.IsValid() ? fp.GetCallsign() : rt.IsValid() ? rt.GetCallsign() : nullptr;
        if (!cs) return;
        if (code == TI_XFREQ) {
            if (!fp.IsValid()) return;
            if (fp.GetTrackingControllerIsMe()) { mine.insert(cs); dismissed.erase(cs); return; }
            const char* who = fp.GetTrackingControllerCallsign();
            if (!who || !*who || !mine.count(cs) || dismissed.count(cs)) return;
            CController c = ControllerSelect(who);
            double f = c.IsValid() ? c.GetPrimaryFrequency() : 0;
            if (f < 100 || f > 199.9) return;   // 199.980 / 199.998: no primary frequency
            snprintf(s, 16, "%.3f", f);
            *colourCode = TAG_COLOR_RGB_DEFINED;
            *rgb = RGB(250, 205, 137);
            return;
        }
        if (code == TI_SQERR) {
            // the assigned code in the warning colour while the transponder shows another one
            // (as the GR plugin's ASSR_E on the ground labels); nothing when they agree
            if (!fp.IsValid() || !rt.IsValid()) return;
            const char* a = fp.GetControllerAssignedData().GetSquawk();
            const char* t = rt.GetPosition().GetSquawk();
            if (!a || strlen(a) != 4 || !t || !strcmp(a, t) || !strcmp(a, "0000")) return;
            strcpy_s(s, 16, a);
            *colourCode = TAG_COLOR_RGB_DEFINED;
            *rgb = RGB(255, 226, 74);
            return;
        }
        if (code == TI_NOTE) {
            // the scratch pad note; "+" while there is none, so the item can be clicked (FN_NOTE)
            if (!fp.IsValid()) return;
            const char* n = fp.GetControllerAssignedData().GetScratchPadString();
            strncpy_s(s, 16, n && *n && !groundWord(n) ? n : "+", _TRUNCATE);
            return;
        }
        Units u;
        auto it = units.find(cs);
        if (it != units.end()) u = it->second;
        int ta = GetTransitionAltitude();
        if (code == TI_ALT && rt.IsValid()) {
            CRadarTargetPositionData p = rt.GetPosition();
            int fl = p.GetFlightLevel();
            fmtAlt(s, fl >= ta ? fl : p.GetPressureAltitude(), u.altFt, fl >= ta);
        } else if (code == TI_CFL && fp.IsValid()) {
            cflText(s, fp.GetControllerAssignedData().GetClearedAltitude(), fp.GetClearedAltitude(), u.altFt, ta);
        } else if (code == TI_GS && rt.IsValid()) {
            int kt = rt.GetGS();
            if (u.spdKt) snprintf(s, 16, "N%03d", kt);
            else snprintf(s, 16, "%d", (int)lround(kt * 1.852 / 10) * 10);
        } else if (code == TI_NPT && fp.IsValid()) {
            // next point of the route: the direct given, else the end of the leg the aircraft is on
            CFlightPlanExtractedRoute er = fp.GetExtractedRoute();
            int n = er.GetPointsNumber(), i = er.GetPointsAssignedIndex();
            if (i < 0) { i = er.GetPointsCalculatedIndex(); if (i >= 0) i++; }
            if (i >= 0 && i < n && er.GetPointName(i)) strncpy_s(s, 16, er.GetPointName(i), _TRUNCATE);
        }
    }

    // A ground state typed into the scratch pad the GR way (STUP, LUAW, ONB...) or in lower case
    // becomes the word EuroScope takes, for the aircraft this controller tracks or nobody does
    void OnFlightPlanControllerAssignedDataUpdate(CFlightPlan fp, int type) override {
        if (type != CTR_DATA_TYPE_SCRATCH_PAD_STRING || !fp.IsValid()) return;
        const char* tc = fp.GetTrackingControllerCallsign();
        if (!fp.GetTrackingControllerIsMe() && tc && *tc) return;
        CFlightPlanControllerAssignedData d = fp.GetControllerAssignedData();
        const char* n = d.GetScratchPadString();
        const char* w = n ? groundWord(n) : nullptr;
        if (w && strcmp(n, w)) d.SetScratchPadString(w);
    }

    void OnFunctionCall(int id, const char* text, POINT, RECT area) override {
        if (id == FN_NOTE) {   // the note item: an edit box with the current note
            CFlightPlan fp = FlightPlanSelectASEL();
            if (!fp.IsValid()) return;
            const char* n = fp.GetControllerAssignedData().GetScratchPadString();
            OpenPopupEdit(area, FN_NOTE_SET, n && !groundWord(n) ? n : "");
            return;
        }
        if (id == FN_NOTE_SET) {   // a ground state word sets that state, any other text is the note
            CFlightPlan fp = FlightPlanSelectASEL();
            if (!fp.IsValid() || !text) return;
            const char* w = groundWord(text);
            fp.GetControllerAssignedData().SetScratchPadString(w ? w : text);
            return;
        }
        if (id == FN_XFREQ) {   // a click on the frequency of a handed-off aircraft takes it away
            CFlightPlan fp = FlightPlanSelectASEL();
            if (fp.IsValid()) { dismissed.insert(fp.GetCallsign()); mine.erase(fp.GetCallsign()); }
            return;
        }
        if (id == FN_UNITS) {
            CFlightPlan fp = FlightPlanSelectASEL();
            if (!fp.IsValid()) return;
            unitsFor = fp.GetCallsign();
            Units u = units[unitsFor];
            OpenPopupList(area, "Units", 2);
            AddPopupListElement("ALT", "metres", FN_ALT_M, false, u.altFt ? POPUP_ELEMENT_UNCHECKED : POPUP_ELEMENT_CHECKED);
            AddPopupListElement("ALT", "feet", FN_ALT_FT, false, u.altFt ? POPUP_ELEMENT_CHECKED : POPUP_ELEMENT_UNCHECKED);
            AddPopupListElement("SPD", "km/h", FN_SPD_KMH, false, u.spdKt ? POPUP_ELEMENT_UNCHECKED : POPUP_ELEMENT_CHECKED);
            AddPopupListElement("SPD", "knots", FN_SPD_KT, false, u.spdKt ? POPUP_ELEMENT_CHECKED : POPUP_ELEMENT_UNCHECKED);
            return;
        }
        if (unitsFor.empty() || id < FN_ALT_M || id > FN_SPD_KT) return;
        Units& u = units[unitsFor];
        if (id == FN_ALT_M || id == FN_ALT_FT) u.altFt = id == FN_ALT_FT;
        else u.spdKt = id == FN_SPD_KT;
        if (!u.altFt && !u.spdKt) units.erase(unitsFor);
    }

    Plugin() : CPlugIn(COMPATIBILITY_CODE, NAME, "1.0", "CAN-sector", "CAN-sector") {
        RegisterTagItemType("ALT (units per aircraft)", TI_ALT);
        RegisterTagItemType("CFL (units per aircraft)", TI_CFL);
        RegisterTagItemType("GS (units per aircraft)", TI_GS);
        RegisterTagItemType("NPT (next route point)", TI_NPT);
        RegisterTagItemType("Frequency of the controller handed off to", TI_XFREQ);
        RegisterTagItemType("Squawk mismatch (assigned code)", TI_SQERR);
        RegisterTagItemType("Note (scratch pad)", TI_NOTE);
        RegisterTagItemFunction("Clear the handoff frequency", FN_XFREQ);
        RegisterTagItemFunction("Note / ground state (edit box)", FN_NOTE);
        RegisterTagItemFunction("Units menu (ALT / SPD)", FN_UNITS);
        loadGround(g_dir + "ground\\");
        loadSectors(g_dir + "sectors.txt");
        loadApps(g_dir + "apps.txt");
        loadProcs(g_dir + "procs.txt");
        loadAlts(g_dir + "alts.txt");
        loadColours(g_dir + "colours.txt");
        loadPoints(g_dir + "points.txt");
        g_cbtHook = SetWindowsHookExW(WH_CBT, cbtHook, nullptr, GetCurrentThreadId());
        g_msgHook = SetWindowsHookExW(WH_GETMESSAGE, msgHook, nullptr, GetCurrentThreadId());
        char m[240];
        snprintf(m, sizeof m, "ground map: %u airports, live sectors: %u, STARs: %u. "
                 "MAPS (top right) or .jmap: display settings. Commands: .jsec .jgnd .jstar .jalt",
                 (unsigned)g_ground.size(), (unsigned)g_sectors.size(), (unsigned)g_procs.size());
        DisplayUserMessage("Message", NAME, m, false, false, false, false, false);
    }
    CRadarScreen* OnRadarScreenCreated(const char* name, bool, bool geo, bool, bool) override {
        if (!geo) return nullptr;
        return new Screen(strcmp(name, "Ground Radar display") == 0);
    }
};

static Plugin* g_plugin = nullptr;

void __declspec(dllexport) EuroScopePlugInInit(CPlugIn** pp) {
    char buf[MAX_PATH] = { 0 };
    HMODULE h = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&EuroScopePlugInInit, &h);
    GetModuleFileNameA(h, buf, MAX_PATH);
    g_hmod = h;
    g_dir = buf;
    g_dir = g_dir.substr(0, g_dir.find_last_of("\\/") + 1);
    G::GdiplusStartupInput in;
    G::GdiplusStartup(&g_gdip, &in, nullptr);
    *pp = g_plugin = new Plugin();
}

void __declspec(dllexport) EuroScopePlugInExit(void) {
    // the hooks and window procedures live in this DLL: undo them before it is unloaded
    if (g_cbtHook) UnhookWindowsHookEx(g_cbtHook);
    g_cbtHook = nullptr;
    if (g_msgHook) UnhookWindowsHookEx(g_msgHook);
    g_msgHook = nullptr;
    if (g_dlg) DestroyWindow(g_dlg);
    UnregisterClassW(DLG_CLASS, g_hmod);
    delete g_plugin;
    g_type.reset();
    g_maps.clear();
    g_plugin = nullptr;
    g_ground.clear();
    g_sectors.clear();
    g_points.clear();
    if (g_gdip) G::GdiplusShutdown(g_gdip);
    g_gdip = 0;
}
#endif  // JS_TEST
