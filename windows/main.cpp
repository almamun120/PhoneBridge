// PhoneBridge Windows client (user-mode).
// phonebridge.exe [--token CODE] [--mirror] [--flipv] [--profile 0|1|2] [--fps 15|30] [--driver] [--vcam] [--flip] [--port 5000] [--video-out file|-] [--mic-out "CABLE Input"] [--spk-in "CABLE-A Output"]
// Every stdin line is forwarded as a control command: TORCH:1  CAMERA:SWITCH  FILTER:rnnoise:0 ...
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <io.h>
#include <fcntl.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <winioctl.h>
#include "../driver/pb_ioctl.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfvirtualcamera.h>
#include "decoder.h"

enum : uint8_t { T_VIDEO = 1, T_MIC = 2, T_SPK = 3, T_CTRL = 4, T_AUTH = 5 };
static std::string g_adb = "adb";

static SOCKET g_sock = INVALID_SOCKET;
static std::mutex g_mu;
static std::atomic<bool> g_run{true};

static bool recvAll(void* b, int n) {
    char* p = (char*)b;
    while (n > 0) { int r = recv(g_sock, p, n, 0); if (r <= 0) return false; p += r; n -= r; }
    return true;
}
static bool sendPkt(uint8_t type, const void* d, uint32_t len) {
    std::lock_guard<std::mutex> l(g_mu);
    if (g_sock == INVALID_SOCKET) return false;
    uint8_t h[13]; h[0] = type; memcpy(h + 1, &len, 4);
    uint64_t ts = GetTickCount64() * 1000; memcpy(h + 5, &ts, 8);
    if (send(g_sock, (char*)h, 13, 0) != 13) return false;
    return len == 0 || send(g_sock, (const char*)d, (int)len, 0) == (int)len;
}

static IMMDevice* findDevice(EDataFlow flow, const std::wstring& match) {
    IMMDeviceEnumerator* en = nullptr;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en);
    IMMDeviceCollection* col = nullptr; en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col);
    UINT n = 0; col->GetCount(&n);
    IMMDevice* found = nullptr;
    for (UINT i = 0; i < n && !found; i++) {
        IMMDevice* d; col->Item(i, &d);
        IPropertyStore* ps; d->OpenPropertyStore(STGM_READ, &ps);
        PROPVARIANT v; PropVariantInit(&v); ps->GetValue(PKEY_Device_FriendlyName, &v);
        if (v.pwszVal && std::wstring(v.pwszVal).find(match) != std::wstring::npos) found = d; else d->Release();
        PropVariantClear(&v); ps->Release();
    }
    col->Release(); en->Release();
    return found;
}

static WAVEFORMATEX fmt48k() { WAVEFORMATEX w{}; w.wFormatTag = WAVE_FORMAT_PCM; w.nChannels = 1; w.nSamplesPerSec = 48000; w.nAvgBytesPerSec = 96000; w.nBlockAlign = 2; w.wBitsPerSample = 16; return w; }
static const DWORD kFlags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

struct Renderer {  // phone mic -> Windows endpoint (e.g. VB-Cable "CABLE Input")
    IAudioClient* ac = nullptr; IAudioRenderClient* rc = nullptr; UINT32 total = 0;
    bool init(IMMDevice* d) {
        if (FAILED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac))) return false;
        WAVEFORMATEX w = fmt48k();
        if (FAILED(ac->Initialize(AUDCLNT_SHAREMODE_SHARED, kFlags, 2000000, 0, &w, nullptr))) return false;
        ac->GetBufferSize(&total); ac->GetService(__uuidof(IAudioRenderClient), (void**)&rc);
        return SUCCEEDED(ac->Start());
    }
    void write(const BYTE* d, UINT32 frames) {
        UINT32 pad = 0; ac->GetCurrentPadding(&pad);
        UINT32 n = std::min(frames, total - pad); if (!n) return;
        BYTE* p; if (SUCCEEDED(rc->GetBuffer(n, &p))) { memcpy(p, d, n * 2); rc->ReleaseBuffer(n, 0); }
    }
};

static void captureLoop(IMMDevice* d) {  // Windows endpoint -> phone speaker
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IAudioClient* ac; IAudioCaptureClient* cc;
    if (FAILED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac))) return;
    WAVEFORMATEX w = fmt48k();
    HRESULT hr = ac->Initialize(AUDCLNT_SHAREMODE_SHARED, kFlags, 1000000, 0, &w, nullptr);
    if (FAILED(hr)) { fprintf(stderr, "speaker capture: cannot open device (0x%08lx)\n", hr); return; }
    ac->GetService(__uuidof(IAudioCaptureClient), (void**)&cc); ac->Start();
    while (g_run) {
        UINT32 n = 0; cc->GetNextPacketSize(&n);
        while (n) {
            BYTE* p; UINT32 fr; DWORD fl;
            cc->GetBuffer(&p, &fr, &fl, nullptr, nullptr);
            std::vector<BYTE> buf(fr * 2, 0);
            if (!(fl & AUDCLNT_BUFFERFLAGS_SILENT)) memcpy(buf.data(), p, fr * 2);
            cc->ReleaseBuffer(fr);
            if (!sendPkt(T_SPK, buf.data(), (uint32_t)buf.size())) Sleep(20);  // phone not connected: drop audio
            cc->GetNextPacketSize(&n);
        }
        Sleep(5);
    }
}


// ---- virtual camera backends ----
static bool isWin11() {
    typedef LONG(WINAPI * F)(PRTL_OSVERSIONINFOW);
    auto f = (F)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    RTL_OSVERSIONINFOW v{}; v.dwOSVersionInfoSize = sizeof v;
    return f && f(&v) == 0 && v.dwBuildNumber >= 22000;
}
typedef HRESULT(WINAPI* PFN_CreateVC)(MFVirtualCameraType, MFVirtualCameraLifetime, MFVirtualCameraAccess, LPCWSTR, LPCWSTR, const GUID*, ULONG, IMFVirtualCamera**);

// Windows 10: DirectShow virtual camera via the Softcam library (softcam.dll must be registered, see README)
struct Softcam {
    HMODULE m = nullptr; void* cam = nullptr; bool flip = false;
    void (*send)(void*, const void*) = nullptr; std::vector<BYTE> bgr;
    bool open() {
        m = LoadLibraryW(L"softcam.dll"); if (!m) return false;
        auto c = (void* (*)(int, int, float))GetProcAddress(m, "scCreateCamera");
        send = (void (*)(void*, const void*))GetProcAddress(m, "scSendFrame");
        if (!c || !send) return false;
        cam = c(kW, kH, 30.f); bgr.resize(kW * kH * 3); return cam != nullptr;
    }
    void frame(const BYTE* nv, DWORD n) {
        if (n < (DWORD)kFrameBytes) return;
        const BYTE* uv = nv + kW * kH;
        auto cl = [](int v) { return (BYTE)(v < 0 ? 0 : v > 255 ? 255 : v); };
        auto rows = [&](int y0, int y1) {  // plain scalar C++ (SSE2 baseline, no AVX needed -> runs on Sandy Bridge)
            for (int y = y0; y < y1; y++) {
                BYTE* d = &bgr[(size_t)(flip ? kH - 1 - y : y) * kW * 3];
                const BYTE* yr = nv + y * kW; const BYTE* ur = uv + (y / 2) * kW;
                for (int x = 0; x < kW; x++) {
                    int Y = 298 * (yr[x] - 16), U = ur[(x & ~1)] - 128, V = ur[(x & ~1) + 1] - 128;
                    d[x * 3] = cl((Y + 516 * U + 128) >> 8); d[x * 3 + 1] = cl((Y - 100 * U - 208 * V + 128) >> 8); d[x * 3 + 2] = cl((Y + 409 * V + 128) >> 8);
                }
            }
        };
        unsigned th = std::thread::hardware_concurrency(); th = th < 1 ? 1 : (th > 4 ? 4 : th);
        std::vector<std::thread> ws;
        for (unsigned i = 1; i < th; i++) ws.emplace_back(rows, kH * i / th, kH * (i + 1) / th);
        rows(0, kH / th);
        for (auto& w : ws) w.join();
        send(cam, bgr.data());
    }
};

static void driverSpkLoop(HANDLE h) {  // virtual speaker (kernel driver) -> phone
    std::vector<BYTE> b(1920);
    while (g_run) {
        DWORD n = 0;
        if (DeviceIoControl(h, IOCTL_PB_READ_SPK, nullptr, 0, b.data(), (DWORD)b.size(), &n, nullptr) && n) {
            sendPkt(T_SPK, b.data(), n);  // dropped while phone is disconnected
        } else Sleep(4);
    }
}

static std::wstring W(const std::string& s) { return std::wstring(s.begin(), s.end()); }

int main(int argc, char** argv) {
    std::string port = "5000", vout, micOut = "CABLE Input", spkIn, profileArg, fpsArg, token; bool vcam = false, flip = false, useDriver = false, mirror = false, flipv = false;
    for (int i = 1; i < argc; i += 2) {
        std::string a = argv[i];
        if (a == "--vcam") { vcam = true; i--; continue; }
        if (a == "--driver") { useDriver = true; i--; continue; }
        if (a == "--flip") { flip = true; i--; continue; }
        if (a == "--mirror") { mirror = true; i--; continue; }
        if (a == "--flipv") { flipv = true; i--; continue; }
        if (i + 1 >= argc) break;
        if (a == "--port") port = argv[i + 1]; else if (a == "--video-out") vout = argv[i + 1];
        else if (a == "--mic-out") micOut = argv[i + 1]; else if (a == "--spk-in") spkIn = argv[i + 1];
        else if (a == "--token") token = argv[i + 1]; else if (a == "--profile") profileArg = argv[i + 1]; else if (a == "--fps") fpsArg = argv[i + 1];
    }
    {   // bundled adb (installer / portable zip) takes priority over PATH
        char ep[MAX_PATH]; GetModuleFileNameA(nullptr, ep, MAX_PATH);
        std::string dir = ep; dir = dir.substr(0, dir.find_last_of('\\'));
        std::string cand = dir + "\\adb\\adb.exe";
        if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) g_adb = cand;
        if (token.empty()) {   // fall back to the code saved by the GUI
            char ad[MAX_PATH]; if (GetEnvironmentVariableA("APPDATA", ad, MAX_PATH)) {
                FILE* f = fopen((std::string(ad) + "\\PhoneBridge\\token.txt").c_str(), "r");
                if (f) { char b[64] = {0}; if (fgets(b, sizeof b, f)) token = b; fclose(f); }
                while (!token.empty() && (token.back() == '\n' || token.back() == '\r' || token.back() == ' ')) token.pop_back();
            }
        }
        if (token.empty()) fprintf(stderr, "no pairing code: use --token CODE (shown in the phone app)\n");
    }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WSADATA wsa; WSAStartup(MAKEWORD(2, 2), &wsa);
    SetConsoleCtrlHandler([](DWORD) -> BOOL { g_run = false; if (g_sock != INVALID_SOCKET) shutdown(g_sock, SD_BOTH); return TRUE; }, TRUE);

    H264Decoder dec; FrameWriter fw; ComPtr<IMFVirtualCamera> vc; Softcam sc; bool useSoft = false;
    if (vcam) {
        MFStartup(MF_VERSION);
        PFN_CreateVC pCreate = nullptr;
        if (isWin11()) if (HMODULE h = LoadLibraryW(L"mfsensorgroup.dll")) pCreate = (PFN_CreateVC)GetProcAddress(h, "MFCreateVirtualCamera");
        dec.setMirror(mirror); dec.setFlipV(flipv);
        if (!dec.init()) { fprintf(stderr, "vcam: H.264 decoder missing (Windows N? install Media Feature Pack)\n"); vcam = false; }
        else if (pCreate) {  // Windows 11: Media Foundation virtual camera
            HRESULT hr = fw.open() ? S_OK : E_FAIL;
            if (SUCCEEDED(hr)) hr = pCreate(MFVirtualCameraType_SoftwareCameraSource, MFVirtualCameraLifetime_Session,
                MFVirtualCameraAccess_CurrentUser, L"PhoneBridge Camera", L"{7E1C3A52-5B0D-4F6A-9C3E-2A4D8B1F0E77}", nullptr, 0, &vc);
            if (SUCCEEDED(hr)) hr = vc->Start(nullptr);
            if (FAILED(hr)) { fprintf(stderr, "vcam: register failed 0x%08lx (ran regsvr32 phonebridge_vcam.dll as admin?)\n", hr); vcam = false; }
        } else {  // Windows 10: DirectShow via Softcam
            sc.flip = flip; useSoft = sc.open();
            if (!useSoft) { fprintf(stderr, "vcam: softcam.dll not found/registered (see README)\n"); vcam = false; }
        }
    }
    FILE* vf = nullptr;
    if (vout == "-") { _setmode(_fileno(stdout), _O_BINARY); vf = stdout; }
    else if (!vout.empty()) vf = fopen(vout.c_str(), "wb");

    Renderer rend; bool haveRend = false; std::thread cap; HANDLE drv = INVALID_HANDLE_VALUE;
    if (useDriver) {
        drv = CreateFileW(PB_DEVICE_USER, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (drv == INVALID_HANDLE_VALUE) fprintf(stderr, "driver not found (installed? running as Administrator?) - falling back to WASAPI/VB-Cable\n");
        else cap = std::thread(driverSpkLoop, drv);
    }
    if (drv == INVALID_HANDLE_VALUE) {
        if (IMMDevice* d = findDevice(eRender, W(micOut))) haveRend = rend.init(d);
        if (!haveRend) fprintf(stderr, "mic output device '%s' not found (install VB-Cable)\n", micOut.c_str());
        if (!spkIn.empty()) {
            if (IMMDevice* d = findDevice(eCapture, W(spkIn))) { cap = std::thread(captureLoop, d); fprintf(stderr, "PC sound -> phone: capturing '%s'\n", spkIn.c_str()); }
            else fprintf(stderr, "speaker capture device '%s' not found (Windows Sound > Recording tab: use the exact name, e.g. \"CABLE-A Output\")\n", spkIn.c_str());
        }
    }

    std::thread cin_t([] {
        std::string line;
        while (g_run && std::getline(std::cin, line)) if (!line.empty()) sendPkt(T_CTRL, line.data(), (uint32_t)line.size());
    });
    cin_t.detach();

    // Auto-connect / auto-reconnect: survives unplugging the cable and restarting the phone app.
    std::vector<uint8_t> payload; bool announced = false; int sessions = 0;
    auto adbOk = [](const std::string& args) { std::string c = "\"\"" + g_adb + "\" " + args + " >nul 2>&1\""; return system(c.c_str()) == 0; };
    while (g_run) {
        if (!adbOk("get-state")) {
            if (!announced) fprintf(stderr, "waiting for phone (USB debugging on, adb in PATH)...\n");
            announced = true; Sleep(1500); continue;
        }
        adbOk("forward tcp:" + port + " tcp:" + port);
        SOCKET so = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((u_short)std::stoi(port)); inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        if (connect(so, (sockaddr*)&a, sizeof a) != 0) {
            closesocket(so);
            if (!announced) fprintf(stderr, "phone found, waiting for the PhoneBridge service (tap Start service)...\n");
            announced = true; Sleep(1500); continue;
        }
        int nd = 1; setsockopt(so, IPPROTO_TCP, 1 /*TCP_NODELAY*/, (char*)&nd, sizeof nd);
        { std::lock_guard<std::mutex> l(g_mu); g_sock = so; }
        ULONGLONG t0 = GetTickCount64(); fprintf(stderr, "[connected]\n"); announced = false;
        sendPkt(T_AUTH, token.data(), (uint32_t)token.size());   // pairing code, must be the first packet
        if (vcam && sessions++ > 0) dec.init();
        if (!profileArg.empty()) { std::string c = "PROFILE:" + profileArg; sendPkt(T_CTRL, c.data(), (uint32_t)c.size()); }
        if (!fpsArg.empty()) { std::string c = "FPS:" + fpsArg; sendPkt(T_CTRL, c.data(), (uint32_t)c.size()); }  // fresh decoder for the new H.264 stream
        while (g_run) {
            uint8_t h[13];
            if (!recvAll(h, 13)) break;
            uint32_t len; memcpy(&len, h + 1, 4);
            if (len > (1u << 22)) break;
            payload.resize(len);
            if (len && !recvAll(payload.data(), (int)len)) break;
            switch (h[0]) {
                case T_VIDEO: if (vcam) dec.feed(payload.data(), len, [&](const BYTE* d, DWORD n) { if (useSoft) sc.frame(d, n); else fw.write(d, n); });
                    if (vf) { fwrite(payload.data(), 1, len, vf); fflush(vf); } break;  // raw H.264 Annex-B
                case T_MIC:
                    if (drv != INVALID_HANDLE_VALUE) { DWORD w; DeviceIoControl(drv, IOCTL_PB_WRITE_MIC, payload.data(), len, nullptr, 0, &w, nullptr); }
                    else if (haveRend) rend.write(payload.data(), len / 2);
                    break;
                case T_CTRL: fprintf(stderr, "[phone] %.*s\n", (int)len, (char*)payload.data()); break;
            }
        }
        { std::lock_guard<std::mutex> l(g_mu); g_sock = INVALID_SOCKET; }
        closesocket(so);
        if (g_run) { fprintf(stderr, "[disconnected]\n"); announced = true; }
        if (GetTickCount64() - t0 < 1500) Sleep(1500);
    }
    g_run = false;
    if (vc) { vc->Remove(); }
    if (cap.joinable()) cap.join();
    WSACleanup();
    return 0;
}
