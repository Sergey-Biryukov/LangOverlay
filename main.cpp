// LangOverlay — shows a large keyboard-language indicator when the layout changes.
#ifndef UNICODE
#define UNICODE
#endif
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <wchar.h>
#include <objidl.h>
#include <gdiplus.h>
using namespace Gdiplus;

#define APP_NAME       L"LangOverlay"
#define WM_TRAY        (WM_APP + 1)
#define TIMER_POLL     1
#define TIMER_HOLD     2
#define TIMER_FADE     3
#define TIMER_FADEIN   4
#define ID_AUTOSTART   100
#define ID_EXIT        101
#define ID_UILANG_BASE 110   // 110 = English, 111 = Ukrainian, 112 = Russian

#define HOLD_MS        1300   // how long the indicator stays fully visible
#define FADE_STEP_MS   20
#define MAX_ALPHA      255   // window opacity; background itself is 72% opaque

static HINSTANCE g_inst;
static HWND g_main, g_popup;
static NOTIFYICONDATAW g_nid;
static UINT g_msgTaskbarCreated;
static LANGID g_lastLang = 0;
static int g_alpha = 0;
static double g_scale = 1.0;
static wchar_t g_code[16] = L"";
static HDC g_memDC; static HBITMAP g_dib; static int g_w, g_h; static ULONG_PTR g_gdipToken;
static const wchar_t *CFG_KEY = L"Software\\LangOverlay";
static const wchar_t *RUN_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

/* ---------- autostart ---------- */
// The app copies itself to %LOCALAPPDATA%\LangOverlay and registers that copy,
// so autostart keeps working even if the original file is moved or deleted.
static const wchar_t *APPROVED_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

static void InstallPath(wchar_t *out, DWORD cch) {
    wchar_t base[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    swprintf(out, cch, L"%ls\\LangOverlay\\LangOverlay.exe", base);
}
static BOOL ReadRunValue(wchar_t *out, DWORD cb) {
    return RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, APP_NAME, RRF_RT_REG_SZ, NULL, out, &cb) == ERROR_SUCCESS;
}
static BOOL DisabledInTaskManager(void) {
    BYTE v[12]; DWORD cb = sizeof v;
    if (RegGetValueW(HKEY_CURRENT_USER, APPROVED_KEY, APP_NAME, RRF_RT_REG_BINARY, NULL, v, &cb) != ERROR_SUCCESS) return FALSE;
    return (v[0] & 1) != 0;   // 03/07 = disabled, 02/06 = enabled
}
static BOOL AutostartEnabled(void) {
    wchar_t val[MAX_PATH + 4];
    return ReadRunValue(val, sizeof val) && !DisabledInTaskManager();
}
static void SetAutostart(BOOL on) {
    HKEY k;
    if (on) {
        wchar_t self[MAX_PATH], inst[MAX_PATH], dir[MAX_PATH], val[MAX_PATH + 4];
        GetModuleFileNameW(NULL, self, MAX_PATH);
        InstallPath(inst, MAX_PATH);
        wcscpy(dir, inst);
        *wcsrchr(dir, L'\\') = 0;
        CreateDirectoryW(dir, NULL);
        const wchar_t *target = self;
        if (!lstrcmpiW(self, inst) || CopyFileW(self, inst, FALSE)) {
            target = inst;
            wchar_t ads[MAX_PATH + 32];
            swprintf(ads, MAX_PATH + 32, L"%ls:Zone.Identifier", inst);
            DeleteFileW(ads);   // remove "downloaded from the internet" mark so Windows doesn't block it at logon
        }
        swprintf(val, MAX_PATH + 4, L"\"%ls\"", target);
        if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
            RegSetValueExW(k, APP_NAME, 0, REG_SZ, (BYTE *)val, (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
            RegCloseKey(k);
        }
        if (RegCreateKeyExW(HKEY_CURRENT_USER, APPROVED_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
            BYTE en[12] = { 2 };   // mark as enabled in Task Manager > Startup apps
            RegSetValueExW(k, APP_NAME, 0, REG_BINARY, en, sizeof en);
            RegCloseKey(k);
        }
    } else {
        if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
            RegDeleteValueW(k, APP_NAME);
            RegCloseKey(k);
        }
        if (RegOpenKeyExW(HKEY_CURRENT_USER, APPROVED_KEY, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
            RegDeleteValueW(k, APP_NAME);
            RegCloseKey(k);
        }
    }
}
// On launch: if autostart is on but points somewhere else (older version, Downloads, temp folder),
// refresh the installed copy and the registry entry.
static void RepairAutostart(void) {
    wchar_t val[MAX_PATH + 4], self[MAX_PATH], inst[MAX_PATH], q[MAX_PATH + 4];
    if (!ReadRunValue(val, sizeof val) || DisabledInTaskManager()) return;
    GetModuleFileNameW(NULL, self, MAX_PATH);
    InstallPath(inst, MAX_PATH);
    swprintf(q, MAX_PATH + 4, L"\"%ls\"", inst);
    if (lstrcmpiW(val, q) || lstrcmpiW(self, inst)) SetAutostart(TRUE);
}

/* ---------- interface language ---------- */
enum { S_TIP, S_AUTOSTART, S_UILANG, S_EXIT, S_COUNT };
static const wchar_t *STR[3][S_COUNT] = {
    { L"Keyboard language indicator", L"Start with Windows", L"Interface language", L"Exit" },
    { L"Індикатор мови", L"Запускати разом з Windows", L"Мова інтерфейсу", L"Вихід" },
    { L"Индикатор языка", L"Запускать вместе с Windows", L"Язык интерфейса", L"Выход" },
};
static const wchar_t *UILANG_NAMES[3] = { L"English", L"Українська", L"Русский" };
static int g_uiLang = -1;
#define T(id) STR[g_uiLang][id]

static int DefaultUiLang(void) {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
    case LANG_UKRAINIAN: return 1;
    case LANG_RUSSIAN:   return 2;
    default:             return 0;
    }
}

/* ---------- settings ---------- */
static void LoadSettings(void) {
    DWORD u = 0, sz = sizeof u;
    if (RegGetValueW(HKEY_CURRENT_USER, CFG_KEY, L"UiLang", RRF_RT_REG_DWORD, NULL, &u, &sz) == ERROR_SUCCESS && u < 3)
        g_uiLang = (int)u;
    else
        g_uiLang = DefaultUiLang();
#ifdef UA_ONLY
    g_uiLang = 1;   // Ukrainian-only build
#endif
}
static void SaveSettings(void) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, CFG_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        DWORD u = (DWORD)g_uiLang;
        RegSetValueExW(k, L"UiLang", 0, REG_DWORD, (BYTE *)&u, sizeof u);
        RegCloseKey(k);
    }
}

/* ---------- input thread ---------- */
// Modern (UWP) apps such as Windows Settings live inside ApplicationFrameWindow;
// the real input thread belongs to the inner CoreWindow.
static HWND InputWindow(HWND fg) {
    wchar_t cls[64] = L"";
    GetClassNameW(fg, cls, 64);
    if (!wcscmp(cls, L"ApplicationFrameWindow")) {
        HWND core = FindWindowExW(fg, NULL, L"Windows.UI.Core.CoreWindow", NULL);
        if (core) return core;
    }
    return fg;
}
static DWORD InputThread(HWND fg) {
    DWORD tid = GetWindowThreadProcessId(InputWindow(fg), NULL);
    GUITHREADINFO gi; gi.cbSize = sizeof gi;
    if (GetGUIThreadInfo(tid, &gi) && gi.hwndFocus)
        tid = GetWindowThreadProcessId(gi.hwndFocus, NULL);
    return tid;
}

/* ---------- tray ---------- */
static void AddTrayIcon(void) {
    ZeroMemory(&g_nid, sizeof g_nid);
    g_nid.cbSize = sizeof g_nid;
    g_nid.hWnd = g_main;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = LoadIconW(g_inst, MAKEINTRESOURCEW(1));
    if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    wcscpy(g_nid.szTip, T(S_TIP));
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}
static void ShowTrayMenu(void) {
    POINT pt; GetCursorPos(&pt);
    HMENU m = CreatePopupMenu();
#ifndef UA_ONLY
    HMENU langs = CreatePopupMenu();
    for (int i = 0; i < 3; i++)
        AppendMenuW(langs, MF_STRING | (i == g_uiLang ? MF_CHECKED : 0), ID_UILANG_BASE + i, UILANG_NAMES[i]);
#endif
    AppendMenuW(m, MF_STRING | (AutostartEnabled() ? MF_CHECKED : 0), ID_AUTOSTART, T(S_AUTOSTART));
#ifndef UA_ONLY
    AppendMenuW(m, MF_POPUP, (UINT_PTR)langs, T(S_UILANG));
#endif
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, ID_EXIT, T(S_EXIT));
    SetForegroundWindow(g_main);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_main, NULL);
    DestroyMenu(m);
}

/* ---------- language info ---------- */
static void DescribeLang(LANGID lid) {
    LCID lcid = MAKELCID(lid, SORT_DEFAULT);
    wchar_t iso[16] = L"";
    GetLocaleInfoW(lcid, LOCALE_SISO639LANGNAME, iso, 16);
    if (!wcscmp(iso, L"uk")) wcscpy(g_code, L"UA");
    else { wcscpy(g_code, iso[0] ? iso : L"??"); CharUpperW(g_code); }

}

/* ---------- popup ---------- */
static void RenderPopup(void) {
    int w = (int)(112 * g_scale + 0.5), h = w;
    if (g_dib) { DeleteObject(g_dib); g_dib = NULL; }
    if (!g_memDC) g_memDC = CreateCompatibleDC(NULL);
    BITMAPINFO bi; ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    g_dib = CreateDIBSection(g_memDC, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    SelectObject(g_memDC, g_dib);
    ZeroMemory(bits, (size_t)w * h * 4);
    g_w = w; g_h = h;
    {
        Bitmap bmp(w, h, w * 4, PixelFormat32bppPARGB, (BYTE *)bits);
        Graphics g(&bmp);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);

        REAL r = (REAL)(24 * g_scale), d = r * 2, W = (REAL)w, H = (REAL)h;
        GraphicsPath path;
        path.AddArc(0.0f, 0.0f, d, d, 180, 90);
        path.AddArc(W - d, 0.0f, d, d, 270, 90);
        path.AddArc(W - d, H - d, d, d, 0, 90);
        path.AddArc(0.0f, H - d, d, d, 90, 90);
        path.CloseFigure();
        SolidBrush bg(Color(184, 32, 32, 34));          // ~72% opaque dark gray
        g.FillPath(&bg, &path);

        FontFamily fam(L"Segoe UI Semibold");
        const FontFamily *ff = fam.IsAvailable() ? &fam : FontFamily::GenericSansSerif();
        Font font(ff, (REAL)(44 * g_scale), FontStyleRegular, UnitPixel);
        StringFormat sf;
        sf.SetAlignment(StringAlignmentCenter);
        sf.SetLineAlignment(StringAlignmentCenter);
        SolidBrush fg(Color(255, 255, 255, 255));
        RectF box(0.0f, (REAL)(-1 * g_scale), W, H);
        g.DrawString(g_code, -1, &font, box, &sf, &fg);
    }
}

static void UpdatePopup(int x, int y, BOOL move) {
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, (BYTE)g_alpha, AC_SRC_ALPHA };
    POINT src = {0, 0}, dst = {x, y};
    SIZE sz = { g_w, g_h };
    UpdateLayeredWindow(g_popup, NULL, move ? &dst : NULL, &sz, g_memDC, &src, 0, &bf, ULW_ALPHA);
}

static void ShowIndicator(HWND fg) {
    DescribeLang(g_lastLang);
    RenderPopup();

    HMONITOR mon = MonitorFromWindow(fg ? fg : GetDesktopWindow(), MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi; mi.cbSize = sizeof mi;
    GetMonitorInfoW(mon, &mi);
    int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - g_w) / 2;
    int y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - g_h) / 2;

    KillTimer(g_main, TIMER_FADE);
    KillTimer(g_main, TIMER_HOLD);
    if (!IsWindowVisible(g_popup)) g_alpha = 0;
    UpdatePopup(x, y, TRUE);
    SetWindowPos(g_popup, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetTimer(g_main, TIMER_FADEIN, 15, NULL);
}

static LRESULT CALLBACK PopupProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ---------- main window ---------- */
static void Poll(void) {
    HWND fg = GetForegroundWindow();
    if (!fg || fg == g_popup) return;
    DWORD tid = InputThread(fg);
    LANGID lid = LOWORD((DWORD_PTR)GetKeyboardLayout(tid));
    if (!lid) return;
    if (g_lastLang == 0) { g_lastLang = lid; return; }   // first reading: don't show
    if (lid != g_lastLang) {
        g_lastLang = lid;
        ShowIndicator(fg);
    }
}

static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_msgTaskbarCreated && g_msgTaskbarCreated) { AddTrayIcon(); return 0; }
    switch (msg) {
    case WM_TIMER:
        if (wp == TIMER_POLL) Poll();
        else if (wp == TIMER_FADEIN) {
            g_alpha += 50;
            if (g_alpha >= MAX_ALPHA) {
                g_alpha = MAX_ALPHA;
                KillTimer(hwnd, TIMER_FADEIN);
                SetTimer(hwnd, TIMER_HOLD, HOLD_MS, NULL);
            }
            UpdatePopup(0, 0, FALSE);
        }
        else if (wp == TIMER_HOLD) {
            KillTimer(hwnd, TIMER_HOLD);
            SetTimer(hwnd, TIMER_FADE, FADE_STEP_MS, NULL);
        } else if (wp == TIMER_FADE) {
            g_alpha -= 17;
            if (g_alpha <= 0) {
                g_alpha = 0;
                KillTimer(hwnd, TIMER_FADE);
                ShowWindow(g_popup, SW_HIDE);
            } else {
                UpdatePopup(0, 0, FALSE);
            }
        }
        return 0;
    case WM_TRAY:
        if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_LBUTTONUP) ShowTrayMenu();
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_AUTOSTART) SetAutostart(!AutostartEnabled());
        else if (LOWORD(wp) >= ID_UILANG_BASE && LOWORD(wp) < ID_UILANG_BASE + 3) {
            g_uiLang = LOWORD(wp) - ID_UILANG_BASE;
            SaveSettings();
            wcscpy(g_nid.szTip, T(S_TIP));
            g_nid.uFlags = NIF_TIP;
            Shell_NotifyIconW(NIM_MODIFY, &g_nid);
        }
        else if (LOWORD(wp) == ID_EXIT) DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show) {
    (void)prev; (void)cmd; (void)show;
    HANDLE mutex = CreateMutexW(NULL, TRUE, L"LangOverlay_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    g_inst = inst;
    GdiplusStartupInput gsi;
    GdiplusStartup(&g_gdipToken, &gsi, NULL);
    SetProcessDPIAware();
    HDC sdc = GetDC(NULL);
    g_scale = GetDeviceCaps(sdc, LOGPIXELSY) / 96.0;
    ReleaseDC(NULL, sdc);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = MainProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"LangOverlayMain";
    RegisterClassW(&wc);

    WNDCLASSW pc = {};
    pc.lpfnWndProc = PopupProc;
    pc.hInstance = inst;
    pc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    pc.lpszClassName = L"LangOverlayPopup";
    RegisterClassW(&pc);

    g_main = CreateWindowExW(0, wc.lpszClassName, APP_NAME, 0, 0, 0, 0, 0, NULL, NULL, inst, NULL);
    g_popup = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                              pc.lpszClassName, L"", WS_POPUP, 0, 0, 10, 10, NULL, NULL, inst, NULL);

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    LoadSettings();
    RepairAutostart();
    AddTrayIcon();
    SetTimer(g_main, TIMER_POLL, 120, NULL);

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    GdiplusShutdown(g_gdipToken);
    if (mutex) { ReleaseMutex(mutex); CloseHandle(mutex); }
    return 0;
}
