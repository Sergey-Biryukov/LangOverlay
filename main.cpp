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
#define ID_BADGE_BASE  120   // 120 = off, 121 = flag, 122 = round flag, 123 = code
#define ID_POPUP_BASE  130   // 130 = off, 131 = short, 132 = normal, 133 = long
#define ID_AUTOSTART   100
#define ID_EXIT        101
#define ID_UILANG_BASE 110   // 110 = English, 111 = Ukrainian, 112 = Russian

#define FADE_STEP_MS   20
#define MAX_ALPHA      255   // window opacity; background itself is 72% opaque

static HINSTANCE g_inst;
static HWND g_main, g_popup;
static NOTIFYICONDATAW g_nid;
static UINT g_msgTaskbarCreated;
static LANGID g_lastLang = 0;
static int g_caps = -1, g_num = -1;   // Caps Lock / Num Lock state, -1 = not read yet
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
enum { S_TIP, S_AUTOSTART, S_UILANG, S_EXIT, S_BADGE, S_BADGE_OFF, S_BADGE_FLAG, S_BADGE_ROUND, S_BADGE_CODE, S_POPUP, S_POP_OFF, S_POP_SHORT, S_POP_NORMAL, S_POP_LONG, S_COUNT };
static const wchar_t *STR[3][S_COUNT] = {
    { L"Keyboard language indicator", L"Start with Windows", L"Interface language", L"Exit", L"Cursor badge", L"Off", L"Flag", L"Round flag", L"Language code", L"Big indicator", L"Off", L"Short (0.8 s)", L"Normal (1.3 s)", L"Long (2 s)" },
    { L"Індикатор мови", L"Запускати разом з Windows", L"Мова інтерфейсу", L"Вихід", L"Значок біля курсора", L"Вимкнено", L"Прапорець", L"Круглий прапорець", L"Код мови", L"Великий напис", L"Вимкнено", L"Коротко (0,8 с)", L"Звичайно (1,3 с)", L"Довго (2 с)" },
    { L"Индикатор языка", L"Запускать вместе с Windows", L"Язык интерфейса", L"Выход", L"Значок у курсора", L"Выключен", L"Флажок", L"Круглый флажок", L"Код языка", L"Большая надпись", L"Выключена", L"Коротко (0,8 с)", L"Обычно (1,3 с)", L"Долго (2 с)" },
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

enum { BADGE_OFF = 0, BADGE_FLAG = 1, BADGE_ROUND = 2, BADGE_CODE = 3 };
enum { POPUP_OFF = 0, POPUP_SHORT = 1, POPUP_NORMAL = 2, POPUP_LONG = 3 };
static int g_popupMode = POPUP_NORMAL;
static UINT HoldMs(void) {          // how long the big indicator stays fully visible
    return g_popupMode == POPUP_SHORT ? 800 : g_popupMode == POPUP_LONG ? 2000 : 1300;
}
static int g_badgeStyle = BADGE_FLAG;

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
    DWORD b = 0; sz = sizeof b;
    if (RegGetValueW(HKEY_CURRENT_USER, CFG_KEY, L"CursorBadge", RRF_RT_REG_DWORD, NULL, &b, &sz) == ERROR_SUCCESS && b <= 3)
        g_badgeStyle = (int)b;
    DWORD p = 0; sz = sizeof p;
    if (RegGetValueW(HKEY_CURRENT_USER, CFG_KEY, L"PopupMode", RRF_RT_REG_DWORD, NULL, &p, &sz) == ERROR_SUCCESS && p <= 3)
        g_popupMode = (int)p;
}
static void SaveSettings(void) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, CFG_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL) == ERROR_SUCCESS) {
        DWORD u = (DWORD)g_uiLang;
        RegSetValueExW(k, L"UiLang", 0, REG_DWORD, (BYTE *)&u, sizeof u);
        DWORD b = (DWORD)g_badgeStyle;
        RegSetValueExW(k, L"CursorBadge", 0, REG_DWORD, (BYTE *)&b, sizeof b);
        DWORD p = (DWORD)g_popupMode;
        RegSetValueExW(k, L"PopupMode", 0, REG_DWORD, (BYTE *)&p, sizeof p);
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
    HMENU badge = CreatePopupMenu();
    AppendMenuW(badge, MF_STRING | (g_badgeStyle == BADGE_OFF ? MF_CHECKED : 0),   ID_BADGE_BASE + BADGE_OFF,   T(S_BADGE_OFF));
    AppendMenuW(badge, MF_STRING | (g_badgeStyle == BADGE_FLAG ? MF_CHECKED : 0),  ID_BADGE_BASE + BADGE_FLAG,  T(S_BADGE_FLAG));
    AppendMenuW(badge, MF_STRING | (g_badgeStyle == BADGE_ROUND ? MF_CHECKED : 0), ID_BADGE_BASE + BADGE_ROUND, T(S_BADGE_ROUND));
    AppendMenuW(badge, MF_STRING | (g_badgeStyle == BADGE_CODE ? MF_CHECKED : 0),  ID_BADGE_BASE + BADGE_CODE,  T(S_BADGE_CODE));
    HMENU pop = CreatePopupMenu();
    for (int i = 0; i <= POPUP_LONG; i++)
        AppendMenuW(pop, MF_STRING | (g_popupMode == i ? MF_CHECKED : 0), ID_POPUP_BASE + i, T(S_POP_OFF + i));
    AppendMenuW(m, MF_POPUP, (UINT_PTR)pop, T(S_POPUP));
    AppendMenuW(m, MF_POPUP, (UINT_PTR)badge, T(S_BADGE));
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

/* ---------- layout info ---------- */
// Everything is derived from the layouts actually installed in Windows (GetKeyboardLayoutList).
struct LayoutInfo {
    wchar_t lang[16];     // ISO 639, e.g. "uk", "en"
    wchar_t country[16];  // ISO 3166, e.g. "UA", "US", "GB"
    wchar_t label[16];    // what we show: "UA", "EN", or "US"/"GB" when one language has several countries
    int index;            // 1, 2, ... when several layouts share the same language and country
};
static HKL g_lastHkl = NULL;

static void GetLayoutInfo(HKL hkl, LayoutInfo *li) {
    LANGID lid = LOWORD((DWORD_PTR)hkl);
    LCID lcid = MAKELCID(lid, SORT_DEFAULT);
    li->lang[0] = li->country[0] = 0;
    GetLocaleInfoW(lcid, LOCALE_SISO639LANGNAME, li->lang, 16);
    GetLocaleInfoW(lcid, LOCALE_SISO3166CTRYNAME, li->country, 16);
    if (!li->lang[0]) wcscpy(li->lang, L"??");

    HKL list[64];
    int n = GetKeyboardLayoutList(64, list);
    BOOL otherCountry = FALSE;
    int sameBefore = 0, sameTotal = 0;
    for (int i = 0; i < n; i++) {
        LANGID o = LOWORD((DWORD_PTR)list[i]);
        if (PRIMARYLANGID(o) == PRIMARYLANGID(lid) && o != lid) otherCountry = TRUE;
        if (o == lid) {
            sameTotal++;
            if (list[i] == hkl) sameBefore = sameTotal;
        }
    }
    li->index = (sameTotal > 1 && sameBefore > 0) ? sameBefore : 0;

    if (otherCountry && li->country[0]) wcscpy(li->label, li->country);       // e.g. US vs GB
    else if (!wcscmp(li->lang, L"uk")) wcscpy(li->label, L"UA");
    else { wcsncpy(li->label, li->lang, 15); li->label[15] = 0; CharUpperW(li->label); }
    if (li->index > 1) {                                                        // second layout of the same language
        size_t len = wcslen(li->label);
        if (len < 14) { li->label[len] = L'0' + (li->index % 10); li->label[len + 1] = 0; }
    }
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
        Font font(ff, (REAL)((wcslen(g_code) > 2 ? 34 : 44) * g_scale), FontStyleRegular, UnitPixel);
        StringFormat sf;
        sf.SetAlignment(StringAlignmentCenter);
        sf.SetLineAlignment(StringAlignmentCenter);
        SolidBrush fg(Color(255, 255, 255, 255));
        RectF box(0.0f, (REAL)(-1 * g_scale), W, H);
        g.DrawString(g_code, -1, &font, box, &sf, &fg);

        // Lock indicators, shown only when on: Caps Lock bottom-left, Num Lock top-right.
        Font small(ff, (REAL)(11 * g_scale), FontStyleRegular, UnitPixel);
        StringFormat lf;
        lf.SetLineAlignment(StringAlignmentCenter);
        REAL dot = (REAL)(5 * g_scale), gap = (REAL)(3 * g_scale), rowH = (REAL)(14 * g_scale);
        REAL padX = (REAL)(13 * g_scale), padY = (REAL)(9 * g_scale);
        auto indicator = [&](const wchar_t *txt, BOOL right, BOOL top) {
            RectF tb;
            g.MeasureString(txt, -1, &small, PointF(0.0f, 0.0f), &tb);
            REAL wTot = dot + gap + tb.Width;
            REAL x = right ? W - padX - wTot : padX;
            REAL y = top ? padY : H - padY - rowH;
            g.FillEllipse(&fg, x, y + (rowH - dot) / 2, dot, dot);
            g.DrawString(txt, -1, &small, RectF(x + dot + gap - 2 * (REAL)g_scale, y, tb.Width + 4, rowH), &lf, &fg);
        };
        if (g_caps == 1) indicator(L"CAPS", FALSE, FALSE);
        if (g_num == 1)  indicator(L"NUM", TRUE, TRUE);
    }
}

static void UpdatePopup(int x, int y, BOOL move) {
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, (BYTE)g_alpha, AC_SRC_ALPHA };
    POINT src = {0, 0}, dst = {x, y};
    SIZE sz = { g_w, g_h };
    UpdateLayeredWindow(g_popup, NULL, move ? &dst : NULL, &sz, g_memDC, &src, 0, &bf, ULW_ALPHA);
}

// True when the active window covers its whole monitor without a title bar (games, video, slideshows).
static BOOL IsFullscreen(HWND fg) {
    if (!fg) return FALSE;
    wchar_t cls[32] = L"";
    GetClassNameW(fg, cls, 32);
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Shell_TrayWnd")) return FALSE;
    if ((GetWindowLongW(fg, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return FALSE;
    RECT wr;
    if (!GetWindowRect(fg, &wr)) return FALSE;
    MONITORINFO mi; mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi);
    return wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top &&
           wr.right >= mi.rcMonitor.right && wr.bottom >= mi.rcMonitor.bottom;
}

static void ShowIndicator(HWND fg) {
    if (g_popupMode == POPUP_OFF || IsFullscreen(fg)) return;
    { LayoutInfo li; GetLayoutInfo(g_lastHkl, &li); wcscpy(g_code, li.label); }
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

/* ---------- cursor badge ---------- */

static void DrawCentered(Graphics &g, const wchar_t *txt, REAL W, REAL H, REAL px, Color c) {
    FontFamily fam(L"Segoe UI");
    const FontFamily *ff = fam.IsAvailable() ? &fam : FontFamily::GenericSansSerif();
    Font font(ff, px, FontStyleBold, UnitPixel);
    StringFormat sf(StringFormatFlagsNoWrap | StringFormatFlagsNoClip);
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    SolidBrush br(c);
    RectF box(-4.0f, 0.0f, W + 8.0f, H + px * 0.06f);
    g.DrawString(txt, -1, &font, box, &sf, &br);
}

static void Stripes(Graphics &g, REAL W, REAL H, BOOL vertical, Color c1, Color c2, Color c3) {
    Color cs[3] = { c1, c2, c3 };
    for (int i = 0; i < 3; i++) {
        SolidBrush b(cs[i]);
        if (vertical) g.FillRectangle(&b, W * i / 3, 0.0f, W / 3 + 0.5f, H);
        else          g.FillRectangle(&b, 0.0f, H * i / 3, W, H / 3 + 0.5f);
    }
}

// Draws the flag for a layout (by its country), or its code when there is no flag for it.
static void DrawFlag(Graphics &g, const LayoutInfo &li, REAL W, REAL H, BOOL round) {
    const wchar_t *c = li.country;
    Color white(255, 255, 255, 255);
    if (!wcscmp(li.lang, L"ru")) {                               // Russian: 404 on black
        SolidBrush black(Color(255, 0, 0, 0));
        g.FillRectangle(&black, 0.0f, 0.0f, W, H);
        DrawCentered(g, L"404", W, H, round ? H * 0.42f : H * 0.66f, white);
    } else if (!wcscmp(c, L"UA")) {
        SolidBrush blue(Color(255, 0, 87, 183)), yellow(Color(255, 255, 213, 0));
        g.FillRectangle(&blue, 0.0f, 0.0f, W, H / 2);
        g.FillRectangle(&yellow, 0.0f, H / 2, W, H - H / 2);
    } else if (!wcscmp(c, L"US")) {                              // simplified: 7 stripes, no stars
        REAL fw = H * 1.5f, x0 = (W - fw) / 2, sh = H / 7.0f;
        SolidBrush wb(white), red(Color(255, 178, 34, 52)), navy(Color(255, 60, 59, 110));
        g.FillRectangle(&wb, 0.0f, 0.0f, W, H);
        for (int i = 0; i < 7; i += 2) g.FillRectangle(&red, 0.0f, i * sh, W, sh);
        g.FillRectangle(&navy, x0, 0.0f, fw * 0.42f, sh * 4);
    } else if (!wcscmp(c, L"GB")) {
        SolidBrush navy(Color(255, 1, 33, 105));
        g.FillRectangle(&navy, 0.0f, 0.0f, W, H);
        REAL fw = H * 1.5f, x0 = (W - fw) / 2;
        Color red(255, 200, 16, 46);
        Pen dw(white, H * 0.2f), dr(red, H * 0.075f), cw(white, H * 0.3f), cr(red, H * 0.175f);
        g.DrawLine(&dw, x0, 0.0f, x0 + fw, H);  g.DrawLine(&dw, x0 + fw, 0.0f, x0, H);
        g.DrawLine(&dr, x0, 0.0f, x0 + fw, H);  g.DrawLine(&dr, x0 + fw, 0.0f, x0, H);
        g.DrawLine(&cw, W / 2, 0.0f, W / 2, H); g.DrawLine(&cw, 0.0f, H / 2, W, H / 2);
        g.DrawLine(&cr, W / 2, 0.0f, W / 2, H); g.DrawLine(&cr, 0.0f, H / 2, W, H / 2);
    } else if (!wcscmp(c, L"PL")) {
        SolidBrush wb(white), red(Color(255, 220, 20, 60));
        g.FillRectangle(&wb, 0.0f, 0.0f, W, H / 2);
        g.FillRectangle(&red, 0.0f, H / 2, W, H - H / 2);
    } else if (!wcscmp(c, L"DE")) Stripes(g, W, H, FALSE, Color(255, 0, 0, 0), Color(255, 221, 0, 0), Color(255, 255, 206, 0));
    else if (!wcscmp(c, L"NL"))   Stripes(g, W, H, FALSE, Color(255, 174, 28, 40), white, Color(255, 33, 70, 139));
    else if (!wcscmp(c, L"LT"))   Stripes(g, W, H, FALSE, Color(255, 253, 185, 19), Color(255, 0, 106, 68), Color(255, 193, 39, 45));
    else if (!wcscmp(c, L"EE"))   Stripes(g, W, H, FALSE, Color(255, 0, 114, 206), Color(255, 0, 0, 0), white);
    else if (!wcscmp(c, L"FR"))   Stripes(g, W, H, TRUE, Color(255, 0, 35, 149), white, Color(255, 237, 41, 57));
    else if (!wcscmp(c, L"IT"))   Stripes(g, W, H, TRUE, Color(255, 0, 146, 70), white, Color(255, 206, 43, 55));
    else if (!wcscmp(c, L"RO"))   Stripes(g, W, H, TRUE, Color(255, 0, 43, 127), Color(255, 252, 209, 22), Color(255, 206, 17, 38));
    else {                                                       // no flag for this country: show the code
        SolidBrush dark(Color(255, 40, 40, 44));
        g.FillRectangle(&dark, 0.0f, 0.0f, W, H);
        DrawCentered(g, li.label, W, H, wcslen(li.label) > 2 ? (round ? H * 0.34f : H * 0.5f) : (round ? H * 0.42f : H * 0.62f), white);
        return;
    }
    if (li.index > 1) {                                          // second layout of the same language: small number
        REAL d = H * (round ? 0.5f : 0.62f), x = W - d - (round ? W * 0.12f : 0.0f), y = H - d - (round ? H * 0.12f : 0.0f);
        SolidBrush dot(Color(235, 32, 32, 34));
        g.FillEllipse(&dot, x, y, d, d);
        wchar_t num[2] = { (wchar_t)(L'0' + li.index % 10), 0 };
        Font f(L"Segoe UI", d * 0.78f, FontStyleBold, UnitPixel);
        StringFormat sf; sf.SetAlignment(StringAlignmentCenter); sf.SetLineAlignment(StringAlignmentCenter);
        SolidBrush wb(white);
        g.DrawString(num, -1, &f, RectF(x, y, d, d), &sf, &wb);
    }
}

// Reads a cursor's pixels as straight-alpha ARGB (handles colour, alpha and monochrome cursors).
static DWORD *CursorPixels(HCURSOR hc, int *pw, int *ph, POINT *hot) {
    ICONINFO ii;
    if (!GetIconInfo(hc, &ii)) return NULL;
    BITMAP bm; GetObject(ii.hbmMask, sizeof bm, &bm);
    int W = bm.bmWidth, H = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2, MH = ii.hbmColor ? H : H * 2;
    DWORD *out = (DWORD *)calloc((size_t)W * H, 4), *mask = (DWORD *)calloc((size_t)W * MH, 4);
    HDC dc = GetDC(NULL);
    BITMAPINFO bi; ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = W; bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    bi.bmiHeader.biHeight = -MH;
    GetDIBits(dc, ii.hbmMask, 0, MH, mask, &bi, DIB_RGB_COLORS);
    if (ii.hbmColor) {
        bi.bmiHeader.biHeight = -H;
        GetDIBits(dc, ii.hbmColor, 0, H, out, &bi, DIB_RGB_COLORS);
        BOOL alpha = FALSE;
        for (int i = 0; i < W * H; i++) if (out[i] >> 24) { alpha = TRUE; break; }
        if (!alpha) for (int i = 0; i < W * H; i++) out[i] = (mask[i] & 0xFFFFFF) ? 0 : (out[i] | 0xFF000000);
    } else {
        for (int i = 0; i < W * H; i++) {
            BOOL andb = (mask[i] & 0xFFFFFF) != 0, xorb = (mask[i + W * H] & 0xFFFFFF) != 0;
            out[i] = (andb && !xorb) ? 0 : (!andb && xorb) ? 0xFFFFFFFF : 0xFF000000;
        }
    }
    ReleaseDC(NULL, dc);
    free(mask);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    DeleteObject(ii.hbmMask);
    *pw = W; *ph = H; hot->x = (LONG)ii.xHotspot; hot->y = (LONG)ii.yHotspot;
    return out;
}

// Builds a copy of `base` with the language flag drawn at (ox, oy) from the hotspot (in 32-px cursor units).
// Dark translucent square with the language code (variant 2).
static void DrawCode(Graphics &g, const LayoutInfo &li, REAL W, REAL H) {
    SolidBrush bg(Color(225, 32, 32, 34));
    g.FillRectangle(&bg, 0.0f, 0.0f, W, H);
    DrawCentered(g, li.label, W, H, wcslen(li.label) > 2 ? H * 0.4f : H * 0.48f, Color(255, 255, 255, 255));
}

static HCURSOR BuildBadgeCursor(HCURSOR base, const LayoutInfo &li, int style, REAL ox, REAL oy) {
    BOOL round = style == BADGE_ROUND, code = style == BADGE_CODE;
    int W, H; POINT hot;
    DWORD *px = CursorPixels(base, &W, &H, &hot);
    if (!px) return NULL;
    REAL k = W / 32.0f;
    int fw = code ? (int)(21 * k + 0.5f) : round ? (int)(17 * k + 0.5f) : (int)(21 * k + 0.5f);
    int fh = (round || code) ? fw : (int)(14 * k + 0.5f);
    int fx = hot.x + (int)(ox * k), fy = hot.y + (int)(oy * k);
    int S = W;
    if (fx + fw + 1 > S) S = fx + fw + 1;
    if (H > S) S = H;
    if (fy + fh + 1 > S) S = fy + fh + 1;

    HDC dc = GetDC(NULL);
    BITMAPINFO bi; ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = S; bi.bmiHeader.biHeight = -S;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HBITMAP color = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, dc);
    if (!color) { free(px); return NULL; }
    DWORD *canvas = (DWORD *)bits;
    ZeroMemory(canvas, (size_t)S * S * 4);
    for (int y = 0; y < H; y++) memcpy(canvas + y * S, px + y * W, (size_t)W * 4);
    free(px);
    {
        REAL FW = (REAL)fw, FH = (REAL)fh;
        Bitmap art(fw, fh, PixelFormat32bppARGB);
        {
            Graphics ag(&art);
            ag.SetSmoothingMode(SmoothingModeAntiAlias);
            ag.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            if (code) DrawCode(ag, li, FW, FH);
            else DrawFlag(ag, li, FW, FH, round);
        }
        Bitmap out(S, S, S * 4, PixelFormat32bppARGB, (BYTE *)canvas);
        Graphics g(&out);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        GraphicsPath path;
        REAL x = fx + 0.5f, y = fy + 0.5f, rw = FW - 1.0f, rh = FH - 1.0f;
        if (round) path.AddEllipse(x, y, rw, rh);
        else {
            REAL d = (code ? 10.5f : 6.0f) * k;
            path.AddArc(x, y, d, d, 180, 90);
            path.AddArc(x + rw - d, y, d, d, 270, 90);
            path.AddArc(x + rw - d, y + rh - d, d, d, 0, 90);
            path.AddArc(x, y + rh - d, d, d, 90, 90);
            path.CloseFigure();
        }
        TextureBrush tb(&art);
        tb.TranslateTransform((REAL)fx, (REAL)fy);
        g.FillPath(&tb, &path);
        Pen edge(code ? Color(70, 255, 255, 255) : Color(110, 0, 0, 0), 1.0f);   // light rim on the dark square
        g.DrawPath(&edge, &path);
    }
    int stride = ((S + 15) / 16) * 2;
    BYTE *zeros = (BYTE *)calloc((size_t)stride * S, 1);
    HBITMAP mask = CreateBitmap(S, S, 1, 1, zeros);
    free(zeros);
    ICONINFO ni; ni.fIcon = FALSE; ni.xHotspot = (DWORD)hot.x; ni.yHotspot = (DWORD)hot.y;
    ni.hbmMask = mask; ni.hbmColor = color;
    HCURSOR c = (HCURSOR)CreateIconIndirect(&ni);
    DeleteObject(mask); DeleteObject(color);
    return c;
}

static HKL g_appliedHkl = NULL;
static int g_appliedStyle = -1;
static BOOL g_cursorsModified = FALSE;

static void RestoreCursors(void) {
    if (g_cursorsModified) { SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0); g_cursorsModified = FALSE; }
}

// Size the user's pointer is shown at (Settings > Accessibility > Mouse pointer size), DPI-scaled.
static int PointerSize(void) {
    DWORD base = 32, sz = sizeof base;
    RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"CursorBaseSize", RRF_RT_REG_DWORD, NULL, &base, &sz);
    if (base < 32 || base > 256) base = 32;
    return (int)(base * g_scale + 0.5);
}

static void ApplyCursorBadge(BOOL force) {
    if (g_badgeStyle == BADGE_OFF || !g_lastHkl) { RestoreCursors(); g_appliedStyle = g_badgeStyle; return; }
    if (!force && g_appliedHkl == g_lastHkl && g_appliedStyle == g_badgeStyle) return;

    SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0);   // start from the user's own cursors
    LayoutInfo li;
    GetLayoutInfo(g_lastHkl, &li);
    int size = PointerSize();
    struct { DWORD id; LPCWSTR res; REAL ox, oy; } targets[] = {
        { 32512 /* OCR_NORMAL */, (LPCWSTR)IDC_ARROW, 13.0f, 18.0f },
        { 32513 /* OCR_IBEAM  */, (LPCWSTR)IDC_IBEAM,  9.0f,  9.0f },   // a bit away from the I-beam
    };
    for (auto &t : targets) {
        HCURSOR sys = LoadCursorW(NULL, t.res);
        HCURSOR sized = (HCURSOR)CopyImage(sys, IMAGE_CURSOR, size, size, LR_COPYFROMRESOURCE);
        if (!sized) sized = (HCURSOR)CopyImage(sys, IMAGE_CURSOR, size, size, 0);
        HCURSOR c = BuildBadgeCursor(sized ? sized : sys, li, g_badgeStyle, t.ox, t.oy);
        if (sized) DestroyCursor(sized);
        if (c) SetSystemCursor(c, t.id);   // the system takes ownership of c
    }
    g_cursorsModified = TRUE;
    g_appliedHkl = g_lastHkl;
    g_appliedStyle = g_badgeStyle;
}

/* ---------- main window ---------- */
static void Poll(void) {
    HWND fg = GetForegroundWindow();
    if (!fg || fg == g_popup) return;

    int caps = GetKeyState(VK_CAPITAL) & 1, num = GetKeyState(VK_NUMLOCK) & 1;
    if (g_caps < 0) { g_caps = caps; g_num = num; }
    else if (caps != g_caps || num != g_num) {      // Caps or Num Lock toggled: show the popup
        g_caps = caps; g_num = num;
        if (g_lastHkl) ShowIndicator(fg);
    }
    DWORD tid = InputThread(fg);
    HKL hkl = GetKeyboardLayout(tid);
    if (!hkl) return;
    if (!g_lastHkl) { g_lastHkl = hkl; g_lastLang = LOWORD((DWORD_PTR)hkl); ApplyCursorBadge(FALSE); return; }   // first reading: don't show
    if (hkl != g_lastHkl) {                 // any layout change, even between two layouts of one language
        g_lastHkl = hkl;
        g_lastLang = LOWORD((DWORD_PTR)hkl);
        ApplyCursorBadge(FALSE);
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
                SetTimer(hwnd, TIMER_HOLD, HoldMs(), NULL);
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
        else if (LOWORD(wp) >= ID_POPUP_BASE && LOWORD(wp) <= ID_POPUP_BASE + POPUP_LONG) {
            g_popupMode = LOWORD(wp) - ID_POPUP_BASE;
            SaveSettings();
        }
        else if (LOWORD(wp) >= ID_BADGE_BASE && LOWORD(wp) <= ID_BADGE_BASE + BADGE_CODE) {
            g_badgeStyle = LOWORD(wp) - ID_BADGE_BASE;
            SaveSettings();
            ApplyCursorBadge(TRUE);
        }
        else if (LOWORD(wp) >= ID_UILANG_BASE && LOWORD(wp) < ID_UILANG_BASE + 3) {
            g_uiLang = LOWORD(wp) - ID_UILANG_BASE;
            SaveSettings();
            wcscpy(g_nid.szTip, T(S_TIP));
            g_nid.uFlags = NIF_TIP;
            Shell_NotifyIconW(NIM_MODIFY, &g_nid);
        }
        else if (LOWORD(wp) == ID_EXIT) DestroyWindow(hwnd);
        return 0;
    case WM_SETTINGCHANGE:
        if (wp == SPI_SETCURSORS) ApplyCursorBadge(TRUE);
        break;
    case WM_ENDSESSION:
        if (wp) RestoreCursors();
        return 0;
    case WM_DESTROY:
        RestoreCursors();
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
    SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0);   // undo anything left by a previous run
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
