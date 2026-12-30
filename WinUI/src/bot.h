#pragma once
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "config.h"
#include "img.h"
#include "input_ctl.h"
#include "json.h"
#include "logger.h"
#include "recognizer.h"

enum class BotState {
    IDLE = 0,
    CAST,
    WAIT_BITE,
    REEL,
    CAUGHT,
    EXTEND,
    PAUSED,
    STOPPED
};

std::string state_value(BotState s);
BotState state_from_value(const std::string& v);

struct FishEntry {
    std::string name;
    std::string weight;
    std::string time;
};

struct Stats {
    int casts = 0;
    int bites = 0;
    int caught = 0;
    int escaped = 0;
    int extends = 0;
    std::vector<FishEntry> fish;
    double start_time = 0.0;

    Json as_json() const;
    void clear_counts();
};

// ============================ TensionGauge ============================

struct TensionRead {
    bool ok = false;
    double pos = 0.0;
    bool has_vel = false;
    double vel = 0.0;
    bool has_green_end = false;
    double green_end = 0.0;
};

class TensionGauge {
public:
    TensionRead read(int L, int T, int W, int H);

private:
    struct Geo {
        bool has = false;
        int left = 0, right = 0, green_end = 0;
    };
    static void inset(int l2, int r2, int green_end, int& out_l, int& out_r, int& out_g);
    Geo band(const Image& hsv, int H, int rh);
    static std::vector<std::pair<double, double>> pointer_cands(const Image& hsv, int rw, int rh, const char* mode);

    Geo geo_;
    double geo_ts_ = 0.0;
    bool has_last_ = false;
    double last_pos_ = 0.0;
    double last_ts_ = 0.0;
};

bool tension_decide(bool has_pos, double pos, bool has_vel, double vel, bool pressed,
                    bool has_green_end, double green_end,
                    bool has_press_at, double press_at,
                    bool has_release_at, double release_at);

// ============================ Bot ============================

class Bot {
public:
    Bot(Recognizer& rec, MouseController& mouse, Logger& log,
        std::function<Config()> config_provider,
        std::function<void(const std::string&, const Json&)> emit);

    bool is_alive() const;
    bool start(HWND hwnd);
    HWND target_hwnd() const { return hwnd_; }
    void stop(const std::string& reason = "手动停止");
    std::string state_value_str() const;

    Stats stats_copy();
    void stats_clear();
    // 仅测试钩子（引擎自测用，正常流程不会调用）：向统计追加一条渔获
    void stats_push_fish_for_test(const FishEntry& e);
    // 仅测试钩子：直接触发一次传奇截图；正常流程由 do_caught 调用
    void capture_legendary_after_catch_for_test(const Config& cfg, int L, int T, int W, int H) {
        rect_L_ = L; rect_T_ = T; rect_W_ = W; rect_H_ = H;
        capture_legendary_after_catch(cfg);
    }

    std::string last_error;

private:
    struct GrabRoi {
        Image sub;
        int ox = 0, oy = 0, W = 0, H = 0;
    };
    struct TextRes {
        std::string text;
        std::vector<RecItem> items;
        double ms = 0.0;
        double ts = 0.0;
        int gen = 0;
    };
    struct Obs {
        std::string sys_text;
        std::string banner_text;
        std::string extend_text;
        std::string hint_text;
        std::string hint_state = "unknown";
        bool extend_hit = false;
        bool has_yes = false;
        double yes_cx = 0.0, yes_cy = 0.0;
        bool has_ext_center = false;
        double ext_cx = 0.0, ext_cy = 0.0;
        std::map<std::string, double> age;
    };
    struct Target {
        double x = 0.0, y = 0.0;
        std::wstring how;
    };

    void set_state(BotState s);
    void emit_stats();
    bool sleep_ms(int ms);
    void read_client();
    GrabRoi grab_roi(const std::string& name);
    ExclaimResult detect_exclaim();
    TextRes ocr_roi(const std::string& name);
    std::vector<std::string> kws(const std::string& key, const char* fallback);
    Obs snapshot();
    bool check_blockers(const Obs& obs);
    void request_pause(const std::string& reason);
    bool tick_sleep(double t0);
    void watch_loop();
    void run();
    void fail(const std::string& msg);
    Config cfg_now();
    void capture_legendary_after_catch(const Config& cfg);
    Target extend_target(const Obs& obs);
    BotState do_cast();
    BotState do_wait_bite();
    BotState do_reel();
    BotState do_caught();
    BotState do_extend();
    void do_pause(const std::string& reason);
    void finish(const std::string& reason);

    Recognizer& rec;
    MouseController& mouse;
    Logger& log;
    std::function<Config()> config_provider;
    std::function<void(const std::string&, const Json&)> emit;

    std::atomic<bool> main_alive_{ false };
    std::atomic<int> state_{ 0 };
    std::atomic<bool> stop_requested_{ false };
    std::atomic<bool> pause_requested_{ false };
    std::mutex pause_mu_;
    std::string pause_reason_;
    std::mutex stop_mu_;
    std::condition_variable stop_cv_;

    HWND hwnd_ = nullptr;
    Config cfg_;
    Stats stats_;
    std::mutex stats_mu_;
    std::thread thread_;
    std::thread watch_thread_;
    std::mutex life_mu_;

    int rect_L_ = 0, rect_T_ = 0, rect_W_ = 0, rect_H_ = 0;
    int extend_remaining_ = 0;
    bool legendary_pending_ = false;
    int anti_kick_recast_count_ = 0;
    std::mutex cache_mu_;
    std::map<std::string, TextRes> cache_;
    std::vector<std::string> watch_plan_;
    int gen_ = 0;
};
