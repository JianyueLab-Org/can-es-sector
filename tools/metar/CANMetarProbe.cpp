// CANMetarProbe - EuroScope test plugin: records how EuroScope asks metar.vatsim.net for a METAR.
// Changes no request. Writes CANMetarProbe.log next to the DLL and shows each line in the message window.
#include "http_probe.h"
#include <fstream>
#include "../plugin/EuroScopePlugIn.h"

using namespace EuroScopePlugIn;

static const char* NAME = "CAN METAR Probe";
static std::string g_log;
static std::mutex g_lock;
static std::vector<std::string> g_lines;   // waiting for EuroScope's own thread

static void record(const std::string& line) {
    SYSTEMTIME t;
    GetSystemTime(&t);
    char time[32];
    snprintf(time, sizeof time, "%02d:%02d:%02dZ ", t.wHour, t.wMinute, t.wSecond);
    std::lock_guard<std::mutex> l(g_lock);
    std::ofstream(g_log, std::ios::app) << time << line << "\n";
    g_lines.push_back(line);
}

static std::string exeVersion() {
    char path[MAX_PATH] = "";
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    DWORD ignored, size = GetFileVersionInfoSizeA(path, &ignored);
    std::vector<char> data(size);
    VS_FIXEDFILEINFO* v = nullptr;
    UINT n = 0;
    if (!size || !GetFileVersionInfoA(path, 0, size, data.data()) || !VerQueryValueA(data.data(), "\\", (void**)&v, &n)) return "unknown";
    return std::to_string(HIWORD(v->dwFileVersionMS)) + "." + std::to_string(LOWORD(v->dwFileVersionMS)) + "."
         + std::to_string(HIWORD(v->dwFileVersionLS)) + "." + std::to_string(LOWORD(v->dwFileVersionLS));
}

class Plugin : public CPlugIn {
public:
    Plugin() : CPlugIn(COMPATIBILITY_CODE, NAME, "0.1", "CAN-sector", "CAN-sector") {
        probe::report = record;
        int n = probe::install();
        std::string dlls;
        for (const char* d : { "libcurl.dll", "wininet.dll", "winhttp.dll" })
            if (GetModuleHandleA(d)) dlls += std::string(" ") + d;
        record("loaded, EuroScope " + exeVersion() + ", entries " + std::to_string(n) + ", present:" + dlls);
    }
    ~Plugin() override { probe::uninstall(); }

    void OnTimer(int counter) override {
        if (counter % 5 == 0) probe::install();
        std::vector<std::string> lines;
        { std::lock_guard<std::mutex> l(g_lock); lines.swap(g_lines); }
        for (auto& s : lines) DisplayUserMessage("CAN METAR", NAME, s.c_str(), true, true, false, false, false);
    }
    void OnNewMetarReceived(const char* station, const char* metar) override {
        record(std::string("EuroScope received ") + station + ": " + metar);
    }
};

static Plugin* g_plugin = nullptr;

void __declspec(dllexport) EuroScopePlugInInit(CPlugIn** out) {
    // Stays loaded until EuroScope exits: a request may still be inside a wrapper when the plugin is removed.
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&EuroScopePlugInInit, &self);
    char path[MAX_PATH] = "";
    GetModuleFileNameA(self, path, MAX_PATH);
    g_log = path;
    g_log = g_log.substr(0, g_log.find_last_of('\\') + 1) + "CANMetarProbe.log";
    *out = g_plugin = new Plugin;
}
void __declspec(dllexport) EuroScopePlugInExit() { delete g_plugin; g_plugin = nullptr; }
