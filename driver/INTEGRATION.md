# Virtual microphone + speaker driver (SysVAD based)  —  STATUS: skeleton, not built/tested

Kernel code can blue-screen the PC. Develop in a VM with test-signing on (`bcdedit /set testsigning on`).

Provided here: the user<->kernel contract (`pb_ioctl.h`), thread-safe ring buffers (`pb_ring.h`) and the control device
(`pb_control.c`). The client side is already in `phonebridge.exe --driver`.

## Wire it into SysVAD
1. `git clone` microsoft/Windows-driver-samples, open `audio/sysvad/sysvad.sln` (VS + matching WDK). Build the `TabletAudioSample` driver.
2. Add `pb_control.c`, `pb_ring.h`, `pb_ioctl.h` to that project (include dir = this folder).
3. `adapter.cpp`: at the end of `DriverEntry`, after `PcInitializeAdapterDriver` succeeds: `extern "C" NTSTATUS PbControlInit(PDRIVER_OBJECT);`
   `if (NT_SUCCESS(ntStatus)) ntStatus = PbControlInit(DriverObject);` and call `PbControlShutdown()` in its unload routine.
4. `minwavertstream.cpp` (class `CMiniportWaveRTStream`), two hooks:
   * render/speaker stream (`WriteBytes`): after the engine's data for this period is located in the DMA buffer,
     `PbRingWrite(&g_PbSpkRing, <ptr to those bytes>, <byte count>);`
   * capture/microphone stream (`ReadBytes`): replace the tone-generator fill with
     `PbRingReadOrSilence(&g_PbMicRing, <dst ptr>, <byte count>);`
5. Restrict the supported stream format to **48 kHz / 16-bit / mono** (the `KSDATARANGE_AUDIO` tables in the miniport headers),
   so the rings carry exactly what the phone expects (Windows' audio engine converts for apps).
6. Remove unneeded endpoints (HDMI/Bluetooth/offload) from the INF/topology; give the INF your own hardware ID.
7. Install: `devcon install PhoneBridge.inf ROOT\PhoneBridgeAudio` (Admin). Run `phonebridge.exe --driver` as Administrator.

## Release signing
Production installs need an EV code-signing certificate + Microsoft Partner Center attestation signing.
