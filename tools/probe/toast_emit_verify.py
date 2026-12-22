"""隐藏桌面验证真实 emit 事件链路：bot 发出 state=已停止 / error → 屏幕提示。
用法: python toast_emit_verify.py <AutofishEngine.exe> <stop|error>
"""
import ctypes, ctypes.wintypes as wt, sys, os, time, json, tempfile, urllib.request

u = ctypes.WinDLL("user32", use_last_error=True)
k = ctypes.WinDLL("kernel32", use_last_error=True)
PORT = 5199
BASE = "http://127.0.0.1:%d" % PORT

class STARTUPINFOW(ctypes.Structure):
    _fields_ = [("cb", wt.DWORD), ("lpReserved", wt.LPWSTR), ("lpDesktop", wt.LPWSTR),
                ("lpTitle", wt.LPWSTR), ("dwX", wt.DWORD), ("dwY", wt.DWORD),
                ("dwXSize", wt.DWORD), ("dwYSize", wt.DWORD), ("dwXCountChars", wt.DWORD),
                ("dwYCountChars", wt.DWORD), ("dwFillAttribute", wt.DWORD), ("dwFlags", wt.DWORD),
                ("wShowWindow", wt.WORD), ("cbReserved2", wt.WORD), ("lpReserved2", ctypes.POINTER(ctypes.c_byte)),
                ("hStdInput", wt.HANDLE), ("hStdOutput", wt.HANDLE), ("hStdError", wt.HANDLE)]
class PROCESS_INFORMATION(ctypes.Structure):
    _fields_ = [("hProcess", wt.HANDLE), ("hThread", wt.HANDLE), ("dwProcessId", wt.DWORD), ("dwThreadId", wt.DWORD)]

u.CreateDesktopW.restype = wt.HANDLE
u.CreateDesktopW.argtypes = [wt.LPCWSTR, wt.LPCWSTR, ctypes.c_void_p, wt.DWORD, wt.DWORD, ctypes.c_void_p]
u.SetThreadDesktop.argtypes = [wt.HANDLE]

def get(path):
    return json.load(urllib.request.urlopen(BASE + path, timeout=5))

def main():
    engine = os.path.abspath(sys.argv[1])
    ev = sys.argv[2] if len(sys.argv) > 2 else "stop"
    expect = {"stop": "脚本已停止", "error": "脚本提示"}[ev]
    desk = "AutoFishEmit_%d" % os.getpid()
    hd = u.CreateDesktopW(desk, None, None, 0, 0x10000000, None)
    u.SetThreadDesktop(hd)
    data = os.path.join(tempfile.gettempdir(), "af_emit_data_%d" % os.getpid())
    os.makedirs(data, exist_ok=True)
    os.environ["AUTOFISH_DATA_DIR"] = data
    os.environ["AUTOFISH_ENGINE_PORT"] = str(PORT)
    os.environ.pop("AUTOFISH_TEST_FISH", None)
    os.environ.pop("AUTOFISH_TEST_PAUSE", None)
    os.environ["AUTOFISH_TEST_EMIT"] = ev
    si = STARTUPINFOW(); si.cb = ctypes.sizeof(STARTUPINFOW); si.lpDesktop = desk
    pi = PROCESS_INFORMATION()
    cmd = ctypes.create_unicode_buffer('"%s"' % engine)
    ok = k.CreateProcessW(engine, cmd, None, None, False, 0x08000000, None,
                          os.path.dirname(engine), ctypes.byref(si), ctypes.byref(pi))
    if not ok: print("CreateProcess failed"); return 2
    try:
        for _ in range(60):
            try: get("/api/ping"); break
            except Exception: time.sleep(0.15)
        s = {"active": False}
        t0 = time.time()
        while time.time() - t0 < 5:
            try:
                s = get("/api/toast")
                if s["active"]: break
            except Exception: pass
            time.sleep(0.06)
        passed = s["active"] and s["title"] == expect
        print(("PASS " if passed else "FAIL ") + "real emit %s -> toast %r" % (ev, s.get("title")))
        return 0 if passed else 1
    finally:
        k.TerminateProcess(pi.hProcess, 0)
        k.WaitForSingleObject(pi.hProcess, 2000)
        k.CloseHandle(pi.hThread); k.CloseHandle(pi.hProcess)
        u.CloseDesktop(hd)

if __name__ == "__main__": sys.exit(main())
