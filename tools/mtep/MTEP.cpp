// MTEP by Jurina - flight plan check for the departure (clearance) list, from the VATPRC division API.
//
// For each flight shown in a list, GET https://uniapi.vatprc.net/api/flights/by-callsign/<CS>/validation
// (no login) on a worker thread; refreshed every 2 minutes, and 20 s after the flight plan changes (the
// API reads the VATSIM data feed, so it trails a refile a little).
//
// List items
//   RT     route check, as the MTEP RT column:
//            Y  route is the preferred (城市对) route, cruise level right
//            S  no preferred route known, route is structurally right, cruise level right
//            P  part of the route wrong, cruise level right
//            Y/S/P in yellow: as above but the cruise level is wrong
//            X  route and cruise level wrong
//            ?  no data (not in the VATPRC feed, or the API is not reachable)
//   CHK    what is wrong, short: RTE AWY RFL RVSM RNAV1 RNPAR TYPE WTC APT XPDR WX (yellow); empty when fine
// Functions (on both items)
//   left   the check in detail, with the preferred route(s), as a private message to myself (handler MTEP);
//          the first preferred route is also copied to the clipboard
//   right  clear the flight (clearance flag). When the departure airport has more than one active
//          departure runway, the runway menu opens first; the flight is cleared once a runway is chosen
//          (or with a second right click within a minute, if the runway stayed the same)
// Command
//   .mtep <callsign>   the same as a left click
#include <windows.h>
#include <winhttp.h>
#ifndef MTEP_TEST
#include "EuroScopePlugIn.h"
using namespace EuroScopePlugIn;
#endif
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

static const char* NAME = "MTEP by Jurina";
static const wchar_t* HOST = L"uniapi.vatprc.net";

// ------------------------------------------------------------------ JSON (just enough to read the API)
struct J {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<J> a;
    std::vector<std::pair<std::string, J>> o;
    const J& operator[](const char* k) const {
        static const J none;
        for (auto& p : o) if (p.first == k) return p.second;
        return none;
    }
    std::string str() const { return t == Str ? s : t == Num ? std::to_string((long long)llround(n)) : ""; }
};

struct Parser {
    const char* p;
    const char* e;
    void ws() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    bool lit(const char* w) { size_t l = strlen(w); if ((size_t)(e - p) >= l && !strncmp(p, w, l)) { p += l; return true; } return false; }
    static void utf8(std::string& out, unsigned c) {
        if (c < 0x80) out += (char)c;
        else if (c < 0x800) { out += (char)(0xC0 | c >> 6); out += (char)(0x80 | (c & 63)); }
        else { out += (char)(0xE0 | c >> 12); out += (char)(0x80 | (c >> 6 & 63)); out += (char)(0x80 | (c & 63)); }
    }
    bool string(std::string& out) {
        if (p >= e || *p != '"') return false;
        p++;
        while (p < e && *p != '"') {
            if (*p == '\\' && p + 1 < e) {
                p++;
                switch (*p) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': break;
                case 'b': case 'f': break;
                case 'u':
                    if (e - p >= 5) { utf8(out, (unsigned)strtoul(std::string(p + 1, p + 5).c_str(), nullptr, 16)); p += 4; }
                    break;
                default: out += *p;
                }
                p++;
            } else out += *p++;
        }
        if (p >= e) return false;
        p++;
        return true;
    }
    bool value(J& v, int depth = 0) {
        if (depth > 64) return false;
        ws();
        if (p >= e) return false;
        if (*p == '{') {
            v.t = J::Obj; p++; ws();
            if (p < e && *p == '}') { p++; return true; }
            for (;;) {
                ws();
                std::string k;
                if (!string(k)) return false;
                ws();
                if (p >= e || *p != ':') return false;
                p++;
                J x;
                if (!value(x, depth + 1)) return false;
                v.o.emplace_back(std::move(k), std::move(x));
                ws();
                if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == '}') { p++; return true; }
                return false;
            }
        }
        if (*p == '[') {
            v.t = J::Arr; p++; ws();
            if (p < e && *p == ']') { p++; return true; }
            for (;;) {
                J x;
                if (!value(x, depth + 1)) return false;
                v.a.push_back(std::move(x));
                ws();
                if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == ']') { p++; return true; }
                return false;
            }
        }
        if (*p == '"') { v.t = J::Str; return string(v.s); }
        if (lit("true")) { v.t = J::Bool; v.b = true; return true; }
        if (lit("false")) { v.t = J::Bool; return true; }
        if (lit("null")) return true;
        char* end = nullptr;
        v.n = strtod(p, &end);
        if (end == p) return false;
        v.t = J::Num;
        p = end;
        return true;
    }
};

static bool parseJson(const std::string& text, J& out) {
    Parser ps{ text.data(), text.data() + text.size() };
    return ps.value(out);
}

// ------------------------------------------------------------------ HTTP
// GET over HTTPS; returns the status code (0 when the request failed)
static int httpGet(const std::wstring& path, std::string& body) {
    int status = 0;
    HINTERNET ses = WinHttpOpen(L"MTEP-by-Jurina/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return 0;
    WinHttpSetTimeouts(ses, 5000, 5000, 8000, 8000);
    HINTERNET con = WinHttpConnect(ses, HOST, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (req && WinHttpSendRequest(req, L"Accept: application/json\r\n", (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        && WinHttpReceiveResponse(req, nullptr)) {
        DWORD code = 0, len = sizeof code;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &code, &len, WINHTTP_NO_HEADER_INDEX);
        status = (int)code;
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(req, &avail) && avail) {
            std::string chunk(avail, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(req, &chunk[0], avail, &got) || !got) break;
            body.append(chunk.data(), got);
            if (body.size() > (4u << 20)) break;
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return status;
}

// ------------------------------------------------------------------ the check, from the API's answer
struct Check {
    enum State { None, Ok, NoData } state = None;
    char rt = '?';
    bool levelBad = false;
    std::string problems;              // CHK item: short codes
    std::vector<std::string> lines;    // detail, for the private message
    std::string preferred;             // first preferred route, for the clipboard
};

static std::string levelType(const std::string& t) {
    if (t == "standard-even") return "even metric level";
    if (t == "standard-odd") return "odd metric level";
    if (t == "standard") return "metric level";
    if (t == "flight-level-even") return "even FL";
    if (t == "flight-level-odd") return "odd FL";
    return t;
}

// feet -> "S0980 (FL321)": China metric levels are in tens of metres
static std::string level(long long ft) {
    char b[48];
    long long m = llround(ft * 0.3048 / 10.0) * 10;
    snprintf(b, sizeof b, "S%04lld (FL%03lld)", m / 10, (ft + 50) / 100);
    return b;
}

static std::string routeText(const J& r) {
    std::string s = r["from"].str() + "-" + r["to"].str() + ": " + r["raw_route"].str();
    std::string lt = levelType(r["cruising_level_restriction"].str());
    if (!lt.empty()) s += " | " + lt;
    if (r["minimal_altitude"].t == J::Num && r["minimal_altitude"].n > 0) s += " | min " + r["minimal_altitude"].str() + " m";
    const J& al = r["allowed_altitudes"];
    if (al.t == J::Arr && !al.a.empty()) {
        s += " | only";
        for (auto& x : al.a) s += " " + level((long long)x.n);
    }
    return s;
}

static std::string problemText(const J& pr) {
    std::string k = pr["kind"].str();
    if (k == "invalid-airport") return "unknown airport";
    if (k == "invalid-aircraft-type") return "unknown aircraft type";
    if (k == "wake-category-mismatch") return "wake category should be " + pr["expected"].str();
    if (k == "aircraft-wingspan-too-large") return "wingspan too large for the airport (max " + pr["maximum"].str() + ")";
    if (k == "no-rvsm") return "no RVSM approval (W) in the equipment";
    if (k == "no-rnav1") return "no RNAV1 in the PBN codes";
    if (k == "rnp-ar") return "RNP AR procedure needs RNP AR approval";
    if (k == "rnp-ar-without-rf") return "RNP AR without RF legs";
    if (k == "no-transponder") return "no transponder";
    if (k == "route-direct-segment") return "direct segment " + pr["from"].str() + " - " + pr["to"].str();
    if (k == "route-unknown-leg-or-fix") return "unknown airway or fix " + pr["ident"].str();
    if (k == "route-leg-direction")
        return pr["ident"].str() + " " + pr["from"].str() + " - " + pr["to"].str() + " flown against its direction";
    if (k == "airway-require-approval")
        return pr["ident"].str() + " " + pr["from"].str() + " - " + pr["to"].str() + " needs approval";
    if (k == "not-preferred-route") return "not a preferred route";
    if (k == "cruising-level-mismatch") return "cruise level should be an " + levelType(pr["expected_type"].str());
    if (k == "cruising-level-not-allowed") {
        std::string s = "cruise level not allowed, use";
        for (auto& x : pr["allowlist_ft"].a) s += " " + level((long long)x.n);
        return s;
    }
    if (k == "cruising-level-too-low") return "cruise level too low, minimum " + level((long long)pr["minimum_ft"].n);
    return k;
}

static const char* shortCode(const std::string& id) {
    static const std::map<std::string, const char*> m = {
        { "preferred-route", "RTE" }, { "route-direct-leg", "AWY" }, { "route-unknown-leg-or-fix", "AWY" },
        { "airway-approval", "AWY" }, { "airway-direction", "AWY" },
        { "directional-cruise-altitude", "RFL" }, { "preferred-route-cruise-altitude", "RFL" },
        { "equipment-rvsm", "RVSM" }, { "equipment-rnav1", "RNAV1" }, { "equipment-rnp-ar", "RNPAR" },
        { "aircraft-type", "TYPE" }, { "departure-aircraft-type", "TYPE" }, { "arrival-aircraft-type", "TYPE" },
        { "wake-category", "WTC" }, { "departure-airport", "APT" }, { "arrival-airport", "APT" },
        { "callsign", "CS" }, { "flight-rule-weather", "WX" },
    };
    auto it = m.find(id);
    return it == m.end() ? "CHK" : it->second;
}

static Check evaluate(const J& v) {
    Check c;
    const J& vs = v["validators"];
    if (vs.t != J::Arr || vs.a.empty()) { c.state = Check::NoData; return c; }
    c.state = Check::Ok;
    bool structBad = false, prefBad = false, prefMatch = false;
    std::vector<std::string> codes, detail, routes;
    for (auto& x : vs.a) {
        std::string id = x["id"].str(), st = x["status"].str();
        bool rejected = st == "rejected";
        if (id == "preferred-route") {
            prefBad = rejected;
            for (auto& pr : x["problems"].a) {
                if (pr["kind"].str() == "route-match-preferred") { prefMatch = true; routes.push_back(routeText(pr)); }
                for (auto& r : pr["routes"].a) routes.push_back(routeText(r));
            }
        }
        if (id == "route-direct-leg" || id == "route-unknown-leg-or-fix" || id == "airway-approval" || id == "airway-direction")
            structBad = structBad || rejected;
        if (id == "directional-cruise-altitude" || id == "preferred-route-cruise-altitude")
            c.levelBad = c.levelBad || rejected;
        if (rejected) {
            const char* sc = shortCode(id);
            bool have = false;
            for (auto& s : codes) have = have || s == sc;
            if (!have) codes.push_back(sc);
            for (auto& pr : x["problems"].a) detail.push_back(problemText(pr));
        }
    }
    bool routeBad = prefBad || structBad;
    c.rt = routeBad ? (c.levelBad ? 'X' : 'P') : prefMatch ? 'Y' : 'S';
    for (auto& s : codes) c.problems += (c.problems.empty() ? "" : " ") + s;

    static const char* meaning[] = { "Y route is the preferred route", "S route structurally right, no preferred route",
                                     "P part of the route wrong", "X route and cruise level wrong" };
    const char* m = c.rt == 'Y' ? meaning[0] : c.rt == 'S' ? meaning[1] : c.rt == 'P' ? meaning[2] : meaning[3];
    c.lines.push_back(std::string("RT ") + m + (c.levelBad && c.rt != 'X' ? ", cruise level wrong" : ""));
    for (auto& d : detail) c.lines.push_back("- " + d);
    if (!routes.empty()) {
        c.lines.push_back(prefMatch ? "Matches preferred route:" : "Preferred route(s):");
        for (auto& r : routes) c.lines.push_back("  " + r);
        // the route itself, for the clipboard: the text after "from-to: " up to the first " | "
        std::string r = routes[0];
        size_t a = r.find(": "), b = r.find(" | ");
        c.preferred = r.substr(a + 2, b == std::string::npos ? std::string::npos : b - a - 2);
    }
    return c;
}

// ------------------------------------------------------------------ cache and worker
struct Entry {
    Check check;
    DWORD due = 0;        // tick when it may be fetched again
    bool fetched = false;
};

static std::mutex g_mx;
static std::condition_variable g_cv;
static std::map<std::string, Entry> g_cache;
static std::deque<std::string> g_queue;
static std::set<std::string> g_queued;
static std::atomic<bool> g_stop{ false };
static std::thread g_worker;

static void worker() {
    for (;;) {
        std::string cs;
        {
            std::unique_lock<std::mutex> lk(g_mx);
            g_cv.wait(lk, [] { return g_stop || !g_queue.empty(); });
            if (g_stop) return;
            cs = g_queue.front();
            g_queue.pop_front();
        }
        std::string body;
        std::wstring path = L"/api/flights/by-callsign/" + std::wstring(cs.begin(), cs.end()) + L"/validation";
        int st = httpGet(path, body);
        Check c;
        J v;
        if (st == 200 && parseJson(body, v)) c = evaluate(v);
        else c.state = Check::NoData;   // 404: not in the VATPRC feed; 0/5xx: not reachable
        {
            std::lock_guard<std::mutex> lk(g_mx);
            Entry& e = g_cache[cs];
            e.check = c;
            e.fetched = true;
            e.due = GetTickCount() + (st == 200 ? 120000 : st == 404 ? 60000 : 30000);
            g_queued.erase(cs);
        }
        Sleep(250);  // gentle on the API
    }
}

// a copy of the check; queues a fetch when it is due
static Check lookup(const std::string& cs) {
    std::lock_guard<std::mutex> lk(g_mx);
    Entry& e = g_cache[cs];
    if ((!e.fetched || (int)(GetTickCount() - e.due) >= 0) && !g_queued.count(cs)) {
        g_queued.insert(cs);
        g_queue.push_back(cs);
        g_cv.notify_one();
    }
    return e.check;
}

static void refetchSoon(const std::string& cs, DWORD ms) {
    std::lock_guard<std::mutex> lk(g_mx);
    auto it = g_cache.find(cs);
    if (it != g_cache.end()) it->second.due = GetTickCount() + ms;
}

static void toClipboard(const std::string& s) {
    if (s.empty() || !OpenClipboard(nullptr)) return;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, s.size() + 1);
    if (h) {
        memcpy(GlobalLock(h), s.c_str(), s.size() + 1);
        GlobalUnlock(h);
        SetClipboardData(CF_TEXT, h);
    }
    CloseClipboard();
}

#ifndef MTEP_TEST
// ------------------------------------------------------------------ plugin
enum { ITEM_RT = 1, ITEM_CHK = 2, FN_SHOW = 1, FN_CLEAR = 2 };

class Plugin;

// a radar screen is needed to run EuroScope's own tag functions (runway menu, clearance flag)
class Screen : public CRadarScreen {
public:
    explicit Screen(Plugin* p) : plugin(p) {}
    void OnAsrContentToBeClosed() override;
    Plugin* plugin;
};

class Plugin : public CPlugIn {
public:
    Plugin() : CPlugIn(COMPATIBILITY_CODE, NAME, "1.0", "Jurina", "VATPRC API flight plan check") {
        RegisterTagItemType("RT route check", ITEM_RT);
        RegisterTagItemType("CHK problems", ITEM_CHK);
        RegisterTagItemFunction("Check details (message to myself)", FN_SHOW);
        RegisterTagItemFunction("Clear (runway first if several)", FN_CLEAR);
        g_stop = false;
        g_worker = std::thread(worker);
    }
    ~Plugin() override {
        { std::lock_guard<std::mutex> lk(g_mx); g_stop = true; }
        g_cv.notify_all();
        if (g_worker.joinable()) g_worker.join();
    }

    std::set<Screen*> screens;
    Screen* last = nullptr;

    CRadarScreen* OnRadarScreenCreated(const char*, bool, bool, bool, bool) override {
        Screen* s = new Screen(this);
        screens.insert(s);
        last = s;
        return s;
    }

    void OnGetTagItem(CFlightPlan fp, CRadarTarget, int code, int, char item[16], int* color, COLORREF* rgb, double*) override {
        if (!fp.IsValid() || (code != ITEM_RT && code != ITEM_CHK)) return;
        Check c = lookup(fp.GetCallsign());
        static const COLORREF YELLOW = RGB(245, 220, 110);
        if (code == ITEM_RT) {
            item[0] = c.state == Check::Ok ? c.rt : c.state == Check::NoData ? '?' : '.';
            item[1] = 0;
            if (c.state == Check::Ok && c.levelBad && c.rt != 'X') { *color = TAG_COLOR_RGB_DEFINED; *rgb = YELLOW; }
        } else if (c.state == Check::Ok && !c.problems.empty()) {
            strncpy_s(item, 16, c.problems.c_str(), _TRUNCATE);
            *color = TAG_COLOR_RGB_DEFINED;
            *rgb = YELLOW;
        }
    }

    void show(CFlightPlan fp) {
        std::string cs = fp.GetCallsign();
        Check c = lookup(cs);
        auto say = [&](const std::string& t) { DisplayUserMessage("MTEP", cs.c_str(), t.c_str(), true, true, false, false, false); };
        CFlightPlanData d = fp.GetFlightPlanData();
        char head[96];
        snprintf(head, sizeof head, "%s-%s %s, filed level %s", d.GetOrigin(), d.GetDestination(), d.GetAircraftFPType(),
                 level(d.GetFinalAltitude()).c_str());
        say(head);
        say(std::string("Filed: ") + d.GetRoute());
        if (c.state == Check::None) { say("checking, ask again in a moment"); return; }
        if (c.state == Check::NoData) { say("? no data: not in the VATPRC feed or the API is not reachable"); return; }
        for (auto& l : c.lines) say(l);
        if (!c.preferred.empty()) { toClipboard(c.preferred); say("(preferred route copied to the clipboard)"); }
    }

    // active departure runways of an airport
    int depRunways(const std::string& icao) {
        int n = 0;
        for (CSectorElement e = SectorFileElementSelectFirst(SECTOR_ELEMENT_RUNWAY); e.IsValid();
             e = SectorFileElementSelectNext(e, SECTOR_ELEMENT_RUNWAY)) {
            std::string a = e.GetAirportName();
            a = a.substr(0, a.find(' '));
            if (a != icao) continue;
            for (int i = 0; i < 2; i++) n += e.IsElementActive(true, i) ? 1 : 0;
        }
        return n;
    }

    // flights waiting for a runway choice before they are cleared: callsign -> (tick, runway then)
    std::map<std::string, std::pair<DWORD, std::string>> pending;

    void setCleared(const std::string& cs, POINT pt, RECT area) {
        Screen* s = last;
        if (!s) return;
        CFlightPlan fp = FlightPlanSelect(cs.c_str());
        if (!fp.IsValid() || fp.GetClearenceFlag()) return;
        s->StartTagFunction(cs.c_str(), nullptr, 0, cs.c_str(), nullptr, TAG_ITEM_FUNCTION_SET_CLEARED_FLAG, pt, area);
    }

    void clear(CFlightPlan fp, POINT pt, RECT area) {
        Screen* s = last;
        if (!s) return;
        std::string cs = fp.GetCallsign();
        if (fp.GetClearenceFlag()) return;
        auto it = pending.find(cs);
        bool asked = it != pending.end() && GetTickCount() - it->second.first < 60000;
        if (!asked && depRunways(fp.GetFlightPlanData().GetOrigin()) > 1) {
            pending[cs] = { GetTickCount(), fp.GetFlightPlanData().GetDepartureRwy() };
            lastPt = pt;
            lastArea = area;
            s->StartTagFunction(cs.c_str(), nullptr, 0, cs.c_str(), nullptr, TAG_ITEM_FUNCTION_ASSIGNED_RUNWAY, pt, area);
            return;
        }
        pending.erase(cs);
        setCleared(cs, pt, area);
    }
    POINT lastPt{};
    RECT lastArea{};

    void OnFunctionCall(int fn, const char*, POINT pt, RECT area) override {
        CFlightPlan fp = FlightPlanSelectASEL();
        if (!fp.IsValid()) return;
        if (fn == FN_SHOW) show(fp);
        if (fn == FN_CLEAR) clear(fp, pt, area);
    }

    void OnFlightPlanFlightPlanDataUpdate(CFlightPlan fp) override {
        if (!fp.IsValid()) return;
        std::string cs = fp.GetCallsign();
        refetchSoon(cs, 20000);
        // a runway was chosen for a flight waiting to be cleared
        auto it = pending.find(cs);
        if (it != pending.end()) {
            std::string now = fp.GetFlightPlanData().GetDepartureRwy();
            if (GetTickCount() - it->second.first > 60000) pending.erase(it);
            else if (!now.empty() && now != it->second.second) {
                pending.erase(it);
                setCleared(cs, lastPt, lastArea);
            }
        }
    }

    bool OnCompileCommand(const char* line) override {
        std::string l = line;
        for (auto& ch : l) ch = (char)toupper((unsigned char)ch);
        if (l.rfind(".MTEP", 0) != 0) return false;
        std::string cs = l.size() > 6 ? l.substr(6) : "";
        while (!cs.empty() && cs.back() == ' ') cs.pop_back();
        CFlightPlan fp = cs.empty() ? FlightPlanSelectASEL() : FlightPlanSelect(cs.c_str());
        if (fp.IsValid()) show(fp);
        else DisplayUserMessage("MTEP", NAME, "usage: .mtep <callsign> (or select a flight)", true, true, false, false, false);
        return true;
    }

    void forget(Screen* s) {
        screens.erase(s);
        if (last == s) last = screens.empty() ? nullptr : *screens.begin();
    }
};

void Screen::OnAsrContentToBeClosed() {
    plugin->forget(this);
    delete this;
}

static Plugin* g_plugin = nullptr;

void __declspec(dllexport) EuroScopePlugInInit(CPlugIn** pp) { *pp = g_plugin = new Plugin(); }

void __declspec(dllexport) EuroScopePlugInExit(void) {
    delete g_plugin;
    g_plugin = nullptr;
}
#endif  // MTEP_TEST
