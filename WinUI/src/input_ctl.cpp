#include "input_ctl.h"
#include "winutil.h"
#include <thread>
#include <chrono>

void MouseController::send(DWORD flags) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flags;
    SendInput(1, &in, sizeof(INPUT));
}

void MouseController::left_down() {
    std::lock_guard<std::mutex> g(mu);
    if (down_flag) return;
    send(MOUSEEVENTF_LEFTDOWN);
    down_flag = true;
}

void MouseController::left_up() {
    std::lock_guard<std::mutex> g(mu);
    send(MOUSEEVENTF_LEFTUP);
    down_flag = false;
}

void MouseController::click(int hold_ms) {
    left_down();
    int ms = hold_ms < 10 ? 10 : hold_ms;
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    left_up();
}

void MouseController::move_to(int x, int y, int steps, int duration_ms) {
    int cx = 0, cy = 0;
    get_cursor_pos(cx, cy);
    if (steps < 1) steps = 1;
    for (int i = 1; i <= steps; i++) {
        int px = (int)(cx + (x - cx) * i / (double)steps);
        int py = (int)(cy + (y - cy) * i / (double)steps);
        set_cursor_pos(px, py);
        double s = duration_ms / 1000.0 / steps;
        if (s < 0.001) s = 0.001;
        std::this_thread::sleep_for(std::chrono::duration<double>(s));
    }
    set_cursor_pos(x, y);
}
