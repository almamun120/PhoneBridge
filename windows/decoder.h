#pragma once
// H.264 (Annex-B) -> NV12 using the built-in Media Foundation decoder MFT (CPU only).
// The phone may send 640x360 / 960x540 / 1280x720; every frame is scaled (nearest) to the fixed kW x kH virtual-camera canvas.
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <strmif.h>   // ICodecAPI (newer SDKs: icodecapi.h clashes with strmif.h)
#include <codecapi.h>
#include <wmcodecdsp.h>
#include <wrl/client.h>
#include <thread>
#include <vector>
#include <cstdlib>
#include <functional>
#include "vcam/shared.h"
using Microsoft::WRL::ComPtr;
using FrameCb = std::function<void(const BYTE*, DWORD)>;

class H264Decoder {
    ComPtr<IMFTransform> t; DWORD outSize = kFrameBytes;
    UINT32 cw = kW, ch = kH, vw = kW, vh = kH; int stride = kW;      // coded size, visible size, row stride
    std::vector<BYTE> canvas = std::vector<BYTE>(kFrameBytes);
    std::vector<int> xmapY, xmapUV;
    bool mirror = false, flipv = false;

    void readOut() {
        ComPtr<IMFMediaType> m; if (FAILED(t->GetOutputCurrentType(0, &m))) return;
        UINT32 w = 0, h = 0; MFGetAttributeSize(m.Get(), MF_MT_FRAME_SIZE, &w, &h); if (!w || !h) return;
        cw = w; ch = h; vw = w; vh = h;
        MFVideoArea ap{};
        if (SUCCEEDED(m->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8*)&ap, sizeof ap, nullptr)) && ap.Area.cx > 0 && ap.Area.cy > 0) { vw = ap.Area.cx; vh = ap.Area.cy; }
        stride = std::abs((int)MFGetAttributeUINT32(m.Get(), MF_MT_DEFAULT_STRIDE, w));
        buildMaps();
    }
    void buildMaps() {
        xmapY.resize(kW); xmapUV.resize(kW / 2);
        for (int x = 0; x < kW; x++) { int sx = mirror ? kW - 1 - x : x; xmapY[x] = (int)((unsigned long long)sx * vw / kW); }
        for (int x = 0; x < kW / 2; x++) { int sx = mirror ? kW / 2 - 1 - x : x; xmapUV[x] = (int)((unsigned long long)sx * (vw / 2) / (kW / 2)) * 2; }
    }
    bool setOut() {
        for (DWORD i = 0;; i++) {
            ComPtr<IMFMediaType> m;
            if (FAILED(t->GetOutputAvailableType(0, i, &m))) return false;
            GUID st; m->GetGUID(MF_MT_SUBTYPE, &st);
            if (st == MFVideoFormat_NV12 && SUCCEEDED(t->SetOutputType(0, m.Get(), 0))) {
                MFT_OUTPUT_STREAM_INFO si{}; t->GetOutputStreamInfo(0, &si);
                outSize = si.cbSize ? si.cbSize : kFrameBytes; readOut(); return true;
            }
        }
    }
    void toCanvas(const BYTE* src) {
        const BYTE* uvs = src + (size_t)stride * ch;
        BYTE* dY = canvas.data(); BYTE* dUV = dY + kW * kH;
        if (!mirror && !flipv && vw == (UINT32)kW && vh == (UINT32)kH) {
            for (int y = 0; y < kH; y++) memcpy(dY + y * kW, src + (size_t)y * stride, kW);
            for (int y = 0; y < kH / 2; y++) memcpy(dUV + y * kW, uvs + (size_t)y * stride, kW);
            return;
        }
        for (int y = 0; y < kH; y++) {
            int yy = flipv ? kH - 1 - y : y;
            const BYTE* sr = src + (size_t)((unsigned long long)yy * vh / kH) * stride; BYTE* dr = dY + y * kW;
            for (int x = 0; x < kW; x++) dr[x] = sr[xmapY[x]];
        }
        for (int y = 0; y < kH / 2; y++) {
            int yy = flipv ? kH / 2 - 1 - y : y;
            const BYTE* sr = uvs + (size_t)((unsigned long long)yy * (vh / 2) / (kH / 2)) * stride; BYTE* dr = dUV + y * kW;
            for (int x = 0; x < kW / 2; x++) { dr[x * 2] = sr[xmapUV[x]]; dr[x * 2 + 1] = sr[xmapUV[x] + 1]; }
        }
    }
    void drain(const FrameCb& cb) {
        for (;;) {
            ComPtr<IMFSample> os; ComPtr<IMFMediaBuffer> ob;
            MFCreateSample(&os); MFCreateMemoryBuffer(outSize, &ob); os->AddBuffer(ob.Get());
            MFT_OUTPUT_DATA_BUFFER o{}; o.pSample = os.Get(); DWORD st = 0;
            HRESULT hr = t->ProcessOutput(0, 1, &o, &st);
            if (o.pEvents) o.pEvents->Release();
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE) { setOut(); continue; }
            if (FAILED(hr)) break;  // NEED_MORE_INPUT or error
            ComPtr<IMFMediaBuffer> cb2; os->ConvertToContiguousBuffer(&cb2);
            BYTE* p; DWORD len;
            if (SUCCEEDED(cb2->Lock(&p, nullptr, &len))) {
                if (len >= (DWORD)((size_t)stride * ch * 3 / 2)) { toCanvas(p); cb(canvas.data(), kFrameBytes); }
                cb2->Unlock();
            }
        }
    }
public:
    void setMirror(bool m) { mirror = m; buildMaps(); }
    void setFlipV(bool f) { flipv = f; buildMaps(); }
    bool init() {
        if (FAILED(CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&t)))) return false;
        ComPtr<IMFAttributes> a; if (SUCCEEDED(t->GetAttributes(&a))) a->SetUINT32(CODECAPI_AVLowLatencyMode, TRUE);
        // Pure CPU decode: no D3D manager is given to the MFT and DXVA is disabled (old GPUs, VMs, RDP).
        ComPtr<ICodecAPI> api;
        if (SUCCEEDED(t.As(&api))) {
            VARIANT v; VariantInit(&v); v.vt = VT_UI4;
            v.ulVal = 0; api->SetValue(&CODECAPI_AVDecVideoAcceleration_H264, &v);
            unsigned th = std::thread::hardware_concurrency(); v.ulVal = th < 1 ? 1 : (th > 4 ? 4 : th);
            api->SetValue(&CODECAPI_AVDecNumWorkerThreads, &v);
        }
        ComPtr<IMFMediaType> in; MFCreateMediaType(&in);
        in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        MFSetAttributeSize(in.Get(), MF_MT_FRAME_SIZE, kW, kH);   // only a hint; real size comes from the SPS
        in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        if (FAILED(t->SetInputType(0, in.Get(), 0)) || !setOut()) return false;
        t->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        t->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        return true;
    }
    void feed(const BYTE* d, DWORD n, const FrameCb& cb) {
        if (!t) return;
        ComPtr<IMFSample> s; ComPtr<IMFMediaBuffer> b; BYTE* p;
        MFCreateSample(&s); MFCreateMemoryBuffer(n, &b); b->Lock(&p, nullptr, nullptr); memcpy(p, d, n); b->Unlock();
        b->SetCurrentLength(n); s->AddBuffer(b.Get());
        if (t->ProcessInput(0, s.Get(), 0) == MF_E_NOTACCEPTING) { drain(cb); t->ProcessInput(0, s.Get(), 0); }
        drain(cb);
    }
};
