// Observes which HTTP API this process uses to reach metar.vatsim.net.
//
// Import table entries that point at the functions below are redirected to a wrapper that reports the
// request and calls the real function with unchanged arguments. Requests to any other host are not reported.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <delayimp.h>
#include <intrin.h>
#include <psapi.h>
#include <algorithm>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace probe {

inline std::function<void(const std::string&)> report;   // called on whichever thread makes the request

inline std::string narrow(const wchar_t* s) {
    if (!s) return "";
    std::string o;
    for (; *s; s++) o += *s < 0x80 ? (char)*s : '?';
    return o;
}
inline std::string narrow(const char* s) { return s ? s : ""; }

inline bool isMetar(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
    return s.find("metar.vatsim.net") != std::string::npos;
}

inline std::string moduleOf(void* address) {
    HMODULE m = nullptr;
    char path[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)address, &m))
        GetModuleFileNameA(m, path, MAX_PATH);
    std::string p = path;
    return p.substr(p.find_last_of('\\') + 1);
}

inline void hit(const char* api, const std::string& what, void* caller) {
    DWORD error = GetLastError();
    if (report) report(std::string(api) + " from " + moduleOf(caller) + ": " + what);
    SetLastError(error);
}

// connection handles opened to the METAR host, so that only their request paths are reported
inline std::mutex connectionsLock;
inline std::set<void*> connections;
inline void noteConnection(void* h, bool metar) {
    std::lock_guard<std::mutex> l(connectionsLock);
    if (metar && h) connections.insert(h); else connections.erase(h);
}
inline bool isMetarConnection(void* h) {
    std::lock_guard<std::mutex> l(connectionsLock);
    return connections.count(h) != 0;
}

// ------------------------------------------------------------------ libcurl
constexpr int CURLOPT_URL = 10002, CURLINFO_EFFECTIVE_URL = 0x100001, CURLINFO_RESPONSE_CODE = 0x200002;
inline int(__cdecl* realSetopt)(void*, int, ...);
inline int(__cdecl* realPerform)(void*);
inline int(__cdecl* realGetinfo)(void*, int, ...);

// The variadic value is one or two stack words (curl_off_t is 64-bit); both are passed on.
inline int __cdecl hookSetopt(void* h, int option, void* a, void* b) {
    if (option == CURLOPT_URL && isMetar(narrow((const char*)a))) hit("libcurl", narrow((const char*)a), _ReturnAddress());
    return realSetopt(h, option, a, b);
}
inline int __cdecl hookPerform(void* h) {
    int result = realPerform(h);
    const char* url = nullptr;
    if (realGetinfo && realGetinfo(h, CURLINFO_EFFECTIVE_URL, &url) == 0 && isMetar(narrow(url))) {
        long status = 0;
        realGetinfo(h, CURLINFO_RESPONSE_CODE, &status);
        hit("libcurl", "finished, result " + std::to_string(result) + ", HTTP " + std::to_string(status), _ReturnAddress());
    }
    return result;
}

// ------------------------------------------------------------------ WinINet
using Ctx = DWORD_PTR;
inline void*(WINAPI* realOpenUrlA)(void*, LPCSTR, LPCSTR, DWORD, DWORD, Ctx);
inline void*(WINAPI* realOpenUrlW)(void*, LPCWSTR, LPCWSTR, DWORD, DWORD, Ctx);
inline void*(WINAPI* realConnectA)(void*, LPCSTR, WORD, LPCSTR, LPCSTR, DWORD, DWORD, Ctx);
inline void*(WINAPI* realConnectW)(void*, LPCWSTR, WORD, LPCWSTR, LPCWSTR, DWORD, DWORD, Ctx);
inline void*(WINAPI* realRequestA)(void*, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPCSTR*, DWORD, Ctx);
inline void*(WINAPI* realRequestW)(void*, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR*, DWORD, Ctx);

inline void* WINAPI hookOpenUrlA(void* h, LPCSTR url, LPCSTR hd, DWORD n, DWORD f, Ctx c) {
    if (isMetar(narrow(url))) hit("WinINet", narrow(url), _ReturnAddress());
    return realOpenUrlA(h, url, hd, n, f, c);
}
inline void* WINAPI hookOpenUrlW(void* h, LPCWSTR url, LPCWSTR hd, DWORD n, DWORD f, Ctx c) {
    if (isMetar(narrow(url))) hit("WinINet", narrow(url), _ReturnAddress());
    return realOpenUrlW(h, url, hd, n, f, c);
}
template <class S, class F>
inline void* connectTo(const char* api, S host, F call, void* caller) {
    bool metar = isMetar(narrow(host));
    if (metar) hit(api, "connect " + narrow(host), caller);
    void* h = call();
    DWORD error = GetLastError();
    noteConnection(h, metar);
    SetLastError(error);
    return h;
}
inline void* WINAPI hookConnectA(void* h, LPCSTR host, WORD port, LPCSTR u, LPCSTR p, DWORD s, DWORD f, Ctx c) {
    return connectTo("WinINet", host, [&] { return realConnectA(h, host, port, u, p, s, f, c); }, _ReturnAddress());
}
inline void* WINAPI hookConnectW(void* h, LPCWSTR host, WORD port, LPCWSTR u, LPCWSTR p, DWORD s, DWORD f, Ctx c) {
    return connectTo("WinINet", host, [&] { return realConnectW(h, host, port, u, p, s, f, c); }, _ReturnAddress());
}
inline void* WINAPI hookRequestA(void* h, LPCSTR verb, LPCSTR path, LPCSTR v, LPCSTR r, LPCSTR* t, DWORD f, Ctx c) {
    if (isMetarConnection(h)) hit("WinINet", "request " + narrow(path), _ReturnAddress());
    return realRequestA(h, verb, path, v, r, t, f, c);
}
inline void* WINAPI hookRequestW(void* h, LPCWSTR verb, LPCWSTR path, LPCWSTR v, LPCWSTR r, LPCWSTR* t, DWORD f, Ctx c) {
    if (isMetarConnection(h)) hit("WinINet", "request " + narrow(path), _ReturnAddress());
    return realRequestW(h, verb, path, v, r, t, f, c);
}

// ------------------------------------------------------------------ WinHTTP
inline void*(WINAPI* realHttpConnect)(void*, LPCWSTR, WORD, DWORD);
inline void*(WINAPI* realHttpRequest)(void*, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR*, DWORD);
inline void* WINAPI hookHttpConnect(void* h, LPCWSTR host, WORD port, DWORD r) {
    return connectTo("WinHTTP", host, [&] { return realHttpConnect(h, host, port, r); }, _ReturnAddress());
}
inline void* WINAPI hookHttpRequest(void* h, LPCWSTR verb, LPCWSTR path, LPCWSTR v, LPCWSTR r, LPCWSTR* t, DWORD f) {
    if (isMetarConnection(h)) hit("WinHTTP", "request " + narrow(path), _ReturnAddress());
    return realHttpRequest(h, verb, path, v, r, t, f);
}

// ------------------------------------------------------------------ DNS: catches a statically linked client
inline int(WINAPI* realAddrA)(PCSTR, PCSTR, const ADDRINFOA*, PADDRINFOA*);
inline int(WINAPI* realAddrW)(PCWSTR, PCWSTR, const ADDRINFOW*, PADDRINFOW*);
inline int WINAPI hookAddrA(PCSTR host, PCSTR s, const ADDRINFOA* i, PADDRINFOA* o) {
    if (isMetar(narrow(host))) hit("DNS", narrow(host), _ReturnAddress());
    return realAddrA(host, s, i, o);
}
inline int WINAPI hookAddrW(PCWSTR host, PCWSTR s, const ADDRINFOW* i, PADDRINFOW* o) {
    if (isMetar(narrow(host))) hit("DNS", narrow(host), _ReturnAddress());
    return realAddrW(host, s, i, o);
}

// ------------------------------------------------------------------ import tables
struct Hook { const char* dll; const char* name; void** real; void* hook; };
inline std::vector<Hook>& hooks() {
    static std::vector<Hook> h = {
        { "libcurl.dll", "curl_easy_setopt", (void**)&realSetopt, (void*)&hookSetopt },
        { "libcurl.dll", "curl_easy_perform", (void**)&realPerform, (void*)&hookPerform },
        { "wininet.dll", "InternetOpenUrlA", (void**)&realOpenUrlA, (void*)&hookOpenUrlA },
        { "wininet.dll", "InternetOpenUrlW", (void**)&realOpenUrlW, (void*)&hookOpenUrlW },
        { "wininet.dll", "InternetConnectA", (void**)&realConnectA, (void*)&hookConnectA },
        { "wininet.dll", "InternetConnectW", (void**)&realConnectW, (void*)&hookConnectW },
        { "wininet.dll", "HttpOpenRequestA", (void**)&realRequestA, (void*)&hookRequestA },
        { "wininet.dll", "HttpOpenRequestW", (void**)&realRequestW, (void*)&hookRequestW },
        { "winhttp.dll", "WinHttpConnect", (void**)&realHttpConnect, (void*)&hookHttpConnect },
        { "winhttp.dll", "WinHttpOpenRequest", (void**)&realHttpRequest, (void*)&hookHttpRequest },
        { "ws2_32.dll", "getaddrinfo", (void**)&realAddrA, (void*)&hookAddrA },
        { "ws2_32.dll", "GetAddrInfoW", (void**)&realAddrW, (void*)&hookAddrW },
    };
    return h;
}

inline int swapSlots(void** slot, bool install) {
    int n = 0;
    for (; *slot; slot++)
        for (auto& h : hooks()) {
            void* from = install ? *h.real : h.hook;
            void* to = install ? h.hook : *h.real;
            if (!from || !to || *slot != from) continue;
            DWORD old;
            if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) break;
            *slot = to;
            VirtualProtect(slot, sizeof *slot, old, &old);
            n++;
            break;
        }
    return n;
}

inline int swapModule(HMODULE module, bool install) {
    auto base = (BYTE*)module;
    auto dos = (IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    auto nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    auto dir = nt->OptionalHeader.DataDirectory;
    int n = 0;
    if (DWORD rva = dir[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress)
        for (auto d = (IMAGE_IMPORT_DESCRIPTOR*)(base + rva); d->Name; d++)
            n += swapSlots((void**)(base + d->FirstThunk), install);
    // a delay-loaded function appears in its slot after its first call
    if (DWORD rva = dir[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT].VirtualAddress)
        for (auto d = (ImgDelayDescr*)(base + rva); d->rvaDLLName; d++)
            if (d->grAttrs & dlattrRva) n += swapSlots((void**)(base + d->rvaIAT), install);
    return n;
}

inline int swapAll(bool install) {
    HMODULE self = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&swapSlots, &self);
    std::vector<HMODULE> modules(1024);
    DWORD bytes = 0;
    if (!EnumProcessModules(GetCurrentProcess(), modules.data(), (DWORD)(modules.size() * sizeof(HMODULE)), &bytes)) return 0;
    modules.resize((std::min)(modules.size(), (size_t)bytes / sizeof(HMODULE)));
    int n = 0;
    for (HMODULE m : modules) {
        HMODULE held;   // keeps the module loaded while its table is walked
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)m, &held)) continue;
        if (held != self || self == GetModuleHandleA(nullptr)) n += swapModule(held, install);
        FreeLibrary(held);
    }
    return n;
}

// Safe to call again: picks up modules and functions loaded since. Returns the entries redirected by this call.
inline int install() {
    for (auto& h : hooks())
        if (!*h.real)
            if (HMODULE m = GetModuleHandleA(h.dll)) *h.real = (void*)GetProcAddress(m, h.name);
    if (!realGetinfo)
        if (HMODULE m = GetModuleHandleA("libcurl.dll")) realGetinfo = (decltype(realGetinfo))GetProcAddress(m, "curl_easy_getinfo");
    return swapAll(true);
}
inline void uninstall() { swapAll(false); }

}  // namespace probe
