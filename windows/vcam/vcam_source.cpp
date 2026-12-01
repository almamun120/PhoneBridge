// Virtual camera media source (loaded by Windows Frame Server via MFCreateVirtualCamera). Windows 11 only.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <wrl/client.h>
#include <atomic>
#include <thread>
#include <string>
#include "shared.h"
using Microsoft::WRL::ComPtr;

// {7E1C3A52-5B0D-4F6A-9C3E-2A4D8B1F0E77}
static const GUID CLSID_PBSource = {0x7e1c3a52, 0x5b0d, 0x4f6a, {0x9c, 0x3e, 0x2a, 0x4d, 0x8b, 0x1f, 0x0e, 0x77}};
static const GUID kPinVideoCapture = {0xFB6C4281, 0x0353, 0x11D1, {0x90, 0x5F, 0x00, 0x00, 0xC0, 0xCC, 0x16, 0xBA}};
static HMODULE g_mod;

#define IUNK_BASE(Self) \
public: \
    LONG ref_ = 1; \
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&ref_); } \
    ULONG STDMETHODCALLTYPE Release() override { LONG r = InterlockedDecrement(&ref_); if (!r) delete this; return r; }

class Stream : public IMFMediaStream2 {
    IUNK_BASE(Stream)
    IMFMediaSource* src; ComPtr<IMFMediaEventQueue> q; ComPtr<IMFStreamDescriptor> sd;
    std::atomic<int> pending{0}; std::atomic<bool> run{false}; std::thread th; FrameReader rd;
    MF_STREAM_STATE state = MF_STREAM_STATE_STOPPED;
public:
    Stream(IMFMediaSource* s, IMFStreamDescriptor* d) : src(s), sd(d) { MFCreateEventQueue(&q); }
    ~Stream() { Stop(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, void** o) override {
        if (r == IID_IUnknown || r == IID_IMFMediaEventGenerator || r == IID_IMFMediaStream || r == IID_IMFMediaStream2) { *o = static_cast<IMFMediaStream2*>(this); AddRef(); return S_OK; }
        *o = nullptr; return E_NOINTERFACE;
    }
    // events
    HRESULT STDMETHODCALLTYPE GetEvent(DWORD f, IMFMediaEvent** e) override { return q->GetEvent(f, e); }
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* c, IUnknown* s) override { return q->BeginGetEvent(c, s); }
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* r, IMFMediaEvent** e) override { return q->EndGetEvent(r, e); }
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType t, REFGUID g, HRESULT hr, const PROPVARIANT* v) override { return q->QueueEventParamVar(t, g, hr, v); }
    // stream
    HRESULT STDMETHODCALLTYPE GetMediaSource(IMFMediaSource** o) override { *o = src; src->AddRef(); return S_OK; }
    HRESULT STDMETHODCALLTYPE GetStreamDescriptor(IMFStreamDescriptor** o) override { return sd.CopyTo(o); }
    HRESULT STDMETHODCALLTYPE RequestSample(IUnknown*) override { if (pending < 4) pending++; return S_OK; }
    HRESULT STDMETHODCALLTYPE SetStreamState(MF_STREAM_STATE s) override { state = s; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetStreamState(MF_STREAM_STATE* s) override { *s = state; return S_OK; }

    void Start() {
        if (run.exchange(true)) return;
        state = MF_STREAM_STATE_RUNNING;
        q->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, nullptr);
        th = std::thread([this] {
            while (run) {
                Sleep(33);
                if (pending > 0) { pending--; Deliver(); }
            }
        });
    }
    void Stop() {
        if (!run.exchange(false)) return;
        if (th.joinable()) th.join();
        state = MF_STREAM_STATE_STOPPED;
        q->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr);
    }
    void Shutdown() { Stop(); q->Shutdown(); }
    void Deliver() {
        ComPtr<IMFSample> s; ComPtr<IMFMediaBuffer> b; BYTE* p = nullptr;
        MFCreateSample(&s); MFCreateMemoryBuffer(kFrameBytes, &b);
        b->Lock(&p, nullptr, nullptr); rd.read(p); b->Unlock(); b->SetCurrentLength(kFrameBytes);
        s->AddBuffer(b.Get()); s->SetSampleTime(MFGetSystemTime()); s->SetSampleDuration(333333);
        q->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, s.Get());
    }
};

class Source : public IMFMediaSourceEx, public IMFGetService, public IKsControl {
    IUNK_BASE(Source)
    ComPtr<IMFMediaEventQueue> q; ComPtr<IMFPresentationDescriptor> pd; ComPtr<IMFStreamDescriptor> sd;
    ComPtr<IMFAttributes> attrs; Stream* st = nullptr;
public:
    Source() {
        MFCreateEventQueue(&q); MFCreateAttributes(&attrs, 1);
        ComPtr<IMFMediaType> mt; MFCreateMediaType(&mt);
        mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        MFSetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, kW, kH); MFSetAttributeRatio(mt.Get(), MF_MT_FRAME_RATE, 30, 1);
        MFSetAttributeRatio(mt.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        mt->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive); mt->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        mt->SetUINT32(MF_MT_DEFAULT_STRIDE, kW); mt->SetUINT32(MF_MT_SAMPLE_SIZE, kFrameBytes);
        IMFMediaType* arr[1] = {mt.Get()};
        MFCreateStreamDescriptor(0, 1, arr, &sd);
        ComPtr<IMFMediaTypeHandler> h; sd->GetMediaTypeHandler(&h); h->SetCurrentMediaType(mt.Get());
        sd->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, kPinVideoCapture);
        sd->SetUINT32(MF_DEVICESTREAM_STREAM_ID, 0);
        sd->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, 1);
        sd->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color);
        IMFStreamDescriptor* sds[1] = {sd.Get()};
        MFCreatePresentationDescriptor(1, sds, &pd); pd->SelectStream(0);
        st = new Stream(this, sd.Get());
    }
    ~Source() { if (st) st->Release(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, void** o) override {
        *o = nullptr;
        if (r == IID_IUnknown || r == IID_IMFMediaEventGenerator || r == IID_IMFMediaSource || r == IID_IMFMediaSourceEx) *o = static_cast<IMFMediaSourceEx*>(this);
        else if (r == IID_IMFGetService) *o = static_cast<IMFGetService*>(this);
        else if (r == __uuidof(IKsControl)) *o = static_cast<IKsControl*>(this);
        else return E_NOINTERFACE;
        AddRef(); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEvent(DWORD f, IMFMediaEvent** e) override { return q->GetEvent(f, e); }
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* c, IUnknown* s) override { return q->BeginGetEvent(c, s); }
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* r, IMFMediaEvent** e) override { return q->EndGetEvent(r, e); }
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType t, REFGUID g, HRESULT hr, const PROPVARIANT* v) override { return q->QueueEventParamVar(t, g, hr, v); }
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD* c) override { *c = MFMEDIASOURCE_IS_LIVE; return S_OK; }
    HRESULT STDMETHODCALLTYPE CreatePresentationDescriptor(IMFPresentationDescriptor** o) override { return pd->Clone(o); }
    HRESULT STDMETHODCALLTYPE Start(IMFPresentationDescriptor*, const GUID*, const PROPVARIANT* pos) override {
        q->QueueEventParamUnk(MENewStream, GUID_NULL, S_OK, static_cast<IMFMediaStream2*>(st));
        st->Start();
        q->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, pos);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stop() override { st->Stop(); q->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, nullptr); return S_OK; }
    HRESULT STDMETHODCALLTYPE Pause() override { return MF_E_INVALID_STATE_TRANSITION; }
    HRESULT STDMETHODCALLTYPE Shutdown() override { st->Shutdown(); q->Shutdown(); return S_OK; }
    HRESULT STDMETHODCALLTYPE GetSourceAttributes(IMFAttributes** o) override { return attrs.CopyTo(o); }
    HRESULT STDMETHODCALLTYPE GetStreamAttributes(DWORD, IMFAttributes** o) override { return sd.CopyTo(o); }
    HRESULT STDMETHODCALLTYPE SetD3DManager(IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetService(REFGUID, REFIID, LPVOID*) override { return MF_E_UNSUPPORTED_SERVICE; }
    HRESULT STDMETHODCALLTYPE KsProperty(PKSPROPERTY, ULONG, LPVOID, ULONG, ULONG*) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    HRESULT STDMETHODCALLTYPE KsMethod(PKSMETHOD, ULONG, LPVOID, ULONG, ULONG*) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
    HRESULT STDMETHODCALLTYPE KsEvent(PKSEVENT, ULONG, LPVOID, ULONG, ULONG*) override { return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND); }
};

class Factory : public IClassFactory {
    IUNK_BASE(Factory)
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, void** o) override {
        if (r == IID_IUnknown || r == IID_IClassFactory) { *o = this; AddRef(); return S_OK; }
        *o = nullptr; return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID r, void** o) override {
        if (outer) return CLASS_E_NOAGGREGATION;
        Source* s = new Source(); HRESULT hr = s->QueryInterface(r, o); s->Release(); return hr;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL) override { return S_OK; }
};

#pragma comment(linker, "/EXPORT:DllGetClassObject,PRIVATE")
#pragma comment(linker, "/EXPORT:DllCanUnloadNow,PRIVATE")
#pragma comment(linker, "/EXPORT:DllRegisterServer,PRIVATE")
#pragma comment(linker, "/EXPORT:DllUnregisterServer,PRIVATE")
BOOL WINAPI DllMain(HMODULE h, DWORD, LPVOID) { g_mod = h; return TRUE; }
STDAPI DllGetClassObject(REFCLSID c, REFIID r, LPVOID* o) {
    if (c != CLSID_PBSource) return CLASS_E_CLASSNOTAVAILABLE;
    Factory* f = new Factory(); HRESULT hr = f->QueryInterface(r, o); f->Release(); return hr;
}
STDAPI DllCanUnloadNow() { return S_FALSE; }
static const wchar_t* kKey = L"Software\\Classes\\CLSID\\{7E1C3A52-5B0D-4F6A-9C3E-2A4D8B1F0E77}";
extern "C" HRESULT STDAPICALLTYPE DllRegisterServer() {  // run `regsvr32` as Administrator
    wchar_t path[MAX_PATH]; GetModuleFileNameW(g_mod, path, MAX_PATH);
    std::wstring k = std::wstring(kKey) + L"\\InprocServer32";
    if (RegSetKeyValueW(HKEY_LOCAL_MACHINE, k.c_str(), nullptr, REG_SZ, path, (DWORD)((wcslen(path) + 1) * 2))) return E_ACCESSDENIED;
    RegSetKeyValueW(HKEY_LOCAL_MACHINE, k.c_str(), L"ThreadingModel", REG_SZ, L"Both", 10);
    return S_OK;
}
extern "C" HRESULT STDAPICALLTYPE DllUnregisterServer() {
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kKey); return S_OK;
}
