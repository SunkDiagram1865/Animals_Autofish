// AutofishEngine.exe —— 猛兽派对自动钓鱼的无窗口引擎后端（复用 src/bot|recognizer|ocr|hotkeys 等）
// 职责：运行真正的钓鱼状态机、热键、OCR；在 127.0.0.1:5180 提供 /api/* 供 Vue 网页壳驱动。
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <shellapi.h>

#include "common.h"
#include "config.h"
#include "logger.h"
#include "recognizer.h"
#include "bot.h"
#include "hotkeys.h"
#include "winutil.h"
#include "input_ctl.h"
#include "json.h"
#include "roi_overlay.h"
#include "toast_overlay.h"

#include <deque>
#include <mutex>
#include <thread>
#include <atomic>
#include <functional>
#include <string>
#include <vector>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>

#ifndef SOCKET_ERROR
#define SOCKET_ERROR (-1)
#endif

static Config g_cfg;
static std::mutex g_cfg_mu;
static std::mutex g_cfg_api_mu;   // 串行化 /api/config 的读-改-写-落盘，避免快速连续保存互相覆盖
static Logger* g_log = nullptr;
static Recognizer* g_rec = nullptr;
static HotkeyManager* g_hk = nullptr;
static Bot* g_bot = nullptr;

static std::mutex g_log_mu;
static std::deque<std::string> g_log_ring;

static std::mutex g_gw_mu;
static std::string g_gw_text = "未检测到游戏窗口（请先启动游戏并进入钓鱼地图）";

// 暂停事件（鱼桶满 / 鱼饵不足）：给 /api/state 与屏幕上方提示卡片共用。
static std::mutex g_pause_mu;
static std::atomic<unsigned long long> g_pause_seq{ 0 };
static std::string g_pause_reason;
// 自检钩子：保存 Bot 的 emit 回调，用于验证「bot 发出 paused 事件 → 屏幕提示」真实链路
static std::function<void(const std::string&, const Json&)> g_pause_test_emit;

// 专注模式：脚本运行期间按专注热键切换，每 focus_interval_s 秒自动把游戏窗口切到前台。
static std::atomic<bool> g_focus_mode{ false };
static std::atomic<unsigned long long> g_focus_seq{ 0 };
static std::mutex g_focus_mu;
static std::condition_variable g_focus_cv;

static Config cfg_snapshot() {
    std::lock_guard<std::mutex> g(g_cfg_mu);
    return g_cfg;
}

static void push_log_line(const std::string& line) {
    std::lock_guard<std::mutex> g(g_log_mu);
    g_log_ring.push_back(line);
    while (g_log_ring.size() > 400) g_log_ring.pop_front();
}

// 旧版 ui_app.py::on_pause / ui/dialogs.py::_Toast 的等价实现：
// 暂停时在屏幕上方弹常驻置顶卡片（不是窗口内 InfoBar），点击或按任意键关闭。
static void show_pause_toast(const std::string& reason) {
    std::string hk;
    { std::lock_guard<std::mutex> g(g_cfg_mu); hk = key_display(g_cfg.hotkey_start); }
    std::wstring title, body, icon;
    std::string shown = reason;
    if (reason == "bucket_full") {
        title = L"鱼桶满了";
        body = u8_to_w(fmt_str("鱼桶装满了，脚本已经停下。\n卖掉鱼、回到河边按 %s 重新开始。", hk.c_str()));
        icon = L"\uE7B8";
        shown = "鱼桶满了";
    } else if (reason == "no_bait") {
        title = L"鱼饵不足";
        body = u8_to_w(fmt_str("鱼饵用完了，脚本已经停下。\n买好鱼饵、回到河边按 %s 重新开始。", hk.c_str()));
        icon = L"\uE7BF";
        shown = "鱼饵不足";
    } else {
        title = L"脚本已暂停";
        body = u8_to_w(fmt_str("%s\n按 %s 重新开始。", reason.c_str(), hk.c_str()));
        icon = L"\uE769";
    }
    toast_overlay::show(title, body, icon);
    if (g_log) g_log->info(fmt_str("已在屏幕上方提醒「%s」，按任意键关闭", shown.c_str()));
}

static void on_pause_event(const std::string& reason) {
    if (g_log) g_log->warn("脚本已暂停：" + reason);
    {
        std::lock_guard<std::mutex> g(g_pause_mu);
        g_pause_reason = reason;
    }
    g_pause_seq.fetch_add(1);
    show_pause_toast(reason);
}

// 旧版 ui_app.py::request_start / main.cpp::request_start 的站位提醒：
// 开始时显示 3.2 秒后自动消失的卡片（无按键关闭提示），文案「请正对背部」。
static void show_start_toast() {
    toast_overlay::show(L"站位提醒", L"请正对背部", L"\uE81D", 3200, false);
    if (g_log) g_log->info("已在屏幕上方提醒「站位提醒」（请正对背部，3.2 秒自动消失）");
}

// 专注模式提示：与「站位提醒」同样使用 3.2 秒自动消失的顶部卡片，不抢焦点。
static int focus_interval_now() {
    return clamp_i(cfg_snapshot().focus_interval_s, 1, 3600);
}

static void show_focus_toast(bool on) {
    if (on) {
        std::string hk = key_display(cfg_snapshot().hotkey_focus);
        toast_overlay::show(
            L"专注模式",
            u8_to_w(fmt_str("已开启，每 %d 秒自动聚焦到游戏窗口\n按 %s 关闭", focus_interval_now(), hk.c_str())),
            L"\uF19D", 3200, false);
    } else {
        toast_overlay::show(L"专注模式", L"已关闭", L"\uF19D", 3200, false);
    }
}

// quiet=true 用于脚本退出/自动开启等场景，不弹卡片覆盖「站位提醒 / 脚本已停止」等提示。
static void set_focus_mode(bool on, bool quiet = false) {
    if (on && (!g_bot || !g_bot->is_alive())) {
        if (!quiet) {
            toast_overlay::show(L"专注模式", L"请先启动脚本", L"\uF19D", 3200, false);
            if (g_log) g_log->info("专注模式：脚本未运行，忽略开启请求");
        }
        return;
    }
    bool was = g_focus_mode.exchange(on);
    if (was == on) return;
    g_focus_seq.fetch_add(1);
    g_focus_cv.notify_all();
    if (g_log) g_log->info(fmt_str("专注模式%s（每 %d 秒自动聚焦到游戏窗口）",
                                  on ? "已开启" : "已关闭", focus_interval_now()));
    if (!quiet) show_focus_toast(on);
}

static void focus_worker() {
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(g_focus_mu);
            g_focus_cv.wait(lk, []() { return g_focus_mode.load(); });
        }
        while (g_focus_mode.load()) {
            HWND target = g_bot ? g_bot->target_hwnd() : nullptr;
            if (target && IsWindow(target)) set_foreground(target);
            std::unique_lock<std::mutex> lk(g_focus_mu);
            g_focus_cv.wait_for(lk, std::chrono::seconds(focus_interval_now()),
                                []() { return !g_focus_mode.load(); });
        }
    }
}

// 旧版 main.cpp tick 检测 was_running_ && !is_alive() && 非暂停 时的「脚本已停止」常驻卡片。
// 新引擎由 Bot 的 state 事件（"已停止"）直接触发，延迟更低且不依赖前端轮询。
static void show_stop_toast() {
    std::string hk;
    { std::lock_guard<std::mutex> g(g_cfg_mu); hk = key_display(g_cfg.hotkey_start); }
    std::wstring body = u8_to_w(fmt_str("脚本已经停下。\n按 %s 可以重新开始。", hk.c_str()));
    toast_overlay::show(L"脚本已停止", body, L"\uE71A", 0, true);
    if (g_log) g_log->info("已在屏幕上方提醒「脚本已停止」，按任意键关闭");
}

// 旧版 handle_event("error") 的「脚本提示」常驻卡片：脚本异常/失败时显示错误正文。
static void show_error_toast(const std::string& payload) {
    toast_overlay::show(L"脚本提示", u8_to_w(payload), L"\uE783", 0, true);
}

// ============================ 窗口 ============================

static std::string refresh_game_windows(bool emit_log) {
    std::vector<GameWindow> wins = list_game_windows();
    std::string text;
    if (wins.empty()) {
        text = "未检测到游戏窗口（请先启动游戏并进入钓鱼地图）";
    } else {
        size_t n = wins.size();
        for (size_t i = 0; i < n; i++) {
            int L = 0, T = 0, W = 0, H = 0;
            client_rect_screen(wins[i].hwnd, L, T, W, H);
            if (i) text += "；";
            text += w_to_u8(wins[i].title) + "(" + std::to_string(W) + "x" + std::to_string(H) + ")";
        }
    }
    {
        std::lock_guard<std::mutex> g(g_gw_mu);
        g_gw_text = text;
    }
    if (emit_log && g_log) {
        if (wins.empty()) g_log->warn("未检测到游戏窗口");
        else g_log->info("检测到游戏窗口：" + text);
    }
    return text;
}

static bool do_start(std::string& err) {
    if (g_bot->is_alive()) return true;
    std::vector<GameWindow> wins = list_game_windows();
    if (wins.empty()) {
        err = "没有检测到猛兽派对窗口。请确认：1) 游戏已启动并进入钓鱼地图；2) 游戏使用「无边框窗口」或「窗口化」模式，而不是独占全屏。";
        if (g_log) g_log->warn("未找到游戏窗口，无法启动脚本");
        return false;
    }
    HWND best = wins[0].hwnd;
    long long best_area = -1;
    for (auto& w : wins) {
        int L = 0, T = 0, W = 0, H = 0;
        client_rect_screen(w.hwnd, L, T, W, H);
        long long a = (long long)W * H;
        if (a > best_area) { best_area = a; best = w.hwnd; }
    }
    refresh_game_windows(false);
    if (g_log) g_log->info("正在启动脚本…");
    bool ok = g_bot->start(best);
    if (!ok) {
        err = "脚本启动失败（可能脚本已在运行中）";
        return false;
    }
    // 旧版 request_start：找到窗口后弹「站位提醒」3.2s 自动消失卡片
    show_start_toast();
    if (cfg_snapshot().focus_on_start) {
        set_focus_mode(true, /*quiet=*/true);
        if (g_log) g_log->info("专注模式已随脚本自动开启");
    }
    return true;
}

static void do_stop() {
    if (!g_bot || !g_bot->is_alive()) return;
    if (g_log) g_log->info("收到停止指令");
    set_focus_mode(false, /*quiet=*/true);
    g_bot->stop("手动停止");
}

// ============================ ROI 识别框覆盖层 ============================
// 与旧版桌面端一致：在游戏窗口客户区上方绘制 5 个识别区域的彩色描边方框
// （点击穿透、置顶、不抢焦点，跟随游戏窗口移动/缩放）。roi_overlay 的窗口与
// 绘制全部在 worker 线程里完成（窗口线程亲和），主线程只通过请求状态通信。

static std::mutex g_roi_mu;
static bool g_roi_want = false;
static HWND g_roi_game = nullptr;
static std::map<std::string, Roi> g_roi_map;
static unsigned long long g_roi_seq = 0;
static std::atomic<bool> g_roi_active{ false };
static std::once_flag g_roi_thread_once;

static HWND pick_largest_game_window() {
    std::vector<GameWindow> wins = list_game_windows();
    HWND best = nullptr;
    long long best_area = -1;
    for (auto& w : wins) {
        int L = 0, T = 0, W = 0, H = 0;
        client_rect_screen(w.hwnd, L, T, W, H);
        long long a = (long long)W * H;
        if (a > best_area) { best_area = a; best = w.hwnd; }
    }
    return best;
}

static void roi_overlay_worker() {
    HWND cur_game = nullptr;
    unsigned long long handled_seq = 0;
    bool started = false;
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        bool want;
        HWND game;
        std::map<std::string, Roi> roi;
        unsigned long long seq;
        {
            std::lock_guard<std::mutex> lk(g_roi_mu);
            want = g_roi_want;
            game = g_roi_game;
            roi = g_roi_map;
            seq = g_roi_seq;
        }

        if (!want) {
            if (started || roi_overlay::active()) {
                roi_overlay::stop();
                started = false;
                g_roi_active.store(false);
            }
            Sleep(80);
            continue;
        }

        // 游戏窗口未找到/已退出时自动重新查找（打开面板后再启动游戏也能显示）
        if (!game || !IsWindow(game)) {
            HWND found = pick_largest_game_window();
            if (found != game) {
                std::lock_guard<std::mutex> lk(g_roi_mu);
                if (g_roi_game == game) {
                    g_roi_game = found;
                    g_roi_seq++;
                    game = found;
                    seq = g_roi_seq;
                }
            }
        }

        if (!game || !IsWindow(game)) {
            if (started || roi_overlay::active()) {
                roi_overlay::stop();
                started = false;
            }
            g_roi_active.store(false);
        } else {
            if (!started || cur_game != game) {
                roi_overlay::start(game, roi);
                cur_game = game;
                handled_seq = seq;
                started = roi_overlay::active();
            } else if (handled_seq != seq) {
                roi_overlay::update(roi);
                handled_seq = seq;
            }
            if (roi_overlay::active()) roi_overlay::tick();
            g_roi_active.store(roi_overlay::active());
        }
        Sleep(80);
    }
}

static void ensure_roi_worker() {
    std::call_once(g_roi_thread_once, []() { std::thread(roi_overlay_worker).detach(); });
}

static void apply_patch_to_cfg(Config& c, const Json& p);
static std::string err_json(const std::string& msg);

// ============================ 每日钓鱼统计日志 ============================
// 与旧版桌面端一致：每钓到一条鱼自动追加写入 logs\fish_stats_YYYYMMDD.log，纯文本每行一条：
//   [HH:MM:SS]品质 鱼名（重量 千克）   例：[11:21:14]标准 鬼虎鱼（119.18 千克）
// 无需手动点「导出日志」。后台线程每 2s 检查一次新渔获。

static std::mutex g_fishlog_mu;
static size_t g_fish_logged = 0;

static void append_new_fish_to_daily_log(const Stats& st) {
    std::lock_guard<std::mutex> lk(g_fishlog_mu);
    size_t n = st.fish.size();
    if (n < g_fish_logged) g_fish_logged = 0;
    if (n <= g_fish_logged) return;
    try {
        std::wstring d = join_path(user_data_dir(), L"logs");
        ensure_dir(d);
        std::wstring p = join_path(d, L"fish_stats_" + u8_to_w(now_ymd8()) + L".log");
        static const char* Q[5] = { "标准", "非凡", "稀有", "史诗", "传奇" };
        std::string out;
        for (size_t i = g_fish_logged; i < n; i++) {
            const FishEntry& f = st.fish[i];
            std::string q;
            std::string fn = f.name.empty() ? "鱼" : f.name;
            if (!f.name.empty()) {
                size_t sp = f.name.find(' ');
                if (sp != std::string::npos) {
                    std::string head = f.name.substr(0, sp);
                    for (int k = 0; k < 5; k++) if (head == Q[k]) { q = head; fn = f.name.substr(sp + 1); break; }
                }
            }
            std::string t = f.time.empty() ? now_hms() : f.time;
            std::string line = "[" + t + "]";
            if (!q.empty()) line += q + " ";
            line += fn;
            if (!f.weight.empty()) line += "（" + f.weight + " 千克）";
            out += line + "\n";
        }
        write_file_utf8(p, out, true);
        g_fish_logged = n;
    } catch (...) {}
}

static void fish_log_worker() {
    for (;;) {
        try {
            if (g_bot) {
                Stats st = g_bot->stats_copy();
                append_new_fish_to_daily_log(st);
            }
        } catch (...) {}
        Sleep(2000);
    }
}

// 读取覆盖层当前状态：面板据此显示「游戏窗口 WxH」、各区域状态与拖动后的最新 ROI。
static void api_roi_overlay_get(int& status, std::string& out) {
    roi_overlay::Snapshot s = roi_overlay::snapshot();
    Json res = Json::obj();
    res.set("ok", Json::boolean(true));
    res.set("active", Json::boolean(s.active));
    res.set("width", Json::integer(s.width));
    res.set("height", Json::integer(s.height));
    res.set("edited", Json::boolean(s.edited));
    res.set("editSeq", Json::integer((long long)s.edit_seq));
    Json ro = Json::obj();
    for (const auto& k : roi_keys()) {
        auto it = s.roi.find(k);
        if (it == s.roi.end()) continue;
        Json a = Json::arr();
        a.push(Json::num(it->second.x0));
        a.push(Json::num(it->second.y0));
        a.push(Json::num(it->second.x1));
        a.push(Json::num(it->second.y1));
        ro.set(k, a);
    }
    res.set("roi", ro);
    status = 200;
    out = res.dump(0);
}

// 以归一化增量模拟拖动/缩放（自检与远程调试用；正常交互由覆盖层鼠标消息完成）。
static void api_roi_overlay_drag(const std::string& body, int& status, std::string& out) {
    bool ok = false;
    Json p = Json::parse(body, &ok);
    if (!ok || !p.is_obj()) { status = 400; out = err_json("请求格式错误"); return; }
    std::string key = p.get("key").as_str("");
    int handle = (int)p.get("handle").as_int(-1);
    double dx = p.get("dx").as_num(0.0), dy = p.get("dy").as_num(0.0);
    // apply_drag 直接改覆盖层 g_roi 并置脏标记，worker 的 tick() 会重绘；
    // 不要动 g_roi_seq，否则 worker 会 update() 清掉「已编辑」标记。
    bool changed = roi_overlay::apply_drag(key, handle, dx, dy);
    Json res = Json::obj();
    res.set("ok", Json::boolean(true));
    res.set("changed", Json::boolean(changed));
    status = 200;
    out = res.dump(0);
}

static void api_roi_overlay(const std::string& body, int& status, std::string& out) {
    bool ok = false;
    Json p = Json::parse(body, &ok);
    if (!ok || !p.is_obj()) { status = 400; out = err_json("请求格式错误"); return; }

    bool enabled = p.get("enabled").as_bool(false);
    Json res = Json::obj();
    if (!enabled) {
        {
            std::lock_guard<std::mutex> lk(g_roi_mu);
            g_roi_want = false;
            g_roi_seq++;
        }
        res.set("ok", Json::boolean(true));
        res.set("active", Json::boolean(false));
        status = 200;
        out = res.dump(0);
        return;
    }

    Config cfg = cfg_snapshot();
    std::map<std::string, Roi> roi = cfg.roi;
    if (p.has("roi") && p.get("roi").is_obj()) {
        Config tmp = cfg;
        apply_patch_to_cfg(tmp, p);
        roi = tmp.roi;
    }
    HWND game = pick_largest_game_window();
    {
        std::lock_guard<std::mutex> lk(g_roi_mu);
        g_roi_want = true;
        g_roi_game = game;
        g_roi_map = roi;
        g_roi_seq++;
    }
    ensure_roi_worker();
    res.set("ok", Json::boolean(true));
    res.set("active", Json::boolean(g_roi_active.load()));
    if (!game) res.set("message", Json::str("未检测到游戏窗口，启动游戏后会自动显示识别框"));
    status = 200;
    out = res.dump(0);
}

// ============================ 数据序列化 ============================

static Json read_config_json() {
    std::string text;
    if (read_file_utf8(config_path_w(), text)) {
        bool ok = false;
        Json j = Json::parse(text, &ok);
        if (ok && j.is_obj()) return j;
    }
    // 文件缺失/损坏：用内存配置落盘后重读
    try { Config c = cfg_snapshot(); c.save(); } catch (...) {}
    if (read_file_utf8(config_path_w(), text)) {
        bool ok = false;
        Json j = Json::parse(text, &ok);
        if (ok && j.is_obj()) return j;
    }
    return Json::obj();
}

static Json read_prefs_json() {
    Json def = Json::obj();
    def.set("minimize_on_start", Json::boolean(false));
    def.set("backdrop", Json::str("mica"));
    std::string text;
    if (!read_file_utf8(join_path(user_data_dir(), L"prefs.json"), text)) return def;
    bool ok = false;
    Json j = Json::parse(text, &ok);
    if (!ok || !j.is_obj()) return def;
    if (!j.has("minimize_on_start")) j.set("minimize_on_start", Json::boolean(false));
    if (!j.has("backdrop")) j.set("backdrop", Json::str("mica"));
    return j;
}

struct WebFishRow {
    std::string time, quality, name, weight_str;
};

static std::vector<WebFishRow> fish_rows_from_stats(const Stats& st, int counts[5], int& total) {
    static const char* Q[5] = { "标准", "非凡", "稀有", "史诗", "传奇" };
    for (int i = 0; i < 5; i++) counts[i] = 0;
    std::vector<WebFishRow> rows;
    for (auto& f : st.fish) {
        WebFishRow r;
        r.time = f.time;
        r.weight_str = f.weight;
        r.name = f.name;
        size_t sp = r.name.find(' ');
        if (sp != std::string::npos) {
            std::string head = r.name.substr(0, sp);
            for (int i = 0; i < 5; i++) {
                if (head == Q[i]) {
                    r.quality = head;
                    counts[i]++;
                    r.name = r.name.substr(sp + 1);
                    break;
                }
            }
        }
        rows.push_back(std::move(r));
    }
    total = (int)rows.size();
    return rows;
}

static Json stats_payload(const Stats& st) {
    int counts[5] = { 0, 0, 0, 0, 0 };
    int total = 0;
    auto rows = fish_rows_from_stats(st, counts, total);
    Json jr = Json::arr();
    for (auto& r : rows) {
        Json o = Json::obj();
        o.set("time", Json::str(r.time));
        o.set("quality", Json::str(r.quality));
        o.set("name", Json::str(r.name));
        double w = 0.0;
        try { w = std::stod(r.weight_str); } catch (...) { w = 0.0; }
        o.set("weight", Json::num(w, false));
        jr.push(o);
    }
    Json j = Json::obj();
    j.set("rows", jr);
    Json ca = Json::arr();
    for (int i = 0; i < 5; i++) ca.push(Json::integer(counts[i]));
    j.set("counts", ca);
    j.set("total", Json::integer(total));
    return j;
}

static std::string build_state_json() {
    Json j = Json::obj();
    j.set("config", read_config_json());
    j.set("prefs", read_prefs_json());

    Stats st = g_bot->stats_copy();
    j.set("stats", stats_payload(st));

    Json kpi = Json::obj();
    kpi.set("casts", Json::integer(st.casts));
    kpi.set("bites", Json::integer(st.bites));
    kpi.set("caught", Json::integer(st.caught));
    kpi.set("escaped", Json::integer(st.escaped));
    kpi.set("extended", Json::integer(st.extends));
    j.set("kpi", kpi);

    Json lines = Json::arr();
    {
        std::lock_guard<std::mutex> g(g_log_mu);
        for (auto& l : g_log_ring) lines.push(Json::str(l));
    }
    j.set("logLines", lines);
    j.set("running", Json::boolean(g_bot->is_alive()));
    j.set("state", Json::str(g_bot->state_value_str()));
    j.set("focusMode", Json::boolean(g_focus_mode.load()));

    refresh_game_windows(false);
    std::string gw;
    {
        std::lock_guard<std::mutex> g(g_gw_mu);
        gw = g_gw_text;
    }
    j.set("gameWindow", Json::str(gw));
    j.set("roiOverlay", Json::boolean(g_roi_active.load()));
    j.set("dataDir", Json::str(w_to_u8(user_data_dir())));
    j.set("pauseSeq", Json::integer((long long)g_pause_seq.load()));
    {
        std::lock_guard<std::mutex> g(g_pause_mu);
        j.set("pauseReason", Json::str(g_pause_reason));
    }
    return j.dump(0);
}

static std::string err_json(const std::string& msg) {
    Json j = Json::obj();
    j.set("ok", Json::boolean(false));
    j.set("error", Json::str(msg));
    return j.dump(0);
}

// ============================ API ============================

static void apply_patch_to_cfg(Config& c, const Json& p) {
    if (!p.is_obj()) return;
    if (p.has("cast_ms")) c.cast_ms = clamp_i((int)p.get("cast_ms").as_int(c.cast_ms), 100, 10000);
    if (p.has("wait_bite_timeout_s")) c.wait_bite_timeout_s = clamp_d(p.get("wait_bite_timeout_s").as_num(c.wait_bite_timeout_s), 5.0, 3600.0);
    if (p.has("reel_timeout_s")) c.reel_timeout_s = clamp_d(p.get("reel_timeout_s").as_num(c.reel_timeout_s), 5.0, 600.0);
    if (p.has("catch_wait_ms")) c.catch_wait_ms = clamp_i((int)p.get("catch_wait_ms").as_int(c.catch_wait_ms), 200, 10000);
    if (p.has("poll_interval_ms")) c.poll_interval_ms = clamp_i((int)p.get("poll_interval_ms").as_int(c.poll_interval_ms), 50, 2000);
    if (p.has("hotkey_start")) c.hotkey_start = p.get("hotkey_start").as_str(c.hotkey_start);
    if (p.has("hotkey_stop")) c.hotkey_stop = p.get("hotkey_stop").as_str(c.hotkey_stop);
    if (p.has("hotkey_focus")) c.hotkey_focus = p.get("hotkey_focus").as_str(c.hotkey_focus);
    if (p.has("focus_interval_s")) c.focus_interval_s = clamp_i((int)p.get("focus_interval_s").as_int(c.focus_interval_s), 1, 3600);
    if (p.has("focus_on_start")) c.focus_on_start = p.get("focus_on_start").as_bool(c.focus_on_start);
    if (p.has("legendary_screenshot")) c.legendary_screenshot = p.get("legendary_screenshot").as_bool(c.legendary_screenshot);
    if (p.has("extend_count")) c.extend_count = clamp_i((int)p.get("extend_count").as_int(c.extend_count), -1, 9999);
    if (p.has("verify_bottom_hint")) c.verify_bottom_hint = p.get("verify_bottom_hint").as_bool(c.verify_bottom_hint);
    if (p.has("anti_kick")) c.anti_kick = p.get("anti_kick").as_bool(c.anti_kick);
    if (p.has("sound_pc")) c.sound_pc = p.get("sound_pc").as_bool(c.sound_pc);
    if (p.has("debug")) c.debug = p.get("debug").as_bool(c.debug);
    if (p.has("tension_enabled")) c.tension_enabled = p.get("tension_enabled").as_bool(c.tension_enabled);
    if (p.has("tension_min")) c.tension_min = clamp_i((int)p.get("tension_min").as_int(c.tension_min), 0, 99);
    if (p.has("tension_max")) c.tension_max = clamp_i((int)p.get("tension_max").as_int(c.tension_max), std::max(c.tension_min + 1, 1), 100);
    if (p.has("roi") && p.get("roi").is_obj()) {
        for (auto& kv : p.get("roi").o) {
            const Json& v = kv.second;
            if (!v.is_arr() || v.a.size() < 4) continue;
            Roi r;
            r.x0 = clamp_d(v.a[0].as_num(), 0.0, 1.0);
            r.y0 = clamp_d(v.a[1].as_num(), 0.0, 1.0);
            r.x1 = clamp_d(v.a[2].as_num(), 0.0, 1.0);
            r.y1 = clamp_d(v.a[3].as_num(), 0.0, 1.0);
            if (r.x1 > r.x0 && r.y1 > r.y0) c.roi[kv.first] = r;
        }
    }
    if (p.has("keywords") && p.get("keywords").is_obj()) {
        for (auto& kv : p.get("keywords").o) {
            const Json& v = kv.second;
            if (!v.is_arr()) continue;
            std::vector<std::string> kws;
            for (auto& s : v.a) {
                std::string t = s.as_str();
                if (!t.empty()) kws.push_back(t);
            }
            if (!kws.empty()) c.keywords[kv.first] = kws;
        }
    }
}

static void api_config(const std::string& body, int& status, std::string& out) {
    std::lock_guard<std::mutex> cfg_api_lock(g_cfg_api_mu);
    bool ok = false;
    Json patch = Json::parse(body, &ok);
    if (!ok || !patch.is_obj()) { status = 400; out = err_json("请求格式错误"); return; }

    Config c = cfg_snapshot();
    apply_patch_to_cfg(c, patch);
    c.tension_min = clamp_i(c.tension_min, 0, 99);
    c.tension_max = clamp_i(c.tension_max, c.tension_min + 1, 100);
    {
        std::lock_guard<std::mutex> g(g_cfg_mu);
        g_cfg = c;
    }
    try { c.save(); } catch (...) {}
    try { if (g_rec) g_rec->set_keywords(c.keywords); } catch (...) {}
    try { if (g_hk) g_hk->rebind(c.hotkey_start, c.hotkey_stop, c.hotkey_focus); } catch (...) {}
    if (patch.has("roi")) {
        std::lock_guard<std::mutex> lk(g_roi_mu);
        if (g_roi_want) { g_roi_map = c.roi; g_roi_seq++; }
    }
    if (g_log) g_log->info("设置已保存：" + w_to_u8(config_path_w()));

    Json res = Json::obj();
    res.set("ok", Json::boolean(true));
    res.set("config", read_config_json());
    status = 200;
    out = res.dump(0);
}

static void api_prefs(const std::string& body, int& status, std::string& out) {
    bool ok = false;
    Json patch = Json::parse(body, &ok);
    if (!ok || !patch.is_obj()) { status = 400; out = err_json("请求格式错误"); return; }
    Json cur = read_prefs_json();
    for (auto& kv : patch.o) cur.set(kv.first, kv.second);
    try {
        std::wstring dir = user_data_dir();
        write_file_utf8(join_path(dir, L"prefs.json"), cur.dump(2));
    } catch (...) {}
    Json res = Json::obj();
    res.set("ok", Json::boolean(true));
    res.set("prefs", cur);
    status = 200;
    out = res.dump(0);
}

static void api_control(const std::string& body, int& status, std::string& out) {
    bool ok = false;
    Json p = Json::parse(body, &ok);
    if (!ok || !p.is_obj()) { status = 400; out = err_json("请求格式错误"); return; }
    std::string action = p.get("action").as_str();
    if (action == "start") {
        std::string err;
        if (!do_start(err)) { status = 400; out = err_json(err); return; }
        Sleep(150);
        Json j = Json::obj();
        j.set("ok", Json::boolean(true));
        j.set("running", Json::boolean(g_bot->is_alive()));
        j.set("state", Json::str(g_bot->state_value_str()));
        status = 200;
        out = j.dump(0);
        return;
    }
    if (action == "stop") {
        do_stop();
        Sleep(150);
        Json j = Json::obj();
        j.set("ok", Json::boolean(true));
        j.set("running", Json::boolean(g_bot->is_alive()));
        status = 200;
        out = j.dump(0);
        return;
    }
    status = 400;
    out = err_json("unknown action");
}

static std::string format_fish_stats(const Stats& st) {
    int counts[5] = { 0, 0, 0, 0, 0 };
    int total = 0;
    auto rows = fish_rows_from_stats(st, counts, total);
    static const char* Q[5] = { "标准", "非凡", "稀有", "史诗", "传奇" };
    std::string out;
    out += "钓鱼统计\n";
    out += "生成时间：" + now_ymdhms() + "\n";
    out += "本次共钓到：" + std::to_string(total) + " 条\n";
    out += "品质统计：";
    for (int i = 0; i < 5; i++) { if (i) out += " | "; out += std::string(Q[i]) + " " + std::to_string(counts[i]); }
    out += "\n";
    out += "品质概率：";
    for (int i = 0; i < 5; i++) {
        if (i) out += " | ";
        long long pct = total ? (long long)std::llround(100.0 * counts[i] / total) : 0;
        out += std::string(Q[i]) + " " + std::to_string(pct) + "%";
    }
    out += "\n----------------------------------------\n";
    for (auto& r : rows) {
        std::string line = "[" + r.time + "]";
        if (!r.quality.empty()) line += r.quality + " ";
        line += r.name;
        if (!r.weight_str.empty()) line += "（" + r.weight_str + " 千克）";
        out += line + "\n";
    }
    return out;
}

static void api_export(int& status, std::string& out) {
    try {
        Stats st = g_bot->stats_copy();
        std::wstring dir = join_path(user_data_dir(), L"logs");
        ensure_dir(dir);
        write_file_utf8(join_path(dir, L"fish_stats.log"), format_fish_stats(st));
        int total = (int)st.fish.size();
        Json j = Json::obj();
        j.set("ok", Json::boolean(true));
        j.set("total", Json::integer(total));
        status = 200;
        out = j.dump(0);
    } catch (...) {
        status = 500;
        out = err_json("导出失败");
    }
}

// ============================ HTTP ============================

static bool send_all(SOCKET s, const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int n = send(s, data + sent, (int)std::min<size_t>(len - sent, 1 << 20), 0);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

static void respond(SOCKET s, int status, const std::string& body) {
    const char* reason = status == 200 ? "OK" : (status == 400 ? "Bad Request" : (status == 404 ? "Not Found" : "Error"));
    std::string head = "HTTP/1.1 " + std::to_string(status) + " " + reason + "\r\n";
    head += "Content-Type: application/json; charset=utf-8\r\n";
    head += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    head += "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    if (send_all(s, head.data(), head.size())) send_all(s, body.data(), body.size());
}

static void handle_client(SOCKET c) {
    DWORD to = 5000;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof(to));
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, (const char*)&to, sizeof(to));

    std::string buf;
    char tmp[8192];
    size_t header_end = std::string::npos;
    while (header_end == std::string::npos) {
        int n = recv(c, tmp, sizeof(tmp), 0);
        if (n <= 0) { closesocket(c); return; }
        buf.append(tmp, (size_t)n);
        header_end = buf.find("\r\n\r\n");
        if (buf.size() > 1u << 20) { closesocket(c); return; }
    }
    std::string head = buf.substr(0, header_end);
    std::string body = buf.substr(header_end + 4);

    size_t line_end = head.find("\r\n");
    std::string req_line = line_end == std::string::npos ? head : head.substr(0, line_end);
    size_t sp1 = req_line.find(' ');
    size_t sp2 = sp1 == std::string::npos ? std::string::npos : req_line.find(' ', sp1 + 1);
    std::string method = sp1 == std::string::npos ? "" : req_line.substr(0, sp1);
    std::string path = sp1 == std::string::npos ? "" : (sp2 == std::string::npos ? req_line.substr(sp1 + 1) : req_line.substr(sp1 + 1, sp2 - sp1 - 1));
    size_t q = path.find('?');
    if (q != std::string::npos) path.resize(q);

    size_t content_length = 0;
    {
        std::string hl = lower_str(head);
        size_t p = hl.find("content-length:");
        if (p != std::string::npos) content_length = (size_t)_strtoui64(head.c_str() + p + 15, nullptr, 10);
    }
    while (body.size() < content_length) {
        int n = recv(c, tmp, sizeof(tmp), 0);
        if (n <= 0) break;
        body.append(tmp, (size_t)n);
    }
    if (body.size() > content_length) body.resize(content_length);

    int status = 200;
    std::string out;
    try {
        if (method == "GET" && path == "/api/state") {
            out = build_state_json();
        } else if (method == "GET" && path == "/api/ping") {
            Json j = Json::obj();
            j.set("ok", Json::boolean(true));
            j.set("engine", Json::str("AutofishEngine"));
            out = j.dump(0);
        } else if (method == "POST" && path == "/api/config") {
            api_config(body, status, out);
        } else if (method == "POST" && path == "/api/prefs") {
            api_prefs(body, status, out);
        } else if (method == "POST" && path == "/api/control") {
            api_control(body, status, out);
        } else if (method == "GET" && path == "/api/roi/overlay") {
            api_roi_overlay_get(status, out);
        } else if (method == "POST" && path == "/api/roi/overlay") {
            api_roi_overlay(body, status, out);
        } else if (method == "POST" && path == "/api/roi/overlay/drag") {
            api_roi_overlay_drag(body, status, out);
        } else if (method == "GET" && path == "/api/toast") {
            auto s = toast_overlay::snapshot();
            Json j = Json::obj();
            j.set("ok", Json::boolean(true));
            j.set("active", Json::boolean(s.active));
            j.set("seq", Json::integer((long long)s.seq));
            j.set("shown", Json::integer((long long)s.shown));
            j.set("title", Json::str(w_to_u8(s.title)));
            j.set("body", Json::str(w_to_u8(s.body)));
            j.set("auto_ms", Json::integer(s.auto_ms));
            j.set("key_hint", Json::boolean(s.key_hint));
            out = j.dump(0);
        } else if (method == "POST" && path == "/api/toast/test") {
            // 仅本地回环自检：覆盖旧版全部提示场景，与真实事件走同一条路径
            bool ok = false;
            Json p = Json::parse(body, &ok);
            std::string scenario = (ok && p.is_obj()) ? p.get("scenario").as_str("") : "";
            std::string reason = (ok && p.is_obj()) ? p.get("reason").as_str("bucket_full") : "bucket_full";
            if (scenario == "start") show_start_toast();
            else if (scenario == "stop") show_stop_toast();
            else if (scenario == "error") show_error_toast("测试错误：脚本异常终止（自检）");
            else if (scenario == "focus") show_focus_toast(true);
            else if (scenario == "focus_off") show_focus_toast(false);
            else if (scenario == "focus_need_start") set_focus_mode(true, false);
            else on_pause_event(reason);
            Json j = Json::obj();
            j.set("ok", Json::boolean(true));
            j.set("scenario", Json::str(scenario.empty() ? std::string("paused") : scenario));
            j.set("reason", Json::str(reason));
            out = j.dump(0);
        } else if (method == "POST" && path == "/api/toast/hide") {
            toast_overlay::hide();
            Json j = Json::obj();
            j.set("ok", Json::boolean(true));
            out = j.dump(0);
        } else if (method == "POST" && path == "/api/refresh") {
            refresh_game_windows(true);
            std::string gw;
            { std::lock_guard<std::mutex> g(g_gw_mu); gw = g_gw_text; }
            Json j = Json::obj();
            j.set("ok", Json::boolean(true));
            j.set("gameWindow", Json::str(gw));
            out = j.dump(0);
        } else if (method == "POST" && path == "/api/stats/export") {
            api_export(status, out);
        } else if (method == "POST" && path == "/api/stats/clear") {
            g_bot->stats_clear();
            if (g_log) g_log->info("已清除统计数据");
            Json j = Json::obj();
            j.set("ok", Json::boolean(true));
            out = j.dump(0);
        } else if (method == "POST" && path == "/api/logs/clear") {
            {
                std::lock_guard<std::mutex> g(g_log_mu);
                g_log_ring.clear();
            }
            Json j = Json::obj();
            j.set("ok", Json::boolean(true));
            out = j.dump(0);
        } else if (method == "POST" && path == "/api/open-logs") {
            try {
                std::wstring logs = join_path(user_data_dir(), L"logs");
                ensure_dir(logs);
                ShellExecuteW(nullptr, L"open", logs.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } catch (...) {}
            Json j = Json::obj();
            j.set("ok", Json::boolean(true));
            out = j.dump(0);
        } else {
            status = 404;
            out = err_json("not found");
        }
    } catch (const std::exception& e) {
        status = 500;
        out = err_json(std::string("engine error: ") + e.what());
    } catch (...) {
        status = 500;
        out = err_json("engine error");
    }
    respond(c, status, out);
    closesocket(c);
}

// ============================ 入口 ============================

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    enable_dpi_awareness();

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;

    int port = 5180;
    if (const char* e = std::getenv("AUTOFISH_ENGINE_PORT")) {
        int p = std::atoi(e);
        if (p > 0 && p < 65536) port = p;
    }

    // 先占端口：如果已有引擎实例在跑，直接静默退出
    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) return 2;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((u_short)port);
    if (bind(ls, (sockaddr*)&addr, sizeof(addr)) != 0) {
        closesocket(ls);
        WSACleanup();
        return 0; // 已有实例
    }
    if (listen(ls, 16) != 0) {
        closesocket(ls);
        WSACleanup();
        return 1;
    }

    g_cfg = Config::load();
    if (!path_exists(config_path_w())) {
        try { g_cfg.save(); } catch (...) {}
    }

    Logger log("INFO");
    g_log = &log;
    log.add_listener([](const std::string& line) { push_log_line(line); });

    Recognizer rec(g_cfg.keywords);
    g_rec = &rec;
    MouseController mouse;
    HotkeyManager hk;
    g_hk = &hk;

    auto emitter = [](const std::string& kind, const Json& payload) {
        if (!g_log) return;
        if (kind == "error") {
            set_focus_mode(false, /*quiet=*/true);
            g_log->error(payload.as_str());
            show_error_toast(payload.as_str());          // 脚本提示（常驻）
        } else if (kind == "paused") {
            set_focus_mode(false, /*quiet=*/true);
            on_pause_event(payload.as_str());
        } else if (kind == "state" && payload.as_str() == "已停止") {
            set_focus_mode(false, /*quiet=*/true);
            show_stop_toast();                            // 脚本已停止（常驻）
        }
    };
    g_pause_test_emit = emitter;
    Bot bot(rec, mouse, log, []() { return cfg_snapshot(); }, emitter);
    g_bot = &bot;
    if (const char* tp = std::getenv("AUTOFISH_TEST_PAUSE")) {
        // 仅测试钩子：模拟 bot 真正发出 paused 事件，验证屏幕上方提示链路
        std::string reason = tp;
        std::thread([reason]() {
            Sleep(800);
            if (g_pause_test_emit) g_pause_test_emit("paused", Json::str(reason));
        }).detach();
    }
    if (const char* te = std::getenv("AUTOFISH_TEST_EMIT")) {
        // 仅测试钩子：模拟 bot 真正发出 state="已停止" / error 事件，验证常驻提示链路
        std::string ev = te;
        std::thread([ev]() {
            Sleep(800);
            if (!g_pause_test_emit) return;
            if (ev == "stop") g_pause_test_emit("state", Json::str("已停止"));
            else if (ev == "error") g_pause_test_emit("error", Json::str("测试：脚本异常终止"));
            else if (ev == "start") show_start_toast();
        }).detach();
    }
    if (std::getenv("AUTOFISH_TEST_FISH")) {
        // 仅测试钩子：注入两条假渔获，用于验证「钓鱼统计自动写入每日日志」
        std::string pn, pw;
        Recognizer::parse_fish("钓到了 鬼虎鱼★ 标准 119.18 千克", &pn, &pw);
        if (g_log) g_log->info("test_parse_fish name=[" + pn + "] weight=[" + pw + "]");
        bot.stats_push_fish_for_test({ "非凡 蓝鳍鱼", "2.50", "12:00:01" });
        bot.stats_push_fish_for_test({ "标准 鲤鱼", "1.20", "12:00:02" });
    }

    hk.on_start = []() { std::string err; do_start(err); };
    hk.on_stop = []() { do_stop(); };
    hk.on_focus = []() { set_focus_mode(!g_focus_mode.load()); };
    hk.on_error = [](const std::wstring& msg) { if (g_log) g_log->error(w_to_u8(msg)); };

    std::thread warm([&rec]() { try { rec.warmup(); } catch (...) {} });
    warm.detach();

    hk.start(g_cfg.hotkey_start, g_cfg.hotkey_stop, g_cfg.hotkey_focus);
    std::thread(focus_worker).detach();

    ensure_roi_worker();
    std::thread(fish_log_worker).detach();
    refresh_game_windows(false);
    log.info("自动钓鱼引擎已启动（WebUI 后端，端口 " + std::to_string(port) + "）");
    log.info(fmt_str("热键：开始 %s / 停止 %s / 专注模式 %s",
                     key_display(g_cfg.hotkey_start).c_str(),
                     key_display(g_cfg.hotkey_stop).c_str(),
                     key_display(g_cfg.hotkey_focus).c_str()));

    for (;;) {
        SOCKET c = accept(ls, nullptr, nullptr);
        if (c == INVALID_SOCKET) { Sleep(10); continue; }
        std::thread([c]() { handle_client(c); }).detach();
    }
    return 0;
}
