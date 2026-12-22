#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <functional>
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstdarg>

// ---------- string conversion ----------
std::wstring u8_to_w(const std::string& s);
std::string w_to_u8(const std::wstring& s);
std::string trim_str(const std::string& s);
std::string lower_str(std::string s);
std::string upper_str(std::string s);
std::vector<std::string> split_str(const std::string& s, char sep);
std::string replace_all(std::string s, const std::string& from, const std::string& to);
std::string fmt_str(const char* f, ...);
std::wstring fmt_wstr(const wchar_t* f, ...);

// ---------- math ----------
inline double clamp_d(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline int clamp_i(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
// Python round(): banker's rounding (half to even)
inline double py_round(double x) { return std::nearbyint(x); }

// ---------- time ----------
double now_monotonic();   // steady seconds
double now_unix();        // unix seconds (double)
std::string fmt_time_local(const char* fmt, double unix_ts = 0);
std::string now_hms();    // HH:MM:SS
std::string now_ymd();    // YYYY-MM-DD
std::string now_ymdhms(); // YYYY-MM-DD HH:MM:SS
std::string now_ymd8();   // YYYYMMDD

// ---------- paths ----------
std::wstring exe_dir();
std::wstring exe_path();
std::wstring user_data_dir();
std::wstring resource_path(const std::wstring& rel);
std::wstring join_path(const std::wstring& a, const std::wstring& b);
bool path_exists(const std::wstring& p);
bool dir_exists(const std::wstring& p);
bool ensure_dir(const std::wstring& p);
bool read_file_bytes(const std::wstring& p, std::string& out);
bool read_file_utf8(const std::wstring& p, std::string& out);
bool write_file_utf8(const std::wstring& p, const std::string& data, bool append = false);
std::wstring file_name_of(const std::wstring& path);
uint64_t file_size_of(const std::wstring& p);
std::wstring expand_env_dir(const wchar_t* name);
