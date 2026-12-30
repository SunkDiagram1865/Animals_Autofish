#include "bot.h"
#include "common.h"
#include "winutil.h"
#include "logger.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <stdexcept>

static const BotState NONE_STATE = (BotState)-1;

std::string state_value(BotState s) {
    switch (s) {
        case BotState::IDLE: return "未运行";
        case BotState::CAST: return "抛竿";
        case BotState::WAIT_BITE: return "等待上钩";
        case BotState::REEL: return "收竿中";
        case BotState::CAUGHT: return "收鱼";
        case BotState::EXTEND: return "处理延时弹窗";
        case BotState::PAUSED: return "已暂停";
        case BotState::STOPPED: return "已停止";
    }
    return "未运行";
}

BotState state_from_value(const std::string& v) {
    if (v == "未运行") return BotState::IDLE;
    if (v == "抛竿") return BotState::CAST;
    if (v == "等待上钩") return BotState::WAIT_BITE;
    if (v == "收竿中") return BotState::REEL;
    if (v == "收鱼") return BotState::CAUGHT;
    if (v == "处理延时弹窗") return BotState::EXTEND;
    if (v == "已暂停") return BotState::PAUSED;
    if (v == "已停止") return BotState::STOPPED;
    return BotState::IDLE;
}

Json Stats::as_json() const {
    Json j = Json::obj();
    j.set("casts", Json::integer(casts));
    j.set("bites", Json::integer(bites));
    j.set("caught", Json::integer(caught));
    j.set("escaped", Json::integer(escaped));
    j.set("extends", Json::integer(extends));
    Json f = Json::arr();
    for (const auto& e : fish) {
        Json a = Json::arr();
        a.push(Json::str(e.name));
        a.push(Json::str(e.weight));
        a.push(Json::str(e.time));
        f.push(a);
    }
    j.set("fish", f);
    double elapsed = start_time ? (now_unix() - start_time) : 0.0;
    j.set("elapsed", Json::num(elapsed, false));
    return j;
}

void Stats::clear_counts() {
    casts = bites = caught = escaped = extends = 0;
    fish.clear();
}

// ============================ TensionGauge ============================

void TensionGauge::inset(int l2, int r2, int green_end, int& out_l, int& out_r, int& out_g) {
    const double BAND_INSET_L = 0.072, BAND_INSET_R = 0.062;
    int span = std::max(1, r2 - l2);
    int nl = l2 + (int)py_round(span * BAND_INSET_L);
    int nr = r2 - (int)py_round(span * BAND_INSET_R);
    if (nr - nl < 10) { out_l = l2; out_r = r2; out_g = green_end; return; }
    int g = nl + (int)py_round((green_end - l2) / (double)span * (nr - nl));
    out_l = nl; out_r = nr; out_g = g;
}

TensionGauge::Geo TensionGauge::band(const Image& hsv, int H, int rh) {
    const double BAND_DX = 0.021, BAND_W = 0.338;
    int rw = hsv.w;
    std::vector<int> gcnt(rw, 0), rcnt(rw, 0);
    for (int y = 0; y < hsv.h; y++) {
        const uint8_t* row = hsv.row(y);
        for (int x = 0; x < rw; x++) {
            int h = row[x * 3 + 0], s = row[x * 3 + 1], v = row[x * 3 + 2];
            if (h >= 38 && h <= 62 && s >= 55 && s <= 120 && v >= 165 && v <= 240) gcnt[x]++;
            if ((h <= 9 || h >= 172) && s >= 140 && v >= 160) rcnt[x]++;
        }
    }
    int gthr = std::max(3, rh / 50);
    int rthr = std::max(3, rh / 70);
    bool has_gc = false, has_rc = false;
    int min_gc = 0, max_gc = 0, max_rc = 0;
    for (int x = 0; x < rw; x++) {
        if (gcnt[x] >= gthr) {
            if (!has_gc) { min_gc = x; has_gc = true; }
            max_gc = x;
        }
        if (rcnt[x] >= rthr) { has_rc = true; max_rc = x; }
    }
    if (has_gc && has_rc) {
        int l2 = min_gc, r2 = max_rc;
        double d = (double)(r2 - l2);
        double lo = 0.75 * BAND_W * H, hi = 1.3 * BAND_W * H;
        if (d >= lo && d <= hi) {
            Geo g;
            g.has = true;
            inset(l2, r2, max_gc, g.left, g.right, g.green_end);
            if (geo_.has && std::fabs((double)(g.left - geo_.left)) <= 6 && std::fabs((double)(g.right - geo_.right)) <= 6)
                return geo_;
            geo_ = g;
            return g;
        }
    }
    if (geo_.has) return geo_;
    int l2 = (int)(BAND_DX * H);
    int r2 = (int)((BAND_DX + BAND_W) * H);
    Geo g;
    g.has = true;
    inset(l2, r2, (int)(l2 + BAND_W * H * 0.807), g.left, g.right, g.green_end);
    return g; // not cached in geo_ (same as Python)
}

std::vector<std::pair<double, double>> TensionGauge::pointer_cands(const Image& hsv, int rw, int rh, const char* mode) {
    int smin, vmin, thr, wmin, wmax, maxcx = -1;
    if (strcmp(mode, "strict") == 0) {
        smin = 180; vmin = 215; thr = std::max(6, (int)(0.1 * rh)); wmin = 6; wmax = (int)(0.09 * rw);
    } else if (strcmp(mode, "loose") == 0) {
        smin = 150; vmin = 170; thr = std::max(6, (int)(0.1 * rh)); wmin = 6; wmax = (int)(0.09 * rw);
    } else {
        smin = 140; vmin = 150; thr = std::max(4, (int)(0.05 * rh)); wmin = 4; wmax = (int)(0.09 * rw);
        maxcx = (int)(0.15 * rw);
    }
    std::vector<int> cnt(rw, 0);
    std::vector<long long> ssum(rw, 0);
    for (int y = 0; y < hsv.h; y++) {
        const uint8_t* row = hsv.row(y);
        for (int x = 0; x < rw; x++) {
            int h = row[x * 3 + 0], s = row[x * 3 + 1], v = row[x * 3 + 2];
            if (h >= 12 && h <= 32 && s >= smin && v >= vmin) {
                cnt[x]++;
                ssum[x] += s;
            }
        }
    }
    bool any = false;
    for (int x = 0; x < rw; x++) if (cnt[x] >= thr) { any = true; break; }
    if (!any) return {};
    std::vector<uint8_t> ok(rw, 0);
    for (int x = 0; x < rw; x++) ok[x] = cnt[x] >= thr ? 1 : 0;
    std::vector<uint8_t> okn(rw, 0);
    for (int x = 0; x < rw; x++) {
        uint8_t v = ok[x];
        if (x > 0 && ok[x - 1]) v = 1;
        if (x + 1 < rw && ok[x + 1]) v = 1;
        okn[x] = v;
    }
    std::vector<std::pair<double, double>> out;
    int i = 0;
    while (i < rw) {
        if (!okn[i]) { i++; continue; }
        int j = i;
        while (j + 1 < rw && okn[j + 1]) j++;
        int w = j - i + 1;
        if (w >= wmin && w <= wmax) {
            double cx = (i + j) / 2.0;
            if (maxcx < 0 || cx <= maxcx) {
                long long seg_sum = 0;
                for (int x = i; x <= j; x++) seg_sum += ssum[x];
                double sat = (double)seg_sum / ((double)rh * w);
                out.push_back({ cx, sat });
            }
        }
        i = j + 1;
    }
    return out;
}

TensionRead TensionGauge::read(int L, int T, int W, int H) {
    TensionRead out;
    if (W <= 0 || H <= 0) return out;
    int half = (int)(0.19 * H);
    int rx = (int)(L + W / 2 - half);
    int ry = (int)(T + 0.795 * H);
    int rw = std::max(8, 2 * half);
    int rh = std::max(8, (int)(0.135 * H));
    Image crop = grab_screen_rect(rx, ry, rw, rh);
    if (crop.empty()) return out;
    Image hsv = hsv_from_bgr(crop);
    double now = now_monotonic();
    int left, right, green_end;
    if (geo_.has && now - geo_ts_ <= 0.45) {
        left = geo_.left; right = geo_.right; green_end = geo_.green_end;
    } else {
        Geo g = band(hsv, H, rh);
        left = g.left; right = g.right; green_end = g.green_end;
        if (geo_.has) {
            geo_ts_ = now;
            left = geo_.left; right = geo_.right; green_end = geo_.green_end;
        }
    }
    int band_w = std::max(1, right - left);
    auto cands = pointer_cands(hsv, rw, rh, "strict");
    if (cands.empty() && has_last_ && now - last_ts_ <= 0.5) {
        auto loose = pointer_cands(hsv, rw, rh, "loose");
        for (auto& c : loose) {
            double d = std::fabs((c.first - left) / (double)band_w - last_pos_);
            if (d <= 0.15) cands.push_back(c);
        }
    }
    if (cands.empty() && has_last_ && last_pos_ < 0.25) cands = pointer_cands(hsv, rw, rh, "nub");
    if (cands.empty()) return out;
    std::pair<double, double> pick;
    bool has_pick = false;
    if (has_last_ && 0.0 <= now - last_ts_ && now - last_ts_ <= 0.5) {
        double best_d = 1e18;
        for (auto& c : cands) {
            double d = std::fabs((c.first - left) / (double)band_w - last_pos_);
            if (d <= 0.35 && d < best_d) { best_d = d; pick = c; has_pick = true; }
        }
    }
    if (!has_pick) {
        double best_sat = -1e18;
        for (auto& c : cands) {
            if (c.second > best_sat) { best_sat = c.second; pick = c; }
        }
    }
    double pos = clamp_d((pick.first - left) / (double)band_w, -0.2, 1.2);
    bool has_g = false;
    double g_end = 0.0;
    has_g = true;
    g_end = clamp_d((green_end - left) / (double)band_w, 0.2, 1.2);
    bool has_vel = false;
    double vel = 0.0;
    double dt = now - last_ts_;
    if (has_last_ && dt > 0.0 && dt < 0.5) {
        has_vel = true;
        vel = (pos - last_pos_) / dt;
    }
    last_pos_ = pos;
    last_ts_ = now;
    has_last_ = true;
    out.ok = true;
    out.pos = pos;
    out.has_vel = has_vel;
    out.vel = vel;
    out.has_green_end = has_g;
    out.green_end = g_end;
    return out;
}

bool tension_decide(bool has_pos, double pos, bool has_vel, double vel, bool pressed,
                    bool has_green_end, double green_end,
                    bool has_press_at, double press_at,
                    bool has_release_at, double release_at) {
    const double T_RELEASE = 0.21, T_PRESS = 0.0, T_PANIC = 0.6, T_FLOOR = 0.06;
    if (!has_pos) return pressed;
    double release = has_release_at ? release_at : T_RELEASE;
    double press = has_press_at ? press_at : T_PRESS;
    press = std::max(0.02, std::min(press, release - 0.02));
    double panic = std::min(0.97, std::max(release + 0.15, T_PANIC));
    if (has_green_end && green_end && green_end >= 0.3 && green_end <= 1.0) {
        panic = std::min(panic, std::max(release + 0.06, green_end * 0.95));
    }
    if (pos >= panic) return false;
    if (pos <= T_FLOOR) return true;
    double lead = (has_vel ? vel : 0.0) * 0.05;
    if (std::fabs(has_vel ? vel : 0.0) > 5.0) lead = 0.0;
    lead = clamp_d(lead, -0.06, 0.06);
    if (pressed) return !(pos + lead >= release);
    return pos + lead <= press;
}

// ============================ Bot ============================

Bot::Bot(Recognizer& rec, MouseController& mouse, Logger& log,
         std::function<Config()> config_provider,
         std::function<void(const std::string&, const Json&)> emit)
    : rec(rec), mouse(mouse), log(log), config_provider(std::move(config_provider)), emit(std::move(emit)) {}

bool Bot::is_alive() const {
    return thread_.joinable() && main_alive_.load();
}

std::string Bot::state_value_str() const {
    return state_value((BotState)state_.load());
}

Stats Bot::stats_copy() {
    std::lock_guard<std::mutex> g(stats_mu_);
    return stats_;
}

void Bot::stats_clear() {
    std::lock_guard<std::mutex> g(stats_mu_);
    stats_.clear_counts();
}

void Bot::stats_push_fish_for_test(const FishEntry& e) {
    std::lock_guard<std::mutex> g(stats_mu_);
    stats_.fish.push_back(e);
    stats_.caught++;
}

bool Bot::start(HWND hwnd) {
    std::lock_guard<std::mutex> lg(life_mu_);
    if (main_alive_.load()) return false;
    // clean up finished threads from a previous run
    if (thread_.joinable()) thread_.join();
    if (watch_thread_.joinable()) {
        stop_requested_ = true;
        stop_cv_.notify_all();
        watch_thread_.join();
    }
    cfg_ = config_provider ? config_provider() : Config();
    hwnd_ = hwnd;
    stop_requested_ = false;
    {
        std::lock_guard<std::mutex> g(pause_mu_);
        pause_reason_.clear();
        pause_requested_ = false;
    }
    extend_remaining_ = (int)cfg_.extend_count;
    legendary_pending_ = false;
    anti_kick_recast_count_ = 0;
    {
        std::lock_guard<std::mutex> g(stats_mu_);
        stats_.start_time = now_unix();
    }
    last_error.clear();
    {
        std::lock_guard<std::mutex> g(cache_mu_);
        cache_.clear();
        watch_plan_.clear();
        gen_ = 0;
    }
    main_alive_ = true;
    watch_thread_ = std::thread([this]() { watch_loop(); });
    thread_ = std::thread([this]() { run(); });
    return true;
}

void Bot::stop(const std::string& reason) {
    std::thread t, w;
    {
        std::lock_guard<std::mutex> lg(life_mu_);
        if (!thread_.joinable() && !watch_thread_.joinable()) {
            set_state(BotState::IDLE);
            return;
        }
        stop_requested_ = true;
        stop_cv_.notify_all();
        t = std::move(thread_);
        w = std::move(watch_thread_);
    }
    if (t.joinable()) t.join();
    mouse.release_all();
    set_state(BotState::STOPPED);
    if (w.joinable()) w.join();
    log.info(fmt_str("脚本已停止（%s）", reason.c_str()));
}

void Bot::set_state(BotState s) {
    state_.store((int)s);
    {
        std::lock_guard<std::mutex> g(cache_mu_);
        gen_++;
        cache_.clear();
        watch_plan_.clear();
        if (s == BotState::WAIT_BITE) watch_plan_ = { "sys_msg", "extend_dialog", "bottom_hint" };
        else if (s == BotState::REEL) watch_plan_ = { "catch_banner", "sys_msg", "extend_dialog", "bottom_hint" };
    }
    try { if (emit) emit("state", Json::str(state_value(s))); } catch (...) {}
}

void Bot::emit_stats() {
    try {
        Json j;
        {
            std::lock_guard<std::mutex> g(stats_mu_);
            j = stats_.as_json();
        }
        if (emit) emit("stats", j);
    } catch (...) {}
}

bool Bot::sleep_ms(int ms) {
    std::unique_lock<std::mutex> lk(stop_mu_);
    if (stop_requested_.load() || pause_requested_.load()) return false;
    if (ms <= 0) return true;
    bool stopped = stop_cv_.wait_for(lk, std::chrono::milliseconds(ms),
                                     [this]() { return stop_requested_.load() || pause_requested_.load(); });
    return !stopped;
}

// 线程安全的暂停请求：由实时监视线程（或状态机自身）调用，立即唤醒所有等待并让 run() 真正暂停。
void Bot::request_pause(const std::string& reason) {
    {
        std::lock_guard<std::mutex> g(pause_mu_);
        if (pause_requested_.load()) return;
        pause_reason_ = reason;
        pause_requested_ = true;
    }
    stop_cv_.notify_all();
}

void Bot::read_client() {
    int L = 0, T = 0, W = 0, H = 0;
    if (hwnd_ && client_rect_screen(hwnd_, L, T, W, H)) {
        rect_L_ = L; rect_T_ = T; rect_W_ = W; rect_H_ = H;
    } else {
        rect_L_ = rect_T_ = rect_W_ = rect_H_ = 0;
    }
}

Bot::GrabRoi Bot::grab_roi(const std::string& name) {
    GrabRoi g;
    read_client();
    int L = rect_L_, T = rect_T_, W = rect_W_, H = rect_H_;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    Config cfg = cfg_now();
    auto it = cfg.roi.find(name);
    Roi r = it != cfg.roi.end() ? it->second : Roi{};
    roi_to_px(r, W, H, 0, 0, x0, y0, x1, y1);
    g.sub = grab_screen_rect(L + x0, T + y0, x1 - x0, y1 - y0);
    g.ox = x0; g.oy = y0; g.W = W; g.H = H;
    return g;
}

ExclaimResult Bot::detect_exclaim() {
    GrabRoi g = grab_roi("exclaim");
    return rec.detect_exclaim(g.sub, g.W, g.H, g.ox, g.oy);
}

Bot::TextRes Bot::ocr_roi(const std::string& name) {
    int gen;
    {
        std::lock_guard<std::mutex> g(cache_mu_);
        gen = gen_;
    }
    GrabRoi g = grab_roi(name);
    OcrOut r = rec.ocr(g.sub, g.W, g.H, g.ox, g.oy);
    TextRes tr;
    tr.text = r.text;
    tr.items = r.items;
    tr.ms = r.ms;
    tr.ts = now_monotonic();
    tr.gen = gen;
    return tr;
}

std::vector<std::string> Bot::kws(const std::string& key, const char* fallback) {
    auto it = cfg_.keywords.find(key);
    if (it != cfg_.keywords.end() && !it->second.empty()) return it->second;
    if (fallback && *fallback) return { std::string(fallback) };
    return {};
}

Bot::Obs Bot::snapshot() {
    Obs obs;
    double now = now_monotonic();
    std::map<std::string, TextRes> cache;
    {
        std::lock_guard<std::mutex> g(cache_mu_);
        cache = cache_;
    }
    for (auto& kv : cache) {
        const std::string& name = kv.first;
        const TextRes& res = kv.second;
        double age = now - res.ts;
        obs.age[name] = age;
        if (age > 2.0) continue;
        if (name == "sys_msg") {
            obs.sys_text = res.text;
        } else if (name == "catch_banner") {
            obs.banner_text = res.text;
        } else if (name == "extend_dialog") {
            obs.extend_text = res.text;
            obs.extend_hit = rec.looks_like_extend(res.text);
            if (obs.extend_hit) {
                double cx = 0, cy = 0;
                std::vector<std::string> yk = kws("yes", "是");
                if (Recognizer::find_box_center(res.items, yk, cx, cy)) {
                    obs.has_yes = true; obs.yes_cx = cx; obs.yes_cy = cy;
                }
                std::vector<std::string> ek = kws("extend", "延长");
                if (Recognizer::find_box_center(res.items, ek, cx, cy)) {
                    obs.has_ext_center = true; obs.ext_cx = cx; obs.ext_cy = cy;
                }
            }
        } else if (name == "bottom_hint") {
            obs.hint_text = res.text;
            obs.hint_state = rec.classify_hint(res.text);
        }
    }
    if (cfg_.debug && (!obs.sys_text.empty() || !obs.banner_text.empty() || !obs.extend_text.empty() || !obs.hint_text.empty())) {
        std::string ages = "{";
        bool first = true;
        for (auto& kv : obs.age) {
            if (!first) ages += ", ";
            first = false;
            ages += fmt_str("'%s': %.1f", kv.first.c_str(), kv.second);
        }
        ages += "}";
        log.debug(fmt_str("缓存 系统=「%s」 横幅=「%s」 弹窗=「%s」 底部=「%s」(%s) 年龄=%s",
                          obs.sys_text.c_str(), obs.banner_text.c_str(), obs.extend_text.c_str(),
                          obs.hint_text.c_str(), obs.hint_state.c_str(), ages.c_str()));
    }
    return obs;
}

bool Bot::check_blockers(const Obs& obs) {
    if (rec.match(obs.sys_text, "bucket_full")) { do_pause("bucket_full"); return true; }
    if (rec.match(obs.sys_text, "no_bait")) { do_pause("no_bait"); return true; }
    return false;
}

bool Bot::tick_sleep(double t0) {
    double elapsed_ms = (now_monotonic() - t0) * 1000.0;
    return sleep_ms((int)std::max(10.0, cfg_.poll_interval_ms - elapsed_ms));
}

void Bot::watch_loop() {
    while (!stop_requested_ && !pause_requested_ && main_alive_) {
        try {
            if (!is_window(hwnd_)) { sleep_ms(500); continue; }
            // 常驻实时监听：不管状态机正处在抛竿、收鱼、等待上钩、收竿还是延时处理，
            // 都持续识别「系统提示区」；一旦出现「鱼饵不足 / 鱼桶满了」立即请求暂停，
            // 不再等程序执行到某个检查点才识别。
            TextRes sysr = ocr_roi("sys_msg");
            if (rec.match(sysr.text, "bucket_full")) { request_pause("bucket_full"); break; }
            if (rec.match(sysr.text, "no_bait")) { request_pause("no_bait"); break; }
            {
                std::lock_guard<std::mutex> g(cache_mu_);
                if (sysr.gen == gen_) cache_["sys_msg"] = sysr;
            }
            if (pause_requested_) break;

            std::vector<std::string> plan;
            {
                std::lock_guard<std::mutex> g(cache_mu_);
                plan = watch_plan_;
            }
            for (auto& name : plan) {
                if (stop_requested_ || pause_requested_) break;
                if (name == "sys_msg") continue;   // 系统提示区已由上面的实时监听到
                bool still;
                {
                    std::lock_guard<std::mutex> g(cache_mu_);
                    still = std::find(watch_plan_.begin(), watch_plan_.end(), name) != watch_plan_.end();
                }
                if (!still) continue;
                TextRes res = ocr_roi(name);
                {
                    std::lock_guard<std::mutex> g(cache_mu_);
                    if (res.gen == gen_) cache_[name] = res;
                }
            }
            int poll = 100;
            { Config cfg = cfg_now(); poll = cfg.poll_interval_ms; }
            if (poll < 30) poll = 30;
            if (poll > 2000) poll = 2000;
            sleep_ms(poll);
        } catch (const std::exception& e) {
            log.warn(fmt_str("文字监视线程异常：%s", e.what()));
            sleep_ms(500);
        } catch (...) {
            sleep_ms(500);
        }
    }
}

void Bot::run() {
    try {
        if (!is_window(hwnd_)) {
            fail("游戏窗口不存在或已关闭");
            mouse.release_all();
            main_alive_ = false;
            return;
        }
        if (is_elevated_window(hwnd_) && !is_admin())
            log.warn("游戏以管理员权限运行，而脚本不是；若按键无效请以管理员身份重新运行本程序");
        if (set_foreground(hwnd_)) log.info("已切换到游戏窗口");
        else log.warn("未能把游戏窗口切到前台；若识别/按键无效请手动点击一下游戏窗口");
        sleep_ms(400);
        std::string ext_txt = cfg_.extend_count < 0 ? "无限" : std::to_string(cfg_.extend_count);
        log.info(fmt_str("脚本启动：抛竿长按 %d ms，等待上钩 %.0f 秒，延续次数 %s",
                         cfg_.cast_ms, cfg_.wait_bite_timeout_s, ext_txt.c_str()));
        BotState nxt = BotState::CAST;
        while (!stop_requested_ && !pause_requested_) {
            if (!is_window(hwnd_)) { fail("游戏窗口已关闭"); break; }
            // 每个状态切换前刷新一次配置：运行中修改的时长/范围等立即在下一个状态生效
            cfg_ = cfg_now();
            // 任何状态（抛竿/收鱼/等待/收竿/延时）都先查系统提示区：
            // 出现「鱼饵不足 / 鱼桶满了」立即暂停，避免在底部提示捷径分支里继续点鼠标左键
            {
                TextRes sysr = ocr_roi("sys_msg");
                Obs obs;
                obs.sys_text = sysr.text;
                if (check_blockers(obs)) break;
            }
            set_state(nxt);
            if (nxt == BotState::CAST) nxt = do_cast();
            else if (nxt == BotState::WAIT_BITE) nxt = do_wait_bite();
            else if (nxt == BotState::REEL) nxt = do_reel();
            else if (nxt == BotState::CAUGHT) nxt = do_caught();
            else if (nxt == BotState::EXTEND) nxt = do_extend();
            else nxt = NONE_STATE;
            if (nxt == NONE_STATE) break;
        }
        if ((BotState)state_.load() == BotState::PAUSED) {
            // 状态机自身已暂停（例如抛竿后检查到提示）：清掉可能同时到达的监听请求，避免重复弹提示
            std::lock_guard<std::mutex> g(pause_mu_);
            pause_requested_ = false;
            pause_reason_.clear();
        } else if (pause_requested_.load()) {
            std::string reason;
            {
                std::lock_guard<std::mutex> g(pause_mu_);
                reason = pause_reason_;
                pause_requested_ = false;
                pause_reason_.clear();
            }
            do_pause(reason.empty() ? "paused" : reason);
        } else {
            set_state(BotState::STOPPED);
        }
    } catch (const std::exception& e) {
        log.error("脚本异常终止", true);
        last_error = e.what();
        try { if (emit) emit("error", Json::str(std::string("脚本异常终止：") + e.what())); } catch (...) {}
        set_state(BotState::STOPPED);
    } catch (...) {
        log.error("脚本异常终止", true);
        try { if (emit) emit("error", Json::str("脚本异常终止：未知错误")); } catch (...) {}
        set_state(BotState::STOPPED);
    }
    mouse.release_all();
    main_alive_ = false;
}

void Bot::fail(const std::string& msg) {
    last_error = msg;
    log.error(msg);
    try { if (emit) emit("error", Json::str(msg)); } catch (...) {}
    set_state(BotState::STOPPED);
}

Config Bot::cfg_now() {
    try {
        if (config_provider) return config_provider();
    } catch (...) {
    }
    return cfg_;
}

// 钓到传奇品质后，1400ms 截取游戏窗口客户区；
// Screenshots 目录只在真的要写图时才创建，已存在则直接写入；文件名 YYYYMMDD_NNN.png。
void Bot::capture_legendary_after_catch(const Config& cfg) {
    (void)cfg;
    if (!sleep_ms(1400)) return;
    if (stop_requested_) return;
    Image shot = grab_screen_rect(rect_L_, rect_T_, rect_W_, rect_H_);
    if (shot.empty()) {
        log.warn("传奇截图失败：无法抓取游戏窗口画面");
        return;
    }
    std::wstring dir = join_path(exe_dir(), L"Screenshots");
    if (!path_exists(dir) && !ensure_dir(dir)) {
        log.warn(fmt_str("传奇截图失败：无法创建目录 %s", w_to_u8(dir).c_str()));
        return;
    }
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t day[32];
    swprintf_s(day, L"%04d%02d%02d", st.wYear, st.wMonth, st.wDay);
    std::wstring prefix = std::wstring(day) + L"_";
    int seq = 1;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(join_path(dir, prefix + L"*.png").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const wchar_t* s = fd.cFileName + prefix.size();
            int n = 0, cnt = 0;
            while (cnt < 9 && s[cnt] >= L'0' && s[cnt] <= L'9') {
                n = n * 10 + (s[cnt] - L'0');
                cnt++;
            }
            if (cnt > 0 && wcscmp(s + cnt, L".png") == 0 && n >= seq) seq = n + 1;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::wstring path;
    for (int guard = 0; guard < 1000; guard++) {
        wchar_t num[16];
        swprintf_s(num, L"%03d", seq + guard);
        path = join_path(dir, prefix + num + L".png");
        if (!path_exists(path)) break;
    }
    if (save_image_png(shot, path)) {
        log.info(fmt_str("已保存传奇截图：%s", w_to_u8(path).c_str()));
    } else {
        log.warn(fmt_str("传奇截图失败：无法写入 %s", w_to_u8(path).c_str()));
    }
}

Bot::Target Bot::extend_target(const Obs& obs) {
    Target t;
    double L = rect_L_, T = rect_T_, W = rect_W_, H = rect_H_;
    if (obs.has_yes) {
        t.x = L + obs.yes_cx;
        t.y = T + obs.yes_cy;
        t.how = L"OCR「是」";
        return t;
    }
    if (obs.has_ext_center) {
        t.x = L + obs.ext_cx + H * 0.075;
        t.y = T + obs.ext_cy + H * 0.067;
        t.how = L"弹窗文字相对定位";
        return t;
    }
    t.x = L + W * 0.542;
    t.y = T + H * 0.545;
    t.how = L"固定比例";
    return t;
}

BotState Bot::do_cast() {
    Config cfg = cfg_now();
    if (cfg.verify_bottom_hint) {
        TextRes hint = ocr_roi("bottom_hint");
        std::string hs = rec.classify_hint(hint.text);
        if (stop_requested_) return NONE_STATE;
        if (hs == "casting") {
            mouse.left_up();
            if (!sleep_ms(300)) return NONE_STATE;
        } else if (hs == "reel" || hs == "collect") {
            // 底部「F结束钓鱼…按住收线 / F收起鱼竿」只是常驻操作提示：不代表有鱼待收，
            // 也不能据此跳过抛竿（旧逻辑据此点 60ms 左键或直接等待，绕过了 cast_ms 长按，
            // 还会在提示持续时一直点左键）。校验开关打开时也只做「释放再按住」的准备，
            // 每次 CAST 都按 cfg.cast_ms 真实抛竿。
            log.debug(fmt_str("底部提示「%s」按正常抛竿处理", hint.text.c_str()));
        } else if (hs == "unknown" && !hint.text.empty()) {
            log.debug(fmt_str("底部提示未能归类：「%s」", hint.text.c_str()));
        }
    }
    mouse.left_down();
    bool ok = sleep_ms(cfg.cast_ms);
    mouse.left_up();
    if (!ok) return NONE_STATE;
    {
        std::lock_guard<std::mutex> g(stats_mu_);
        stats_.casts++;
    }
    log.info(fmt_str("抛竿（长按 %d ms）", cfg.cast_ms));
    emit_stats();
    sleep_ms(450);
    if (stop_requested_) return NONE_STATE;
    TextRes sysr = ocr_roi("sys_msg");
    Obs obs;
    obs.sys_text = sysr.text;
    if (check_blockers(obs)) return NONE_STATE;
    return BotState::WAIT_BITE;
}

BotState Bot::do_wait_bite() {
    Config& cfg = cfg_;
    double deadline = now_monotonic() + cfg.wait_bite_timeout_s;
    int tick = 0;
    int charge_streak = 0;
    while (!stop_requested_ && !pause_requested_) {
        double t0 = now_monotonic();
        ExclaimResult ex = detect_exclaim();
        if (ex.hit) {
            anti_kick_recast_count_ = 0;
            {
                std::lock_guard<std::mutex> g(stats_mu_);
                stats_.bites++;
            }
            log.info(fmt_str("鱼上钩！检测到感叹号（(%d, %d, %d, %d)），开始长按收竿", ex.x, ex.y, ex.w, ex.h));
            emit_stats();
            return BotState::REEL;
        }
        tick++;
        Obs obs = snapshot();
        if (obs.extend_hit) {
            log.info(fmt_str("检测到房间延时弹窗：%s", obs.extend_text.c_str()));
            return BotState::EXTEND;
        }
        if (check_blockers(obs)) return NONE_STATE;
        if (rec.match(obs.sys_text, "escaped")) {
            {
                std::lock_guard<std::mutex> g(stats_mu_);
                stats_.escaped++;
            }
            log.info(fmt_str("鱼跑了（%s），重新抛竿", obs.sys_text.c_str()));
            emit_stats();
            sleep_ms(900);
            return BotState::CAST;
        }
        // 注意：底部「F收起鱼竿」不是「已钓到鱼」的信号（鱼上钩前它也会出现），
        // 不能据此进入 CAUGHT 点左键（曾导致每次抛竿后 ~1 秒就多点一次左键）。
        // 真正钓到鱼由 do_reel() 的捕获横幅识别进入 CAUGHT。
        if (obs.hint_state == "charge") {
            charge_streak++;
            if (charge_streak >= 2) {
                log.warn(fmt_str("鱼竿仍握在手中（%s），重新抛竿", obs.hint_text.c_str()));
                if (cfg_now().anti_kick) {
                    anti_kick_recast_count_++;
                    if (anti_kick_recast_count_ >= 3) {
                        log.warn("防踢模式：已连续 3 次重新抛竿，自动停止脚本");
                        return NONE_STATE;
                    }
                } else {
                    anti_kick_recast_count_ = 0;
                }
                return BotState::CAST;
            }
        } else {
            charge_streak = 0;
        }
        if (now_monotonic() > deadline) {
            log.info(fmt_str("等待上钩超时（%.0f 秒），重新抛竿", cfg.wait_bite_timeout_s));
            return BotState::CAST;
        }
        if (!tick_sleep(t0)) return NONE_STATE;
    }
    return NONE_STATE;
}

BotState Bot::do_reel() {
    Config cfg = cfg_now();
    TensionGauge gauge;
    bool pressed = true;
    bool tension_on = cfg.tension_enabled;
    double press_at = std::max(0.02, std::min(0.95, (double)cfg.tension_min / 100.0));
    double release_at = std::max(press_at + 0.02, std::min(0.99, (double)cfg.tension_max / 100.0));
    mouse.left_down();
    if (tension_on) {
        log.info(fmt_str("开始收竿：盯住底部张力条，指针到右侧 %d%% 松竿、回到左侧 %d%% 再按住",
                         (int)py_round(release_at * 100), (int)py_round(press_at * 100)));
        if (release_at - press_at < 0.05) {
            log.warn(fmt_str("张力范围只有 %d%%~%d%%，太窄了：指针一动就会松手，大概率收不上线，建议回设置里把右点往右拖",
                             (int)py_round(press_at * 100), (int)py_round(release_at * 100)));
        }
    } else {
        log.info("开始收竿：张力条保护已关闭，一直按住收竿");
    }
    double deadline = now_monotonic() + cfg.reel_timeout_s;
    int charge_streak = 0;
    int settled = 0;
    double next_check = 0.0;
    bool has_miss = false;
    double miss_since = 0.0;
    bool seen = false;
    bool blind = false;
    double probe_t = 0.0;
    double last_probe_log = 0.0;
    double last_switch = 0.0;
    int retry_press = 0;   // 首次长按未生效时允许补发一次
    while (!stop_requested_ && !pause_requested_) {
        double t0 = now_monotonic();
        if (tension_on) {
            TensionRead r;
            try {
                read_client();
                r = gauge.read(rect_L_, rect_T_, rect_W_, rect_H_);
            } catch (...) {
                r = TensionRead();
            }
            if (r.ok) {
                seen = true;
                has_miss = false;
                if (blind) {
                    blind = false;
                    log.info("重新看到张力指针，恢复张力保护");
                }
                bool want = tension_decide(true, r.pos, r.has_vel, r.vel, pressed,
                                           r.has_green_end, r.green_end, true, press_at, true, release_at);
                double now = now_monotonic();
                double dwell = want ? 0.04 : 0.012;
                if (want != pressed && now - last_switch >= dwell) {
                    pressed = want;
                    last_switch = now;
                    if (want) mouse.left_down();
                    else mouse.left_up();
                }
                if (cfg.debug && now_monotonic() - last_probe_log > 1.0) {
                    last_probe_log = now_monotonic();
                    std::string ge = r.has_green_end ? fmt_str("，绿区到 %.2f", r.green_end) : "";
                    log.debug(fmt_str("张力指针 %.2f%s（%s）", r.pos, ge.c_str(), pressed ? "按住" : "松开"));
                }
            } else {
                double now = now_monotonic();
                if (!has_miss) {
                    has_miss = true;
                    miss_since = now;
                }
                double miss = now - miss_since;
                if (!seen && miss > 1.5) {
                    if (retry_press == 0) {
                        // 日志证据：约两成「检测到感叹号」后 1.5 秒仍不见张力条，
                        // 说明首次长按可能被系统丢弃或与游戏状态不同步。补发一次再观察。
                        retry_press++;
                        mouse.left_up();
                        if (!sleep_ms(80)) { mouse.left_up(); return NONE_STATE; }
                        mouse.left_down();
                        pressed = true;
                        has_miss = false;
                        miss_since = now;
                        blind = false;
                        log.warn("1.5 秒没看到张力条，补发一次长按收竿再观察");
                    } else {
                        mouse.left_up();
                        log.warn("1.5 秒没看到张力条，判定没有真的上钩，松开重新抛竿");
                        return BotState::CAST;
                    }
                }
                if (miss > 0.3) {
                    if (!blind) {
                        blind = true;
                        probe_t = now;
                        log.warn("看不到张力指针，先按住收线（按 0.3 秒 / 松 0.12 秒 试探）");
                    }
                    if (pressed && now - probe_t >= 0.3) {
                        pressed = false;
                        probe_t = now;
                        last_switch = now;
                        mouse.left_up();
                    } else if (!pressed && now - probe_t >= 0.12) {
                        pressed = true;
                        probe_t = now;
                        last_switch = now;
                        mouse.left_down();
                    }
                }
            }
        }
        if (now_monotonic() >= next_check) {
            next_check = now_monotonic() + std::max(0.05, cfg.poll_interval_ms / 1000.0);
            Obs obs = snapshot();
            settled++;
            if (obs.extend_hit) {
                mouse.left_up();
                log.info("收竿中出现延时弹窗，先处理");
                return BotState::EXTEND;
            }
            if (rec.match(obs.banner_text, "caught")) {
                mouse.left_up();
                std::string name, w;
                Recognizer::parse_fish(obs.banner_text, &name, &w);
                {
                    std::lock_guard<std::mutex> g(stats_mu_);
                    stats_.caught++;
                    stats_.fish.push_back({ name, w, now_hms() });
                }
                // §15.21 曾为去掉鱼名里的 ★ 连这条整行日志一起删除；parse_fish 已剔除
                // ★/☆，这里恢复「钓到了什么鱼」的输出，星号仍不出现。
                log.info(fmt_str("钓到了 %s（%s 千克）！", name.c_str(), w.c_str()));
                if (obs.banner_text.find("传奇") != std::string::npos || name.rfind("传奇 ", 0) == 0) {
                    legendary_pending_ = true;
                    log.info("钓到传奇品质，将在 1400ms 后截图");
                }
                emit_stats();
                return BotState::CAUGHT;
            }
            if (rec.match(obs.sys_text, "escaped")) {
                mouse.left_up();
                {
                    std::lock_guard<std::mutex> g(stats_mu_);
                    stats_.escaped++;
                }
                log.info(fmt_str("鱼跑了（%s），重新抛竿", obs.sys_text.c_str()));
                emit_stats();
                sleep_ms(1000);
                return BotState::CAST;
            }
            if (check_blockers(obs)) {
                mouse.left_up();
                return NONE_STATE;
            }
            if (settled > 3 && obs.hint_state == "charge" && obs.sys_text.empty()) {
                charge_streak++;
                if (charge_streak >= 2) {
                    mouse.left_up();
                    TextRes sysr = ocr_roi("sys_msg");
                    if (rec.match(sysr.text, "escaped")) {
                        {
                            std::lock_guard<std::mutex> g(stats_mu_);
                            stats_.escaped++;
                        }
                        log.info(fmt_str("鱼跑了（%s），重新抛竿", sysr.text.c_str()));
                    } else {
                        log.warn("收线结束但未捕获（鱼竿已回到手中），重新抛竿");
                    }
                    emit_stats();
                    sleep_ms(600);
                    return BotState::CAST;
                }
            } else {
                charge_streak = 0;
            }
            if (now_monotonic() > deadline) {
                mouse.left_up();
                log.warn(fmt_str("收竿超时（%.0f 秒），松开并重新抛竿", cfg.reel_timeout_s));
                return BotState::CAST;
            }
        }
        double rest = 15.0 - (now_monotonic() - t0) * 1000.0;
        if (rest < 2.0) rest = 2.0;
        if (!sleep_ms((int)rest)) break;
    }
    mouse.left_up();
    return NONE_STATE;
}

BotState Bot::do_caught() {
    mouse.left_up();
    if (cfg_.legendary_screenshot && legendary_pending_) {
        legendary_pending_ = false;
        capture_legendary_after_catch(cfg_);
    }
    if (!sleep_ms(350)) return NONE_STATE;
    {
        // 收鱼点击前再确认一次「鱼饵不足 / 鱼桶满了」：命中则暂停，不点击左键
        TextRes sysr = ocr_roi("sys_msg");
        Obs obs;
        obs.sys_text = sysr.text;
        if (check_blockers(obs)) return NONE_STATE;
    }
    mouse.click(60);
    log.info("点按左键收鱼");
    if (!sleep_ms(cfg_.catch_wait_ms)) return NONE_STATE;
    return BotState::CAST;
}

BotState Bot::do_extend() {
    Config& cfg = cfg_;
    mouse.left_up();
    if (stop_requested_) return NONE_STATE;
    TextRes ext = ocr_roi("extend_dialog");
    if (!rec.looks_like_extend(ext.text)) {
        log.info("延时弹窗已消失，继续钓鱼");
        return BotState::CAST;
    }
    if (cfg.extend_count == 0) {
        log.warn("房间即将结束，设置为不延续，脚本停止");
        finish("房间即将结束，未延续");
        return NONE_STATE;
    }
    Obs obs;
    obs.extend_hit = true;
    obs.extend_text = ext.text;
    {
        double cx = 0, cy = 0;
        std::vector<std::string> yk = kws("yes", "是");
        if (Recognizer::find_box_center(ext.items, yk, cx, cy)) {
            obs.has_yes = true; obs.yes_cx = cx; obs.yes_cy = cy;
        }
        std::vector<std::string> ek = kws("extend", "延长");
        if (Recognizer::find_box_center(ext.items, ek, cx, cy)) {
            obs.has_ext_center = true; obs.ext_cx = cx; obs.ext_cy = cy;
        }
    }
    bool success = false;
    for (int attempt = 1; attempt <= 3; attempt++) {
        Target t = extend_target(obs);
        log.info(fmt_str("点击「是」延长房间（第 %d 次，定位方式：%s）", attempt, w_to_u8(t.how).c_str()));
        mouse.move_to((int)t.x, (int)t.y, 10, 350);
        if (!sleep_ms(200)) return NONE_STATE;
        mouse.click(80);
        if (!sleep_ms(1500)) return NONE_STATE;
        ext = ocr_roi("extend_dialog");
        if (!rec.looks_like_extend(ext.text)) {
            success = true;
            break;
        }
        double cx = 0, cy = 0;
        std::vector<std::string> yk = kws("yes", "是");
        if (Recognizer::find_box_center(ext.items, yk, cx, cy)) {
            obs.has_yes = true; obs.yes_cx = cx; obs.yes_cy = cy;
        }
        std::vector<std::string> ek = kws("extend", "延长");
        if (Recognizer::find_box_center(ext.items, ek, cx, cy)) {
            obs.has_ext_center = true; obs.ext_cx = cx; obs.ext_cy = cy;
        }
    }
    if (!success) {
        log.error("多次点击「是」后弹窗仍存在，脚本停止");
        finish("延时弹窗处理失败");
        return NONE_STATE;
    }
    {
        std::lock_guard<std::mutex> g(stats_mu_);
        stats_.extends++;
    }
    if (extend_remaining_ > 0) extend_remaining_--;
    std::string rest = cfg.extend_count < 0 ? "无限" : std::to_string(std::max(0, extend_remaining_));
    log.info(fmt_str("已延长房间，剩余可延续次数：%s", rest.c_str()));
    emit_stats();
    sleep_ms(800);
    if (stop_requested_) return NONE_STATE;
    return BotState::CAST;
}

void Bot::do_pause(const std::string& reason) {
    mouse.release_all();
    std::string title = (reason == "bucket_full") ? "鱼桶满了" : "鱼饵不足";
    log.warn(fmt_str("%s，脚本已暂停。处理后回到河边按开始热键重新启动", title.c_str()));
    set_state(BotState::PAUSED);
    try { if (emit) emit("paused", Json::str(reason)); } catch (...) {}
}

void Bot::finish(const std::string& reason) {
    log.info(fmt_str("脚本结束：%s", reason.c_str()));
    set_state(BotState::STOPPED);
}
