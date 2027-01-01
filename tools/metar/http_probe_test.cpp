// Runs http_probe.h against a fake libcurl and the real WinINet, WinHTTP and DNS. Built by build.bat.
#include "http_probe.h"
#include <wininet.h>
#include <cstdio>

extern "C" {
__declspec(dllimport) int __cdecl curl_easy_setopt(void*, int, ...);
__declspec(dllimport) int __cdecl curl_easy_perform(void*);
__declspec(dllimport) const char* fake_url();
__declspec(dllimport) long long fake_big();
// winhttp.h and wininet.h cannot be included together
__declspec(dllimport) void* WINAPI WinHttpOpen(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
__declspec(dllimport) void* WINAPI WinHttpConnect(void*, LPCWSTR, WORD, DWORD);
__declspec(dllimport) void* WINAPI WinHttpOpenRequest(void*, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR*, DWORD);
}

static std::vector<std::string> seen;
static int failures = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); failures++; } } while (0)
static bool saw(const std::string& s) {
    for (auto& l : seen) if (l.find(s) != std::string::npos) return true;
    return false;
}

static void lookup(const char* host) {
    addrinfo* r = nullptr;
    if (getaddrinfo(host, "443", nullptr, &r) == 0) freeaddrinfo(r);
}

int main() {
    int handle;
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
    probe::report = [](const std::string& s) { seen.push_back(s); };
    CHECK(probe::install() > 0);
    CHECK(probe::install() == 0);

    // libcurl: reported, and the real function still gets every argument and returns its own result
    CHECK(curl_easy_setopt(&handle, 10002, "https://metar.vatsim.net/ZSLQ") == 0);
    CHECK(saw("libcurl from http_probe_test.exe: https://metar.vatsim.net/ZSLQ"));
    CHECK(std::string(fake_url()) == "https://metar.vatsim.net/ZSLQ");
    CHECK(curl_easy_perform(&handle) == 7);
    CHECK(saw("result 7, HTTP 204"));
    CHECK(curl_easy_setopt(&handle, 30115, 0x123456789ALL) == 48);
    CHECK(fake_big() == 0x123456789ALL);

    // other hosts are never reported
    seen.clear();
    curl_easy_setopt(&handle, 10002, "https://auth.vatsim.net/api/fsd-jwt");
    curl_easy_perform(&handle);
    curl_easy_setopt(&handle, 10015, "password=metar.vatsim.net");
    HINTERNET net = InternetOpenA("probe", INTERNET_OPEN_TYPE_DIRECT, nullptr, nullptr, 0);
    HINTERNET other = InternetConnectA(net, "localhost", 443, nullptr, nullptr, INTERNET_SERVICE_HTTP, 0, 0);
    CHECK(other && HttpOpenRequestA(other, "GET", "/secret", nullptr, nullptr, nullptr, 0, 0));
    lookup("localhost");
    CHECK(seen.empty());

    // WinINet, narrow and wide
    HINTERNET a = InternetConnectA(net, "metar.vatsim.net", 443, nullptr, nullptr, INTERNET_SERVICE_HTTP, 0, 0);
    CHECK(a && HttpOpenRequestA(a, "GET", "/ZSLQ", nullptr, nullptr, nullptr, 0, 0));
    CHECK(saw("WinINet from http_probe_test.exe: connect metar.vatsim.net"));
    CHECK(saw("WinINet from http_probe_test.exe: request /ZSLQ"));
    HINTERNET b = InternetConnectW(net, L"METAR.vatsim.net", 443, nullptr, nullptr, INTERNET_SERVICE_HTTP, 0, 0);
    CHECK(b && HttpOpenRequestW(b, L"GET", L"/ZSSS", nullptr, nullptr, nullptr, 0, 0));
    CHECK(saw("request /ZSSS"));

    // WinHTTP
    void* session = WinHttpOpen(L"probe", 1, nullptr, nullptr, 0);
    void* c = WinHttpConnect(session, L"metar.vatsim.net", 443, 0);
    CHECK(c && WinHttpOpenRequest(c, L"GET", L"/ZBAA", nullptr, nullptr, nullptr, 0));
    CHECK(saw("WinHTTP from http_probe_test.exe: request /ZBAA"));

    // DNS
    lookup("metar.vatsim.net");
    CHECK(saw("DNS from http_probe_test.exe: metar.vatsim.net"));

    // uninstall restores every entry
    probe::uninstall();
    seen.clear();
    curl_easy_setopt(&handle, 10002, "https://metar.vatsim.net/ZSLQ");
    lookup("metar.vatsim.net");
    CHECK(seen.empty());
    CHECK(probe::install() > 0);

    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
