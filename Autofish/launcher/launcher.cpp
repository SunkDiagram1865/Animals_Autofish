// Framework-dependent launcher for the WinUI app.
// Checks for an installed .NET 10 runtime (Microsoft.NETCore.App 10.x) on every
// start. When missing, opens the official .NET 10 download page in the default
// browser; otherwise starts AutofishApp.exe and waits for it to exit.

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#include <windows.h>
#include <shellapi.h>

#include <stdio.h>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kDownloadUrl[] = L"https://dotnet.microsoft.com/download/dotnet/10.0";

std::wstring GetEnv(const wchar_t* name) {
    const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
    if (size == 0) return {};
    std::wstring value(size, L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), size);
    if (written == 0 || written >= size) return {};
    value.resize(written);
    return value;
}

std::wstring ReadRegistryString(HKEY root, const wchar_t* subkey, const wchar_t* value) {
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegGetValueW(root, subkey, value, RRF_RT_REG_SZ, &type, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t)) {
        return {};
    }
    std::wstring result(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, subkey, value, RRF_RT_REG_SZ, &type, result.data(), &bytes) != ERROR_SUCCESS) {
        return {};
    }
    while (!result.empty() && result.back() == L'\0') result.pop_back();
    return result;
}

bool HasRuntime10Under(const std::wstring& root) {
    if (root.empty()) return false;
    std::wstring pattern = root;
    if (pattern.back() != L'\\' && pattern.back() != L'/') pattern.push_back(L'\\');
    pattern += L"shared\\Microsoft.NETCore.App\\*";

    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW(pattern.c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return false;

    bool found = false;
    do {
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
        // Runtime directories are version names such as 10.0.0 or 10.0.12.
        if (data.cFileName[0] == L'1' && data.cFileName[1] == L'0' && data.cFileName[2] == L'.') {
            found = true;
            break;
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return found;
}

bool HasDotnet10Runtime() {
    std::vector<std::wstring> roots;
    auto add_root = [&roots](const std::wstring& root) {
        if (!root.empty()) roots.push_back(root);
    };

    add_root(GetEnv(L"DOTNET_ROOT"));
    add_root(ReadRegistryString(HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\dotnet\\Setup\\InstalledVersions\\x64", L"InstallLocation"));
    add_root(ReadRegistryString(HKEY_CURRENT_USER,
        L"SOFTWARE\\dotnet\\Setup\\InstalledVersions\\x64", L"InstallLocation"));

    const std::wstring program_files = GetEnv(L"ProgramFiles");
    if (!program_files.empty()) add_root(program_files + L"\\dotnet");
    const std::wstring local_app_data = GetEnv(L"LOCALAPPDATA");
    if (!local_app_data.empty()) add_root(local_app_data + L"\\Microsoft\\dotnet");
    const std::wstring user_profile = GetEnv(L"USERPROFILE");
    if (!user_profile.empty()) add_root(user_profile + L"\\.dotnet");

    wchar_t found[MAX_PATH] = {};
    const DWORD length = SearchPathW(nullptr, L"dotnet.exe", nullptr, MAX_PATH, found, nullptr);
    if (length > 0 && length < MAX_PATH) {
        std::wstring path(found);
        const size_t slash = path.find_last_of(L"\\/");
        if (slash != std::wstring::npos) add_root(path.substr(0, slash));
    }

    for (const auto& root : roots) {
        if (HasRuntime10Under(root)) return true;
    }
    return false;
}

std::wstring ArgumentsAfterExecutable() {
    const wchar_t* cmd = GetCommandLineW();
    if (cmd == nullptr) return {};
    const wchar_t* p = cmd;
    while (*p == L' ' || *p == L'\t') ++p;
    if (*p == L'"') {
        ++p;
        while (*p != L'\0' && *p != L'"') ++p;
        if (*p == L'"') ++p;
    } else {
        while (*p != L'\0' && *p != L' ' && *p != L'\t') ++p;
    }
    while (*p == L' ' || *p == L'\t') ++p;
    return std::wstring(p);
}

std::wstring GetModulePath() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return {};
    path.resize(length);
    return path;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    // Test hooks: simulate a missing runtime and/or suppress opening the browser.
    const bool force_missing = GetEnv(L"AUTOFISH_LAUNCHER_FORCE_MISSING") == L"1";
    const bool suppress_browser = GetEnv(L"AUTOFISH_LAUNCHER_NO_BROWSER") == L"1";

    if (force_missing || !HasDotnet10Runtime()) {
        if (suppress_browser) return 42;
        const HINSTANCE result = ShellExecuteW(nullptr, L"open", kDownloadUrl, nullptr, nullptr, SW_SHOWNORMAL);
        return reinterpret_cast<INT_PTR>(result) > 32 ? 0 : 1;
    }

    const std::wstring self = GetModulePath();
    if (self.empty()) return 1;
    const size_t slash = self.find_last_of(L"\\/");
    const std::wstring dir = slash == std::wstring::npos ? std::wstring(L".") : self.substr(0, slash);
    const std::wstring app = dir + L"\\AutofishApp.exe";
    if (GetFileAttributesW(app.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(nullptr,
            L"找不到 AutofishApp.exe，请重新安装程序。",
            L"猛兽派对自动钓鱼", MB_OK | MB_ICONERROR);
        return 1;
    }

    std::wstring command = L"\"" + app + L"\"";
    const std::wstring args = ArgumentsAfterExecutable();
    if (!args.empty()) command += L" " + args;

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(app.c_str(), command.data(), nullptr, nullptr, FALSE, 0,
            nullptr, dir.c_str(), &startup, &process)) {
        wchar_t message[256];
        swprintf_s(message, L"无法启动程序 AutofishApp.exe（错误代码 %lu）。", GetLastError());
        MessageBoxW(nullptr, message, L"猛兽派对自动钓鱼", MB_OK | MB_ICONERROR);
        return 1;
    }

    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exit_code = 0;
    GetExitCodeProcess(process.hProcess, &exit_code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<int>(exit_code);
}
