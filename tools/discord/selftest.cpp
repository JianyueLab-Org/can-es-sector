// Self-check of the Discord worker against a fake Discord, without EuroScope (Discord must not be running):
//   cl /EHsc /utf-8 /std:c++17 /DCD_TEST selftest.cpp user32.lib && selftest.exe
#include "CANDiscord.cpp"
#include <cassert>

static bool readFrame(HANDLE pipe, std::string& body) {
    int32_t h[2];
    DWORD n = 0;
    if (!ReadFile(pipe, h, sizeof h, &n, nullptr) || n != sizeof h) return false;
    body.assign(h[1], 0);
    return ReadFile(pipe, &body[0], h[1], &n, nullptr) && (int)n == h[1];
}

// Answers the first `answers` frames, then only listens. Returns the time the worker took to stop.
static ULONGLONG stopTime(int answers, int wanted, std::vector<std::string>& frames) {
    HANDLE pipe = CreateNamedPipeA("\\\\.\\pipe\\discord-ipc-0", PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0, nullptr);
    assert(pipe != INVALID_HANDLE_VALUE);
    HANDLE got = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    std::thread server([&] {
        if (!ConnectNamedPipe(pipe, nullptr) && GetLastError() != ERROR_PIPE_CONNECTED) return;
        std::string body;
        while (readFrame(pipe, body)) {
            frames.push_back(body);
            if ((int)frames.size() <= answers) {
                int32_t h[2] = { 1, 2 };
                DWORD n;
                WriteFile(pipe, h, sizeof h, &n, nullptr);
                WriteFile(pipe, "{}", 2, &n, nullptr);
            }
            if ((int)frames.size() == wanted) SetEvent(got);
        }
    });
    Config c;
    c.clientId = "1";
    std::unique_ptr<Worker> w(new Worker(c));
    Presence p;
    p.on = true;
    p.callsign = "ZBAA_CTR";
    w->post(p);
    assert(WaitForSingleObject(got, 20000) == WAIT_OBJECT_0);
    Sleep(200);   // the worker is waiting for the answer, or idle
    ULONGLONG t = GetTickCount64();
    w.reset();
    t = GetTickCount64() - t;
    server.join();
    CloseHandle(pipe);
    CloseHandle(got);
    return t;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::vector<std::string> a, b, c;
    ULONGLONG t = stopTime(99, 2, a);
    printf("Discord answers: stopped in %llu ms, %u frames\n", t, (unsigned)a.size());
    assert(a.size() == 3 && a[1].find("ZBAA_CTR") != std::string::npos && a[2].find("\"activity\":null") != std::string::npos);
    t = stopTime(0, 1, b);
    printf("no answer to the handshake: stopped in %llu ms\n", t);
    assert(t < 2000);
    t = stopTime(2, 2, c);
    printf("no answer to the last frame: stopped in %llu ms\n", t);
    assert(t < 2000 && c.size() == 3);
    puts("ok");
}
