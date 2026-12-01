#pragma once
// Frame exchange between phonebridge.exe (writer) and the virtual-camera DLL (reader, runs inside Windows Frame Server).
// A memory-mapped file is used because Frame Server runs in another session/account (no Global\ object privileges needed).
#include <windows.h>
#include <sddl.h>
#include <cstdint>

#ifdef PB_CANVAS_1080
constexpr int kW = 1920, kH = 1080;   // build with -DPB_CANVAS_1080=ON (needs a fast PC)
#else
constexpr int kW = 1280, kH = 720;
#endif
constexpr int kFrameBytes = kW * kH * 3 / 2;  // NV12
struct FrameHdr { volatile LONG seq; LONG w, h, pad; };
constexpr DWORD kMapBytes = sizeof(FrameHdr) + kFrameBytes;
inline const wchar_t* ShmDir()  { return L"C:\\ProgramData\\PhoneBridge"; }
inline const wchar_t* ShmPath() { return L"C:\\ProgramData\\PhoneBridge\\frame.bin"; }

struct FrameWriter {
    HANDLE f = INVALID_HANDLE_VALUE, m = nullptr; BYTE* v = nullptr;
    bool open() {
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, FALSE};
        ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;OICI;GA;;;WD)", SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr);
        CreateDirectoryW(ShmDir(), &sa);
        f = CreateFileW(ShmPath(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;
        m = CreateFileMappingW(f, nullptr, PAGE_READWRITE, 0, kMapBytes, nullptr);
        v = m ? (BYTE*)MapViewOfFile(m, FILE_MAP_WRITE, 0, 0, kMapBytes) : nullptr;
        if (v) { auto* h = (FrameHdr*)v; h->w = kW; h->h = kH; }
        return v != nullptr;
    }
    void write(const BYTE* nv12, DWORD n) {
        if (!v) return;
        auto* h = (FrameHdr*)v;
        InterlockedIncrement(&h->seq);                       // odd = writing
        memcpy(v + sizeof(FrameHdr), nv12, n < kFrameBytes ? n : kFrameBytes);
        InterlockedIncrement(&h->seq);                       // even = stable
    }
};

struct FrameReader {
    HANDLE f = INVALID_HANDLE_VALUE, m = nullptr; BYTE* v = nullptr;
    void tryOpen() {
        if (v) return;
        f = CreateFileW(ShmPath(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
        m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, kMapBytes, nullptr);
        if (m) v = (BYTE*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, kMapBytes);
    }
    void read(BYTE* dst) {  // always fills dst; black frame if nothing is being written
        tryOpen();
        if (v) {
            auto* h = (const FrameHdr*)v;
            for (int i = 0; i < 3; i++) {
                LONG s1 = h->seq;
                if (s1 && !(s1 & 1)) { memcpy(dst, v + sizeof(FrameHdr), kFrameBytes); if (h->seq == s1) return; }
                Sleep(1);
            }
        }
        memset(dst, 0x10, kW * kH); memset(dst + kW * kH, 0x80, kW * kH / 2);
    }
    ~FrameReader() { if (v) UnmapViewOfFile(v); if (m) CloseHandle(m); if (f != INVALID_HANDLE_VALUE) CloseHandle(f); }
};
