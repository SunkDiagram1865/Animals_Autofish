#include "winutil.h"
#include "common.h"
#include <dwmapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#pragma comment(lib, "dwmapi.lib")

void enable_dpi_awareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        typedef BOOL(WINAPI* PFN_SetProcessDpiAwarenessContext)(HANDLE);
        auto fn = (PFN_SetProcessDpiAwarenessContext)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (fn && fn((HANDLE)(LONG_PTR)-4)) return;
    }
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore) {
        typedef HRESULT(WINAPI* PFN_SetProcessDpiAwareness)(int);
        auto fn = (PFN_SetProcessDpiAwareness)GetProcAddress(shcore, "SetProcessDpiAwareness");
        if (fn && SUCCEEDED(fn(2))) { FreeLibrary(shcore); return; }
        FreeLibrary(shcore);
    }
    SetProcessDPIAware();
}

bool is_admin() {
    BOOL r = FALSE;
    typedef BOOL(WINAPI* PFN_IsUserAnAdmin)();
    HMODULE shell = GetModuleHandleW(L"shell32.dll");
    if (shell) {
        auto fn = (PFN_IsUserAnAdmin)GetProcAddress(shell, "IsUserAnAdmin");
        if (fn) r = fn();
    }
    return r != FALSE;
}

static DWORD window_pid(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid;
}

static std::wstring process_name(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return L"";
    wchar_t buf[1024];
    DWORD size = 1024;
    std::wstring name;
    if (QueryFullProcessImageNameW(h, 0, buf, &size)) {
        std::wstring full(buf, size);
        size_t pos = full.find_last_of(L"\\/");
        name = pos == std::wstring::npos ? full : full.substr(pos + 1);
    }
    CloseHandle(h);
    return name;
}

static bool is_cloaked(HWND hwnd) {
    DWORD cloaked = 0;
    HRESULT hr = DwmGetWindowAttribute(hwnd, 14 /*DWMWA_CLOAKED*/, &cloaked, sizeof(cloaked));
    if (FAILED(hr)) return false;
    return cloaked != 0;
}

static std::wstring window_title(HWND hwnd) {
    int n = GetWindowTextLengthW(hwnd);
    if (n <= 0) return L"";
    std::wstring buf(n + 1, L'\0');
    GetWindowTextW(hwnd, buf.data(), n + 1);
    buf.resize(n);
    return buf;
}

bool is_window(HWND hwnd) {
    return hwnd && IsWindow(hwnd) && IsWindowVisible(hwnd);
}

bool is_elevated_window(HWND hwnd) {
    DWORD pid = window_pid(hwnd);
    if (!pid) return false;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    HANDLE tok = nullptr;
    if (!OpenProcessToken(h, TOKEN_QUERY, &tok)) { CloseHandle(h); return false; }
    DWORD elev = 0, ret = 0;
    bool r = false;
    if (GetTokenInformation(tok, TokenElevation, &elev, sizeof(elev), &ret)) r = elev != 0;
    CloseHandle(tok);
    CloseHandle(h);
    return r;
}

bool client_rect_screen(HWND hwnd, int& L, int& T, int& W, int& H) {
    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) return false;
    POINT pt{ 0, 0 };
    ClientToScreen(hwnd, &pt);
    L = pt.x; T = pt.y;
    W = rc.right - rc.left;
    H = rc.bottom - rc.top;
    return true;
}

std::vector<GameWindow> list_game_windows() {
    struct Ctx {
        std::vector<GameWindow> results;
        static BOOL CALLBACK cb(HWND hwnd, LPARAM lp) {
            Ctx* c = (Ctx*)lp;
            if (!IsWindowVisible(hwnd)) return TRUE;
            if (is_cloaked(hwnd)) return TRUE;
            RECT rc{};
            GetClientRect(hwnd, &rc);
            if (rc.right - rc.left < 200 || rc.bottom - rc.top < 150) return TRUE;
            DWORD pid = window_pid(hwnd);
            std::wstring pname = process_name(pid);
            std::wstring title = window_title(hwnd);
            std::wstring pl = lower_str(w_to_u8(pname)).empty() ? L"" : u8_to_w(lower_str(w_to_u8(pname)));
            std::wstring tl = u8_to_w(lower_str(w_to_u8(title)));
            size_t b = 0, e = tl.size();
            while (b < e && tl[b] <= L' ') b++;
            while (e > b && tl[e - 1] <= L' ') e--;
            tl = tl.substr(b, e - b);
            bool match = (pl == L"partyanimals.exe") || (tl == L"party animals") || (tl == L"猛兽派对");
            if (match) {
                GameWindow g;
                g.hwnd = hwnd;
                g.title = title.empty() ? pname : title;
                g.pid = pid;
                g.pname = pname;
                c->results.push_back(g);
            }
            return TRUE;
        }
    };
    Ctx ctx;
    EnumWindows(&Ctx::cb, (LPARAM)&ctx);
    std::vector<GameWindow> out;
    std::vector<HWND> seen;
    for (auto& r : ctx.results) {
        bool dup = false;
        for (auto h : seen) if (h == r.hwnd) { dup = true; break; }
        if (dup) continue;
        seen.push_back(r.hwnd);
        out.push_back(r);
    }
    return out;
}

bool set_foreground(HWND hwnd) {
    try {
        if (IsIconic(hwnd)) {
            ShowWindow(hwnd, SW_RESTORE);
            Sleep(200);
        }
        HWND fg = GetForegroundWindow();
        if (fg == hwnd) return true;
        DWORD t_fg = GetWindowThreadProcessId(fg, nullptr);
        DWORD t_me = GetCurrentThreadId();
        AttachThreadInput(t_me, t_fg, TRUE);
        SetForegroundWindow(hwnd);
        BringWindowToTop(hwnd);
        AttachThreadInput(t_me, t_fg, FALSE);
        Sleep(150);
        return GetForegroundWindow() == hwnd;
    } catch (...) {
        return false;
    }
}

void get_cursor_pos(int& x, int& y) {
    POINT pt{};
    GetCursorPos(&pt);
    x = pt.x; y = pt.y;
}

void set_cursor_pos(int x, int y) {
    SetCursorPos(x, y);
}

void screen_size(int& w, int& h) {
    w = GetSystemMetrics(SM_CXSCREEN);
    h = GetSystemMetrics(SM_CYSCREEN);
}

void message_box_w(const std::wstring& text, const std::wstring& title, UINT flags) {
    try {
        MessageBoxW(nullptr, text.c_str(), title.c_str(), flags);
    } catch (...) {}
}
