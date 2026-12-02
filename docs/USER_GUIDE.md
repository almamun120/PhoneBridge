# PhoneBridge — User guide / ব্যবহার নির্দেশিকা

## 1. Install / ইনস্টল
**PC:** run `PhoneBridge-Setup.exe` (or unzip `PhoneBridge-portable.zip`). The installer registers the virtual camera
(Windows 11: Media Foundation, Windows 10: DirectShow/Softcam) and includes `adb`.
**Phone:** install the signed `.apk` from the same GitHub Release.

## 2. First start / প্রথমবার
1. Phone: Settings → About → tap *Build number* 7 times → Developer options → enable **USB debugging**.
2. Connect USB. Accept the "Allow USB debugging" prompt (tick "Always allow").
3. Open **PhoneBridge** on the phone → allow Camera / Microphone / Notifications → tap **Start service**.
   Also tap **Allow unrestricted battery** so Android does not kill it in the background.
4. The phone shows a **pairing code**. Open **PhoneBridge** on the PC, type the code in *Pairing code*, tick *Virtual camera*, press **Start**.
5. In Zoom/Teams/OBS choose camera **PhoneBridge Camera** (Windows 10: the Softcam camera).
   Microphone/speaker: install VB-Cable. In the GUI, *PC sound -> phone* = capture device (e.g. `CABLE-A Output`; set Windows playback to `CABLE-A Input`), *Phone mic -> PC* = `CABLE Input` (apps record from `CABLE Output`).

## 3. Everyday use / প্রতিদিনের ব্যবহার
* The PC app waits for the phone and reconnects automatically after unplug/replug.
* Use the buttons for torch, camera switch, RNNoise, zoom and brightness. Minimise → tray icon (double-click to restore).
* Weak PC (e.g. Intel HD 2000): Resolution **360p**, **15 fps**. Image looks mirrored/upside-down? Use *Mirror* / *Flip*.
* Hold the phone **landscape**.

## 4. Troubleshooting / সমস্যা সমাধান
| Problem | Fix |
|---|---|
| "waiting for phone" | Replug cable, accept USB-debugging prompt, try another cable/port |
| "waiting for the PhoneBridge service" | Tap **Start service** on the phone |
| `AUTH_FAIL` | Pairing code wrong — copy the one shown on the phone |
| No camera in app | Windows 11: run installer as admin again. Windows 10: Windows Camera/UWP apps can't see DirectShow cameras; use Zoom/OBS/Chrome |
| Service dies after hours | Allow unrestricted battery; lock the app in recents; on Xiaomi/Huawei/Oppo enable "autostart" |
| Android 14+ | Camera/mic foreground service must be started while the app is on screen; it cannot auto-start at boot. After a reboot open the app once and tap **Start service** |
| SmartScreen warning | Binaries are unsigned unless the release was built with a code-signing certificate |
