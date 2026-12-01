// Control device "\\.\PhoneBridgeAudio" added to the SysVAD driver. See INTEGRATION.md.
#include <ntddk.h>
#include <wdm.h>
#include "pb_ioctl.h"
#include "pb_ring.h"

PB_RING g_PbSpkRing;   // written by the render (speaker) stream hook, read by IOCTL_PB_READ_SPK
PB_RING g_PbMicRing;   // written by IOCTL_PB_WRITE_MIC, read by the capture (microphone) stream hook

static PDEVICE_OBJECT g_Ctl;
static PDRIVER_DISPATCH g_OrigCreate, g_OrigClose, g_OrigIoctl;

static NTSTATUS PbDone(PIRP irp, NTSTATUS st, ULONG_PTR info) {
    irp->IoStatus.Status = st; irp->IoStatus.Information = info;
    IoCompleteRequest(irp, IO_NO_INCREMENT); return st;
}

static NTSTATUS PbCreateClose(PDEVICE_OBJECT dev, PIRP irp) {
    if (dev == g_Ctl) return PbDone(irp, STATUS_SUCCESS, 0);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    PDRIVER_DISPATCH orig = sp->MajorFunction == IRP_MJ_CREATE ? g_OrigCreate : g_OrigClose;
    return orig ? orig(dev, irp) : PbDone(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

static NTSTATUS PbIoctl(PDEVICE_OBJECT dev, PIRP irp) {
    if (dev != g_Ctl) return g_OrigIoctl ? g_OrigIoctl(dev, irp) : PbDone(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    PUCHAR buf = (PUCHAR)irp->AssociatedIrp.SystemBuffer;  // METHOD_BUFFERED
    switch (sp->Parameters.DeviceIoControl.IoControlCode) {
    case IOCTL_PB_READ_SPK: {
        ULONG len = sp->Parameters.DeviceIoControl.OutputBufferLength & ~1u;
        ULONG n = len ? PbRingRead(&g_PbSpkRing, buf, len) : 0;
        return PbDone(irp, STATUS_SUCCESS, n);
    }
    case IOCTL_PB_WRITE_MIC: {
        ULONG len = sp->Parameters.DeviceIoControl.InputBufferLength & ~1u;
        if (len) PbRingWrite(&g_PbMicRing, buf, len);
        return PbDone(irp, STATUS_SUCCESS, 0);
    }
    }
    return PbDone(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

// Call at the END of DriverEntry, after PcInitializeAdapterDriver() succeeded (PortCls installs its own dispatch table first).
NTSTATUS PbControlInit(PDRIVER_OBJECT drv) {
    UNICODE_STRING nt, dos; NTSTATUS st;
    RtlInitUnicodeString(&nt, PB_DEVICE_NT); RtlInitUnicodeString(&dos, PB_DEVICE_DOS);
    st = PbRingInit(&g_PbSpkRing); if (!NT_SUCCESS(st)) return st;
    st = PbRingInit(&g_PbMicRing); if (!NT_SUCCESS(st)) return st;
    st = IoCreateDevice(drv, 0, &nt, FILE_DEVICE_PB, FILE_DEVICE_SECURE_OPEN, FALSE, &g_Ctl);  // default ACL: SYSTEM/Admins
    if (!NT_SUCCESS(st)) return st;
    st = IoCreateSymbolicLink(&dos, &nt);
    if (!NT_SUCCESS(st)) { IoDeleteDevice(g_Ctl); g_Ctl = NULL; return st; }
    g_Ctl->Flags |= DO_BUFFERED_IO; g_Ctl->Flags &= ~DO_DEVICE_INITIALIZING;
    g_OrigCreate = drv->MajorFunction[IRP_MJ_CREATE]; g_OrigClose = drv->MajorFunction[IRP_MJ_CLOSE];
    g_OrigIoctl = drv->MajorFunction[IRP_MJ_DEVICE_CONTROL];
    drv->MajorFunction[IRP_MJ_CREATE] = PbCreateClose; drv->MajorFunction[IRP_MJ_CLOSE] = PbCreateClose;
    drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = PbIoctl;
    return STATUS_SUCCESS;
}

// Call from the driver's unload routine.
void PbControlShutdown(void) {
    UNICODE_STRING dos; RtlInitUnicodeString(&dos, PB_DEVICE_DOS);
    if (g_Ctl) { IoDeleteSymbolicLink(&dos); IoDeleteDevice(g_Ctl); g_Ctl = NULL; }
    PbRingFree(&g_PbSpkRing); PbRingFree(&g_PbMicRing);
}
