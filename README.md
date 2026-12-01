# PhoneBridge
Use an Android phone (cameras, mic, speaker, torch) from a Windows PC over USB.

**Android** (`android/`): Kotlin foreground service (camera|microphone), TCP server on 127.0.0.1:5000, Camera2 + MediaCodec H.264,
48 kHz mono PCM mic with filter chain (High-pass, RNNoise, Noise gate, AGC; each toggleable in the app or via `FILTER:name:1|0`).
**Windows** (`windows/`): `phonebridge.exe` runs `adb forward`, receives video/mic, sends PC audio, forwards stdin lines as commands.

## Protocol
`[type:1][len:4 LE][ts:8 LE][payload]` — 1 video(H.264), 2 mic PCM16, 3 speaker PCM16, 4 control (text).
Commands: `PROFILE:0|1|2` (360p/540p/720p), `FPS:15|30`, `TORCH:1|0`, `CAMERA:SWITCH`, `VIDEO:1|0`, `MIC:1|0`, `SPK:1|0`, `FILTER:rnnoise|hpf|gate|agc:1|0`.

## Auto-connect
`phonebridge.exe` waits for a phone, connects, and reconnects automatically after unplug/replug or an app restart (Ctrl+C to quit).
On the phone, tap **Start service** once (it keeps running in the background).

## What's new
* Pairing code (8 chars, shown in the phone app): `phonebridge.exe --token CODE` (the GUI saves it).
* `phonebridge_gui.exe`: Win32 GUI with tray icon, start/stop, torch, camera switch, RNNoise, zoom, EV.
* Phone: connection status, Stop button in the notification, echo cancellation, 1080p profile, zoom/EV/continuous autofocus.
* PC: `--mirror`, `--flipv`; optional 1920x1080 virtual-camera canvas via `cmake -DPB_CANVAS_1080=ON`.
* CI: Android unit tests, Windows installer (Inno Setup), bundled adb, portable zip, optional code signing
  (secrets `WIN_CERT_BASE64`, `WIN_CERT_PASSWORD` — a PFX code-signing certificate).
* Commands added: `ZOOM:100..400`, `EV:-4..4`, `FILTER:aec:1|0`. See `docs/USER_GUIDE.md`.

## Quick test
`phonebridge.exe --video-out - | ffplay -f h264 -fflags nobuffer -i -`
Mic: install VB-Cable, choose "CABLE Output" as mic in your app. Speaker: use a 2nd cable and `--spk-in "<name>"`.

## Signed release via GitHub Actions
```
keytool -genkey -v -keystore release.jks -alias phonebridge -keyalg RSA -keysize 2048 -validity 10000
base64 -w0 release.jks   # paste into secret KEYSTORE_BASE64
```
Repo secrets: `KEYSTORE_BASE64`, `KEYSTORE_PASSWORD`, `KEY_ALIAS`, `KEY_PASSWORD`.
Every push builds both; `git tag v1.0.0 && git push --tags` publishes a GitHub Release with the signed APK + exe.

## Virtual camera (Windows 11 22000+)
1. Once, as Administrator: `regsvr32 phonebridge_vcam.dll` (keep the DLL where it is; it is registered by path).
2. Run `phonebridge.exe --vcam`. "PhoneBridge Camera" appears in Zoom/Teams/OBS while the exe runs. Hold the phone landscape (1280x720).
Flow: H.264 -> Media Foundation decoder -> NV12 in C:\ProgramData\PhoneBridge\frame.bin -> vcam DLL inside Frame Server.

### Windows 10 (DirectShow, via Softcam)
`phonebridge.exe --vcam` picks the backend automatically (Win11 -> Media Foundation, Win10 -> Softcam).
1. Once, as Administrator: `softcam_installer.exe register softcam.dll` (same folder as the exe).
2. Run `phonebridge.exe --vcam` (add `--flip` if the image is upside down).
Works in DirectShow apps (Zoom, OBS, Discord, Chrome, Skype). The Windows Camera app / UWP apps do not list DirectShow cameras.
Softcam is MIT-licensed (github.com/tshino/softcam) and fetched/built in CI.

## Old / weak GPUs & software rendering (e.g. Intel HD 2000)
Nothing in the PC side uses the GPU: H.264 is decoded by the Media Foundation software decoder (DXVA explicitly disabled,
multi-threaded), colour conversion is multi-threaded plain C++ (no AVX/AVX2 requirement), and the cameras are CPU-fed
(Softcam / frame.bin). It therefore also works in VMs, RDP sessions and with basic display drivers.
HD 2000 PCs can't run Windows 11 -> they use the Windows 10 (Softcam) path. If the CPU is a bottleneck, lower the phone's
stream load (fewer filters, e.g. turn RNNoise off) — pick a lighter stream with `--profile 0 --fps 15` (640x360@15) or in the phone app. The virtual camera output stays 1280x720; smaller streams are scaled up on the PC.

## Virtual mic/speaker driver
`driver/` holds the SysVAD extension skeleton (control device + ring buffers); `phonebridge.exe --driver` uses it and falls back to
VB-Cable if the driver is absent. Run `python driver/locate_hooks.py <sysvad dir>` to find the hook points. See `driver/INTEGRATION.md` — the SysVAD hooks are not wired/built/tested yet.
