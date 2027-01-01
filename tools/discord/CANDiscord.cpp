// CANDiscord - EuroScope plugin: Discord Rich Presence while controlling on CAN (Cerulean Aviation Network).
//
// Shows "Controlling with CAN", your callsign and primary frequency, the time since you connected and
// the CAN logo (hover: network + callsign). Talks to the Discord desktop app over its local IPC pipe
// (\\.\pipe\discord-ipc-N): no Discord SDK needed. Nothing is shown while EuroScope is offline,
// in a sweatbox, a playback or a simulator session.
//
// Settings: CANDiscord.txt next to the DLL (key=value; client_id is the Discord application ID).
// Command: .discord  switches the presence off / on for this session.
//
// EuroScope may only be called on its own thread: OnTimer reads the state there once a second and
// hands it to a worker thread, which does the (blocking) pipe I/O and reconnects when Discord restarts.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "../plugin/EuroScopePlugIn.h"

using namespace EuroScopePlugIn;

static const char* NAME = "CAN Discord";
static std::string g_dir;

// ------------------------------------------------------------------ settings
struct Config {
    std::string clientId;
    std::string largeImage = "https://ceruleanavi.net/icon-512.png";
    std::string network = "Cerulean Aviation Network";
    std::string details = "Controlling with CAN";
    std::string observing = "Observing on CAN";
    std::string buttonLabel = "CAN";
    std::string buttonUrl = "https://ceruleanavi.net/";
    std::string button2Label = "Join us";
    std::string button2Url = "https://ceruleanavi.net/";
    bool showTracked = true;
};

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

static Config loadConfig(const std::string& path) {
    Config c;
    std::ifstream f(path, std::ios::binary);
    std::string l;
    std::map<std::string, std::string> kv;
    while (std::getline(f, l)) {
        l = trim(l);
        if (l.empty() || l[0] == '#' || l[0] == ';') continue;
        size_t eq = l.find('=');
        if (eq != std::string::npos) kv[trim(l.substr(0, eq))] = trim(l.substr(eq + 1));
    }
    auto get = [&](const char* k, std::string& v) { auto it = kv.find(k); if (it != kv.end()) v = it->second; };
    get("client_id", c.clientId);
    get("large_image", c.largeImage);
    get("network", c.network);
    get("details", c.details);
    get("observing", c.observing);
    get("button_label", c.buttonLabel);
    get("button_url", c.buttonUrl);
    get("button2_label", c.button2Label);
    get("button2_url", c.button2Url);
    auto it = kv.find("show_tracked");
    if (it != kv.end()) c.showTracked = it->second != "0";
    return c;
}

// ------------------------------------------------------------------ JSON (only what we send)
static std::string jstr(const std::string& s) {
    std::string o = "\"";
    for (unsigned char ch : s) {
        switch (ch) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (ch < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", ch); o += b; }
            else o += (char)ch;
        }
    }
    return o + "\"";
}

// ------------------------------------------------------------------ what to show
struct Presence {
    bool on = false;            // false: clear the activity
    std::string callsign, freq;
    bool controller = false;
    int tracked = 0, inRange = 0;
    long long since = 0;        // unix seconds, connection start
    bool operator==(const Presence& o) const {
        return on == o.on && callsign == o.callsign && freq == o.freq && controller == o.controller
            && tracked == o.tracked && inRange == o.inRange && since == o.since;
    }
    bool operator!=(const Presence& o) const { return !(*this == o); }
};

static std::string activityJson(const Config& c, const Presence& p) {
    // line 1: the position (callsign · frequency); line 2: aircraft in radar range · tracked by me
    const std::string dot = " \xC2\xB7 ";                                              // " · "
    std::string details = p.callsign.empty() ? (p.controller ? c.details : c.observing) : p.callsign;
    if (p.controller && !p.freq.empty()) details += dot + p.freq;
    std::string state = std::to_string(p.inRange) + " in range";
    if (c.showTracked && p.controller) state += dot + std::to_string(p.tracked) + " tracked";
    if (!p.controller) state = c.observing + dot + state;
    std::string a = "{";
    a += "\"details\":" + jstr(details);
    a += ",\"state\":" + jstr(state);
    a += ",\"timestamps\":{\"start\":" + std::to_string(p.since) + "}";
    a += ",\"assets\":{\"large_image\":" + jstr(c.largeImage)
       + ",\"large_text\":" + jstr(p.controller ? c.details + dot + c.network : c.network) + "}";
    // up to two buttons (Discord's limit); one with an empty label or URL is left out
    std::string buttons;
    for (auto& b : { std::make_pair(c.buttonLabel, c.buttonUrl), std::make_pair(c.button2Label, c.button2Url) })
        if (!b.first.empty() && !b.second.empty())
            buttons += std::string(buttons.empty() ? "" : ",") + "{\"label\":" + jstr(b.first) + ",\"url\":" + jstr(b.second) + "}";
    if (!buttons.empty()) a += ",\"buttons\":[" + buttons + "]";
    a += "}";
    return a;
}

// ------------------------------------------------------------------ Discord IPC
// frame: int32 opcode (0 handshake, 1 frame, 2 close), int32 length, JSON payload (little-endian)
class DiscordIpc {
public:
    // stop: an event that ends a wait for Discord at once
    explicit DiscordIpc(HANDLE stop) : stop_(stop), done_(CreateEventA(nullptr, TRUE, FALSE, nullptr)) {}
    ~DiscordIpc() { close(); CloseHandle(done_); }
    bool connected() const { return pipe_ != INVALID_HANDLE_VALUE; }

    bool open(const std::string& clientId) {
        close();
        for (int i = 0; i < 10 && pipe_ == INVALID_HANDLE_VALUE; i++) {
            char name[64];
            snprintf(name, sizeof name, "\\\\.\\pipe\\discord-ipc-%d", i);
            pipe_ = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        }
        if (pipe_ == INVALID_HANDLE_VALUE) return false;
        if (!send(0, "{\"v\":1,\"client_id\":" + jstr(clientId) + "}") || !receive()) { close(); return false; }
        return true;
    }
    // SET_ACTIVITY; activity "null" clears it
    bool setActivity(const std::string& activity) {
        char nonce[32];
        snprintf(nonce, sizeof nonce, "%lu", ++nonce_);
        std::string msg = "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(GetCurrentProcessId())
            + ",\"activity\":" + activity + "},\"nonce\":\"" + nonce + "\"}";
        if (!send(1, msg) || !receive()) { close(); return false; }
        return true;
    }
    // clears the activity while the plugin stops: the stop event is set by then, Discord gets a moment
    void clearAndClose() {
        stop_ = nullptr;
        timeout_ = 300;
        setActivity("null");
        close();
    }
    void close() {
        if (pipe_ != INVALID_HANDLE_VALUE) { CloseHandle(pipe_); pipe_ = INVALID_HANDLE_VALUE; }
    }

private:
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    unsigned long nonce_ = 0;

    HANDLE stop_, done_;
    DWORD timeout_ = 5000;   // for each read or write: a frozen Discord keeps its pipe open and never answers

    bool transfer(bool write, void* p, DWORD n, DWORD& moved) {
        OVERLAPPED o = {};
        o.hEvent = done_;
        moved = 0;
        if (!(write ? WriteFile(pipe_, p, n, nullptr, &o) : ReadFile(pipe_, p, n, nullptr, &o))
            && GetLastError() != ERROR_IO_PENDING) return false;
        HANDLE events[] = { done_, stop_ };
        bool finished = WaitForMultipleObjects(stop_ ? 2 : 1, events, FALSE, timeout_) == WAIT_OBJECT_0;
        if (!finished) CancelIoEx(pipe_, &o);
        return GetOverlappedResult(pipe_, &o, &moved, TRUE) && finished;   // waits until the buffer is free again
    }
    bool writeAll(const void* p, DWORD n) {
        DWORD w;
        return transfer(true, (void*)p, n, w) && w == n;
    }
    bool readAll(void* p, DWORD n) {
        char* c = (char*)p;
        while (n) {
            DWORD r;
            if (!transfer(false, c, n, r) || r == 0) return false;
            c += r; n -= r;
        }
        return true;
    }
    bool send(int op, const std::string& json) {
        int32_t h[2] = { op, (int32_t)json.size() };
        return writeAll(h, sizeof h) && writeAll(json.data(), (DWORD)json.size());
    }
    // one reply frame; its content is not needed (an error reply only means the presence was not shown)
    bool receive() {
        int32_t h[2];
        if (!readAll(h, sizeof h) || h[1] < 0 || h[1] > (1 << 20)) return false;
        std::vector<char> body(h[1]);
        if (h[1] && !readAll(body.data(), (DWORD)h[1])) return false;
        return h[0] != 2;   // 2 = Discord closed the connection
    }
};

// ------------------------------------------------------------------ worker thread
class Worker {
public:
    explicit Worker(Config c) : cfg_(std::move(c)), stopEvent_(CreateEventA(nullptr, TRUE, FALSE, nullptr)), thread_([this] { run(); }) {}
    ~Worker() {
        { std::lock_guard<std::mutex> l(m_); stop_ = true; }
        SetEvent(stopEvent_);
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
        CloseHandle(stopEvent_);
    }
    void post(const Presence& p) {
        { std::lock_guard<std::mutex> l(m_); if (p == want_) return; want_ = p; }
        cv_.notify_all();
    }

private:
    Config cfg_;
    std::mutex m_;
    std::condition_variable cv_;
    Presence want_;
    bool stop_ = false;
    HANDLE stopEvent_;
    std::thread thread_;   // last: starts after the members above exist

    void run() {
        DiscordIpc ipc(stopEvent_);
        Presence shown;
        bool known = false;          // whether `shown` is what Discord has
        ULONGLONG nextTry = 0;
        for (;;) {
            Presence p;
            {
                std::unique_lock<std::mutex> l(m_);
                if (!stop_) cv_.wait_for(l, std::chrono::seconds(2));   // set while the pipe was busy: no notify to wait for
                if (stop_) break;
                p = want_;
            }
            if (!ipc.connected()) {
                if (GetTickCount64() < nextTry) continue;
                if (!ipc.open(cfg_.clientId)) { nextTry = GetTickCount64() + 15000; continue; }  // Discord not running
                known = false;
            }
            if (known && p == shown) continue;
            if (ipc.setActivity(p.on ? activityJson(cfg_, p) : "null")) { shown = p; known = true; }
            else nextTry = GetTickCount64() + 5000;
        }
        if (ipc.connected()) ipc.clearAndClose();
    }
};

#ifndef CD_TEST
// ------------------------------------------------------------------ plugin
class Plugin : public CPlugIn {
public:
    Plugin() : CPlugIn(COMPATIBILITY_CODE, NAME, "1.0", "CAN-sector", "CAN-sector") {
        Config c = loadConfig(g_dir + "CANDiscord.txt");
        if (c.clientId.empty()) {
            DisplayUserMessage("Message", NAME, "client_id is not set in CANDiscord.txt: Discord presence is off.",
                               true, true, false, false, false);
            return;
        }
        worker_.reset(new Worker(c));
    }

    void OnTimer(int) override {
        if (!worker_) return;
        Presence p;
        int conn = GetConnectionType();
        bool online = conn == CONNECTION_TYPE_DIRECT || conn == CONNECTION_TYPE_VIA_PROXY;
        if (online && enabled_) {
            if (since_ == 0) since_ = (long long)time(nullptr);
            CController me = ControllerMyself();
            p.on = true;
            p.callsign = me.IsValid() && me.GetCallsign() ? me.GetCallsign() : "";
            p.controller = me.IsValid() && me.IsController() && me.GetFacility() > 0;
            double f = me.IsValid() ? me.GetPrimaryFrequency() : 0;
            if (f > 100 && f < 199.9) {   // 199.980 / 199.998: none selected
                char b[16]; snprintf(b, sizeof b, "%.3f", f); p.freq = b; }
            if (++tick_ % 5 == 0 || tracked_ < 0) { tracked_ = countTracked(); inRange_ = countInRange(); }
            p.tracked = tracked_;
            p.inRange = inRange_;
            p.since = since_;
        } else {
            if (!online) since_ = 0;
            tracked_ = -1;
        }
        worker_->post(p);
    }

    bool OnCompileCommand(const char* cmd) override {
        std::string c = cmd ? cmd : "";
        for (auto& ch : c) ch = (char)tolower((unsigned char)ch);
        if (trim(c) != ".discord") return false;
        enabled_ = !enabled_;
        DisplayUserMessage("Message", NAME, enabled_ ? "Discord presence on." : "Discord presence off.",
                           true, true, false, false, false);
        return true;
    }

private:
    std::unique_ptr<Worker> worker_;
    bool enabled_ = true;
    long long since_ = 0;
    int tracked_ = -1, inRange_ = 0, tick_ = 0;

    // aircraft EuroScope shows: radar targets with a position report in the last minute
    int countInRange() {
        int n = 0;
        for (CRadarTarget rt = RadarTargetSelectFirst(); rt.IsValid(); rt = RadarTargetSelectNext(rt))
            if (rt.GetPosition().IsValid() && rt.GetPosition().GetReceivedTime() < 60) n++;
        return n;
    }

    int countTracked() {
        int n = 0;
        for (CFlightPlan fp = FlightPlanSelectFirst(); fp.IsValid(); fp = FlightPlanSelectNext(fp))
            if (fp.GetTrackingControllerIsMe()) n++;
        return n;
    }
};

static Plugin* g_plugin = nullptr;

void __declspec(dllexport) EuroScopePlugInInit(CPlugIn** pp) {
    char buf[MAX_PATH] = { 0 };
    HMODULE h = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&EuroScopePlugInInit, &h);
    GetModuleFileNameA(h, buf, MAX_PATH);
    g_dir = buf;
    g_dir = g_dir.substr(0, g_dir.find_last_of("\\/") + 1);
    *pp = g_plugin = new Plugin();
}

void __declspec(dllexport) EuroScopePlugInExit(void) {
    delete g_plugin;   // the worker clears the presence and stops
    g_plugin = nullptr;
}
#endif  // CD_TEST
