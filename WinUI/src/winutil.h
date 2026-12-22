#pragma once
#include <windows.h>
#include <string>
#include <vector>

struct GameWindow {
    HWND hwnd = nullptr;
    std::wstring title;
    DWORD pid = 0;
    std::wstring pname;
};

void enable_dpi_awareness();
bool is_admin();
bool is_window(HWND hwnd);
bool is_elevated_window(HWND hwnd);
bool client_rect_screen(HWND hwnd, int& L, int& T, int& W, int& H);
std::vector<GameWindow> list_game_windows();
bool set_foreground(HWND hwnd);
void get_cursor_pos(int& x, int& y);
void set_cursor_pos(int x, int y);
void screen_size(int& w, int& h);
void message_box_w(const std::wstring& text, const std::wstring& title, UINT flags = 0x40);
