#include "hotkeys.h"
#include "common.h"
#include <map>
#include <chrono>

#ifndef WM_APP_REBIND
#define WM_APP_REBIND (WM_APP + 1)
#endif

static const std::map<std::string, int>& vk_map() {
    static const std::map<std::string, int> m = []() {
        std::map<std::string, int> v;
        v["SPACE"] = 32; v["TAB"] = 9; v["ESC"] = 27; v["ESCAPE"] = 27;
        v["ENTER"] = 13; v["RETURN"] = 13; v["HOME"] = 36; v["END"] = 35;
        v["PAGEUP"] = 33; v["PGUP"] = 33; v["PRIOR"] = 33;
        v["PAGEDOWN"] = 34; v["PGDN"] = 34; v["NEXT"] = 34;
        v["INSERT"] = 45; v["INS"] = 45; v["DELETE"] = 46; v["DEL"] = 46;
        v["BACKSPACE"] = 8; v["LEFT"] = 37; v["UP"] = 38; v["RIGHT"] = 39; v["DOWN"] = 40;
        v["`"] = 192; v["-"] = 189; v["="] = 187; v["["] = 219; v["]"] = 221;
        v["\\"] = 220; v[";"] = 186; v["'"] = 222; v[","] = 188; v["."] = 190; v["/"] = 191;
        for (int i = 1; i <= 24; i++) v[fmt_str("F%d", i)] = 111 + i;
        for (int i = 0; i < 10; i++) v[fmt_str("NUM%d", i)] = 96 + i;
        for (char c = 'A'; c <= 'Z'; c++) v[std::string(1, c)] = (int)c;
        for (char c = '0'; c <= '9'; c++) v[std::string(1, c)] = (int)c;
        return v;
    }();
    return m;
}

static const std::map<std::string, int>& mod_map() {
    static const std::map<std::string, int> m = {
        { "CTRL", 2 }, { "CONTROL", 2 }, { "ALT", 1 }, { "SHIFT", 4 }, { "WIN", 8 }, { "WINDOWS", 8 },
    };
    return m;
}

bool parse_hotkey(const std::string& s, int& mods_out, int& vk_out) {
    if (s.empty()) return false;
    std::vector<std::string> parts;
    for (auto& p : split_str(s, '+')) {
        std::string t = trim_str(p);
        if (t.empty()) continue;
        parts.push_back(upper_str(t));
    }
    if (parts.empty()) return false;
    int mods = 0;
    for (size_t i = 0; i + 1 < parts.size(); i++) {
        auto it = mod_map().find(parts[i]);
        if (it == mod_map().end()) return false;
        mods |= it->second;
    }
    const std::string& main = parts.back();
    auto it = vk_map().find(main);
    if (it == vk_map().end()) return false;
    mods_out = mods | 0x4000; // MOD_NOREPEAT
    vk_out = it->second;
    return true;
}

std::string key_display(const std::string& s) {
    return upper_str(trim_str(s));
}

void HotkeyManager::start(const std::string& start_key, const std::string& stop_key, const std::string& focus_key) {
    bool already = false;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (running_) {
            start_key_ = start_key;
            stop_key_ = stop_key;
            focus_key_ = focus_key;
            already = true;
        } else {
            start_key_ = start_key;
            stop_key_ = stop_key;
            focus_key_ = focus_key;
            running_ = true;
            ready_ = false;
            thread_ = std::thread([this]() { run(); });
        }
    }
    if (already) {
        DWORD tid = 0;
        {
            std::lock_guard<std::mutex> g(mu_);
            tid = thread_id_;
        }
        if (tid) PostThreadMessageW(tid, WM_APP_REBIND, 0, 0);
        return;
    }
    std::unique_lock<std::mutex> lk(mu_);
    cv_.wait_for(lk, std::chrono::seconds(3), [this]() { return ready_; });
}

void HotkeyManager::rebind(const std::string& start_key, const std::string& stop_key, const std::string& focus_key) {
    DWORD tid = 0;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (!running_) return;
        start_key_ = start_key;
        stop_key_ = stop_key;
        focus_key_ = focus_key;
        tid = thread_id_;
    }
    if (tid) PostThreadMessageW(tid, WM_APP_REBIND, 0, 0);
}

void HotkeyManager::stop() {
    DWORD tid = 0;
    std::thread th;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (!running_) return;
        running_ = false;
        tid = thread_id_;
        th = std::move(thread_);
    }
    if (tid) PostThreadMessageW(tid, WM_QUIT, 0, 0);
    if (th.joinable()) th.join();
    {
        std::lock_guard<std::mutex> g(mu_);
        thread_id_ = 0;
    }
}

bool HotkeyManager::register_hotkeys() {
    UnregisterHotKey(nullptr, 1);
    UnregisterHotKey(nullptr, 2);
    UnregisterHotKey(nullptr, 3);
    std::string sk, tk, fk;
    {
        std::lock_guard<std::mutex> g(mu_);
        sk = start_key_;
        tk = stop_key_;
        fk = focus_key_;
    }
    struct Item { UINT id; std::string key; const wchar_t* label; };
    Item items[3] = { { 1, sk, L"开始" }, { 2, tk, L"停止" }, { 3, fk, L"专注模式" } };
    bool ok = true;
    for (auto& it : items) {
        int mods = 0, vk = 0;
        if (!parse_hotkey(it.key, mods, vk)) {
            if (!warned_ && on_error)
                on_error(fmt_wstr(L"热键「%s」格式无效（%s）", it.label, u8_to_w(it.key).c_str()));
            ok = false;
            continue;
        }
        if (!RegisterHotKey(nullptr, it.id, mods, vk)) {
            if (!warned_ && on_error)
                on_error(fmt_wstr(L"热键「%s」(%s) 注册失败：多半是上一个版本的窗口还开着，关掉旧的再试（本程序每 5 秒自动重试）",
                                  it.label, u8_to_w(key_display(it.key)).c_str()));
            ok = false;
        }
    }
    warned_ = ok;
    return ok;
}

void HotkeyManager::run() {
    MSG msg;
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
    {
        std::lock_guard<std::mutex> g(mu_);
        thread_id_ = GetCurrentThreadId();
    }
    if (!register_hotkeys()) {
        timer_id_ = SetTimer(nullptr, 1, 5000, nullptr);
    }
    {
        std::lock_guard<std::mutex> g(mu_);
        ready_ = true;
    }
    cv_.notify_all();
    while (true) {
        BOOL ret = GetMessageW(&msg, nullptr, 0, 0);
        if (ret == 0 || ret == -1) break;
        if (msg.message == WM_HOTKEY) {
            if (msg.wParam == 1) {
                try { if (on_start) on_start(); } catch (...) {}
            } else if (msg.wParam == 2) {
                try { if (on_stop) on_stop(); } catch (...) {}
            } else if (msg.wParam == 3) {
                try { if (on_focus) on_focus(); } catch (...) {}
            }
        } else if (msg.message == WM_TIMER && timer_id_ && msg.wParam == timer_id_) {
            if (register_hotkeys()) {
                KillTimer(nullptr, timer_id_);
                timer_id_ = 0;
            }
        } else if (msg.message == WM_APP_REBIND) {
            register_hotkeys();
        }
    }
    if (timer_id_) {
        KillTimer(nullptr, timer_id_);
        timer_id_ = 0;
    }
    UnregisterHotKey(nullptr, 1);
    UnregisterHotKey(nullptr, 2);
    UnregisterHotKey(nullptr, 3);
}
