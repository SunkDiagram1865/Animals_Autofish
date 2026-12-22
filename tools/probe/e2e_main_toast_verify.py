"""端到端验证：主程序 Autofish.exe 实际启动链路 -> 拉起新引擎 -> 屏幕顶部提示可用。

不触碰用户桌面：CreateDesktopW + SetThreadDesktop + lpDesktop。
刻意不设 AUTOFISH_DATA_DIR，让 EngineClient.ResolveDataDir() 按真实产品逻辑
（逐级向上查找 WinUI\\dist）解析数据目录，从而验证「publish 里的主程序用的就是新引擎」。
用法: python e2e_main_toast_verify.py <Autofish.exe 路径>
"""
import ctypes, ctypes.wintypes as wt, sys, os, time, json, urllib.request

u = ctypes.WinDLL("user32", use_last_error=True)
k = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi")

PORT = 5203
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
u.CloseDesktop.argtypes = [wt.HANDLE]
k.CreateProcessW.restype = wt.BOOL
k.CreateProcessW.argtypes = [wt.LPCWSTR, wt.LPWSTR, ctypes.c_void_p, ctypes.c_void_p, wt.BOOL,
                             wt.DWORD, ctypes.c_void_p, wt.LPCWSTR, ctypes.c_void_p, ctypes.c_void_p]
k.TerminateProcess.argtypes = [wt.HANDLE, wt.DWORD]
k.OpenProcess.restype = wt.HANDLE
k.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k.QueryFullProcessImageNameW.argtypes = [wt.HANDLE, wt.DWORD, wt.LPWSTR, ctypes.POINTER(wt.DWORD)]
k.QueryFullProcessImageNameW.restype = wt.BOOL
psapi.EnumProcesses.argtypes = [ctypes.POINTER(wt.DWORD), wt.DWORD, ctypes.POINTER(wt.DWORD)]

def get(path):
    return json.load(urllib.request.urlopen(BASE + path, timeout=3))
def post(path, obj=None):
    r = urllib.request.Request(BASE + path, data=json.dumps(obj or {}).encode(),
                               headers={"Content-Type": "application/json"}, method="POST")
    return json.load(urllib.request.urlopen(r, timeout=3))

def proc_path(pid):
    h = k.OpenProcess(0x1000, False, pid)
    if not h: return ""
    buf = ctypes.create_unicode_buffer(1024); sz = wt.DWORD(1024)
    ok = k.QueryFullProcessImageNameW(h, 0, buf, ctypes.byref(sz))
    k.CloseHandle(h)
    return buf.value if ok else ""

def engine_pids():
    arr = (wt.DWORD * 4096)(); need = wt.DWORD()
    if not psapi.EnumProcesses(arr, ctypes.sizeof(arr), ctypes.byref(need)): return []
    n = need.value // ctypes.sizeof(wt.DWORD)
    return [p for p in arr[:n] if os.path.basename(proc_path(p)).lower() == "autofishengine.exe"]

def wait_active(want, timeout=3.0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        try:
            s = get("/api/toast")
            if s["active"] == want: return s
        except Exception: pass
        time.sleep(0.06)
    return get("/api/toast")

def main():
    exe = os.path.abspath(sys.argv[1])
    desk = "AutoFishE2E_%d" % os.getpid()
    hd = u.CreateDesktopW(desk, None, None, 0, 0x10000000, None)
    if not hd: print("CreateDesktop failed", ctypes.get_last_error()); return 2
    if not u.SetThreadDesktop(hd): print("SetThreadDesktop failed", ctypes.get_last_error()); return 2
    # 关键：不设 AUTOFISH_DATA_DIR，走真实 ResolveDataDir()
    os.environ.pop("AUTOFISH_DATA_DIR", None)
    os.environ["AUTOFISH_ENGINE_PORT"] = str(PORT)
    for v in ("AUTOFISH_TEST_FISH", "AUTOFISH_TEST_PAUSE", "AUTOFISH_TEST_EMIT"):
        os.environ.pop(v, None)

    si = STARTUPINFOW(); si.cb = ctypes.sizeof(STARTUPINFOW); si.lpDesktop = desk
    pi = PROCESS_INFORMATION()
    cmdline = ctypes.create_unicode_buffer('"%s"' % exe)
    ok = k.CreateProcessW(exe, cmdline, None, None, False, 0x08000000, None,
                          os.path.dirname(exe), ctypes.byref(si), ctypes.byref(pi))
    if not ok:
        print("CreateProcess failed", ctypes.get_last_error()); u.CloseDesktop(hd); return 2
    print("main pid", pi.dwProcessId)
    fails = []
    def check(name, cond, extra=""):
        print(("PASS " if cond else "FAIL ") + name + ("  " + extra if extra else ""))
        if not cond: fails.append(name)

    before = set(engine_pids())
    try:
        ready = False
        for _ in range(80):
            try: get("/api/ping"); ready = True; break
            except Exception: time.sleep(0.2)
        check("主程序拉起引擎并监听 /api/ping", ready)
        if not ready:
            print("RESULT FAIL (no engine)")
            return 1

        pids = set(engine_pids()) - before
        paths = [proc_path(p) for p in pids]
        print("engine pids", sorted(pids), "paths", paths)
        check("引擎进程来自 WinUI\\dist", any("WinUI\\dist" in p.replace("/", "\\") for p in paths),
              "paths=%r" % paths)
        st = get("/api/state")
        check("/api/state 可用", isinstance(st, dict) and "config" in st)

        s0 = get("/api/toast")
        check("运行的是 §15.39 新引擎（/api/toast 含 auto_ms/key_hint）",
              "auto_ms" in s0 and "key_hint" in s0, "keys=%r" % sorted(s0.keys()))

        # 开始站位提醒：3.2s 自动消失、无关闭提示
        post("/api/toast/test", {"scenario": "start"})
        s = wait_active(True)
        check("站位提醒卡片出现", s["active"] and s.get("title") == "站位提醒",
              "title=%r auto_ms=%r key_hint=%r" % (s.get("title"), s.get("auto_ms"), s.get("key_hint")))
        check("站位提醒 3.2s 自动消失型", s.get("auto_ms") == 3200 and s.get("key_hint") is False)
        s = wait_active(False, timeout=6.0)
        check("站位提醒到点自动消失", not s["active"], "active=%r" % s["active"])

        # 脚本已停止：常驻
        post("/api/toast/test", {"scenario": "stop"})
        s = wait_active(True)
        check("脚本已停止卡片出现且常驻", s["active"] and s.get("title") == "脚本已停止" and not s.get("auto_ms"),
              "title=%r" % s.get("title"))
        post("/api/toast/hide")
        s = wait_active(False)
        check("关闭后无残留", not s["active"])
    finally:
        try: post("/api/toast/hide")
        except Exception: pass
        for p in set(engine_pids()) - before:
            h = k.OpenProcess(0x0001, False, p)
            if h: k.TerminateProcess(h, 0); k.CloseHandle(h)
        k.TerminateProcess(pi.hProcess, 0)
        k.CloseHandle(pi.hThread); k.CloseHandle(pi.hProcess)
        u.CloseDesktop(hd)

    print("RESULT " + ("OK" if not fails else "FAIL " + repr(fails)))
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
