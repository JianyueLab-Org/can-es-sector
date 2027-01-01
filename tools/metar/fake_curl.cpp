// Stand-in libcurl.dll for http_probe_test: remembers what reached it.
#include <cstdarg>
#include <string>
static std::string url;
static long long big;
extern "C" {
__declspec(dllexport) int __cdecl curl_easy_setopt(void*, int option, ...) {
    va_list a;
    va_start(a, option);
    if (option == 10002) url = va_arg(a, const char*);
    else big = va_arg(a, long long);
    va_end(a);
    return option == 10002 ? 0 : 48;
}
__declspec(dllexport) int __cdecl curl_easy_perform(void*) { return 7; }
__declspec(dllexport) int __cdecl curl_easy_getinfo(void*, int info, ...) {
    va_list a;
    va_start(a, info);
    if (info == 0x100001) *va_arg(a, const char**) = url.c_str();
    else *va_arg(a, long*) = 204;
    va_end(a);
    return 0;
}
__declspec(dllexport) const char* fake_url() { return url.c_str(); }
__declspec(dllexport) long long fake_big() { return big; }
}
