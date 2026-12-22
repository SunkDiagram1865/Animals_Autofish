"""Run the WinUI app on an invisible desktop, wait for exit, report exit code and log markers."""
import ctypes, ctypes.wintypes as wt, sys, time, os, glob, shutil

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

class STARTUPINFOW(ctypes.Structure):
    _fields_ = [
        ("cb", wt.DWORD), ("lpReserved", wt.LPWSTR), ("lpDesktop", wt.LPWSTR),
        ("lpTitle", wt.LPWSTR), ("dwX", wt.DWORD), ("dwY", wt.DWORD),
        ("dwXSize", wt.DWORD), ("dwYSize", wt.DWORD), ("dwXCountChars", wt.DWORD),
        ("dwYCountChars", wt.DWORD), ("dwFillAttribute", wt.DWORD), ("dwFlags", wt.DWORD),
        ("wShowWindow", wt.WORD), ("cbReserved2", wt.WORD), ("lpReserved2", ctypes.POINTER(ctypes.c_byte)),
        ("hStdInput", wt.HANDLE), ("hStdOutput", wt.HANDLE), ("hStdError", wt.HANDLE),
    ]

class PROCESS_INFORMATION(ctypes.Structure):
    _fields_ = [("hProcess", wt.HANDLE), ("hThread", wt.HANDLE), ("dwProcessId", wt.DWORD), ("dwThreadId", wt.DWORD)]

user32.CreateDesktopW.restype = wt.HANDLE
user32.CreateDesktopW.argtypes = [wt.LPCWSTR, wt.LPCWSTR, ctypes.c_void_p, wt.DWORD, wt.DWORD, ctypes.c_void_p]
user32.CloseDesktop.argtypes = [wt.HANDLE]
user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]

def find_windows(pid):
    res = []
    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def cb(hwnd, lparam):
        p = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p))
        if p.value == pid:
            buf = ctypes.create_unicode_buffer(256)
            user32.GetWindowTextW(hwnd, buf, 256)
            res.append((hwnd, buf.value))
        return True
    user32.EnumWindows(cb, 0)
    return res

def main():
    exe = sys.argv[1]
    args = sys.argv[2] if len(sys.argv) > 2 else ""
    timeout = float(sys.argv[3]) if len(sys.argv) > 3 else 20.0
    cwd = os.path.dirname(exe)
    desk_name = "AutoFishHidden_%d" % os.getpid()
    hdesk = user32.CreateDesktopW(desk_name, None, None, 0, 0x10000000, None)  # GENERIC_ALL
    if not hdesk:
        print("CreateDesktop failed", ctypes.get_last_error()); return 2
    si = STARTUPINFOW(); si.cb = ctypes.sizeof(STARTUPINFOW)
    si.lpDesktop = desk_name
    pi = PROCESS_INFORMATION()
    cmd = ('"%s" %s' % (exe, args)).strip()
    ok = kernel32.CreateProcessW(exe, ctypes.create_unicode_buffer(cmd), None, None, False,
                                 0x08000000, None, cwd, ctypes.byref(si), ctypes.byref(pi))
    if not ok:
        print("CreateProcess failed", ctypes.get_last_error())
        user32.CloseDesktop(hdesk); return 2
    print("pid", pi.dwProcessId)
    r = kernel32.WaitForSingleObject(pi.hProcess, int(timeout * 1000))
    killed = False
    if r != 0:
        # timeout: politely close
        print("still alive after %.1fs -> posting WM_CLOSE" % timeout)
        for hwnd, title in find_windows(pi.dwProcessId):
            print("  window:", hex(hwnd), repr(title))
            user32.PostMessageW(hwnd, 0x0010, 0, 0)
        r2 = kernel32.WaitForSingleObject(pi.hProcess, 4000)
        if r2 != 0:
            print("did not exit after WM_CLOSE -> TerminateProcess")
            kernel32.TerminateProcess(pi.hProcess, 0xDEAD)
            kernel32.WaitForSingleObject(pi.hProcess, 2000)
            killed = True
    code = wt.DWORD()
    kernel32.GetExitCodeProcess(pi.hProcess, ctypes.byref(code))
    print("exit_code=0x%08X (%d) killed=%s" % (code.value, code.value if code.value < 0x80000000 else code.value - 0x100000000, killed))
    print("windows_at_end:", [(hex(h), t) for h, t in find_windows(pi.dwProcessId)])
    kernel32.CloseHandle(pi.hThread); kernel32.CloseHandle(pi.hProcess)
    user32.CloseDesktop(hdesk)
    # show latest log tail
    logs = sorted(glob.glob(os.path.join(cwd, "logs", "*.log")), key=os.path.getmtime)
    if logs:
        print("--- log tail:", os.path.basename(logs[-1]))
        try:
            with open(logs[-1], "rb") as f:
                data = f.read().decode("utf-8", "replace").splitlines()
            for line in data[-25:]:
                sys.stdout.buffer.write((line + "\n").encode("utf-8", "replace"))
            sys.stdout.buffer.flush()
        except Exception as e:
            print("log read err", e)
    else:
        print("(no log files)")
    return 0

if __name__ == "__main__":
    sys.exit(main())
