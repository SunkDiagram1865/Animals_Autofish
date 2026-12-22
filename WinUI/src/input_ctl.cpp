#include "input_ctl.h"
#include "winutil.h"
#include <thread>
#include <chrono>

void MouseController::send(DWORD flags) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = flags;
    // SendInput 偶尔返回 0（注入被丢弃：焦点切换/UIPI 等），此时按键根本没送到游戏。
    // 正常路径只发一次，失败时短暂等待后补发一次，避免「识别到感叹号但不收竿」。
    for (int i = 0; i < 2; i++) {
        if (SendInput(1, &in, sizeof(INPUT)) == 1) return;
        Sleep(5);
    }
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
