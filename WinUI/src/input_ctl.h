#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <cstdint>
#include <mutex>

struct MouseController {
    std::mutex mu;
    bool down_flag = false;

    void send(DWORD flags);
    void left_down();
    void left_up();
    void release_all() { left_up(); }
    void click(int hold_ms = 60);
    void move_to(int x, int y, int steps = 8, int duration_ms = 300);
};
