#pragma once
#include <string>
#include <vector>
#include <functional>
#include <mutex>

struct Logger {
    using Listener = std::function<void(const std::string&)>;

    explicit Logger(const std::string& level = "INFO");

    void log(const std::string& msg, const std::string& level = "INFO");
    void info(const std::string& msg) { log(msg, "INFO"); }
    void warn(const std::string& msg) { log(msg, "WARN"); }
    void error(const std::string& msg, bool exc = false);
    void debug(const std::string& msg) { log(msg, "DEBUG"); }

    void add_listener(Listener cb);
    void remove_listener(Listener cb);
    const std::wstring& path() const { return path_; }

private:
    std::mutex mu_;
    std::vector<Listener> listeners_;
    int level_ = 20;
    std::wstring path_;
    std::string path_day_;
};
