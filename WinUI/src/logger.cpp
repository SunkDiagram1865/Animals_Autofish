#include "logger.h"
#include "config.h"
#include "common.h"

static int level_value(const std::string& lv) {
    if (lv == "DEBUG") return 10;
    if (lv == "INFO") return 20;
    if (lv == "WARN") return 30;
    if (lv == "ERROR") return 40;
    return 20;
}

Logger::Logger(const std::string& level) {
    level_ = level_value(level);
    try {
        std::wstring dir = join_path(user_data_dir(), L"logs");
        ensure_dir(dir);
        path_day_ = now_ymd8();
        path_ = join_path(dir, L"bot_" + u8_to_w(path_day_) + L".log");
    } catch (...) {
        path_.clear();
    }
}

void Logger::add_listener(Listener cb) {
    std::lock_guard<std::mutex> g(mu_);
    listeners_.push_back(std::move(cb));
}

void Logger::remove_listener(Listener cb) {
    // not needed in practice
    (void)cb;
}

void Logger::log(const std::string& msg, const std::string& level) {
    if (level_value(level) < level_) return;
    std::string line = "[" + now_hms() + "] [" + level + "] " + msg;
    std::vector<Listener> cbs;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (!path_.empty()) {
            try {
                // 按自然日切换日志文件（bot_YYYYMMDD.log）：跨天后自动换新文件；旧日志保留、不删除任何历史日志
                std::string day = now_ymd8();
                if (day != path_day_) {
                    path_day_ = day;
                    path_ = join_path(join_path(user_data_dir(), L"logs"), L"bot_" + u8_to_w(day) + L".log");
                }
                std::string full = line + "\n";
                write_file_utf8(path_, full, true);
            } catch (...) {}
        }
        cbs = listeners_;
    }
    for (auto& cb : cbs) {
        try { if (cb) cb(line); } catch (...) {}
    }
}

void Logger::error(const std::string& msg, bool exc) {
    std::string m = msg;
    if (exc) m += "\n(traceback unavailable in native build)";
    log(m, "ERROR");
}
