#pragma once
// Contract between the kernel driver and phonebridge.exe. Include <winioctl.h> (user mode) or <wdm.h> (kernel) first.
// Audio format on both rings: 48 kHz, 16-bit, mono, little-endian PCM.
#define PB_DEVICE_NT   L"\\Device\\PhoneBridgeAudio"
#define PB_DEVICE_DOS  L"\\DosDevices\\PhoneBridgeAudio"
#define PB_DEVICE_USER L"\\\\.\\PhoneBridgeAudio"
#define FILE_DEVICE_PB 0x8000
// Read PC speaker audio (what Windows played to the virtual speaker). Non-blocking; returns 0 bytes if empty.
#define IOCTL_PB_READ_SPK  CTL_CODE(FILE_DEVICE_PB, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)
// Push phone-microphone audio; the virtual microphone returns it to apps (silence when empty).
#define IOCTL_PB_WRITE_MIC CTL_CODE(FILE_DEVICE_PB, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS)
