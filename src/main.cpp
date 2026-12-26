#define WIN32_LEAN_AND_MEAN
#define _SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <objbase.h>
#include <richedit.h>
#include <gdiplus.h>
#include <map>
#include <string>
#include <memory>
#include <filesystem>
#include <fstream>

#include <libssh/libssh.h>

#ifndef EM_SETBKCOLOR
#define EM_SETBKCOLOR (WM_USER + 63)
#endif

#include "ssh_engine.h"
#include "ui_output_queue.h"
#include "vnc_proxy.h"
#include "vnc_viewer.h"
#include "commands.h"
#include "plugin_loader.h"
#include "sk_protocol.h"
#include "mcast_ctrl.h"
#include "selfprotect.h"
#include "hardening.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "msimg32.lib")
#pragma comment(lib, "gdiplus.lib")

// ==================== DPI awareness + UI Scale ====================
// The whole interface is laid out on the original 720x540 grid and uniformly
// enlarged by 1.2x in logical pixels. On high-DPI displays the process is made
// DPI-aware and every dimension is additionally multiplied by the system DPI
// factor (e.g. 2.0 at 200%), so Windows never bitmap-stretches the window —
// that stretching is what made text and rounded corners blurry.
static ULONG_PTR g_gdiplusToken = 0;
static double DetectUiScale() {
    typedef BOOL (WINAPI *SetProcessDpiAwarenessContextFn)(HANDLE);
    bool aware = false;
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        auto setCtx = (SetProcessDpiAwarenessContextFn)GetProcAddress(
            user32, "SetProcessDpiAwarenessContext");
        if (setCtx) aware = setCtx((HANDLE)(LONG_PTR)-2) != 0;  // SYSTEM_AWARE
    }
    if (!aware) SetProcessDPIAware();
    HDC hdc = GetDC(nullptr);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc) ReleaseDC(nullptr, hdc);
    if (dpi < 96) dpi = 96;
    Gdiplus::GdiplusStartupInput gsi;
    Gdiplus::GdiplusStartup(&g_gdiplusToken, &gsi, nullptr);
    return 1.2 * (double)dpi / 96.0;
}
static const double UI_SCALE = DetectUiScale();
static int UI(int v) { return (int)(v * UI_SCALE + 0.5); }

// ==================== Color Theme (deep pine + soft jade, calm Morandi tones) ====================
const COLORREF CLR_BG           = RGB(242, 245, 244);   // misty sage-gray page canvas
const COLORREF CLR_CARD         = RGB(255, 255, 255);
const COLORREF CLR_CARD_LINE    = RGB(219, 226, 224);
const COLORREF CLR_PRIMARY      = RGB(15, 138, 128);    // jade teal, primary actions
const COLORREF CLR_PRIMARY_HV   = RGB(20, 163, 150);    // lighter on hover
const COLORREF CLR_PRIMARY_PR   = RGB(11, 110, 102);    // deeper on press
const COLORREF CLR_PRIMARY_TX   = RGB(13, 122, 112);
const COLORREF CLR_SUCCESS      = RGB(22, 122, 87);
const COLORREF CLR_DANGER       = RGB(181, 71, 90);
const COLORREF CLR_WARN         = RGB(176, 100, 14);
const COLORREF CLR_TEXT         = RGB(23, 34, 38);      // near-black pine ink
const COLORREF CLR_TEXT2        = RGB(98, 116, 112);    // muted sage-gray captions
const COLORREF CLR_INPUT_BG     = RGB(255, 255, 255);
const COLORREF CLR_BTN_BG       = RGB(255, 255, 255);
const COLORREF CLR_BTN_HOVER    = RGB(238, 244, 242);
const COLORREF CLR_BTN_PRESS    = RGB(224, 235, 232);
// Header gradient: deep pine -> muted teal
const COLORREF CLR_HEADER       = RGB(14, 38, 42);
const COLORREF CLR_HEADER_2     = RGB(25, 74, 72);
const COLORREF CLR_HEADER_LINE  = RGB(45, 212, 191);
const COLORREF CLR_LOGO_BG      = RGB(94, 234, 212);
const COLORREF CLR_LOGO_LINE    = RGB(153, 246, 228);
const COLORREF CLR_LOGO_TX      = RGB(11, 61, 58);
const COLORREF CLR_HEADER_SUB   = RGB(153, 205, 199);
const COLORREF CLR_PILL_BG      = RGB(22, 63, 61);
const COLORREF CLR_PILL_LINE    = RGB(45, 142, 134);
const COLORREF CLR_PILL_TX      = RGB(204, 251, 241);
const COLORREF CLR_SHADOW       = RGB(215, 226, 223);
const COLORREF CLR_TAB_IDLE     = RGB(238, 243, 242);
const COLORREF CLR_TAB_EDGE     = RGB(223, 232, 229);
const COLORREF CLR_FOCUS_RING   = RGB(15, 138, 128);
const COLORREF CLR_SUCCESS_BG   = RGB(234, 249, 242);
const COLORREF CLR_SUCCESS_LN   = RGB(167, 225, 199);
const COLORREF CLR_SUCCESS_TX   = RGB(22, 122, 87);
const COLORREF CLR_SUCCESS_HV_BG = RGB(217, 247, 234);
const COLORREF CLR_SUCCESS_HV_LN = RGB(94, 201, 160);
const COLORREF CLR_SUCCESS_PR_BG = RGB(190, 240, 218);
const COLORREF CLR_SUCCESS_PR_TX = RGB(14, 96, 69);
const COLORREF CLR_DANGER_BG    = RGB(255, 235, 239);
const COLORREF CLR_DANGER_LN    = RGB(243, 209, 215);
const COLORREF CLR_DANGER_TX    = RGB(179, 69, 88);
const COLORREF CLR_DANGER_HV_LN = RGB(232, 154, 167);
const COLORREF CLR_DANGER_PR_BG = RGB(251, 220, 225);
const COLORREF CLR_DANGER_PR_TX = RGB(153, 55, 73);
const COLORREF CLR_MUTED        = RGB(148, 168, 163);
const COLORREF CLR_TRACK        = RGB(209, 224, 220);

// ==================== Control IDs ====================
#define IDC_EDIT_IP        2001
#define IDC_EDIT_USER      2002
#define IDC_EDIT_PASSWORD  2003
#define IDC_EDIT_DELAY     2004
#define IDC_EDIT_LOOP_INT  2005
#define IDC_CHK_LOOP       2006
#define IDC_BTN_TARGET_ROWS 2007
#define IDC_EDIT_COMMAND   2012
#define IDC_BTN_EXECUTE    2013
#define IDC_EDIT_OUTPUT    2014
#define IDC_PROGRESS       2015
#define IDC_TAB_MAIN       2021
#define IDC_EDIT_SCP_LOCAL 2016
#define IDC_BTN_SCP_BROWSE 2017
#define IDC_EDIT_SCP_REMOTE 2018
#define IDC_BTN_SCP_PUSH   2019
#define IDC_BTN_SCP_PULL   2020
#define IDC_BTN_AGENT_DEPLOY  2024
#define IDC_BTN_AGENT_PING    2025
#define IDC_CMB_AGENT_ACTION  2026
#define IDC_EDIT_AGENT_PARAM  2027
#define IDC_BTN_AGENT_SEND    2028
#define IDC_BTN_SCP_RUN       2029
#define IDC_STATUS_L          2030
#define IDC_STATUS_R          2031
#define IDC_LIST_AGENT        2032
#define IDC_EDIT_CTRL_TEXT    2033
#define IDC_BTN_CTRL_BSOD     2034
#define IDC_BTN_CTRL_LOCK     2035
#define IDC_BTN_CTRL_BANNER   2036
#define IDC_BTN_CTRL_FSMSG    2037
#define IDC_BTN_CTRL_MSGLOOP  2038
#define IDC_BTN_CTRL_JIT      2039
#define IDC_BTN_CTRL_FLIP     2040
#define IDC_BTN_CTRL_SWAP     2041
#define IDC_BTN_CTRL_UNLOCK   2042

// Plugin buttons start at 3000. Reserve a wide range; plugin index is
// (id - PLUGIN_BTN_BASE).
#define PLUGIN_BTN_BASE 3000

// ==================== Custom Messages ====================
#define WM_MCAST_REPLY     (WM_USER + 102)
#define WM_MCAST_DONE      (WM_USER + 103)
#define WM_SELFPROTECT     (WM_USER + 104)

// ==================== Context Menu IDs ====================
#define IDM_CUT       3101
#define IDM_COPY      3102
#define IDM_PASTE     3103
#define IDM_SELECTALL 3104

constexpr UINT_PTR UI_OUTPUT_TIMER = 1;
constexpr UINT UI_OUTPUT_INTERVAL_MS = 33;
static UiOutputQueue g_uiOutput;
static bool g_closing = false;  // accessed only on the UI thread

// ==================== Globals ====================
static HFONT g_fontNormal, g_fontBold, g_fontMono, g_fontSmall, g_fontTitle;
static HBRUSH g_brBg, g_brCard, g_brInput, g_brBtn;
static HWND g_hEditIP, g_hEditUser, g_hEditPassword, g_hEditDelay, g_hEditLoopInt;
static HWND g_hChkLoop, g_hEditCommand, g_hEditOutput;
static bool g_loopChecked = false;   // owner-drawn checkbox state
static HWND g_hProgress, g_hBtnExecute;
static HWND g_hEditScpLocal, g_hBtnScpBrowse, g_hEditScpRemote, g_hBtnScpPush, g_hBtnScpPull;
static HWND g_hMainWnd = nullptr;
static HWND g_hTab = nullptr;

// Controls placed inside each tab page. Used to show/hide on tab switch.
static std::vector<HWND> g_cmdTabControls;
static std::vector<HWND> g_scpTabControls;
static std::vector<HWND> g_agentTabControls;

static std::unique_ptr<BatchSSHExecutor> g_sshExecutor;
static std::unique_ptr<VNCProxy> g_vncProxy;
static std::unique_ptr<HttpFileServer> g_httpServer;
static std::vector<std::unique_ptr<VNCViewerWindow>> g_vncWindows;
static std::string g_resDir;
static std::vector<Plugin> g_plugins;

// Agent 分发
static HWND g_hBtnAgentDeploy, g_hLblAgentOnline, g_hBtnAgentPing;
static HWND g_hCmbAgentAction, g_hEditAgentParam, g_hBtnAgentSend, g_hBtnScpRun;
static int g_yAgentRow = 0;
// 在线机器台账：回执即落表，未回执标记离线（放在"管控"Tab）
static HWND g_hAgentList = nullptr, g_hAgentHeader = nullptr;
static std::map<std::string, int> g_agentRows;
// 管控 Tab：恐吓按钮阵列 + 文字参数
static std::vector<HWND> g_ctrlTabControls;
static HWND g_hEditCtrlText = nullptr;
static HWND g_hBtnCtrl[9] = {nullptr};
static uint8_t g_agentPrv[SK_PRIV_LEN] = {0};   // ECDSA P-256 private blob
static bool g_haveKey = false;
static std::string g_keyPath, g_pubPath, g_agentExePath;
static McastController g_mcast;

// 状态栏 + 高亮文本控件
static HWND g_hStatusL;
static std::string g_localIp = "0.0.0.0";
static std::vector<HWND> g_accentStatics;   // section headers drawn in accent color
static std::vector<HWND> g_statusStatics;   // status bar statics (bg = window bg)
static std::map<HWND, bool> g_btnHover, g_btnPress;

// ==================== Layout geometry ====================
// Consistent grid + spacing used by WM_CREATE / WM_SIZE, enlarged 1.2x via UI().
static const int HEADER_H = UI(62);
static const int LAYOUT_MARGIN = UI(16);
static const int LAYOUT_INPUT_H = UI(28);
static const int TARGET_ROW_H = UI(28);
static const int TARGET_EXPANDED_H = UI(64);
static const int TARGET_LABEL_W = UI(80);
static const int TARGET_BUTTON_W = UI(92);
static const int CTRL_LIST_H = UI(54);
static const int MAIN_WIDTH = UI(720);
static const int MAIN_HEIGHT = UI(540);

// Vertical positions computed once in WM_CREATE, then reused by WM_SIZE to
// re-flex horizontal widths on window resize.
static int g_yIP = 0, g_yCmd = 0, g_yScpLocal = 0, g_yScpRemote = 0;
static HWND g_hOutputLabel, g_hTargetRows;
static std::vector<HWND> g_connectionControls;
static int g_yTab = 0;
static int g_hIP = TARGET_ROW_H;
static const int g_hCmd = UI(52);
static int g_tabHeights[] = {UI(208), UI(160), UI(160), UI(240)};

// Forward declarations for tab helpers.
static void SwitchTab(int idx);
static void ShowControls(const std::vector<HWND>& controls, int showCmd);

// ==================== Encoding utils (same as sk2.cpp) ====================
static std::string WstringToGbk(const std::wstring& wstr) {
    if (wstr.empty()) return "";
    int bufSize = WideCharToMultiByte(CP_ACP, 0, wstr.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (bufSize <= 0) return "";
    std::string str(bufSize, 0);
    WideCharToMultiByte(CP_ACP, 0, wstr.c_str(), -1, &str[0], bufSize, nullptr, nullptr);
    str.pop_back();
    return str;
}

static std::wstring GbkToWstring(const std::string& str) {
    if (str.empty()) return L"";
    int bufSize = MultiByteToWideChar(CP_ACP, 0, str.c_str(), -1, nullptr, 0);
    if (bufSize <= 0) return L"";
    std::wstring wstr(bufSize, 0);
    MultiByteToWideChar(CP_ACP, 0, str.c_str(), -1, &wstr[0], bufSize);
    wstr.pop_back();
    return wstr;
}

static std::string getEditText(HWND hEdit) {
    int len = GetWindowTextLengthW(hEdit);
    if (len <= 0) return "";
    std::wstring buf(len + 1, 0);
    GetWindowTextW(hEdit, &buf[0], len + 1);
    buf.resize(len);
    return WstringToGbk(buf);
}

// Same as getEditText but yields UTF-8 (used for agent JSON payloads, whose
// wire protocol is UTF-8).
static std::string getEditTextUtf8(HWND hEdit) {
    int len = GetWindowTextLengthW(hEdit);
    if (len <= 0) return "";
    std::wstring buf(len + 1, 0);
    GetWindowTextW(hEdit, &buf[0], len + 1);
    buf.resize(len);
    if (buf.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, buf.c_str(), (int)buf.size(),
                                nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, buf.c_str(), (int)buf.size(), &out[0], n,
                        nullptr, nullptr);
    return out;
}

// Display decode for any byte soup coming from the network/console: strict
// UTF-8 first (agent replies, our own UTF-8 literals), GBK fallback (remote
// cmd.exe output on zh-CN Windows).
static std::wstring ToDisplayWide(const std::string& str) {
    if (str.empty()) return L"";
    int n8 = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                 str.data(), (int)str.size(), nullptr, 0);
    if (n8 > 0) {
        std::wstring w(n8, 0);
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                            str.data(), (int)str.size(), &w[0], n8);
        return w;
    }
    return GbkToWstring(str);
}

static void setEditText(HWND hEdit, const std::string& text) {
    SetWindowTextW(hEdit, GbkToWstring(text).c_str());
}

// ==================== Logging ====================
static void WriteLog(const std::string& message) {
    std::ofstream logFile("debug.log", std::ios::app);
    if (logFile.is_open()) {
        logFile << "[" << __TIME__ << "] " << message << std::endl;
        logFile.close();
    }
    OutputDebugStringA(("SeewoKiller: " + message + "\n").c_str());
}

// ==================== Button styling: accent map + hover tracking ====================
static bool IsAccentButton(int id) {
    switch (id) {
    case IDC_BTN_EXECUTE:
    case IDC_BTN_SCP_PUSH:
    case IDC_BTN_SCP_PULL:
    case IDC_BTN_SCP_RUN:
    case IDC_BTN_AGENT_DEPLOY:
    case IDC_BTN_AGENT_PING:
    case IDC_BTN_AGENT_SEND:
        return true;
    }
    return false;
}

static bool IsSuccessButton(int id) {
    return id == IDC_BTN_CTRL_UNLOCK;   // 一键解除用成功绿
}

static bool IsDangerButton(int id) {
    switch (id) {
    case IDC_BTN_CTRL_BSOD:
    case IDC_BTN_CTRL_LOCK:
    case IDC_BTN_CTRL_BANNER:
    case IDC_BTN_CTRL_FSMSG:
    case IDC_BTN_CTRL_MSGLOOP:
    case IDC_BTN_CTRL_JIT:
    case IDC_BTN_CTRL_FLIP:
    case IDC_BTN_CTRL_SWAP:
        return true;
    }
    return false;
}

// Track hover/pressed state for owner-drawn buttons.
static LRESULT CALLBACK BtnSubclassProc(HWND hWnd, UINT msg, WPARAM wParam,
                                        LPARAM lParam, UINT_PTR uIdSubclass,
                                        DWORD_PTR) {
    switch (msg) {
    case WM_MOUSEMOVE: {
        if (!g_btnHover[hWnd]) {
            g_btnHover[hWnd] = true;
            InvalidateRect(hWnd, nullptr, TRUE);
        }
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hWnd, 0 };
        TrackMouseEvent(&tme);
        break;
    }
    case WM_MOUSELEAVE:
        g_btnHover[hWnd] = false;
        g_btnPress[hWnd] = false;
        InvalidateRect(hWnd, nullptr, TRUE);
        break;
    case WM_LBUTTONDOWN:
        g_btnPress[hWnd] = true;
        InvalidateRect(hWnd, nullptr, TRUE);
        break;
    case WM_LBUTTONUP:
        g_btnPress[hWnd] = false;
        InvalidateRect(hWnd, nullptr, TRUE);
        break;
    case WM_NCDESTROY:
        g_btnHover.erase(hWnd);
        g_btnPress.erase(hWnd);
        RemoveWindowSubclass(hWnd, BtnSubclassProc, uIdSubclass);
        break;
    }
    return DefSubclassProc(hWnd, msg, wParam, lParam);
}

static void MakeHoverButton(HWND h) {
    if (h) SetWindowSubclass(h, BtnSubclassProc, 0, 0);
}

// ==================== Modern field chrome ====================
// Anti-aliased rounded rectangle path (GDI+), corner radius = `radius`.
static void AddRoundRectPath(Gdiplus::GraphicsPath& path, float left, float top,
                             float right, float bottom, float radius) {
    float w = right - left, h = bottom - top;
    if (w <= 0.0f || h <= 0.0f) return;
    float d = radius * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    path.AddArc(left, top, d, d, 180.0f, 90.0f);
    path.AddArc(right - d, top, d, d, 270.0f, 90.0f);
    path.AddArc(right - d, bottom - d, d, d, 0.0f, 90.0f);
    path.AddArc(left, bottom - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

// Rounded rectangle filled with `fill` and outlined with `border`.
// Drawn through GDI+ with anti-aliasing so corners are silky, never jagged.
static void FillRoundRect(HDC hdc, const RECT& rc, int radius, COLORREF fill,
                          COLORREF border, int borderWidth = 1) {
    if (!hdc) return;
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    const float stroke = borderWidth > 0
        ? (float)(borderWidth * (UI_SCALE / 1.2)) : 0.0f;
    const float inset = stroke * 0.5f;
    Gdiplus::GraphicsPath path;
    AddRoundRectPath(path, (float)rc.left + inset, (float)rc.top + inset,
                     (float)rc.right - inset, (float)rc.bottom - inset, (float)radius);
    Gdiplus::SolidBrush brush(Gdiplus::Color(255, GetRValue(fill), GetGValue(fill), GetBValue(fill)));
    g.FillPath(&brush, &path);
    if (stroke > 0.0f) {
        Gdiplus::Pen pen(Gdiplus::Color(255, GetRValue(border), GetGValue(border), GetBValue(border)), stroke);
        g.DrawPath(&pen, &path);
    }
}

// Stroke-only anti-aliased rounded outline (used on top of native controls).
static void StrokeRoundRect(HDC hdc, const RECT& rc, int radius, COLORREF color, float stroke) {
    if (!hdc) return;
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    const float inset = stroke * 0.5f;
    Gdiplus::GraphicsPath path;
    AddRoundRectPath(path, (float)rc.left + inset, (float)rc.top + inset,
                     (float)rc.right - inset, (float)rc.bottom - inset, (float)radius);
    Gdiplus::Pen pen(Gdiplus::Color(255, GetRValue(color), GetGValue(color), GetBValue(color)), stroke);
    g.DrawPath(&pen, &path);
}

// EDIT fields keep their native client-area painting (text, selection,
// caret, IME) completely untouched. The rounded frame lives in the
// non-client band instead, so native partial repaints can never erase it.
static LRESULT CALLBACK FieldSubclassProc(HWND hWnd, UINT msg, WPARAM wParam,
                                          LPARAM lParam, UINT_PTR uIdSubclass,
                                          DWORD_PTR) {
    switch (msg) {
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        // Focus change only switches the frame color (non-client band).
        RedrawWindow(hWnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
        break;
    case WM_NCCALCSIZE: {
        // Reserve a transparent margin around the native edit client for the
        // rounded frame. All fields sit on white cards, matching CLR_INPUT_BG.
        const int m = UI(4);
        if (wParam) {
            auto* nc = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
            InflateRect(&nc->rgrc[0], -m, -m);
        } else if (lParam) {
            InflateRect(reinterpret_cast<RECT*>(lParam), -m, -m);
        }
        return 0;
    }
    case WM_NCPAINT: {
        HDC hdc = GetWindowDC(hWnd);
        if (hdc) {
            RECT rc;
            GetWindowRect(hWnd, &rc);
            const int w = rc.right - rc.left, h = rc.bottom - rc.top;
            RECT full = { 0, 0, w, h };
            // Fill the non-client band (and rounded-outside corners) with the
            // same white as the card background.
            HBRUSH bg = CreateSolidBrush(CLR_INPUT_BG);
            FillRect(hdc, &full, bg);
            DeleteObject(bg);
            const bool focused = (GetFocus() == hWnd);
            const float dpiMul = (float)(UI_SCALE / 1.2);
            StrokeRoundRect(hdc, full, UI(7),
                            focused ? CLR_FOCUS_RING : CLR_CARD_LINE,
                            (focused ? 3.0f : 2.0f) * dpiMul);
            ReleaseDC(hWnd, hdc);
        }
        return 0;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(hWnd, FieldSubclassProc, uIdSubclass);
        break;
    }
    return DefSubclassProc(hWnd, msg, wParam, lParam);
}

static void SetupField(HWND h, HFONT font, int hMargin = UI(10)) {
    if (!h) return;
    SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                 MAKELPARAM(hMargin, hMargin));
    SetWindowSubclass(h, FieldSubclassProc, 0, 0);
    // Borderless EDIT controls get no WM_NCCALCSIZE on their own; force a frame
    // recalculation so the non-client band (where our rounded frame lives) is
    // actually carved out of the native edit window.
    SetWindowPos(h, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

// ==================== Main window chrome painting ====================
// Deep-navy gradient header (logo tile + product title + subtitle + version
// pill) and the rounded white connection card underneath it.
static void PaintMainChrome(HWND hwnd, HDC hdc) {
    RECT cr;
    GetClientRect(hwnd, &cr);
    const int width = cr.right - cr.left;

    TRIVERTEX v[2];
    v[0].x = 0; v[0].y = 0;
    v[0].Red = (COLOR16)(GetRValue(CLR_HEADER) * 257);
    v[0].Green = (COLOR16)(GetGValue(CLR_HEADER) * 257);
    v[0].Blue = (COLOR16)(GetBValue(CLR_HEADER) * 257);
    v[0].Alpha = 0;
    v[1].x = width; v[1].y = HEADER_H;
    v[1].Red = (COLOR16)(GetRValue(CLR_HEADER_2) * 257);
    v[1].Green = (COLOR16)(GetGValue(CLR_HEADER_2) * 257);
    v[1].Blue = (COLOR16)(GetBValue(CLR_HEADER_2) * 257);
    v[1].Alpha = 0;
    GRADIENT_RECT gr = { 0, 1 };
    GradientFill(hdc, v, 2, &gr, 1, GRADIENT_FILL_RECT_H);

    // Bright accent hairline along the bottom of the header.
    RECT hair = { 0, HEADER_H - UI(1), width, HEADER_H };
    HBRUSH hb = CreateSolidBrush(CLR_HEADER_LINE);
    FillRect(hdc, &hair, hb);
    DeleteObject(hb);

    // Product title + subtitle (no SK logo tile; title starts at the left margin)
    SetBkMode(hdc, TRANSPARENT);
    const int tx = LAYOUT_MARGIN;
    HFONT oldFont = (HFONT)SelectObject(hdc, g_fontTitle);
    RECT titleRc = { tx, UI(11), width - UI(150), UI(11) + UI(34) };
    SetTextColor(hdc, RGB(255, 255, 255));
    DrawTextW(hdc, L"SeewoKiller-pro", -1, &titleRc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdc, oldFont);

    RECT subRc = { tx, UI(44), width - UI(150), UI(44) + UI(18) };
    oldFont = (HFONT)SelectObject(hdc, g_fontSmall);
    SetTextColor(hdc, CLR_HEADER_SUB);
    DrawTextW(hdc, L"设备管控中心  ·  批量命令 / 文件传输 / Agent 分发 / 实时管控", -1, &subRc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(hdc, oldFont);

    // Version pill on the right
    const int pw = UI(52), ph = UI(23);
    RECT pill = { width - LAYOUT_MARGIN - pw, (HEADER_H - ph) / 2,
                  width - LAYOUT_MARGIN, (HEADER_H - ph) / 2 + ph };
    FillRoundRect(hdc, pill, ph / 2, CLR_PILL_BG, CLR_PILL_LINE, 2);
    SetTextColor(hdc, CLR_PILL_TX);
    oldFont = (HFONT)SelectObject(hdc, g_fontBold);
    DrawTextW(hdc, L"v4", -1, &pill, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldFont);

    // Rounded white card behind the target-host + connection fields.
    if (g_yTab > 0) {
        RECT card = { LAYOUT_MARGIN - UI(8), HEADER_H + UI(8),
                      width - LAYOUT_MARGIN + UI(8), g_yTab - UI(9) };
        RECT shadow = card;
        OffsetRect(&shadow, 0, UI(2));
        FillRoundRect(hdc, shadow, UI(12), CLR_SHADOW, CLR_SHADOW, 1);
        FillRoundRect(hdc, card, UI(12), CLR_CARD, CLR_CARD_LINE, 2);
    }
}

// Output area: forward right-click to the parent so the context menu works.
static LRESULT CALLBACK OutputSubclassProc(HWND hWnd, UINT msg, WPARAM wParam,
                                           LPARAM lParam, UINT_PTR uIdSubclass,
                                           DWORD_PTR) {
    if (msg == WM_CONTEXTMENU) {
        SendMessageW(g_hMainWnd, WM_CONTEXTMENU, wParam, lParam);
        return 0;
    }
    LRESULT r = DefSubclassProc(hWnd, msg, wParam, lParam);
    if (msg == WM_PAINT) {
        HDC hdc = GetDC(hWnd);
        if (hdc) {
            RECT rc;
            GetClientRect(hWnd, &rc);
            StrokeRoundRect(hdc, rc, UI(8), CLR_CARD_LINE,
                            2.0f * (float)(UI_SCALE / 1.2));
            ReleaseDC(hWnd, hdc);
        }
    }
    return r;
}

// ==================== Tab helpers ====================
// 台账更新：按 IP 找行，无则插入；col0=IP, col1=主机名, col2=状态
static void AgentListUpsert(const std::string& ip, const std::string& hostUtf8,
                            const wchar_t* status) {
    if (!g_hAgentList) return;
    int row = -1;
    auto it = g_agentRows.find(ip);
    if (it != g_agentRows.end()) {
        row = it->second;
    } else {
        row = (int)SendMessageW(g_hAgentList, LVM_GETITEMCOUNT, 0, 0);
        LVITEMW lv = {};
        lv.mask = LVIF_TEXT;
        lv.iItem = row;
        std::wstring wip = ToDisplayWide(ip);
        lv.pszText = (LPWSTR)wip.c_str();
        SendMessageW(g_hAgentList, LVM_INSERTITEMW, 0, (LPARAM)&lv);
        g_agentRows[ip] = row;
    }
    std::wstring wh = ToDisplayWide(hostUtf8);
    LVITEMW lv = {};
    lv.iSubItem = 1;
    lv.pszText = (LPWSTR)wh.c_str();
    SendMessageW(g_hAgentList, LVM_SETITEMTEXTW, (WPARAM)row, (LPARAM)&lv);
    lv.iSubItem = 2;
    lv.pszText = (LPWSTR)status;
    SendMessageW(g_hAgentList, LVM_SETITEMTEXTW, (WPARAM)row, (LPARAM)&lv);
}

static void ShowControls(const std::vector<HWND>& controls, int showCmd) {
    for (HWND h : controls) {
        if (h) ShowWindow(h, showCmd);
    }
}

static void SwitchTab(int idx) {
    ShowControls(g_cmdTabControls, idx == 0 ? SW_SHOW : SW_HIDE);
    ShowControls(g_scpTabControls, idx == 1 ? SW_SHOW : SW_HIDE);
    ShowControls(g_agentTabControls, idx == 2 ? SW_SHOW : SW_HIDE);
    ShowControls(g_ctrlTabControls, idx == 3 ? SW_SHOW : SW_HIDE);
}

// Fully custom-painted tab strip: rounded pill tabs on the white page card.
// Native tab painting is bypassed so no classic separators or etched frame remain.
// The four pills share the full strip width equally.
static bool TabPillRect(HWND hWnd, int idx, RECT* out) {
    const int n = TabCtrl_GetItemCount(hWnd);
    if (n <= 0 || idx < 0 || idx >= n || !out) return false;
    RECT rcClient;
    GetClientRect(hWnd, &rcClient);
    const int padX = UI(3);
    const int gap = UI(3);
    const int top = UI(3);
    const int height = UI(28) - 2 * UI(3);
    const int total = rcClient.right - 2 * padX;
    const int w = (total - (n - 1) * gap) / n;
    out->left = padX + idx * (w + gap);
    out->right = out->left + w;
    out->top = top;
    out->bottom = top + height;
    return true;
}

static void DrawTabSurface(HWND hWnd, HDC hdc) {
    RECT rcClient;
    GetClientRect(hWnd, &rcClient);
    FillRect(hdc, &rcClient, g_brCard);
    const int n = TabCtrl_GetItemCount(hWnd);
    const int sel = TabCtrl_GetCurSel(hWnd);
    HFONT oldFont = (HFONT)SelectObject(hdc, g_fontBold);
    SetBkMode(hdc, TRANSPARENT);
    for (int i = 0; i < n; ++i) {
        RECT ri{};
        if (!TabPillRect(hWnd, i, &ri)) continue;
        const bool active = (i == sel);
        FillRoundRect(hdc, ri, UI(10),
                      active ? CLR_PRIMARY : CLR_TAB_IDLE,
                      active ? CLR_PRIMARY : CLR_TAB_EDGE, 2);
        WCHAR text[128] = {0};
        TCITEMW tci = { TCIF_TEXT };
        tci.pszText = text;
        tci.cchTextMax = 128;
        SendMessageW(hWnd, TCM_GETITEMW, (WPARAM)i, (LPARAM)&tci);
        SetTextColor(hdc, active ? RGB(255, 255, 255) : CLR_TEXT2);
        DrawTextW(hdc, text, -1, &ri,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    SelectObject(hdc, oldFont);
}

static LRESULT CALLBACK TabSubclassProc(HWND hWnd, UINT msg, WPARAM wParam,
                                          LPARAM lParam, UINT_PTR uIdSubclass,
                                          DWORD_PTR) {
    switch (msg) {
    case WM_ERASEBKGND: {
        return TRUE;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hWnd, &ps);
        DrawTabSurface(hWnd, hdc);
        EndPaint(hWnd, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: {
        DrawTabSurface(hWnd, (HDC)wParam);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        const int x = GET_X_LPARAM(lParam);
        const int n = TabCtrl_GetItemCount(hWnd);
        int hit = -1;
        for (int i = 0; i < n; ++i) {
            RECT r{};
            if (TabPillRect(hWnd, i, &r) && x >= r.left && x < r.right) {
                hit = i;
                break;
            }
        }
        if (hit >= 0 && hit != TabCtrl_GetCurSel(hWnd)) {
            TabCtrl_SetCurSel(hWnd, hit);
            InvalidateRect(hWnd, nullptr, TRUE);
            NMHDR nmh = { hWnd, (UINT_PTR)GetDlgCtrlID(hWnd), (UINT)TCN_SELCHANGE };
            SendMessageW(GetParent(hWnd), WM_NOTIFY, (WPARAM)nmh.idFrom, (LPARAM)&nmh);
        }
        return 0;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(hWnd, TabSubclassProc, uIdSubclass);
        break;
    }
    return DefSubclassProc(hWnd, msg, wParam, lParam);
}

// ==================== Agent / misc helpers ====================
static void AppendOutput(std::string text) {
    g_uiOutput.append(std::move(text));
}

static void ClearOutput() {
    g_uiOutput.clear();
    SetWindowTextW(g_hEditOutput, L"");
    SendMessageW(g_hProgress, PBM_SETPOS, 0, 0);
}

static COLORREF OutputColor(const std::string& text) {
    if (text.rfind("[+]", 0) == 0) return CLR_SUCCESS;
    if (text.rfind("[-]", 0) == 0) return CLR_DANGER;
    if (text.rfind("===", 0) == 0) return CLR_WARN;
    if (text.rfind("[\u56de\u6267]", 0) == 0) return CLR_PRIMARY_TX;
    return CLR_TEXT;
}

static void FlushOutputSlice() {
    auto slice = g_uiOutput.take();
    if (slice.progress) {
        SendMessageW(g_hProgress, PBM_SETPOS, *slice.progress, 0);
        if (*slice.progress >= 100 && !g_closing)
            SetWindowTextW(g_hBtnExecute, L"\u5f00\u59cb\u6267\u884c");
    }
    if (slice.lines.empty()) return;

    // Combine adjacent entries of the same color, without reordering any text.
    std::vector<std::pair<COLORREF, std::wstring>> runs;
    for (const auto& line : slice.lines) {
        const COLORREF color = OutputColor(line);
        if (runs.empty() || runs.back().first != color) runs.emplace_back(color, std::wstring{});
        runs.back().second += ToDisplayWide(line);
    }

    const HWND edit = g_hEditOutput;
    CHARRANGE selection{};
    POINT scroll{};
    SendMessageW(edit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    SendMessageW(edit, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
    SCROLLINFO si{};
    si.cbSize = sizeof(si);
    si.fMask = SIF_PAGE | SIF_POS | SIF_RANGE;
    const bool follow = selection.cpMin == selection.cpMax &&
        (!GetScrollInfo(edit, SB_VERT, &si) || si.nPos >= si.nMax - static_cast<int>(si.nPage) + 1);

    SendMessageW(edit, WM_SETREDRAW, FALSE, 0);
    SendMessageW(edit, EM_SETREADONLY, FALSE, 0);
    const LONG end = GetWindowTextLengthW(edit);
    CHARRANGE appendAt{end, end};
    SendMessageW(edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&appendAt));
    CHARFORMATW cf{};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_COLOR;
    for (const auto& [color, text] : runs) {
        cf.crTextColor = color;
        SendMessageW(edit, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&cf));
        SendMessageW(edit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
    }
    SendMessageW(edit, EM_SETREADONLY, TRUE, 0);
    if (follow) {
        SendMessageW(edit, EM_SCROLLCARET, 0, 0);
    } else {
        SendMessageW(edit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));
        SendMessageW(edit, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
    }
    SendMessageW(edit, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(edit, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
}

static std::string GetLocalIpForMulticast() {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return "0.0.0.0";
    sockaddr_in g{};
    g.sin_family = AF_INET;
    g.sin_addr.s_addr = inet_addr(SK_MCAST_GROUP);
    g.sin_port = htons(SK_MCAST_PORT);
    std::string ip = "0.0.0.0";
    if (connect(s, (sockaddr*)&g, sizeof(g)) == 0) {
        sockaddr_in me;
        int l = sizeof(me);
        if (getsockname(s, (sockaddr*)&me, &l) == 0)
            ip = inet_ntoa(me.sin_addr);
    }
    closesocket(s);
    return ip;
}

static std::string JsonEscStr(const std::string& in) {
    char buf[4096];
    if (sk_json_escape(in.c_str(), buf, sizeof(buf)) != 0) return "";
    return buf;
}

static std::string BuildScpRunCommand(const std::string& remoteFull) {
    std::string win = remoteFull;
    for (auto& c : win) if (c == '/') c = '\\';
    std::string tr = (win.find(' ') == std::string::npos) ? win : "\"" + win + "\"";
    return SK_OBF("schtasks /Create /F /TN SKRun /TR ") + tr +
           SK_OBF(" /SC ONCE /ST 00:00 /RL HIGHEST /IT & schtasks /Run /TN SKRun");
}

// ==================== Main Window Proc ====================
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        WriteLog("Window created");

        // === Fonts (all enlarged 1.2x together with the layout) ===
        g_fontNormal = CreateFontW(UI(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        g_fontBold = CreateFontW(UI(13), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        g_fontMono = CreateFontW(UI(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Consolas");
        g_fontSmall = CreateFontW(UI(11), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        g_fontTitle = CreateFontW(UI(20), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");

        // === Brushes ===
        g_brBg = CreateSolidBrush(CLR_BG);
        g_brCard = CreateSolidBrush(CLR_CARD);
        g_brInput = CreateSolidBrush(CLR_INPUT_BG);
        g_brBtn = CreateSolidBrush(CLR_BTN_BG);

        const int M = LAYOUT_MARGIN;
        RECT clientRc;
        GetClientRect(hwnd, &clientRc);
        const int W = clientRc.right - clientRc.left - 2 * M;  // usable width

        int y = HEADER_H + UI(12);

        g_cmdTabControls.clear();
        g_scpTabControls.clear();

        // === 目标主机 ===
        HWND hTargetLabel = CreateWindowW(L"STATIC", L"\u76ee\u6807\u4e3b\u673a",
            WS_VISIBLE | WS_CHILD, M, y + UI(4), TARGET_LABEL_W, UI(20), hwnd, nullptr,
            GetModuleHandle(nullptr), nullptr);
        SendMessage(hTargetLabel, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
        g_statusStatics.push_back(hTargetLabel);
        g_hEditIP = CreateWindowW(L"EDIT", L"172.16.20.6-12",
            WS_VISIBLE | WS_CHILD | ES_MULTILINE | WS_VSCROLL | ES_AUTOVSCROLL | ES_WANTRETURN,
            M + TARGET_LABEL_W, y, W - TARGET_LABEL_W - TARGET_BUTTON_W - UI(8), g_hIP,
            hwnd, (HMENU)IDC_EDIT_IP, GetModuleHandle(nullptr), nullptr);
        SetupField(g_hEditIP, g_fontMono);
        g_hTargetRows = CreateWindowW(L"BUTTON", L"\u591a\u884c\u8f93\u5165",
            WS_VISIBLE | WS_CHILD | BS_OWNERDRAW, M + W - TARGET_BUTTON_W, y,
            TARGET_BUTTON_W, TARGET_ROW_H, hwnd, (HMENU)IDC_BTN_TARGET_ROWS,
            GetModuleHandle(nullptr), nullptr);
        MakeHoverButton(g_hTargetRows);
        g_yIP = y;
        y += g_hIP + UI(8);

        // === 连接配置 ===
        {
            HWND hLbl;
            auto fieldLabel = [&](int col, const wchar_t* text) {
                hLbl = CreateWindowW(L"STATIC", text, WS_VISIBLE | WS_CHILD,
                    M + UI(col), y, UI(120), UI(20), hwnd, nullptr, GetModuleHandle(nullptr), nullptr);
                SendMessage(hLbl, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
                g_connectionControls.push_back(hLbl);
                g_statusStatics.push_back(hLbl);
            };
            fieldLabel(0,   L"\u7528\u6237\u540d");
            fieldLabel(140, L"\u7ba1\u7406\u5458\u5bc6\u7801");
            fieldLabel(290, L"\u5ef6\u8fdf(\u79d2)");
            fieldLabel(400, L"\u5faa\u73af\u95f4\u9694(\u79d2)");
            y += UI(20);

            g_hEditUser = CreateWindowW(L"EDIT", L"seewo",
                WS_VISIBLE | WS_CHILD | ES_LEFT,
                M + UI(0), y, UI(130), LAYOUT_INPUT_H, hwnd, (HMENU)IDC_EDIT_USER,
                GetModuleHandle(nullptr), nullptr);
            SetupField(g_hEditUser, g_fontNormal);
            g_hEditPassword = CreateWindowW(L"EDIT", L"",
                WS_VISIBLE | WS_CHILD | ES_LEFT | ES_PASSWORD,
                M + UI(140), y, UI(130), LAYOUT_INPUT_H, hwnd, (HMENU)IDC_EDIT_PASSWORD,
                GetModuleHandle(nullptr), nullptr);
            SetupField(g_hEditPassword, g_fontNormal);
            g_hEditDelay = CreateWindowW(L"EDIT", L"0",
                WS_VISIBLE | WS_CHILD | ES_LEFT | ES_NUMBER,
                M + UI(290), y, UI(80), LAYOUT_INPUT_H, hwnd, (HMENU)IDC_EDIT_DELAY,
                GetModuleHandle(nullptr), nullptr);
            SetupField(g_hEditDelay, g_fontNormal);
            g_hEditLoopInt = CreateWindowW(L"EDIT", L"60",
                WS_VISIBLE | WS_CHILD | ES_LEFT | ES_NUMBER,
                M + UI(400), y, UI(90), LAYOUT_INPUT_H, hwnd, (HMENU)IDC_EDIT_LOOP_INT,
                GetModuleHandle(nullptr), nullptr);
            SetupField(g_hEditLoopInt, g_fontNormal);
            g_hChkLoop = CreateWindowW(L"BUTTON", L"\u5faa\u73af\u6267\u884c",
                WS_VISIBLE | WS_CHILD | BS_OWNERDRAW,
                M + UI(520), y + UI(5), UI(110), UI(22), hwnd, (HMENU)IDC_CHK_LOOP,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(g_hChkLoop, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            MakeHoverButton(g_hChkLoop);
            g_connectionControls.insert(g_connectionControls.end(),
                {g_hEditUser, g_hEditPassword, g_hEditDelay, g_hEditLoopInt, g_hChkLoop});
        }
        y += LAYOUT_INPUT_H + UI(12);

        // === Mode Tab Control ===
        g_yTab = y;
        g_hTab = CreateWindowW(WC_TABCONTROLW, L"",
            WS_VISIBLE | WS_CHILD | TCS_OWNERDRAWFIXED | TCS_TABS,
            M, y, W, g_tabHeights[0], hwnd, (HMENU)IDC_TAB_MAIN, GetModuleHandle(nullptr), nullptr);
        SendMessage(g_hTab, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
        TabCtrl_SetItemSize(g_hTab, (W - UI(8)) / 4, UI(28));
        SetWindowSubclass(g_hTab, TabSubclassProc, 0, 0);

        // Use the explicit Unicode message to avoid ANSI/Unicode macro confusion.
        TCITEMW tci = { TCIF_TEXT };
        tci.pszText = (LPWSTR)L"\u547d\u4ee4\u6267\u884c";
        SendMessageW(g_hTab, TCM_INSERTITEMW, 0, (LPARAM)&tci);
        tci.pszText = (LPWSTR)L"\u6587\u4ef6\u4f20\u8f93";
        SendMessageW(g_hTab, TCM_INSERTITEMW, 1, (LPARAM)&tci);
        tci.pszText = (LPWSTR)L"Agent\u5206\u53d1";
        SendMessageW(g_hTab, TCM_INSERTITEMW, 2, (LPARAM)&tci);
        tci.pszText = (LPWSTR)L"\u7ba1\u63a7";
        SendMessageW(g_hTab, TCM_INSERTITEMW, 3, (LPARAM)&tci);

        // Compute tab content area in parent coordinates.
        RECT tcRc;
        GetClientRect(g_hTab, &tcRc);
        TabCtrl_AdjustRect(g_hTab, FALSE, &tcRc);
        int contentX = M + tcRc.left;
        int contentY = y + tcRc.top;
        int contentW = tcRc.right - tcRc.left;
        int cx = contentX;
        int cy = contentY;

        // === Command Tab Content ===
        {
            HWND hLbl = CreateWindowW(L"STATIC", L"\u5feb\u6377\u547d\u4ee4\uff08\u63d2\u4ef6\uff09",
                WS_VISIBLE | WS_CHILD, cx, cy, contentW, UI(22), hwnd, nullptr,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(hLbl, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
            g_cmdTabControls.push_back(hLbl);
            cy += UI(24);

            const int buttonsPerRow = 5;
            const int hGap = UI(8);
            const int btnW = (contentW - (buttonsPerRow - 1) * hGap) / buttonsPerRow;
            const int btnH = UI(28);
            int x = cx;
            for (size_t i = 0; i < g_plugins.size(); ++i) {
                if (i > 0 && i % (size_t)buttonsPerRow == 0) {
                    x = cx;
                    cy += btnH + UI(8);
                }
                const std::wstring label = g_plugins[i].displayW();
                HWND hBtn = CreateWindowW(L"BUTTON", label.c_str(),
                    WS_VISIBLE | WS_CHILD | BS_OWNERDRAW,
                    x, cy, btnW, btnH, hwnd, (HMENU)(PLUGIN_BTN_BASE + i),
                    GetModuleHandle(nullptr), nullptr);
                MakeHoverButton(hBtn);
                g_cmdTabControls.push_back(hBtn);
                x += btnW + hGap;
            }
            cy += g_plugins.empty() ? 0 : btnH + UI(8);

            hLbl = CreateWindowW(L"STATIC", L"\u81ea\u5b9a\u4e49\u547d\u4ee4",
                WS_VISIBLE | WS_CHILD, cx, cy, contentW, UI(22), hwnd, nullptr,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(hLbl, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
            g_cmdTabControls.push_back(hLbl);
            cy += UI(24);

            g_hEditCommand = CreateWindowW(L"EDIT", L"whoami",
                WS_VISIBLE | WS_CHILD | ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL | WS_VSCROLL,
                cx, cy, contentW - UI(118), g_hCmd, hwnd, (HMENU)IDC_EDIT_COMMAND,
                GetModuleHandle(nullptr), nullptr);
            SetupField(g_hEditCommand, g_fontMono);
            g_cmdTabControls.push_back(g_hEditCommand);
            g_yCmd = cy;
            g_hBtnExecute = CreateWindowW(L"BUTTON", L"\u5f00\u59cb\u6267\u884c",
                WS_VISIBLE | WS_CHILD | BS_OWNERDRAW,
                cx + contentW - UI(110), cy, UI(110), g_hCmd, hwnd, (HMENU)IDC_BTN_EXECUTE,
                GetModuleHandle(nullptr), nullptr);
            MakeHoverButton(g_hBtnExecute);
            g_cmdTabControls.push_back(g_hBtnExecute);
            g_tabHeights[0] = cy + g_hCmd - g_yTab + UI(8);
        }

        // === SCP Tab Content (initially hidden) ===
        {
            HWND hLbl;
            // 本地路径 row
            hLbl = CreateWindowW(L"STATIC", L"\u672c\u5730\u8def\u5f84",
                WS_VISIBLE | WS_CHILD, cx, contentY + UI(6), UI(120), UI(20),
                hwnd, nullptr, GetModuleHandle(nullptr), nullptr);
            SendMessage(hLbl, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            g_scpTabControls.push_back(hLbl);

            int scy = contentY + UI(26);
            g_hEditScpLocal = CreateWindowW(L"EDIT", L"",
                WS_VISIBLE | WS_CHILD | ES_LEFT | ES_AUTOHSCROLL,
                cx, scy, contentW - UI(98), LAYOUT_INPUT_H, hwnd, (HMENU)IDC_EDIT_SCP_LOCAL,
                GetModuleHandle(nullptr), nullptr);
            SetupField(g_hEditScpLocal, g_fontNormal);
            g_scpTabControls.push_back(g_hEditScpLocal);
            g_yScpLocal = scy;
            g_hBtnScpBrowse = CreateWindowW(L"BUTTON", L"\u6d4f\u89c8...",
                WS_VISIBLE | WS_CHILD | BS_OWNERDRAW,
                cx + contentW - UI(90), scy, UI(90), LAYOUT_INPUT_H, hwnd, (HMENU)IDC_BTN_SCP_BROWSE,
                GetModuleHandle(nullptr), nullptr);
            MakeHoverButton(g_hBtnScpBrowse);
            g_scpTabControls.push_back(g_hBtnScpBrowse);

            scy += LAYOUT_INPUT_H + UI(12);
            hLbl = CreateWindowW(L"STATIC", L"\u8fdc\u7a0b\u8def\u5f84",
                WS_VISIBLE | WS_CHILD, cx, scy, UI(120), UI(20), hwnd, nullptr,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(hLbl, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            g_scpTabControls.push_back(hLbl);

            scy += UI(24);
            g_hEditScpRemote = CreateWindowW(L"EDIT", L"C:/Users/seewo/Desktop/",
                WS_VISIBLE | WS_CHILD | ES_LEFT | ES_AUTOHSCROLL,
                cx, scy, contentW - UI(310), LAYOUT_INPUT_H, hwnd, (HMENU)IDC_EDIT_SCP_REMOTE,
                GetModuleHandle(nullptr), nullptr);
            SetupField(g_hEditScpRemote, g_fontNormal);
            g_scpTabControls.push_back(g_hEditScpRemote);
            g_yScpRemote = scy;
            g_hBtnScpPush = CreateWindowW(L"BUTTON", L"\u4e0a\u4f20\u5230\u5168\u90e8",
                WS_VISIBLE | WS_CHILD | BS_OWNERDRAW,
                cx + contentW - UI(306), scy, UI(90), LAYOUT_INPUT_H, hwnd, (HMENU)IDC_BTN_SCP_PUSH,
                GetModuleHandle(nullptr), nullptr);
            MakeHoverButton(g_hBtnScpPush);
            g_scpTabControls.push_back(g_hBtnScpPush);
            g_hBtnScpPull = CreateWindowW(L"BUTTON", L"\u4ece\u9996\u53f0\u62c9\u53d6",
                WS_VISIBLE | WS_CHILD | BS_OWNERDRAW,
                cx + contentW - UI(206), scy, UI(90), LAYOUT_INPUT_H, hwnd, (HMENU)IDC_BTN_SCP_PULL,
                GetModuleHandle(nullptr), nullptr);
            MakeHoverButton(g_hBtnScpPull);
            g_scpTabControls.push_back(g_hBtnScpPull);
            g_hBtnScpRun = CreateWindowW(L"BUTTON", L"\u4e0a\u4f20\u5e76\u8fd0\u884c",
                WS_VISIBLE | WS_CHILD | BS_OWNERDRAW,
                cx + contentW - UI(106), scy, UI(100), LAYOUT_INPUT_H, hwnd, (HMENU)IDC_BTN_SCP_RUN,
                GetModuleHandle(nullptr), nullptr);
            MakeHoverButton(g_hBtnScpRun);
            g_scpTabControls.push_back(g_hBtnScpRun);

            scy += LAYOUT_INPUT_H + UI(8);
            hLbl = CreateWindowW(L"STATIC", L"\u62c9\u53d6\uff1a\u4efb\u610f\u4e00\u53f0\u6210\u529f\u5373\u505c\u6b62",
                WS_VISIBLE | WS_CHILD, cx, scy, contentW, UI(18), hwnd, nullptr,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(hLbl, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
            g_scpTabControls.push_back(hLbl);
            g_tabHeights[1] = scy + UI(26) - g_yTab;
        }

        // === Agent Tab Content (initially hidden) ===
        {
            g_yAgentRow = contentY;
            int ay = contentY + UI(6);
            g_hBtnAgentDeploy = CreateWindowW(L"BUTTON", L"\u4e00\u952e\u90e8\u7f72\u5230\u5168\u90e8",
                WS_VISIBLE | WS_CHILD | BS_OWNERDRAW,
                cx, ay, UI(150), UI(34), hwnd, (HMENU)IDC_BTN_AGENT_DEPLOY,
                GetModuleHandle(nullptr), nullptr);
            MakeHoverButton(g_hBtnAgentDeploy);
            g_agentTabControls.push_back(g_hBtnAgentDeploy);

            g_hLblAgentOnline = CreateWindowW(L"STATIC", L"\u5728\u7ebf: --",
                WS_VISIBLE | WS_CHILD, cx + UI(170), ay + UI(8), UI(120), UI(20), hwnd, nullptr,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(g_hLblAgentOnline, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
            g_accentStatics.push_back(g_hLblAgentOnline);
            g_agentTabControls.push_back(g_hLblAgentOnline);

            g_hBtnAgentPing = CreateWindowW(L"BUTTON", L"\u5237\u65b0\u5728\u7ebf",
                WS_VISIBLE | WS_CHILD | BS_OWNERDRAW,
                cx + UI(300), ay, UI(100), UI(30), hwnd, (HMENU)IDC_BTN_AGENT_PING,
                GetModuleHandle(nullptr), nullptr);
            MakeHoverButton(g_hBtnAgentPing);
            g_agentTabControls.push_back(g_hBtnAgentPing);

            ay = contentY + UI(50);
            HWND hLbl = CreateWindowW(L"STATIC", L"\u52a8\u4f5c",
                WS_VISIBLE | WS_CHILD, cx, ay + UI(6), UI(42), UI(20), hwnd, nullptr,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(hLbl, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            g_agentTabControls.push_back(hLbl);

            g_hCmbAgentAction = CreateWindowW(L"COMBOBOX", nullptr,
                WS_VISIBLE | WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL,
                cx + UI(46), ay, UI(150), UI(300), hwnd, (HMENU)IDC_CMB_AGENT_ACTION,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(g_hCmbAgentAction, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            {
                const wchar_t* items[] = {
                    L"exec \u6267\u884c\u547d\u4ee4",
                    L"exec_wait \u53d6\u7ed3\u679c",
                    L"killgames \u6740\u6e38\u620f",
                    L"killproc \u6740\u8fdb\u7a0b",
                    L"msg \u5f39\u516c\u544a",
                    L"open_url \u5f00\u7f51\u9875",
                    L"power \u5173\u673a",
                    L"power \u91cd\u542f",
                    L"power \u6ce8\u9500",
                    L"power \u9501\u5c4f",
                    L"isolate \u7f51\u7edc\u9694\u79bb",
                    L"unisolate \u89e3\u9664\u9694\u79bb",
                    L"exit \u5173\u95edagent"
                };
                for (const wchar_t* it : items)
                    SendMessageW(g_hCmbAgentAction, CB_ADDSTRING, 0, (LPARAM)it);
                SendMessageW(g_hCmbAgentAction, CB_SETCURSEL, 0, 0);
            }
            g_agentTabControls.push_back(g_hCmbAgentAction);

            hLbl = CreateWindowW(L"STATIC", L"\u53c2\u6570",
                WS_VISIBLE | WS_CHILD, cx + UI(206), ay + UI(6), UI(40), UI(20), hwnd, nullptr,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(hLbl, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            g_agentTabControls.push_back(hLbl);

            g_hEditAgentParam = CreateWindowW(L"EDIT", L"notepad.exe",
                WS_VISIBLE | WS_CHILD | ES_LEFT | ES_AUTOHSCROLL,
                cx + UI(250), ay, contentW - UI(332), LAYOUT_INPUT_H, hwnd, (HMENU)IDC_EDIT_AGENT_PARAM,
                GetModuleHandle(nullptr), nullptr);
            SetupField(g_hEditAgentParam, g_fontMono);
            g_agentTabControls.push_back(g_hEditAgentParam);

            g_hBtnAgentSend = CreateWindowW(L"BUTTON", L"\u53d1\u9001",
                WS_VISIBLE | WS_CHILD | BS_OWNERDRAW,
                cx + contentW - UI(74), ay, UI(74), LAYOUT_INPUT_H, hwnd, (HMENU)IDC_BTN_AGENT_SEND,
                GetModuleHandle(nullptr), nullptr);
            MakeHoverButton(g_hBtnAgentSend);
            g_agentTabControls.push_back(g_hBtnAgentSend);

            hLbl = CreateWindowW(L"STATIC",
                L"\u53c2\u6570: exec/exec_wait=\u547d\u4ee4, msg=\u6587\u5b57, open_url=\u7f51\u5740, killproc=\u8fdb\u7a0b\u540d(\u5206\u53f7\u5206\u9694), \u5176\u4f59\u7559\u7a7a;\r\n"
                L"\u6240\u6709\u52a8\u4f5c\u4ec5\u5bf9\u4e0a\u65b9IP\u8303\u56f4\u5185\u7684\u4e3b\u673a\u751f\u6548, \u56de\u6267\u663e\u793a\u5728\u4e0b\u65b9\u8f93\u51fa\u533a",
                WS_VISIBLE | WS_CHILD, cx, contentY + UI(92), contentW, UI(42), hwnd, nullptr,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(hLbl, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
            g_agentTabControls.push_back(hLbl);
            g_tabHeights[2] = contentY + UI(142) - g_yTab;
        }

        // === 管控 Tab Content (恐吓按钮阵列 + 机器台账, initially hidden) ===
        {
            HWND hLbl = CreateWindowW(L"STATIC", L"\u6587\u5b57",
                WS_VISIBLE | WS_CHILD, cx, contentY + UI(8), UI(42), UI(20), hwnd, nullptr,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(hLbl, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            g_ctrlTabControls.push_back(hLbl);

            g_hEditCtrlText = CreateWindowW(L"EDIT", L"\u8bf7\u8ba4\u771f\u542c\u8bb2",
                WS_VISIBLE | WS_CHILD | ES_LEFT | ES_AUTOHSCROLL,
                cx + UI(46), contentY, contentW - UI(46), LAYOUT_INPUT_H, hwnd,
                (HMENU)IDC_EDIT_CTRL_TEXT, GetModuleHandle(nullptr), nullptr);
            SetupField(g_hEditCtrlText, g_fontMono);
            g_ctrlTabControls.push_back(g_hEditCtrlText);

            const wchar_t* btns[] = {
                L"\u5047\u84dd\u5c4f", L"\u9501\u952e\u9f20", L"\u6eda\u52a8\u5b57\u5e55",
                L"\u5168\u5c4f\u5927\u5b57", L"\u5f39\u7a97\u8f70\u70b8",
                L"\u6296\u9f20\u6807", L"\u5012\u7f6e\u5c4f\u5e55",
                L"\u4e92\u6362\u9f20\u6807", L"\u5168\u90e8\u89e3\u9664"
            };
            const int ids[] = { IDC_BTN_CTRL_BSOD, IDC_BTN_CTRL_LOCK, IDC_BTN_CTRL_BANNER,
                                IDC_BTN_CTRL_FSMSG, IDC_BTN_CTRL_MSGLOOP, IDC_BTN_CTRL_JIT,
                                IDC_BTN_CTRL_FLIP, IDC_BTN_CTRL_SWAP, IDC_BTN_CTRL_UNLOCK };
            int bw = (contentW - 4 * UI(8)) / 5;
            for (int i = 0; i < 9; ++i) {
                int row = i / 5, col = i % 5;
                g_hBtnCtrl[i] = CreateWindowW(L"BUTTON", btns[i],
                    WS_VISIBLE | WS_CHILD | BS_OWNERDRAW,
                    cx + col * (bw + UI(8)), contentY + UI(36) + row * UI(34), bw, UI(30),
                    hwnd, (HMENU)(INT_PTR)ids[i], GetModuleHandle(nullptr), nullptr);
                MakeHoverButton(g_hBtnCtrl[i]);
                g_ctrlTabControls.push_back(g_hBtnCtrl[i]);
            }

            hLbl = CreateWindowW(L"STATIC", L"\u5728\u7ebf\u673a\u5668\u53f0\u8d26",
                WS_VISIBLE | WS_CHILD, cx, contentY + UI(104), contentW, UI(18), hwnd, nullptr,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(hLbl, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
            g_accentStatics.push_back(hLbl);
            g_ctrlTabControls.push_back(hLbl);

            // 台账：回执落表，未回执标离线
            g_hAgentList = CreateWindowExW(0, WC_LISTVIEWW, L"",
                WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_NOSORTHEADER | LVS_SHOWSELALWAYS,
                cx, contentY + UI(124), contentW, CTRL_LIST_H, hwnd,
                (HMENU)IDC_LIST_AGENT, GetModuleHandle(nullptr), nullptr);
            SendMessageW(g_hAgentList, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            SendMessageW(g_hAgentList, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
                         LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
            SendMessageW(g_hAgentList, LVM_SETBKCOLOR, 0, CLR_CARD);
            SendMessageW(g_hAgentList, LVM_SETTEXTBKCOLOR, 0, CLR_CARD);
            SendMessageW(g_hAgentList, LVM_SETTEXTCOLOR, 0, CLR_TEXT);
            {
                LVCOLUMNW lc = {};
                lc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
                const wchar_t* cols[] = { L"IP", L"\u4e3b\u673a\u540d", L"\u72b6\u6001" };
                const int wds[] = { UI(130), UI(160), UI(90) };
                for (int i = 0; i < 3; ++i) {
                    lc.iSubItem = i; lc.pszText = (LPWSTR)cols[i]; lc.cx = wds[i];
                    SendMessageW(g_hAgentList, LVM_INSERTCOLUMNW, (WPARAM)i, (LPARAM)&lc);
                }
            }
            g_hAgentHeader = (HWND)SendMessageW(g_hAgentList, LVM_GETHEADER, 0, 0);
            if (g_hAgentHeader) SendMessageW(g_hAgentHeader, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
            g_ctrlTabControls.push_back(g_hAgentList);
            g_tabHeights[3] = contentY + UI(124) + CTRL_LIST_H + UI(8) - g_yTab;
        }

        // Show the active tab, hide the other.
        TabCtrl_SetCurSel(g_hTab, 0);
        SwitchTab(0);

        // Output and footer follow the selected tab; WM_SIZE positions them.
        g_hProgress = CreateWindow(PROGRESS_CLASS, nullptr,
            WS_VISIBLE | WS_CHILD | PBS_SMOOTH,
            M, y, UI(120), UI(8), hwnd, (HMENU)IDC_PROGRESS, GetModuleHandle(nullptr), nullptr);
        SendMessage(g_hProgress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
        SendMessage(g_hProgress, PBM_SETBARCOLOR, 0, CLR_PRIMARY);
        SendMessage(g_hProgress, PBM_SETBKCOLOR, 0, CLR_TRACK);
        // === 执行输出 (RichEdit: colored per-line log) ===
        g_hOutputLabel = CreateWindowW(L"STATIC", L"\u6267\u884c\u8f93\u51fa",
            WS_VISIBLE | WS_CHILD, M, y, UI(120), UI(20), hwnd, nullptr, GetModuleHandle(nullptr), nullptr);
        SendMessage(g_hOutputLabel, WM_SETFONT, (WPARAM)g_fontBold, TRUE);
        g_statusStatics.push_back(g_hOutputLabel);
        LoadLibraryW(L"msftedit.dll");   // RICHEDIT50W provider
        g_hEditOutput = CreateWindowW(MSFTEDIT_CLASS, L"",
            WS_VISIBLE | WS_CHILD | ES_MULTILINE | WS_VSCROLL | ES_AUTOVSCROLL | ES_READONLY,
            M, y, W, UI(180), hwnd, (HMENU)IDC_EDIT_OUTPUT, GetModuleHandle(nullptr), nullptr);
        // RichEdit ignores the window name at creation, set text explicitly.
        SetWindowTextW(g_hEditOutput, L"\u5c31\u7eea\u3002\r\n");
        SetWindowSubclass(g_hEditOutput, OutputSubclassProc, 0, 0);
        SendMessage(g_hEditOutput, EM_SETBKCOLOR, 0, CLR_INPUT_BG);
        SendMessage(g_hEditOutput, EM_EXLIMITTEXT, 0, 0x7FFFFFF0);
        {
            CHARFORMATW cf = {};
            cf.cbSize = sizeof(cf);
            cf.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_BOLD;
            cf.dwEffects = 0;
            // RichEdit twips are absolute physical units (1/1440 inch), so this
            // must NOT be multiplied by the DPI factor. Console output is set
            // clearly smaller than the already-reduced main UI:
            // 150 twips = 7.5pt (20px @ 192 DPI).
            cf.yHeight = 150;
            cf.crTextColor = CLR_TEXT;
            wcscpy_s(cf.szFaceName, LF_FACESIZE, L"Consolas");
            cf.bPitchAndFamily = FIXED_PITCH | FF_MODERN;
            SendMessageW(g_hEditOutput, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&cf);
        }

        // === Status bar ===
        {
            g_hStatusL = CreateWindowW(L"STATIC", L"",
                WS_VISIBLE | WS_CHILD, M, 10, UI(420), UI(22), hwnd, (HMENU)IDC_STATUS_L,
                GetModuleHandle(nullptr), nullptr);
            SendMessage(g_hStatusL, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
            g_statusStatics.push_back(g_hStatusL);
            std::string st = "\u672c\u673a: " + g_localIp + "    \u5728\u7ebf: --";
            SetWindowTextW(g_hStatusL, ToDisplayWide(st).c_str());
        }

        SendMessageW(hwnd, WM_SIZE, 0, 0);
        if (!SetTimer(hwnd, UI_OUTPUT_TIMER, UI_OUTPUT_INTERVAL_MS, nullptr)) return -1;
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        PaintMainChrome(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DRAWITEM: {
        LPDRAWITEMSTRUCT pDraw = (LPDRAWITEMSTRUCT)lParam;

        // Owner-drawn Tab Control: rounded pill segments, active = royal blue.
        if (pDraw->CtlType == ODT_TAB) {
            int idx = (int)pDraw->itemID;
            bool active = (idx == (int)SendMessageW(pDraw->hwndItem, TCM_GETCURSEL, 0, 0));
            RECT rcItem = pDraw->rcItem;
            InflateRect(&rcItem, -UI(2), -UI(3));
            FillRoundRect(pDraw->hDC, rcItem, UI(10),
                          active ? CLR_PRIMARY : CLR_TAB_IDLE,
                          active ? CLR_PRIMARY : CLR_TAB_EDGE, 2);

            WCHAR text[128] = {0};
            TCITEMW tci = { TCIF_TEXT };
            tci.pszText = text;
            tci.cchTextMax = 128;
            SendMessageW(pDraw->hwndItem, TCM_GETITEMW, idx, (LPARAM)&tci);
            SetBkMode(pDraw->hDC, TRANSPARENT);
            SetTextColor(pDraw->hDC, active ? RGB(255, 255, 255) : CLR_TEXT2);
            HFONT hOldFont = (HFONT)SelectObject(pDraw->hDC, g_fontBold);
            DrawTextW(pDraw->hDC, text, -1, &rcItem,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(pDraw->hDC, hOldFont);
            return TRUE;
        }

        if (pDraw->CtlType != ODT_BUTTON) return 0;

        int id = (int)pDraw->CtlID;
        HWND hBtn = pDraw->hwndItem;
        bool hover = g_btnHover[hBtn];
        bool press = g_btnPress[hBtn];
        bool disabled = (pDraw->itemState & ODS_DISABLED) != 0;

        // Custom-drawn checkbox: rounded accent box + tick + label.
        if (id == IDC_CHK_LOOP) {
            RECT r = pDraw->rcItem;
            HBRUSH hb = CreateSolidBrush(CLR_CARD);
            FillRect(pDraw->hDC, &r, hb);
            DeleteObject(hb);
            const bool checked = g_loopChecked;
            const int box = UI(18);
            RECT br = { r.left, (r.top + r.bottom - box) / 2,
                        r.left + box, (r.top + r.bottom - box) / 2 + box };
            if (checked)
                FillRoundRect(pDraw->hDC, br, UI(5), CLR_PRIMARY, CLR_PRIMARY, 2);
            else
                FillRoundRect(pDraw->hDC, br, UI(5), CLR_CARD,
                              hover ? CLR_PRIMARY : CLR_MUTED, 2);
            if (checked) {
                HPEN pen = CreatePen(PS_SOLID, UI(2), RGB(255, 255, 255));
                HPEN oldPen = (HPEN)SelectObject(pDraw->hDC, pen);
                int x0 = br.left, y0 = br.top;
                MoveToEx(pDraw->hDC, x0 + box * 22 / 100, y0 + box * 52 / 100, nullptr);
                LineTo(pDraw->hDC, x0 + box * 42 / 100, y0 + box * 72 / 100);
                LineTo(pDraw->hDC, x0 + box * 78 / 100, y0 + box * 30 / 100);
                SelectObject(pDraw->hDC, oldPen);
                DeleteObject(pen);
            }
            WCHAR ctext[100];
            GetWindowTextW(hBtn, ctext, 100);
            RECT tr = r;
            tr.left = br.right + UI(9);
            SetBkMode(pDraw->hDC, TRANSPARENT);
            SetTextColor(pDraw->hDC, CLR_TEXT);
            HFONT oldChkFont = (HFONT)SelectObject(pDraw->hDC, g_fontNormal);
            DrawTextW(pDraw->hDC, ctext, -1, &tr,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(pDraw->hDC, oldChkFont);
            return TRUE;
        }

        COLORREF bgColor, borderColor, textColor;
        if (disabled) {
            bgColor = CLR_TAB_IDLE;
            borderColor = CLR_TAB_EDGE;
            textColor = CLR_MUTED;
        } else if (IsAccentButton(id)) {
            bgColor = press ? CLR_PRIMARY_PR : hover ? CLR_PRIMARY_HV : CLR_PRIMARY;
            borderColor = bgColor;
            textColor = RGB(255, 255, 255);
        } else if (IsSuccessButton(id)) {
            bgColor = press ? CLR_SUCCESS_PR_BG : hover ? CLR_SUCCESS_HV_BG : CLR_SUCCESS_BG;
            borderColor = hover ? CLR_SUCCESS_HV_LN : CLR_SUCCESS_LN;
            textColor = CLR_SUCCESS_TX;
        } else if (IsDangerButton(id)) {
            bgColor = press ? CLR_DANGER_PR_BG : hover ? CLR_DANGER_BG : CLR_CARD;
            borderColor = hover ? CLR_DANGER_HV_LN : CLR_DANGER_LN;
            textColor = press ? CLR_DANGER_PR_TX : CLR_DANGER_TX;
        } else {
            bgColor = press ? CLR_BTN_PRESS : hover ? CLR_BTN_HOVER : CLR_BTN_BG;
            borderColor = hover ? CLR_MUTED : CLR_CARD_LINE;
            textColor = CLR_TEXT;
        }

        RECT rcBtn = pDraw->rcItem;
        FillRoundRect(pDraw->hDC, rcBtn, UI(8), bgColor, borderColor, 2);

        WCHAR text[100];
        GetWindowTextW(pDraw->hwndItem, text, 100);
        SetBkMode(pDraw->hDC, TRANSPARENT);
        SetTextColor(pDraw->hDC, textColor);
        HFONT hOldFont = (HFONT)SelectObject(pDraw->hDC, g_fontBold);
        DrawTextW(pDraw->hDC, text, -1, &rcBtn,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(pDraw->hDC, hOldFont);

        return TRUE;
    }

    case WM_NOTIFY: {
        LPNMHDR nmhdr = (LPNMHDR)lParam;
        // 台账表头暗色（header 默认绘制吃 SetBk/SetText 色）
        if (nmhdr->hwndFrom == g_hAgentHeader && nmhdr->code == NM_CUSTOMDRAW) {
            LPNMCUSTOMDRAW cd = (LPNMCUSTOMDRAW)lParam;
            if (cd->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->dwDrawStage == CDDS_ITEMPREPAINT) {
                SetBkColor(cd->hdc, CLR_CARD);
                SetTextColor(cd->hdc, CLR_TEXT2);
                FillRect(cd->hdc, &cd->rc, g_brCard);
                return CDRF_DODEFAULT;
            }
            return CDRF_DODEFAULT;
        }
        if (nmhdr->idFrom == IDC_TAB_MAIN && nmhdr->code == TCN_SELCHANGE) {
            int idx = (int)TabCtrl_GetCurSel(nmhdr->hwndFrom);
            SwitchTab(idx);
            SendMessageW(hwnd, WM_SIZE, 0, 0);
            InvalidateRect(g_hTab, nullptr, TRUE);
            return 0;
        }
        return 0;
    }

    case WM_ERASEBKGND: {
        HDC hdc = (HDC)wParam;
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, g_brBg);

        return 1;
    }

    case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wParam;
        HWND hCtl = (HWND)lParam;
        bool isStatus = false;
        bool isAccent = false;
        for (HWND h : g_statusStatics) if (h == hCtl) { isStatus = true; break; }
        for (HWND h : g_accentStatics) if (h == hCtl) { isAccent = true; break; }
        if (hCtl == g_hStatusL) {
            SetTextColor(hdc, CLR_TEXT2);
            SetBkColor(hdc, CLR_BG);
            SetBkMode(hdc, TRANSPARENT);
            return (LRESULT)g_brBg;
        }
        if (hCtl == g_hOutputLabel) {
            // Section caption sits directly on the page background, not on a card.
            SetTextColor(hdc, CLR_TEXT);
            SetBkColor(hdc, CLR_BG);
            SetBkMode(hdc, TRANSPARENT);
            return (LRESULT)g_brBg;
        }
        if (isStatus) {
            // Target/field captions sit on the rounded white connection card.
            SetTextColor(hdc, CLR_TEXT2);
            SetBkColor(hdc, CLR_CARD);
            SetBkMode(hdc, TRANSPARENT);
            return (LRESULT)g_brCard;
        }
        SetTextColor(hdc, isAccent ? CLR_PRIMARY_TX : CLR_TEXT);
        SetBkColor(hdc, CLR_CARD);
        SetBkMode(hdc, TRANSPARENT);
        return (LRESULT)g_brCard;
    }

    case WM_CTLCOLORLISTBOX: {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, CLR_TEXT);
        SetBkColor(hdc, CLR_INPUT_BG);
        return (LRESULT)g_brInput;
    }

    case WM_CTLCOLOREDIT: {
        HDC hdc = (HDC)wParam;
        HWND hEdit = (HWND)lParam;
        SetTextColor(hdc, CLR_TEXT);
        SetBkColor(hdc, CLR_INPUT_BG);
        return (LRESULT)g_brInput;
    }

    case WM_CTLCOLORBTN: {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, CLR_TEXT);
        SetBkColor(hdc, CLR_BTN_BG);
        return (LRESULT)g_brBtn;
    }

    case WM_CONTEXTMENU: {
        // Right-click context menu for edit controls (copy/paste/cut/selectall)
        HWND hTarget = (HWND)wParam;
        bool isReadOnly = (hTarget == g_hEditOutput);
        if (hTarget == g_hEditCommand || hTarget == g_hEditIP ||
            hTarget == g_hEditOutput || hTarget == g_hEditUser ||
            hTarget == g_hEditPassword || hTarget == g_hEditDelay || hTarget == g_hEditLoopInt) {
            HMENU hMenu = CreatePopupMenu();
            if (!isReadOnly) {
                AppendMenuW(hMenu, MF_STRING, IDM_CUT, L"\u526a\u5207");
            }
            AppendMenuW(hMenu, MF_STRING, IDM_COPY, L"\u590d\u5236");
            if (!isReadOnly) {
                AppendMenuW(hMenu, MF_STRING, IDM_PASTE, L"\u7c98\u8d34");
            }
            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(hMenu, MF_STRING, IDM_SELECTALL, L"\u5168\u9009");

            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            // If invoked by keyboard, use caret position
            if (pt.x == -1 && pt.y == -1) {
                RECT rc;
                GetWindowRect(hTarget, &rc);
                pt.x = rc.left;
                pt.y = rc.top;
            }

            // TrackPopupMenu needs a window that owns the menu messages
            MENUINFO mi = { sizeof(mi), MIM_STYLE, MNS_NOTIFYBYPOS };
            SetMenuInfo(hMenu, &mi);

            int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_NONOTIFY,
                pt.x, pt.y, 0, hwnd, nullptr);
            DestroyMenu(hMenu);

            switch (cmd) {
            case IDM_CUT:
                SendMessage(hTarget, WM_CUT, 0, 0);
                break;
            case IDM_COPY:
                SendMessage(hTarget, WM_COPY, 0, 0);
                break;
            case IDM_PASTE:
                SendMessage(hTarget, WM_PASTE, 0, 0);
                break;
            case IDM_SELECTALL:
                SendMessage(hTarget, EM_SETSEL, 0, -1);
                break;
            }
        }
        return 0;
    }

    case WM_COMMAND: {
        if (g_closing) return 0;
        int id = LOWORD(wParam);

        if (id == IDC_BTN_TARGET_ROWS && HIWORD(wParam) == BN_CLICKED) {
            const int oldHeight = g_hIP;
            g_hIP = oldHeight == TARGET_ROW_H ? TARGET_EXPANDED_H : TARGET_ROW_H;
            const int delta = g_hIP - oldHeight;
            // Shift the controls below the editor without changing input contents.
            auto shift = [&](const std::vector<HWND>& controls) {
                for (HWND child : controls) {
                    RECT r;
                    GetWindowRect(child, &r);
                    MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&r), 2);
                    SetWindowPos(child, nullptr, r.left, r.top + delta, 0, 0,
                        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
            };
            shift(g_connectionControls);
            shift(g_cmdTabControls);
            shift(g_scpTabControls);
            shift(g_agentTabControls);
            shift(g_ctrlTabControls);
            g_yTab += delta;
            g_yCmd += delta;
            g_yScpLocal += delta;
            g_yScpRemote += delta;
            g_yAgentRow += delta;
            SetWindowTextW(g_hTargetRows, g_hIP == TARGET_ROW_H
                ? L"\u591a\u884c\u8f93\u5165" : L"\u6536\u8d77");
            SendMessageW(hwnd, WM_SIZE, 0, 0);
            if (g_hIP == TARGET_EXPANDED_H) SetFocus(g_hEditIP);
            return 0;
        }

        // Owner-drawn checkbox keeps its own check state (BS_OWNERDRAW does
        // not auto-toggle like BS_AUTOCHECKBOX).
        if (id == IDC_CHK_LOOP && HIWORD(wParam) == BN_CLICKED) {
            g_loopChecked = !g_loopChecked;
            InvalidateRect(g_hChkLoop, nullptr, TRUE);
            return 0;
        }

        // --- Plugin button dispatch ---
        if (id >= PLUGIN_BTN_BASE && id < PLUGIN_BTN_BASE + (int)g_plugins.size()) {
            auto& p = g_plugins[id - PLUGIN_BTN_BASE];
            if (p.isAction() && p.actionName() == "vnc") {
                std::string ipStr = getEditText(g_hEditIP);
                auto ips = ParseIPList(ipStr);
                if (ips.empty()) {
                    MessageBoxW(hwnd, L"\u672a\u89e3\u6790\u5230\u6709\u6548IP\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                    return 0;
                }
                int proxyId = g_vncProxy->startProxy(ips[0], Commands::VNC_PORT);
                if (proxyId == 0) {
                    MessageBoxW(hwnd, L"\u521b\u5efaVNC\u4ee3\u7406\u5931\u8d25\uff01", L"\u9519\u8bef", MB_ICONERROR);
                    return 0;
                }
                auto info = g_vncProxy->getProxyInfo(proxyId);
                auto vncWin = std::make_unique<VNCViewerWindow>();
                vncWin->open(ips[0], Commands::VNC_PORT, info.port, g_httpServer->getPort(),
                             Commands::VNC_PASSWORD, g_resDir);
                g_vncWindows.push_back(std::move(vncWin));
            } else {
                // One-click fill: load command into the command box.
                SetWindowTextW(g_hEditCommand, Utf8ToWide(p.command).c_str());
            }
            return 0;
        }

        // --- SCP file transfer ---
        if (id == IDC_BTN_SCP_BROWSE) {
            wchar_t szFile[MAX_PATH] = {0};
            OPENFILENAMEW ofn = {0};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFile = szFile;
            ofn.nMaxFile = MAX_PATH;
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (GetOpenFileNameW(&ofn)) {
                std::wstring ws(szFile);
                SetWindowTextW(g_hEditScpLocal, ws.c_str());
            }
            return 0;
        }
        if (id == IDC_BTN_SCP_PUSH || id == IDC_BTN_SCP_PULL) {
            if (g_sshExecutor && g_sshExecutor->isRunning()) {
                MessageBoxW(hwnd, L"\u6b63\u5728\u6267\u884c\uff0c\u8bf7\u5148\u505c\u6b62\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            std::string ipStr = getEditText(g_hEditIP);
            auto ips = ParseIPList(ipStr);
            if (ips.empty()) {
                MessageBoxW(hwnd, L"\u672a\u89e3\u6790\u5230\u6709\u6548IP\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            std::string username = getEditText(g_hEditUser);
            std::string password = getEditText(g_hEditPassword);
            if (username.empty()) {
                MessageBoxW(hwnd, L"\u8bf7\u8f93\u5165\u7528\u6237\u540d\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }

            // Local path: get as wide (may contain non-GBK chars)
            wchar_t wlocal[MAX_PATH] = {0};
            GetWindowTextW(g_hEditScpLocal, wlocal, MAX_PATH);
            std::string localPath = WstringToGbk(wlocal);
            std::string remotePath = getEditText(g_hEditScpRemote);

            if (localPath.empty()) {
                MessageBoxW(hwnd, L"\u8bf7\u8f93\u5165\u672c\u5730\u8def\u5f84\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            if (remotePath.empty()) {
                MessageBoxW(hwnd, L"\u8bf7\u8f93\u5165\u8fdc\u7a0b\u8def\u5f84\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }

            // For pull: if local path is a directory, append remote filename
            if (id == IDC_BTN_SCP_PULL) {
                std::error_code ec;
                if (std::filesystem::is_directory(localPath, ec)) {
                    auto pos = remotePath.find_last_of("/\\");
                    std::string fname = (pos == std::string::npos) ? remotePath : remotePath.substr(pos + 1);
                    if (fname.empty()) fname = "pulled.dat";
                    localPath = std::string(std::filesystem::path(localPath).string()) + "\\" + fname;
                }
            }

            ClearOutput();

            if (id == IDC_BTN_SCP_PUSH) {
                WriteLog("SCP push: " + std::to_string(ips.size()) + " targets");
                g_sshExecutor->executeScpPush(ips, username, password, localPath, remotePath);
            } else {
                WriteLog("SCP pull (first success): " + std::to_string(ips.size()) + " targets");
                g_sshExecutor->executeScpPull(ips, username, password, remotePath, localPath);
            }
            return 0;
        }

        // --- Agent 分发：一键部署 ---
        if (id == IDC_BTN_AGENT_DEPLOY) {
            if (g_sshExecutor && g_sshExecutor->isRunning()) {
                MessageBoxW(hwnd, L"\u6b63\u5728\u6267\u884c\uff0c\u8bf7\u5148\u505c\u6b62\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            std::string ipStr = getEditText(g_hEditIP);
            auto ips = ParseIPList(ipStr);
            if (ips.empty()) {
                MessageBoxW(hwnd, L"\u672a\u89e3\u6790\u5230\u6709\u6548IP\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            std::string username = getEditText(g_hEditUser);
            std::string password = getEditText(g_hEditPassword);
            if (username.empty()) {
                MessageBoxW(hwnd, L"\u8bf7\u8f93\u5165\u7528\u6237\u540d\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            std::error_code ec;
            if (!std::filesystem::exists(g_agentExePath, ec)) {
                MessageBoxW(hwnd, L"\u672a\u627e\u5230 skagent.exe(\u5e94\u4e0e\u4e3b\u7a0b\u5e8f\u540c\u76ee\u5f55)",
                            L"\u9519\u8bef", MB_ICONERROR);
                return 0;
            }
            if (!g_haveKey || !std::filesystem::exists(g_pubPath, ec)) {
                MessageBoxW(hwnd, L"\u7b7e\u540d\u5bc6\u94a5\u672a\u521d\u59cb\u5316(keys\\pubkey.bin \u7f3a\u5931)",
                            L"\u9519\u8bef", MB_ICONERROR);
                return 0;
            }

            ClearOutput();
            WriteLog("Agent deploy 1/3: stop old + dirs + firewall");
            AppendOutput("=== Agent \u90e8\u7f72 1/3: \u505c\u65e7\u8fdb\u7a0b + \u521b\u5efa\u76ee\u5f55 + \u9632\u706b\u5899\u653e\u884c ===\r\n");
            g_sshExecutor->executeNow(ips, username, password,
                SK_OBF("taskkill /F /IM skagent.exe >nul 2>&1 & taskkill /F /IM skwatch.exe >nul 2>&1 & "
                       "md C:\\Temp\\SK >nul 2>&1 & "
                       "netsh advfirewall firewall delete rule name=SKAgentIn >nul 2>&1 & "
                       "netsh advfirewall firewall add rule name=SKAgentIn dir=in action=allow program=C:\\Temp\\SK\\skagent.exe & "
                       "netsh advfirewall firewall add rule name=SKAgentUDP dir=in action=allow protocol=UDP localport=47381"));

            WriteLog("Agent deploy 2/3: push agent + pubkey");
            AppendOutput("=== Agent \u90e8\u7f72 2/3: \u63a8\u9001 skagent.exe + pubkey.bin ===\r\n");
            g_sshExecutor->executeScpPush(ips, username, password, g_agentExePath, "C:/Temp/SK/skagent.exe");
            g_sshExecutor->executeScpPush(ips, username, password, g_pubPath, "C:/Temp/SK/pubkey.bin");

            WriteLog("Agent deploy 3/3: watchdog copy + schtasks ONLOGON + run");
            AppendOutput("=== Agent \u90e8\u7f72 3/3: \u590d\u5236 watchdog + \u6ce8\u518c ONLOGON \u4efb\u52a1(HIGHEST) \u5e76\u542f\u52a8 ===\r\n");
            g_sshExecutor->executeNow(ips, username, password,
                SK_OBF("copy /y C:\\Temp\\SK\\skagent.exe C:\\Temp\\SK\\skwatch.exe >nul & "
                       "schtasks /Create /F /TN SeewoAgent /TR C:\\Temp\\SK\\skagent.exe /SC ONLOGON /RL HIGHEST /IT & "
                       "schtasks /Run /TN SeewoAgent"));

            AppendOutput("=== \u90e8\u7f72\u5b8c\u6210, \u70b9\u51fb [\u5237\u65b0\u5728\u7ebf] \u9a8c\u8bc1 ===\r\n");
            return 0;
        }

        // --- Agent：刷新在线 / 组播发送 / 管控按钮（均以顶部 IP 范围为目标）---
        bool isCtrlBtn = (id >= IDC_BTN_CTRL_BSOD && id <= IDC_BTN_CTRL_UNLOCK);
        if (id == IDC_BTN_AGENT_PING || id == IDC_BTN_AGENT_SEND || isCtrlBtn) {
            if (g_mcast.busy()) {
                MessageBoxW(hwnd, L"\u4e0a\u4e00\u8f6e\u56de\u6536\u8fdb\u884c\u4e2d\uff0c\u8bf7\u7a0d\u5019...", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            // 目标 IP 范围（随命令下发，agent 侧自检不匹配则静默忽略）
            std::string ipRaw = getEditText(g_hEditIP);
            if (ParseIPList(ipRaw).empty()) {
                MessageBoxW(hwnd, L"\u8bf7\u5148\u5728\u9876\u90e8\u586b\u5199\u76ee\u6807IP\u8303\u56f4\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            std::string targetsKv = "\"targets\":\"" + JsonEscStr(ipRaw) + "\"";
            std::string body;
            if (id == IDC_BTN_AGENT_PING) {
                body = targetsKv + ",\"action\":\"ping\"";
            } else if (isCtrlBtn) {
                static const char* acts[] = { "bsod", "lock", "banner", "fsmsg",
                    "msgloop", "mousejit", "flip", "swapmouse", "unlock" };
                const char* act = acts[id - IDC_BTN_CTRL_BSOD];
                bool needText = (id == IDC_BTN_CTRL_LOCK || id == IDC_BTN_CTRL_BANNER ||
                                 id == IDC_BTN_CTRL_FSMSG || id == IDC_BTN_CTRL_MSGLOOP);
                std::string p = getEditTextUtf8(g_hEditCtrlText);
                if (p.empty() && needText) {
                    // 锁屏要正式文案，其余默认"请认真听讲"
                    p = (id == IDC_BTN_CTRL_LOCK)
                        ? "\u4e0a\u8bfe\u65f6\u95f4\uff0c\u8bf7\u52ff\u4f7f\u7528\u7535\u8111"
                        : "\u8bf7\u8ba4\u771f\u542c\u8bb2";
                }
                body = targetsKv + ",\"action\":\"" + act + "\"";
                if (!p.empty()) body += ",\"text\":\"" + JsonEscStr(p) + "\"";
            } else {
                int sel = (int)SendMessageW(g_hCmbAgentAction, CB_GETCURSEL, 0, 0);
                std::string param = getEditTextUtf8(g_hEditAgentParam);
                std::string esc = JsonEscStr(param);
                auto needParam = [&]() {
                    if (param.empty()) {
                        MessageBoxW(hwnd, L"\u8be5\u52a8\u4f5c\u9700\u8981\u53c2\u6570\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                        return true;
                    }
                    return false;
                };
                switch (sel) {
                case 0:  if (needParam()) return 0; body = targetsKv + ",\"action\":\"exec\",\"cmd\":\"" + esc + "\""; break;
                case 1:  if (needParam()) return 0; body = targetsKv + ",\"action\":\"exec_wait\",\"cmd\":\"" + esc + "\""; break;
                case 2:  body = targetsKv + ",\"action\":\"killgames\""; break;
                case 3:  if (needParam()) return 0; body = targetsKv + ",\"action\":\"killproc\",\"proc\":\"" + esc + "\""; break;
                case 4:  if (needParam()) return 0; body = targetsKv + ",\"action\":\"msg\",\"text\":\"" + esc + "\""; break;
                case 5:  if (needParam()) return 0; body = targetsKv + ",\"action\":\"open_url\",\"url\":\"" + esc + "\""; break;
                case 6:  body = targetsKv + ",\"action\":\"power\",\"mode\":\"off\""; break;
                case 7:  body = targetsKv + ",\"action\":\"power\",\"mode\":\"reboot\""; break;
                case 8:  body = targetsKv + ",\"action\":\"power\",\"mode\":\"logoff\""; break;
                case 9:  body = targetsKv + ",\"action\":\"power\",\"mode\":\"lock\""; break;
                case 10: body = targetsKv + ",\"action\":\"isolate\",\"allow_ip\":\"" + GetLocalIpForMulticast() + "\""; break;
                case 11: body = targetsKv + ",\"action\":\"unisolate\""; break;
                case 12: body = targetsKv + ",\"action\":\"exit\""; break;
                default: body = targetsKv + ",\"action\":\"ping\""; break;
                }
            }
            // 刷新在线 = 重建台账
            if (id == IDC_BTN_AGENT_PING) {
                SendMessageW(g_hAgentList, LVM_DELETEALLITEMS, 0, 0);
                g_agentRows.clear();
            }
            bool ok = g_mcast.start(body, 2500, ParseIPList(ipRaw),
                [](const McastReply& r) {
                    auto* p = new McastReply(r);
                    PostMessage(g_hMainWnd, WM_MCAST_REPLY, 0, (LPARAM)p);
                },
                [](const McastResult& res) {
                    auto* v = new std::vector<std::string>(res.noReply);
                    PostMessage(g_hMainWnd, WM_MCAST_DONE, (WPARAM)res.total,
                                (LPARAM)v);
                });
            if (!ok) {
                MessageBoxW(hwnd, L"\u53d1\u9001\u5931\u8d25(\u5957\u63a5\u5b57\u521b\u5efa/\u5fd9)", L"\u9519\u8bef", MB_ICONERROR);
                return 0;
            }
            AppendOutput("=== \u7ec4\u64ad\u5df2\u53d1\u9001: " + body +
                         " | \u56de\u6536 2.5s + \u672a\u56de\u6267\u5355\u64ad\u91cd\u53d1\u4e24\u8f6e ===\r\n");
            return 0;
        }

        // --- 上传并运行（SFTP 推送 + schtasks 在桌面会话启动）---
        if (id == IDC_BTN_SCP_RUN) {
            if (g_sshExecutor && g_sshExecutor->isRunning()) {
                MessageBoxW(hwnd, L"\u6b63\u5728\u6267\u884c\uff0c\u8bf7\u5148\u505c\u6b62\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            std::string ipStr = getEditText(g_hEditIP);
            auto ips = ParseIPList(ipStr);
            if (ips.empty()) {
                MessageBoxW(hwnd, L"\u672a\u89e3\u6790\u5230\u6709\u6548IP\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            std::string username = getEditText(g_hEditUser);
            std::string password = getEditText(g_hEditPassword);
            if (username.empty()) {
                MessageBoxW(hwnd, L"\u8bf7\u8f93\u5165\u7528\u6237\u540d\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            wchar_t wlocal[MAX_PATH] = {0};
            GetWindowTextW(g_hEditScpLocal, wlocal, MAX_PATH);
            std::string localPath = WstringToGbk(wlocal);
            std::string remotePath = getEditText(g_hEditScpRemote);
            if (localPath.empty() || remotePath.empty()) {
                MessageBoxW(hwnd, L"\u8bf7\u8f93\u5165\u672c\u5730\u8def\u5f84\u548c\u8fdc\u7a0b\u8def\u5f84\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            std::error_code ec;
            if (!std::filesystem::exists(localPath, ec)) {
                MessageBoxW(hwnd, L"\u672c\u5730\u6587\u4ef6\u4e0d\u5b58\u5728\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            std::string target = remotePath;
            if (!target.empty() && (target.back() == '/' || target.back() == '\\')) {
                auto pos = localPath.find_last_of("/\\");
                target += (pos == std::string::npos) ? localPath : localPath.substr(pos + 1);
            }

            ClearOutput();
            AppendOutput("=== \u4e0a\u4f20\u5e76\u8fd0\u884c 1/2: SFTP \u63a8\u9001 ===\r\n");
            g_sshExecutor->executeScpPush(ips, username, password, localPath, target);
            AppendOutput("=== \u4e0a\u4f20\u5e76\u8fd0\u884c 2/2: schtasks \u5728\u684c\u9762\u4f1a\u8bdd\u542f\u52a8 ===\r\n");
            g_sshExecutor->executeNow(ips, username, password, BuildScpRunCommand(target));
            return 0;
        }

        if (id == IDC_BTN_EXECUTE) {
            WriteLog("Execute button clicked");

            if (g_sshExecutor && g_sshExecutor->isRunning()) {
                g_sshExecutor->stopLoop();
                SetWindowTextW(g_hBtnExecute, L"\u5f00\u59cb\u6267\u884c");
                return 0;
            }

            std::string ipStr = getEditText(g_hEditIP);
            std::string username = getEditText(g_hEditUser);
            std::string password = getEditText(g_hEditPassword);
            std::string command = getEditText(g_hEditCommand);
            int delay = std::atoi(getEditText(g_hEditDelay).c_str());
            bool loopEnabled = g_loopChecked;
            int loopInterval = std::atoi(getEditText(g_hEditLoopInt).c_str());

            if (username.empty()) {
                MessageBoxW(hwnd, L"\u8bf7\u8f93\u5165\u7528\u6237\u540d\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }
            if (command.empty()) {
                MessageBoxW(hwnd, L"\u8bf7\u9009\u62e9\u5feb\u6377\u547d\u4ee4\u6216\u8f93\u5165\u81ea\u5b9a\u4e49\u547d\u4ee4\uff01", L"\u63d0\u793a", MB_ICONWARNING);
                return 0;
            }

            auto ips = ParseIPList(ipStr);
            if (ips.empty()) {
                MessageBoxW(hwnd, L"\u672a\u89e3\u6790\u5230\u6709\u6548IP\uff01", L"\u63d0\u793a", MB_ICONINFORMATION);
                return 0;
            }

            // Clear output and reset progress
            ClearOutput();

            if (loopEnabled) {
                SetWindowTextW(g_hBtnExecute, L"\u505c\u6b62\u5faa\u73af");
            }

            WriteLog("Starting batch execution: " + std::to_string(ips.size()) + " IPs, user=" + username);
            g_sshExecutor->execute(ips, username, password, command, delay, loopEnabled, loopInterval);
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == UI_OUTPUT_TIMER) {
            FlushOutputSlice();
            if (g_closing && (!g_sshExecutor || g_sshExecutor->workerHasExited()))
                SendMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    case WM_MCAST_REPLY: {
        McastReply* r = reinterpret_cast<McastReply*>(lParam);
        if (r) {
            AgentListUpsert(r->ip, r->host, L"\u5728\u7ebf");
            std::string line = "[\u56de\u6267] " + r->ip + " " + r->host + " st=" + r->st +
                               " rc=" + std::to_string(r->rc) + " " + r->info + "\r\n";
            AppendOutput(std::move(line));
            delete r;
        }
        return 0;
    }

    case WM_MCAST_DONE: {
        int total = (int)wParam;
        auto* off = reinterpret_cast<std::vector<std::string>*>(lParam);
        if (g_hLblAgentOnline) {
            std::wstring t = L"\u5728\u7ebf: " + std::to_wstring(total);
            SetWindowTextW(g_hLblAgentOnline, t.c_str());
        }
        if (g_hStatusL) {
            std::string st = "\u672c\u673a: " + g_localIp + "    \u5728\u7ebf: " + std::to_string(total);
            SetWindowTextW(g_hStatusL, ToDisplayWide(st).c_str());
        }
        AppendOutput("\u2014\u2014 \u56de\u6536\u5b8c\u6210: " + std::to_string(total) +
                     " \u53f0\u5e94\u7b54 \u2014\u2014\r\n");
        if (off) {
            for (const auto& ip : *off)
                AgentListUpsert(ip, "?", L"\u672a\u6536\u5230\u56de\u6267");
            if (!off->empty()) {
                std::string line = "\u2014\u2014 \u672a\u6536\u5230\u56de\u6267: ";
                for (size_t i = 0; i < off->size(); ++i)
                    line += (*off)[i] + (i + 1 < off->size() ? ", " : "");
                line += " \u2014\u2014\r\n";
                AppendOutput(std::move(line));
            }
        }
        delete off;
        return 0;
    }

    case WM_SELFPROTECT: {
        std::string* s = reinterpret_cast<std::string*>(lParam);
        if (s) {
            AppendOutput("=== \u542f\u52a8\u81ea\u9632\u62a4 ===\r\n" + *s);
            delete s;
        }
        return 0;
    }

    case WM_GETMINMAXINFO: {
        LPMINMAXINFO mmi = (LPMINMAXINFO)lParam;
        mmi->ptMinTrackSize.x = MAIN_WIDTH;
        mmi->ptMinTrackSize.y = MAIN_HEIGHT;
        return 0;
    }

    case WM_SIZE: {
        if (wParam == SIZE_MINIMIZED || !g_hEditOutput) return 0;
        RECT cr;
        GetClientRect(hwnd, &cr);
        int clientW = cr.right - cr.left;
        int clientH = cr.bottom - cr.top;
        const int M = LAYOUT_MARGIN;
        int W = (std::max)(UI(100), clientW - 2 * M);

        SetWindowPos(g_hEditIP, nullptr, M + TARGET_LABEL_W, g_yIP,
                     W - TARGET_LABEL_W - TARGET_BUTTON_W - UI(8), g_hIP, SWP_NOZORDER);
        SetWindowPos(g_hTargetRows, nullptr, M + W - TARGET_BUTTON_W, g_yIP,
                     TARGET_BUTTON_W, TARGET_ROW_H, SWP_NOZORDER);
        const int tab = (std::max)(0, (int)TabCtrl_GetCurSel(g_hTab));
        const int tabHeight = g_tabHeights[tab];

        if (g_hTab) {
            SetWindowPos(g_hTab, nullptr, M, g_yTab, W, tabHeight, SWP_NOZORDER);
            TabCtrl_SetItemSize(g_hTab, (W - UI(8)) / 4, UI(28));
            // Rounded card silhouette for the tab page panel.
            SetWindowRgn(g_hTab, CreateRoundRectRgn(0, 0, W + 1, tabHeight + 1,
                                                    UI(16), UI(16)), TRUE);

            // Recompute tab content area after horizontal resize.
            RECT tcRc;
            GetClientRect(g_hTab, &tcRc);
            TabCtrl_AdjustRect(g_hTab, FALSE, &tcRc);
            int cx = M + tcRc.left;
            int cw = tcRc.right - tcRc.left;

            if (g_hEditCommand)
                SetWindowPos(g_hEditCommand, nullptr, cx, g_yCmd, cw - UI(118), g_hCmd, SWP_NOZORDER);
            if (g_hBtnExecute)
                SetWindowPos(g_hBtnExecute, nullptr, cx + cw - UI(110), g_yCmd, UI(110), g_hCmd, SWP_NOZORDER);

            if (g_hEditScpLocal)
                SetWindowPos(g_hEditScpLocal, nullptr, cx, g_yScpLocal, cw - UI(98), LAYOUT_INPUT_H, SWP_NOZORDER);
            if (g_hBtnScpBrowse)
                SetWindowPos(g_hBtnScpBrowse, nullptr, cx + cw - UI(90), g_yScpLocal, UI(90), LAYOUT_INPUT_H, SWP_NOZORDER);
            if (g_hEditScpRemote)
                SetWindowPos(g_hEditScpRemote, nullptr, cx, g_yScpRemote, cw - UI(310), LAYOUT_INPUT_H, SWP_NOZORDER);
            if (g_hBtnScpPush)
                SetWindowPos(g_hBtnScpPush, nullptr, cx + cw - UI(306), g_yScpRemote, UI(90), LAYOUT_INPUT_H, SWP_NOZORDER);
            if (g_hBtnScpPull)
                SetWindowPos(g_hBtnScpPull, nullptr, cx + cw - UI(206), g_yScpRemote, UI(90), LAYOUT_INPUT_H, SWP_NOZORDER);
            if (g_hBtnScpRun)
                SetWindowPos(g_hBtnScpRun, nullptr, cx + cw - UI(106), g_yScpRemote, UI(100), LAYOUT_INPUT_H, SWP_NOZORDER);

            if (g_hCmbAgentAction)
                SetWindowPos(g_hCmbAgentAction, nullptr, cx + UI(46), g_yAgentRow + UI(50), UI(150), UI(300), SWP_NOZORDER);
            if (g_hEditAgentParam)
                SetWindowPos(g_hEditAgentParam, nullptr, cx + UI(250), g_yAgentRow + UI(50), cw - UI(332), LAYOUT_INPUT_H, SWP_NOZORDER);
            if (g_hBtnAgentSend)
                SetWindowPos(g_hBtnAgentSend, nullptr, cx + cw - UI(74), g_yAgentRow + UI(50), UI(74), LAYOUT_INPUT_H, SWP_NOZORDER);

            // 管控 Tab：文字参数 + 5x2 恐吓按钮 + 台账
            if (g_hEditCtrlText)
                SetWindowPos(g_hEditCtrlText, nullptr, cx + UI(46), g_yAgentRow, cw - UI(46), LAYOUT_INPUT_H, SWP_NOZORDER);
            {
                int bw = (cw - 4 * UI(8)) / 5;
                for (int i = 0; i < 9; ++i) {
                    if (!g_hBtnCtrl[i]) continue;
                    int row = i / 5, col = i % 5;
                    SetWindowPos(g_hBtnCtrl[i], nullptr, cx + col * (bw + UI(8)),
                                 g_yAgentRow + UI(36) + row * UI(34), bw, UI(30), SWP_NOZORDER);
                }
            }
            if (g_hAgentList) {
                SetWindowPos(g_hAgentList, nullptr, cx, g_yAgentRow + UI(124), cw, CTRL_LIST_H, SWP_NOZORDER);
                SendMessageW(g_hAgentList, LVM_SETCOLUMNWIDTH, 1,
                             MAKELPARAM((std::max)(UI(60), cw - UI(240)), 0));
                SendMessageW(g_hAgentList, LVM_SETCOLUMNWIDTH, 2,
                             MAKELPARAM(UI(90), 0));
                SetWindowRgn(g_hAgentList, CreateRoundRectRgn(0, 0, cw + 1, CTRL_LIST_H + 1,
                                                              UI(12), UI(12)), TRUE);
            }
        }

        const int labelY = g_yTab + tabHeight + UI(8);
        const int outputY = labelY + UI(24);
        const int footerY = clientH - UI(28);
        const int outH = (std::max)(0, footerY - outputY - UI(4));
        SetWindowPos(g_hOutputLabel, nullptr, M, labelY, UI(120), UI(20), SWP_NOZORDER);
        SetWindowPos(g_hEditOutput, nullptr, M, outputY, W, outH, SWP_NOZORDER);
        if (g_hEditOutput && outH > 0) {
            SetWindowRgn(g_hEditOutput, CreateRoundRectRgn(0, 0, W + 1, outH + 1,
                                                           UI(16), UI(16)), TRUE);
        }
        SetWindowPos(g_hStatusL, nullptr, M, footerY + UI(4), W - UI(136), UI(20), SWP_NOZORDER);
        SetWindowPos(g_hProgress, nullptr, M + W - UI(120), footerY + UI(10), UI(120), UI(8), SWP_NOZORDER);
        if (g_hProgress) {
            SetWindowRgn(g_hProgress, CreateRoundRectRgn(0, 0, UI(120) + 1, UI(8) + 1,
                                                         UI(8), UI(8)), TRUE);
            InvalidateRect(g_hProgress, nullptr, TRUE);
        }
        InvalidateRect(hwnd, nullptr, TRUE);

        return 0;
    }

    case WM_CLOSE: {
        if (!g_closing) {
            g_closing = true;
            if (g_sshExecutor) g_sshExecutor->stopLoop();
        }
        if (g_sshExecutor && !g_sshExecutor->workerHasExited()) {
            // Keep pumping UI messages while an existing SSH task winds down.
            SetWindowTextW(g_hStatusL, L"\u6b63\u5728\u5173\u95ed\uff0c\u7b49\u5f85 SSH \u4efb\u52a1\u505c\u6b62\u2026");
            return 0;
        }
        WriteLog("WM_CLOSE received, stopping background operations");
        if (g_vncProxy) {
            g_vncProxy->stopAllProxies();
        }
        g_mcast.stop();
        DestroyWindow(hwnd);
        return 0;
    }

    case WM_DESTROY: {
        KillTimer(hwnd, UI_OUTPUT_TIMER);
        WriteLog("Window destroyed");
        // Background operations already stopped in WM_CLOSE
        g_sshExecutor.reset();
        g_vncProxy.reset();
        g_httpServer.reset();
        g_vncWindows.clear();
        g_mcast.stop();
        g_uiOutput.clear();

        for (auto f : {g_fontNormal, g_fontBold, g_fontMono, g_fontSmall, g_fontTitle})
            if (f) DeleteObject(f);
        for (auto b : {g_brBg, g_brCard, g_brInput, g_brBtn})
            if (b) DeleteObject(b);

        PostQuitMessage(0);
        return 0;
    }

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

// ==================== WinMain ====================
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    try {
        WriteLog("=== SeewoKiller v3 Starting ===");
        sk_hardening_init();   // 反调试：入口检查 + 后台看守

        // Init Common Controls
        INITCOMMONCONTROLSEX icex = { sizeof(icex), ICC_WIN95_CLASSES | ICC_PROGRESS_CLASS | ICC_TAB_CLASSES };
        InitCommonControlsEx(&icex);

        // Init Winsock
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            MessageBoxW(nullptr, L"Winsock init failed", L"Error", MB_ICONERROR);
            return 1;
        }
        g_localIp = GetLocalIpForMulticast();

        // Init COM (for WebView2)
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

        // Init libssh
        ssh_init();

        // Determine res directory
        wchar_t exePath[MAX_PATH];
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();
        g_resDir = WstringToGbk((exeDir / "res").wstring());

        // Load plugins BEFORE creating the window (WM_CREATE builds buttons
        // from g_plugins and the layout height depends on plugin count).
        {
            auto pluginsDir = (exeDir / "plugins").string();
            g_plugins = PluginLoader::loadFromDirectory(pluginsDir);
            WriteLog("Loaded " + std::to_string(g_plugins.size()) + " plugins from " + pluginsDir);
        }

        // ECDSA signing key (keys\ctrl.prv + keys\pubkey.bin next to the exe;
        // the public half is pushed to agents at deploy time, the private key
        // never leaves this machine; protocol v2 agents reject unsigned or
        // old-format commands)
        {
            g_agentExePath = WstringToGbk((exeDir / SK_OBF("skagent.exe")).wstring());
            std::filesystem::path keyDir = exeDir / SK_OBF("keys");
            std::error_code ecKey;
            std::filesystem::create_directories(keyDir, ecKey);
            g_keyPath = WstringToGbk((keyDir / SK_OBF("ctrl.prv")).wstring());
            g_pubPath = WstringToGbk((keyDir / SK_OBF("pubkey.bin")).wstring());
            bool ok = false;
            std::ifstream kf(g_keyPath, std::ios::binary);
            if (kf) {
                kf.read((char*)g_agentPrv, SK_PRIV_LEN);
                if (kf.gcount() == SK_PRIV_LEN) ok = true;
            }
            if (!ok) {
                uint8_t pub[SK_PUB_LEN];
                if (sk_ecdsa_genkeypair(g_agentPrv, pub) == 0) {
                    std::ofstream of(g_keyPath, std::ios::binary | std::ios::trunc);
                    of.write((const char*)g_agentPrv, SK_PRIV_LEN);
                    std::ofstream pf(g_pubPath, std::ios::binary | std::ios::trunc);
                    pf.write((const char*)pub, SK_PUB_LEN);
                    WriteLog("Generated ECDSA P-256 keypair: " + g_keyPath);
                    ok = true;
                }
                if (!ok) WriteLog("ERROR: ECDSA keypair generation failed");
            }
            g_haveKey = ok;
        }

        // Start HTTP file server
        g_httpServer = std::make_unique<HttpFileServer>();
        int httpPort = g_httpServer->start(18923, g_resDir);
        WriteLog("HTTP server on port " + std::to_string(httpPort));

        // Init VNC proxy
        g_vncProxy = std::make_unique<VNCProxy>();

        // Create main window first (needed for callback)
        const wchar_t CLASS_NAME[] = L"SeewoKillerV3Main";
        // Brand icon: res/app.rc embeds res/app.ico as resource ID 101 (IDI_APP_ICON).
        // Load DPI-appropriate big/small variants for title bar, Alt+Tab and taskbar.
        HICON hIconBig = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON,
            GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
        HICON hIconSmall = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
        if (!hIconBig) hIconBig = LoadIconW(hInst, MAKEINTRESOURCEW(101));
        if (!hIconSmall) hIconSmall = LoadIconW(hInst, MAKEINTRESOURCEW(101));
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInst;
        wc.lpszClassName = CLASS_NAME;
        wc.hbrBackground = CreateSolidBrush(CLR_BG);
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hIcon = hIconBig ? hIconBig : LoadIcon(nullptr, IDI_APPLICATION);
        wc.hIconSm = hIconSmall ? hIconSmall : nullptr;
        wc.style = CS_HREDRAW | CS_VREDRAW;
        RegisterClassExW(&wc);

        {
            g_hMainWnd = CreateWindowExW(0, CLASS_NAME, L"SeewoKiller-pro",
                WS_OVERLAPPEDWINDOW | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME,
                CW_USEDEFAULT, CW_USEDEFAULT, MAIN_WIDTH, MAIN_HEIGHT,
                nullptr, nullptr, hInst, nullptr);
        }

        if (!g_hMainWnd) {
            MessageBoxW(nullptr, L"Window creation failed", L"Error", MB_ICONERROR);
            WSACleanup();
            return 1;
        }

        // Explicitly bind both icon sizes to the window instance as well, so the
        // title-bar corner and taskbar always show the marmot app.ico.
        if (hIconBig) SendMessageW(g_hMainWnd, WM_SETICON, ICON_BIG, (LPARAM)hIconBig);
        if (hIconSmall) SendMessageW(g_hMainWnd, WM_SETICON, ICON_SMALL, (LPARAM)hIconSmall);

        ShowWindow(g_hMainWnd, nCmdShow);
        UpdateWindow(g_hMainWnd);
        WriteLog("Window created, hwnd=" + std::to_string((uintptr_t)g_hMainWnd));

        // Init SSH executor - now g_hMainWnd is valid
        g_sshExecutor = std::make_unique<BatchSSHExecutor>();
        g_sshExecutor->setOutputCallback([](const std::string& text) {
            AppendOutput(text);
        });
        g_sshExecutor->setProgressCallback([](const ProgressInfo& prog) {
            g_uiOutput.setProgress(prog.percent);
        });

        // Multicast controller + startup self-protection (runs elevated)
        g_mcast.setSigningKey(g_agentPrv, SK_PRIV_LEN);
        std::thread([]() {
            std::string txt = SelfProtect_Run().text();
            auto* rep = new std::string(std::move(txt));
            while (!g_hMainWnd) Sleep(50);
            PostMessage(g_hMainWnd, WM_SELFPROTECT, 0, (LPARAM)rep);
        }).detach();

        // Message loop
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        // Cleanup
        ssh_finalize();
        CoUninitialize();
        WSACleanup();
        WriteLog("=== SeewoKiller v3 Exited ===");
        return 0;
    }
    catch (const std::exception& e) {
        WriteLog("Fatal exception in wWinMain: " + std::string(e.what()));
        MessageBoxA(nullptr, ("Program crashed: " + std::string(e.what())).c_str(), "Error", MB_ICONERROR);
        return 1;
    }
    catch (...) {
        WriteLog("Unknown fatal exception in wWinMain");
        MessageBoxW(nullptr, L"Program crashed with unknown error", L"Error", MB_ICONERROR);
        return 1;
    }
}
