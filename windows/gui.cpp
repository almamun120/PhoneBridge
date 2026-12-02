// PhoneBridge GUI: configures and launches phonebridge.exe, sends live commands, lives in the tray.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <string>
#include <thread>
#include <vector>

enum { ID_TOKEN = 100, ID_PROFILE, ID_FPS, ID_VCAM, ID_MIRROR, ID_FLIPV, ID_FLIP, ID_DRIVER, ID_START, ID_STOP,
       ID_TORCH_ON, ID_TORCH_OFF, ID_SWITCH, ID_RN_ON, ID_RN_OFF, ID_ZOOM, ID_EV, ID_SPKIN, ID_MICOUT, ID_LOG, ID_TRAY_SHOW, ID_TRAY_EXIT };
static const UINT WM_LOG = WM_APP + 1, WM_TRAY = WM_APP + 2;
static HWND g_wnd, g_log; static HANDLE g_proc, g_in; static NOTIFYICONDATAW g_nid;

static std::wstring appData() { wchar_t p[MAX_PATH] = {}; GetEnvironmentVariableW(L"APPDATA", p, MAX_PATH); std::wstring d = std::wstring(p) + L"\\PhoneBridge"; CreateDirectoryW(d.c_str(), nullptr); return d; }
static std::wstring exeDir() { wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH); std::wstring s = p; return s.substr(0, s.find_last_of(L'\\')); }
static std::wstring getText(int id) { wchar_t b[256] = {}; GetDlgItemTextW(g_wnd, id, b, 256); std::wstring s = b; while (!s.empty() && s.back() == L' ') s.pop_back(); return s; }
static bool checked(int id) { return IsDlgButtonChecked(g_wnd, id) == BST_CHECKED; }
static int sel(int id) { return (int)SendDlgItemMessageW(g_wnd, id, CB_GETCURSEL, 0, 0); }
static void logAppend(const std::wstring& s) { int n = GetWindowTextLengthW(g_log); SendMessageW(g_log, EM_SETSEL, n, n); SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)s.c_str()); }
static void sendCmd(const std::string& c) { if (!g_in) { logAppend(L"(not running)\r\n"); return; } std::string l = c + "\n"; DWORD w; WriteFile(g_in, l.data(), (DWORD)l.size(), &w, nullptr); }

static const wchar_t* kBools[] = {L"vcam", L"mirror", L"flipv", L"flip", L"driver"};
static const int kBoolIds[] = {ID_VCAM, ID_MIRROR, ID_FLIPV, ID_FLIP, ID_DRIVER};
static void saveIni() {
    std::wstring ini = appData() + L"\\gui.ini", tok = getText(ID_TOKEN);
    WritePrivateProfileStringW(L"gui", L"token", tok.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"gui", L"profile", std::to_wstring(sel(ID_PROFILE)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"gui", L"fps", std::to_wstring(sel(ID_FPS)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"gui", L"spkin", getText(ID_SPKIN).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"gui", L"micout", getText(ID_MICOUT).c_str(), ini.c_str());
    for (int i = 0; i < 5; i++) WritePrivateProfileStringW(L"gui", kBools[i], checked(kBoolIds[i]) ? L"1" : L"0", ini.c_str());
    FILE* f = _wfopen((appData() + L"\\token.txt").c_str(), L"w"); if (f) { fputws(tok.c_str(), f); fclose(f); }
}

static void startProc() {
    if (g_proc) return;
    saveIni();
    std::wstring tok = getText(ID_TOKEN);
    std::wstring cmd = L"\"" + exeDir() + L"\\phonebridge.exe\" --profile " + std::to_wstring(sel(ID_PROFILE)) + L" --fps " + (sel(ID_FPS) == 0 ? L"15" : L"30");
    if (checked(ID_VCAM)) cmd += L" --vcam";
    if (checked(ID_MIRROR)) cmd += L" --mirror";
    if (checked(ID_FLIPV)) cmd += L" --flipv";
    if (checked(ID_FLIP)) cmd += L" --flip";
    if (checked(ID_DRIVER)) cmd += L" --driver";
    if (!tok.empty()) cmd += L" --token " + tok;
    // audio devices: names contain spaces, so they MUST be quoted (the exe's argv parser takes one value per switch)
    std::wstring spkIn = getText(ID_SPKIN), micOut = getText(ID_MICOUT);
    if (!spkIn.empty()) cmd += L" --spk-in \"" + spkIn + L"\"";
    if (!micOut.empty()) cmd += L" --mic-out \"" + micOut + L"\"";
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE inR, inW, errR, errW;
    CreatePipe(&inR, &inW, &sa, 0); SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
    CreatePipe(&errR, &errW, &sa, 0); SetHandleInformation(errR, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{sizeof si}; si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = inR; si.hStdError = errW; si.hStdOutput = nul;
    PROCESS_INFORMATION pi{}; std::vector<wchar_t> buf(cmd.begin(), cmd.end()); buf.push_back(0);
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, exeDir().c_str(), &si, &pi)) {
        logAppend(L"Cannot start phonebridge.exe\r\n");
        CloseHandle(inR); CloseHandle(inW); CloseHandle(errR); CloseHandle(errW); CloseHandle(nul); return;
    }
    CloseHandle(pi.hThread); CloseHandle(inR); CloseHandle(errW); CloseHandle(nul);
    g_proc = pi.hProcess; g_in = inW;
    logAppend(L"Started.\r\n");
    std::thread([errR] {
        char b[512]; DWORD n;
        while (ReadFile(errR, b, sizeof b - 1, &n, nullptr) && n) {
            int w = MultiByteToWideChar(CP_ACP, 0, b, (int)n, nullptr, 0);
            auto* s = new std::wstring(w, L'\0'); MultiByteToWideChar(CP_ACP, 0, b, (int)n, s->data(), w);
            PostMessageW(g_wnd, WM_LOG, 0, (LPARAM)s);
        }
        CloseHandle(errR); PostMessageW(g_wnd, WM_LOG, 1, 0);
    }).detach();
}
static void stopProc() { if (g_proc) TerminateProcess(g_proc, 0); }

static void tray(bool on) {
    if (on) {
        g_nid = {sizeof g_nid}; g_nid.hWnd = g_wnd; g_nid.uID = 1; g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        g_nid.uCallbackMessage = WM_TRAY; g_nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION); wcscpy_s(g_nid.szTip, L"PhoneBridge");
        Shell_NotifyIconW(NIM_ADD, &g_nid); ShowWindow(g_wnd, SW_HIDE);
    } else { Shell_NotifyIconW(NIM_DELETE, &g_nid); ShowWindow(g_wnd, SW_SHOW); ShowWindow(g_wnd, SW_RESTORE); SetForegroundWindow(g_wnd); }
}

// Fill an (editable) combo box with the names of the active audio endpoints. Substring match is used by phonebridge.exe.
static void fillDevices(int id, EDataFlow flow) {
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en)) || !en) return;
    IMMDeviceCollection* col = nullptr; UINT n = 0;
    if (SUCCEEDED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col)) && col) {
        col->GetCount(&n);
        for (UINT i = 0; i < n; i++) {
            IMMDevice* d = nullptr; if (FAILED(col->Item(i, &d)) || !d) continue;
            IPropertyStore* ps = nullptr;
            if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps)) && ps) {
                PROPVARIANT v; PropVariantInit(&v);
                if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.pwszVal) SendDlgItemMessageW(g_wnd, id, CB_ADDSTRING, 0, (LPARAM)v.pwszVal);
                PropVariantClear(&v); ps->Release();
            }
            d->Release();
        }
        col->Release();
    }
    en->Release();
}

static void build(HWND h) {
    std::wstring ini = appData() + L"\\gui.ini";
    auto mk = [&](const wchar_t* cls, const wchar_t* txt, DWORD st, int x, int y, int w, int hh, int id) {
        return CreateWindowW(cls, txt, WS_CHILD | WS_VISIBLE | st, x, y, w, hh, h, (HMENU)(INT_PTR)id, nullptr, nullptr);
    };
    auto label = [&](const wchar_t* t, int x, int y) { mk(L"STATIC", t, 0, x, y + 3, 110, 20, 0); };
    wchar_t tok[64] = {}; GetPrivateProfileStringW(L"gui", L"token", L"", tok, 64, ini.c_str());
    label(L"Pairing code", 10, 10); mk(L"EDIT", tok, WS_BORDER | ES_UPPERCASE, 125, 10, 150, 22, ID_TOKEN);
    label(L"Resolution", 10, 40);
    HWND c = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 125, 40, 200, 150, ID_PROFILE);
    for (auto s : {L"360p (lightest)", L"540p", L"720p", L"1080p"}) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)s);
    SendMessageW(c, CB_SETCURSEL, GetPrivateProfileIntW(L"gui", L"profile", 2, ini.c_str()), 0);
    label(L"Frame rate", 10, 70);
    c = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 125, 70, 200, 100, ID_FPS);
    for (auto s : {L"15 fps", L"30 fps"}) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)s);
    SendMessageW(c, CB_SETCURSEL, GetPrivateProfileIntW(L"gui", L"fps", 1, ini.c_str()), 0);
    label(L"PC sound -> phone", 10, 100);   // phonebridge.exe --spk-in: capture device that carries the PC sound (e.g. "CABLE-A Output")
    c = mk(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL, 125, 100, 295, 200, ID_SPKIN);
    fillDevices(ID_SPKIN, eCapture);
    { wchar_t b[256] = {}; GetPrivateProfileStringW(L"gui", L"spkin", L"CABLE-A Output", b, 256, ini.c_str()); SetDlgItemTextW(h, ID_SPKIN, b); }
    label(L"Phone mic -> PC", 10, 130);     // phonebridge.exe --mic-out: playback device that feeds the virtual mic (e.g. "CABLE Input")
    c = mk(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL, 125, 130, 295, 200, ID_MICOUT);
    fillDevices(ID_MICOUT, eRender);
    { wchar_t b[256] = {}; GetPrivateProfileStringW(L"gui", L"micout", L"CABLE Input", b, 256, ini.c_str()); SetDlgItemTextW(h, ID_MICOUT, b); }
    const wchar_t* names[] = {L"Virtual camera", L"Mirror image", L"Flip vertical", L"Flip (Win10 upside-down fix)", L"Use kernel driver (else VB-Cable)"};
    for (int i = 0; i < 5; i++) {
        mk(L"BUTTON", names[i], BS_AUTOCHECKBOX, 10, 160 + i * 22, 320, 20, kBoolIds[i]);
        CheckDlgButton(h, kBoolIds[i], GetPrivateProfileIntW(L"gui", kBools[i], i == 0 ? 1 : 0, ini.c_str()) ? BST_CHECKED : BST_UNCHECKED);
    }
    mk(L"BUTTON", L"Start", BS_PUSHBUTTON, 10, 278, 100, 28, ID_START); mk(L"BUTTON", L"Stop", BS_PUSHBUTTON, 120, 278, 100, 28, ID_STOP);
    mk(L"BUTTON", L"Torch ON", BS_PUSHBUTTON, 10, 316, 100, 26, ID_TORCH_ON); mk(L"BUTTON", L"Torch OFF", BS_PUSHBUTTON, 120, 316, 100, 26, ID_TORCH_OFF);
    mk(L"BUTTON", L"Switch camera", BS_PUSHBUTTON, 230, 316, 110, 26, ID_SWITCH);
    mk(L"BUTTON", L"RNNoise ON", BS_PUSHBUTTON, 10, 348, 100, 26, ID_RN_ON); mk(L"BUTTON", L"RNNoise OFF", BS_PUSHBUTTON, 120, 348, 100, 26, ID_RN_OFF);
    label(L"Zoom", 10, 382);
    c = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 125, 382, 100, 150, ID_ZOOM);
    for (auto s : {L"1x", L"1.5x", L"2x", L"3x", L"4x"}) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)s);
    SendMessageW(c, CB_SETCURSEL, 0, 0);
    label(L"Brightness (EV)", 10, 410);
    c = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 125, 410, 100, 150, ID_EV);
    for (auto s : {L"-2", L"-1", L"0", L"+1", L"+2"}) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)s);
    SendMessageW(c, CB_SETCURSEL, 2, 0);
    g_log = mk(L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 10, 444, 410, 170, ID_LOG);
    EnumChildWindows(h, [](HWND ch, LPARAM) -> BOOL { SendMessageW(ch, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE); return TRUE; }, 0);
}

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: g_wnd = h; build(h); return 0;
    case WM_COMMAND: {
        int id = LOWORD(w);
        switch (id) {
        case ID_START: startProc(); break;
        case ID_STOP: stopProc(); break;
        case ID_TORCH_ON: sendCmd("TORCH:1"); break;
        case ID_TORCH_OFF: sendCmd("TORCH:0"); break;
        case ID_SWITCH: sendCmd("CAMERA:SWITCH"); break;
        case ID_RN_ON: sendCmd("FILTER:rnnoise:1"); break;
        case ID_RN_OFF: sendCmd("FILTER:rnnoise:0"); break;
        case ID_ZOOM: if (HIWORD(w) == CBN_SELCHANGE) { static const int z[] = {100, 150, 200, 300, 400}; sendCmd("ZOOM:" + std::to_string(z[sel(ID_ZOOM)])); } break;
        case ID_EV: if (HIWORD(w) == CBN_SELCHANGE) sendCmd("EV:" + std::to_string(sel(ID_EV) - 2)); break;
        case ID_TRAY_SHOW: tray(false); break;
        case ID_TRAY_EXIT: DestroyWindow(h); break;
        }
        return 0;
    }
    case WM_LOG:
        if (w == 1) { if (g_proc) CloseHandle(g_proc); if (g_in) CloseHandle(g_in); g_proc = g_in = nullptr; logAppend(L"Stopped.\r\n"); }
        else { auto* s = (std::wstring*)l; std::wstring o; for (wchar_t c : *s) { if (c == L'\n') o += L"\r\n"; else if (c != L'\r') o += c; } logAppend(o); delete s; }
        return 0;
    case WM_SIZE: if (w == SIZE_MINIMIZED) tray(true); return 0;
    case WM_TRAY:
        if (l == WM_LBUTTONDBLCLK) tray(false);
        else if (l == WM_RBUTTONUP) {
            HMENU mn = CreatePopupMenu(); AppendMenuW(mn, MF_STRING, ID_TRAY_SHOW, L"Open"); AppendMenuW(mn, MF_STRING, ID_TRAY_EXIT, L"Exit");
            POINT p; GetCursorPos(&p); SetForegroundWindow(h); TrackPopupMenu(mn, TPM_RIGHTBUTTON, p.x, p.y, 0, h, nullptr); DestroyMenu(mn);
        }
        return 0;
    case WM_DESTROY: stopProc(); saveIni(); Shell_NotifyIconW(NIM_DELETE, &g_nid); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    InitCommonControls();
    WNDCLASSW wc{}; wc.lpfnWndProc = Proc; wc.hInstance = inst; wc.lpszClassName = L"PhoneBridgeGui";
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    RegisterClassW(&wc);
    CreateWindowW(wc.lpszClassName, L"PhoneBridge", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE,
                  CW_USEDEFAULT, CW_USEDEFAULT, 450, 670, nullptr, nullptr, inst, nullptr);
    MSG msg; while (GetMessageW(&msg, nullptr, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}
