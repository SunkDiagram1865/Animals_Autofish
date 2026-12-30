#pragma once
#include <string>
#include <vector>
#include <map>

extern const wchar_t* APP_NAME_CN;
extern const wchar_t* APP_VERSION;
extern const wchar_t* APP_DIR_NAME;

struct Roi {
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    double* data() { return &x0; }
    const double* data() const { return &x0; }
};

const std::vector<std::string>& roi_keys();      // exclaim, catch_banner, sys_msg, extend_dialog, bottom_hint
const std::vector<std::string>& keyword_keys();  // bucket_full ... hint_casting

std::map<std::string, Roi> default_roi();
std::map<std::string, Roi> default_roi_colors(); // not used as Roi; placeholder avoided
inline std::map<std::string, Roi> default_roi_map() { return default_roi(); }
std::map<std::string, std::vector<std::string>> default_keywords();

std::wstring roi_label_cn(const std::string& key);
std::wstring roi_color_hex(const std::string& key);

struct Config {
    int cast_ms = 900;
    double wait_bite_timeout_s = 60.0;
    double reel_timeout_s = 40.0;
    int catch_wait_ms = 1600;
    int poll_interval_ms = 200;
    std::string hotkey_start = "1";
    std::string hotkey_stop = "2";
    std::string hotkey_focus = "3";
    int focus_interval_s = 5;
    bool focus_on_start = false;
    bool legendary_screenshot = false;
    int extend_count = 0;
    bool verify_bottom_hint = true;
    bool anti_kick = false;
    bool sound_pc = true;
    bool debug = false;
    bool tension_enabled = true;
    int tension_min = 0;
    int tension_max = 21;
    std::map<std::string, Roi> roi;
    std::map<std::string, std::vector<std::string>> keywords;

    Config();

    static Config load();                       // from user_data_dir()/config.json
    std::wstring save() const;                  // to user_data_dir()/config.json, returns path
    std::wstring save_to(const std::wstring& path) const;
};

std::wstring config_path_w();
