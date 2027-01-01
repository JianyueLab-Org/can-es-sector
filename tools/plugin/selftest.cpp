// Self-check of the data loaders and the vatSys coverage rule, without EuroScope:
//   cl /EHsc /utf-8 /DJS_TEST selftest.cpp EuroScopePlugInDll.lib gdiplus.lib user32.lib gdi32.lib comctl32.lib && selftest.exe <dir of the ground folder>
#include "JurinasSector.cpp"
#include <cassert>
int idOf(const char* id) { for (int i = 0; i < (int)g_sectors.size(); i++) if (g_sectors[i].id == id) return i; return -1; }
int main(int argc, char** argv) {
    std::string d = argc > 1 ? argv[1] : "";
    loadGround(d + "ground\\");
    loadSectors(d + "sectors.txt");
    size_t items = 0, bytes = 0;
    for (auto& a : g_ground) {
        items += a.s.items.size();
        bytes += a.s.items.capacity() * sizeof(Item) + a.s.pts.capacity() * sizeof(float);
        for (auto& t : a.s.texts) bytes += sizeof(t) + (t.capacity() > 7 ? (t.capacity() + 1) * 2 : 0);
    }
    printf("airports %u items %u (%.1f MB) sectors %u\n", (unsigned)g_ground.size(), (unsigned)items, bytes / 1048576.0,
           (unsigned)g_sectors.size());
    assert(g_ground.size() > 50 && g_sectors.size() > 200);
    // ground points are offsets from the airport corner: the first ZBAA item maps back into its bounds
    for (auto& a : g_ground)
        if (a.icao == "ZBAA") {
            const Item& it = a.s.items[0];
            double lat = a.s.rlat + a.s.pts[2 * it.p0], lon = a.s.rlon + a.s.pts[2 * it.p0 + 1];
            assert(lat >= a.lat0 - 0.02 && lat <= a.lat1 + 0.02 && lon >= a.lon0 - 0.02 && lon <= a.lon1 + 0.02);
        }
    // map layers of a FIR
    g_dir = d;
    FirMap* m = loadMap("ZBPE");
    size_t mb = m->s.items.capacity() * sizeof(Item) + m->s.pts.capacity() * sizeof(float);
    printf("ZBPE map: layers %u items %u (%.1f MB)\n", (unsigned)m->layers.size(), (unsigned)m->s.items.size(), mb / 1048576.0);
    assert(m->layers.size() > 50 && m->s.items.size() > 1000);
    size_t texts = 0, syms = 0;
    for (auto& it : m->s.items) { texts += it.kind == 'T'; syms += it.kind == 'S'; }
    assert(texts > 100 && syms > 100);
    assert(keyOf("ZBAA_E__CTR") == "ZBAA_E_CTR");
    int bj = idOf("ZBPE.BJ"), bje = idOf("ZBPE.BJE"), bje1 = idOf("ZBPE.BJE1");
    assert(bj >= 0 && bje >= 0 && bje1 >= 0 && g_sectors[bje1].parent == bje && g_sectors[bje].parent == bj);
    // the main tower closed: the east one has its airspace
    std::vector<Holder> twr = { { "ZBAA_E_TWR", "ZBAA_E_TWR", g_sectors[idOf("ZBPE.AATE")].khz, true } };
    assert(owners(twr)[idOf("ZBPE.AAT")] == 0);
    // only ZBAA_CTR online: it covers its splits
    std::vector<Holder> hs = { { "ZBAA_CTR", "ZBAA_CTR", g_sectors[bj].khz, true } };
    auto o = owners(hs);
    assert(o[bje1] == 0 && o[bje] == 0);
    // ZBAA_E_CTR opens: E and E1 leave the parent
    hs.push_back({ "ZBAA_E_CTR", "ZBAA_E_CTR", g_sectors[bje].khz, false });
    o = owners(hs);
    assert(o[bje] == 1 && o[bje1] == 1 && o[idOf("ZBPE.BJN1")] == 0);
    // a ground position on the frequency of another area's sector holds nothing
    int xas = idOf("ZLHW.XAS");
    std::vector<Holder> gnd = { { "ZLXY_CTR", "ZLXY_CTR", g_sectors[idOf("ZLHW.XA")].khz, true },
                                { "ZLLL_GND", "ZLLL_GND", g_sectors[xas].khz, false } };
    assert(owners(gnd)[xas] == 0);
    gnd.push_back({ "ZLXY_S_CTR", "ZLXY_S_CTR", g_sectors[xas].khz, false });
    assert(owners(gnd)[xas] == 2);
    // a limit for "10L,10R" holds for either runway
    loadAlts(d + "alts.txt");
    std::set<std::string> rw;
    for (auto& a : g_alts["ZULS DUM10A UGOVA"]) rw.insert(a.first);
    assert(rw == (std::set<std::string>{ "10L", "10R" }));
    // one outline drawn in both directions (Qingdao and its high sector) stays filled
    G::GdiplusStartupInput in;
    G::GdiplusStartup(&g_gdip, &in, nullptr);
    {
        G::GraphicsPath path(G::FillModeWinding);
        for (const char* id : { "ZSHA.QD", "ZSHA.QDH" })
            for (auto& poly : g_sectors[idOf(id)].polys) {
                std::vector<G::PointF> pts;
                for (auto& q : poly) pts.push_back(G::PointF((float)q.lon * 10, (float)q.lat * -10));
                oneWay(pts);
                path.AddPolygon(pts.data(), (INT)pts.size());
            }
        assert(path.IsVisible(1215.0f, -365.0f));
    }
    G::GdiplusShutdown(g_gdip);
    // CFL item: an approach clearance, else the level (EuroScope gives the final one when none is assigned)
    auto cfl = [](int assigned, int cleared, bool feet) { char s[16] = ""; cflText(s, assigned, cleared, feet, 9850); return std::string(s); };
    assert(cfl(1, 32100, false) == "ILS" && cfl(2, 32100, false) == "VA");
    assert(cfl(1, 32100, true) == "ILS");
    assert(cfl(8900, 8900, false) == "0270" && cfl(8900, 8900, true) == "A089");
    assert(cfl(0, 32100, false) == "0980" && cfl(0, 0, false) == "");
    // below the transition altitude by flight level: an altitude, also when its number is above it
    char alt[16];
    fmtAlt(alt, 9960, true, false);
    assert(std::string(alt) == "A100");
    fmtAlt(alt, 32100, true, true);
    assert(std::string(alt) == "F321");
    puts("ok");
}
