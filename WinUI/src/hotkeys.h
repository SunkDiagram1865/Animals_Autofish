#pragma once
#include <string>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <windows.h>

bool parse_hotkey(const std::string& s, int& mods, int& vk);
std::string key_display(const std::string& s);

class HotkeyManager {
public:
    std::function<void()> on_start;
    std::function<void()> on_stop;
    std::function<void()> on_focus;
    std::function<void(const std::wstring&)> on_error;

    void start(const std::string& start_key, const std::string& stop_key, const std::string& focus_key = "3");
    void rebind(const std::string& start_key, const std::string& stop_key, const std::string& focus_key = "3");
    void stop();

private:
    bool register_hotkeys();
    void run();

    std::mutex mu_;
    std::condition_variable cv_;
    bool ready_ = false;
    bool running_ = false;
    bool warned_ = false;
    std::thread thread_;
    DWORD thread_id_ = 0;
    std::string start_key_, stop_key_, focus_key_;
    UINT_PTR timer_id_ = 0;
};
