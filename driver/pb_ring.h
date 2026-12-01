#pragma once
// Non-paged byte ring buffers shared between the audio streams (DISPATCH_LEVEL) and the control device (PASSIVE_LEVEL).
#include <wdm.h>
#define PB_RING_SIZE (1u << 16)   // 64 KiB ~ 0.68 s @ 96000 B/s
#define PB_TAG 'rBhP'

typedef struct _PB_RING { KSPIN_LOCK Lock; PUCHAR Buf; ULONG Rd, Wr, Count; } PB_RING;

static __inline NTSTATUS PbRingInit(PB_RING* r) {
    KeInitializeSpinLock(&r->Lock); r->Rd = r->Wr = r->Count = 0;
    r->Buf = (PUCHAR)ExAllocatePool2(POOL_FLAG_NON_PAGED, PB_RING_SIZE, PB_TAG);
    return r->Buf ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}
static __inline void PbRingFree(PB_RING* r) { if (r->Buf) { ExFreePoolWithTag(r->Buf, PB_TAG); r->Buf = NULL; } }

// Writes len bytes; on overflow the oldest data is dropped (keeps latency bounded).
static __inline void PbRingWrite(PB_RING* r, const UCHAR* src, ULONG len) {
    KIRQL irql; if (!r->Buf) return;
    if (len > PB_RING_SIZE) { src += len - PB_RING_SIZE; len = PB_RING_SIZE; }
    KeAcquireSpinLock(&r->Lock, &irql);
    for (ULONG i = 0; i < len; i++) { r->Buf[r->Wr] = src[i]; r->Wr = (r->Wr + 1) & (PB_RING_SIZE - 1); }
    r->Count += len;
    if (r->Count > PB_RING_SIZE) { r->Rd = r->Wr; r->Count = PB_RING_SIZE; }
    KeReleaseSpinLock(&r->Lock, irql);
}
// Reads up to len bytes, returns number read.
static __inline ULONG PbRingRead(PB_RING* r, UCHAR* dst, ULONG len) {
    KIRQL irql; ULONG n; if (!r->Buf) return 0;
    KeAcquireSpinLock(&r->Lock, &irql);
    n = r->Count < len ? r->Count : len;
    for (ULONG i = 0; i < n; i++) { dst[i] = r->Buf[r->Rd]; r->Rd = (r->Rd + 1) & (PB_RING_SIZE - 1); }
    r->Count -= n;
    KeReleaseSpinLock(&r->Lock, irql);
    return n;
}
// Fills dst fully: ring data first, silence for the remainder (virtual microphone side).
static __inline void PbRingReadOrSilence(PB_RING* r, UCHAR* dst, ULONG len) {
    ULONG n = PbRingRead(r, dst, len);
    if (n < len) RtlZeroMemory(dst + n, len - n);
}
