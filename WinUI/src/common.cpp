#include "common.h"
#include <chrono>
#include <ctime>
#include <filesystem>
#include <shlobj.h>

std::wstring u8_to_w(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string w_to_u8(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n, nullptr, nullptr);
    return r;
}

std::string trim_str(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (unsigned char)s[b] <= ' ') b++;
    while (e > b && (unsigned char)s[e - 1] <= ' ') e--;
    return s.substr(b, e - b);
}

std::string lower_str(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

std::string upper_str(std::string s) {
    for (auto& c : s) if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    return s;
}

std::vector<std::string> split_str(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t pos = s.find(sep, start);
        if (pos == std::string::npos) { out.push_back(s.substr(start)); break; }
        out.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

std::string fmt_str(const char* f, ...) {
    char buf[4096];
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    if (n < 0) return "";
    if (n < (int)sizeof(buf)) return std::string(buf, n);
    std::string out(n, '\0');
    va_list ap2;
    va_start(ap2, f);
    vsnprintf(out.data(), n + 1, f, ap2);
    va_end(ap2);
    return out;
}

std::wstring fmt_wstr(const wchar_t* f, ...) {
    wchar_t buf[4096];
    va_list ap;
    va_start(ap, f);
    int n = _vsnwprintf(buf, 4095, f, ap);
    va_end(ap);
    if (n < 0) n = 4095;
    buf[n] = 0;
    return std::wstring(buf, n);
}

double now_monotonic() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

double now_unix() {
    using namespace std::chrono;
    return duration<double>(system_clock::now().time_since_epoch()).count();
}

std::string fmt_time_local(const char* fmt, double unix_ts) {
    time_t t = unix_ts > 0 ? (time_t)unix_ts : time(nullptr);
    struct tm tmv;
    localtime_s(&tmv, &t);
    char buf[128];
    size_t n = strftime(buf, sizeof(buf), fmt, &tmv);
    return std::string(buf, n);
}

std::string now_hms() { return fmt_time_local("%H:%M:%S"); }
std::string now_ymd() { return fmt_time_local("%Y-%m-%d"); }
std::string now_ymdhms() { return fmt_time_local("%Y-%m-%d %H:%M:%S"); }
std::string now_ymd8() { return fmt_time_local("%Y%m%d"); }

std::wstring exe_path() {
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(nullptr, buf, 32768);
    return std::wstring(buf, n);
}

std::wstring exe_dir() {
    std::wstring p = exe_path();
    size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L"";
    return p.substr(0, pos);
}

std::wstring join_path(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    wchar_t last = a.back();
    if (last == L'\\' || last == L'/') return a + b;
    return a + L"\\" + b;
}

bool path_exists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES;
}

bool dir_exists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool ensure_dir(const std::wstring& p) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(p), ec);
    return dir_exists(p);
}

std::wstring expand_env_dir(const wchar_t* name) {
    wchar_t buf[32768];
    DWORD n = GetEnvironmentVariableW(name, buf, 32768);
    if (n == 0 || n >= 32768) return L"";
    return std::wstring(buf, n);
}

static bool writable_dir(const std::wstring& d) {
    std::wstring tmp = join_path(d, L".write_test.tmp");
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    DeleteFileW(tmp.c_str());
    return true;
}

std::wstring user_data_dir() {
    static std::wstring cached;
    if (!cached.empty()) return cached;
    std::wstring d = exe_dir();
    if (!d.empty() && writable_dir(d)) { cached = d; return cached; }
    std::wstring appdata = expand_env_dir(L"APPDATA");
    if (appdata.empty()) appdata = expand_env_dir(L"USERPROFILE");
    if (appdata.empty()) appdata = L".";
    d = join_path(appdata, L"PartyAnimalsFishingBot");
    ensure_dir(d);
    cached = d;
    return cached;
}

std::wstring resource_path(const std::wstring& rel) {
    std::wstring p = join_path(exe_dir(), rel);
    if (path_exists(p)) return p;
    std::wstring alt = join_path(join_path(exe_dir(), L"src"), rel);
    if (path_exists(alt)) return alt;
    return p;
}

bool read_file_bytes(const std::wstring& p, std::string& out) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz)) { CloseHandle(h); return false; }
    out.resize((size_t)sz.QuadPart);
    DWORD total = 0;
    while (total < out.size()) {
        DWORD got = 0;
        if (!ReadFile(h, out.data() + total, (DWORD)std::min<size_t>(out.size() - total, 1 << 20), &got, nullptr) || got == 0)
            break;
        total += got;
    }
    out.resize(total);
    CloseHandle(h);
    return true;
}

bool read_file_utf8(const std::wstring& p, std::string& out) {
    if (!read_file_bytes(p, out)) return false;
    // strip UTF-8 BOM
    if (out.size() >= 3 && (unsigned char)out[0] == 0xEF && (unsigned char)out[1] == 0xBB && (unsigned char)out[2] == 0xBF)
        out.erase(0, 3);
    return true;
}

bool write_file_utf8(const std::wstring& p, const std::string& data, bool append) {
    HANDLE h = CreateFileW(p.c_str(), append ? FILE_APPEND_DATA : GENERIC_WRITE,
                           FILE_SHARE_READ, nullptr,
                           append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD total = 0;
    bool ok = true;
    while (total < data.size()) {
        DWORD wr = 0;
        if (!WriteFile(h, data.data() + total, (DWORD)std::min<size_t>(data.size() - total, 1 << 20), &wr, nullptr) || wr == 0) {
            ok = false; break;
        }
        total += wr;
    }
    CloseHandle(h);
    return ok;
}

std::wstring file_name_of(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return path;
    return path.substr(pos + 1);
}

uint64_t file_size_of(const std::wstring& p) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return 0;
    return ((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}
