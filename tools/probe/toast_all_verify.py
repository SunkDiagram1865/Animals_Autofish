"""隐藏桌面验证「屏幕上方提示」全部场景的恢复情况。
覆盖旧版 6 类提示：站位提醒(开始,3.2s自动消失)、脚本已停止(常驻)、脚本提示(error 常驻)、
鱼桶满(常驻)、鱼饵不足(常驻)、点击/接口关闭。不触碰用户桌面：CreateDesktopW + SetThreadDesktop。
用法: python toast_all_verify.py <AutofishEngine.exe> [截图路径]
"""
import ctypes, ctypes.wintypes as wt, sys, os, time, json, tempfile, subprocess, urllib.request

u = ctypes.WinDLL("user32", use_last_error=True)
k = ctypes.WinDLL("kernel32", use_last_error=True)
g = ctypes.WinDLL("gdi32", use_last_error=True)

PORT = 5198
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
u.SendMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
u.SendMessageW.restype = ctypes.c_longlong
u.GetWindowLongW.argtypes = [wt.HWND, ctypes.c_int]
u.GetWindowLongW.restype = ctypes.c_long
u.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
u.GetClassNameW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
u.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
u.PrintWindow.argtypes = [wt.HWND, wt.HDC, wt.UINT]
u.GetDC.restype = wt.HDC
u.GetDC.argtypes = [wt.HWND]
u.ReleaseDC.argtypes = [wt.HWND, wt.HDC]
g.CreateCompatibleDC.restype = wt.HDC
g.CreateCompatibleDC.argtypes = [wt.HDC]
g.CreateCompatibleBitmap.restype = wt.HBITMAP
g.CreateCompatibleBitmap.argtypes = [wt.HDC, ctypes.c_int, ctypes.c_int]
g.SelectObject.argtypes = [wt.HDC, wt.HANDLE]
g.GetDIBits.argtypes = [wt.HDC, wt.HBITMAP, wt.UINT, wt.UINT, ctypes.c_void_p, ctypes.c_void_p, wt.UINT]
g.DeleteDC.argtypes = [wt.HDC]
g.DeleteObject.argtypes = [wt.HANDLE]

def get(path):
    return json.load(urllib.request.urlopen(BASE + path, timeout=5))
def post(path, obj=None):
    r = urllib.request.Request(BASE + path, data=json.dumps(obj or {}).encode(),
                               headers={"Content-Type": "application/json"}, method="POST")
    return json.load(urllib.request.urlopen(r, timeout=5))

def find_toast(pid):
    found = []
    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def cb(h, l):
        p = wt.DWORD(); u.GetWindowThreadProcessId(h, ctypes.byref(p))
        if p.value == pid:
            cn = ctypes.create_unicode_buffer(256); u.GetClassNameW(h, cn, 256)
            if cn.value == "AutoFishToastOverlay": found.append(h)
        return True
    u.EnumWindows(cb, 0)
    return found

def grab(hwnd, path):
    rc = wt.RECT(); u.GetWindowRect(hwnd, ctypes.byref(rc))
    w, h = rc.right - rc.left, rc.bottom - rc.top
    hdc = u.GetDC(None)
    mdc = g.CreateCompatibleDC(hdc); bmp = g.CreateCompatibleBitmap(hdc, w, h)
    g.SelectObject(mdc, bmp)
    ok = u.PrintWindow(hwnd, mdc, 2)
    class BIH(ctypes.Structure):
        _fields_ = [("biSize", wt.DWORD), ("biWidth", ctypes.c_long), ("biHeight", ctypes.c_long),
                    ("biPlanes", wt.WORD), ("biBitCount", wt.WORD), ("biCompression", wt.DWORD),
                    ("biSizeImage", wt.DWORD), ("biXPelsPerMeter", ctypes.c_long),
                    ("biYPelsPerMeter", ctypes.c_long), ("biClrUsed", wt.DWORD), ("biClrImportant", wt.DWORD)]
    bi = BIH(); bi.biSize = ctypes.sizeof(bi); bi.biWidth = w; bi.biHeight = -h
    bi.biPlanes = 1; bi.biBitCount = 32; bi.biCompression = 0
    buf = ctypes.create_string_buffer(w * h * 4)
    g.GetDIBits(mdc, bmp, 0, h, buf, ctypes.byref(bi), 0)
    from PIL import Image
    Image.frombuffer("RGBA", (w, h), buf, "raw", "BGRA", 0, 1).convert("RGB").save(path)
    print("shot ->", path, "PrintWindow=%s size=%dx%d" % (ok, w, h))
    g.DeleteObject(bmp); g.DeleteDC(mdc); u.ReleaseDC(None, hdc)

def wait_state(active, timeout=3.0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        try:
            s = get("/api/toast")
            if s["active"] == active: return s
        except Exception: pass
        time.sleep(0.06)
    return get("/api/toast")

def main():
    engine = os.path.abspath(sys.argv[1])
    shot = sys.argv[2] if len(sys.argv) > 2 and not sys.argv[2].startswith("--") else None
    desk = "AutoFishToastAll_%d" % os.getpid()
    hd = u.CreateDesktopW(desk, None, None, 0, 0x10000000, None)
    if not hd: print("CreateDesktop failed", ctypes.get_last_error()); return 2
    if not u.SetThreadDesktop(hd): print("SetThreadDesktop failed", ctypes.get_last_error()); return 2
    data = os.path.join(tempfile.gettempdir(), "af_toast_all_data_%d" % os.getpid())
    os.makedirs(data, exist_ok=True)
    os.environ["AUTOFISH_DATA_DIR"] = data
    os.environ["AUTOFISH_ENGINE_PORT"] = str(PORT)
    os.environ.pop("AUTOFISH_TEST_FISH", None)
    os.environ.pop("AUTOFISH_TEST_PAUSE", None)
    si = STARTUPINFOW(); si.cb = ctypes.sizeof(STARTUPINFOW); si.lpDesktop = desk
    pi = PROCESS_INFORMATION()
    cmdline = ctypes.create_unicode_buffer('"%s"' % engine)
    ok = k.CreateProcessW(engine, cmdline, None, None, False, 0x08000000, None,
                          os.path.dirname(engine), ctypes.byref(si), ctypes.byref(pi))
    if not ok: print("CreateProcess failed", ctypes.get_last_error()); return 2
    print("engine pid", pi.dwProcessId)
    fails = []
    def check(name, cond, extra=""):
        print(("PASS " if cond else "FAIL ") + name + ("  " + extra if extra else ""))
        if not cond: fails.append(name)
    try:
        for _ in range(60):
            try: get("/api/ping"); break
            except Exception: time.sleep(0.15)
        st = get("/api/state")
        hotkey = st["config"].get("hotkey_start")
        print("config hotkey_start =", hotkey)

        # 1) 鱼桶满（常驻）
        post("/api/toast/test", {"scenario": "paused", "reason": "bucket_full"})
        s = wait_state(True)
        check("bucket_full toast", s["active"] and s["title"] == "鱼桶满了" and s["auto_ms"] == 0 and s["key_hint"],
              "title=%r auto=%s key=%s" % (s["title"], s["auto_ms"], s["key_hint"]))
        check("bucket_full body restart hint", "重新开始" in s["body"] and "按 " in s["body"], "body=%r" % s["body"])
        wins = find_toast(pi.dwProcessId)
        check("toast hwnd on hidden desktop", len(wins) == 1, "hwnds=%s" % [hex(x) for x in wins])
        if wins:
            h = wins[0]
            ex = u.GetWindowLongW(h, -20)
            check("topmost+toolwindow+layered+noactivate", all(ex & f for f in (0x8,0x80,0x80000,0x08000000)),
                  "exstyle=0x%08X" % (ex & 0xFFFFFFFF))
            rc = wt.RECT(); u.GetWindowRect(h, ctypes.byref(rc))
            sw = u.GetSystemMetrics(0)
            check("screen-top centered 560x132", rc.top == 18 and abs((rc.left+rc.right)/2 - sw/2) <= 2 and
                  rc.right-rc.left == 560 and rc.bottom-rc.top == 132,
                  "rect=(%d,%d,%d,%d)" % (rc.left, rc.top, rc.right, rc.bottom))
            if shot: grab(h, shot)
            u.SendMessageW(h, 0x0201, 1, 0)  # WM_LBUTTONDOWN 关闭
            check("click closes", not wait_state(False)["active"])

        # 2) 鱼饵不足（常驻）
        post("/api/toast/test", {"scenario": "paused", "reason": "no_bait"})
        s = wait_state(True)
        check("no_bait toast", s["active"] and s["title"] == "鱼饵不足" and s["auto_ms"] == 0, "title=%r" % s["title"])
        post("/api/toast/hide"); wait_state(False)

        # 3) 脚本已停止（常驻）— 旧版丢失场景
        post("/api/toast/test", {"scenario": "stop"})
        s = wait_state(True)
        check("STOP toast restored", s["active"] and s["title"] == "脚本已停止" and s["auto_ms"] == 0 and s["key_hint"],
              "title=%r auto=%s key=%s" % (s["title"], s["auto_ms"], s["key_hint"]))
        check("stop body has restart hint", "脚本已经停下" in s["body"] and "重新开始" in s["body"] and "按 " in s["body"], "body=%r hotkey=%s" % (s["body"], hotkey))
        post("/api/toast/hide"); wait_state(False)

        # 4) 脚本提示 error（常驻）— 旧版丢失场景
        post("/api/toast/test", {"scenario": "error"})
        s = wait_state(True)
        check("ERROR toast restored", s["active"] and s["title"] == "脚本提示" and s["auto_ms"] == 0 and s["key_hint"],
              "title=%r body=%r" % (s["title"], s["body"]))
        post("/api/toast/hide"); wait_state(False)

        # 5) 站位提醒（开始，3.2s 自动消失，无按键提示）— 旧版丢失场景
        post("/api/toast/test", {"scenario": "start"})
        s = wait_state(True)
        check("START toast restored", s["active"] and s["title"] == "站位提醒" and s["body"] == "请正对背部" and
              s["auto_ms"] == 3200 and not s["key_hint"],
              "title=%r body=%r auto=%s key=%s" % (s["title"], s["body"], s["auto_ms"], s["key_hint"]))
        check("start toast hwnd present", len(find_toast(pi.dwProcessId)) == 1)
        # 自动消失：3.2s 后应自行关闭（无需点击/按键）
        s2 = wait_state(False, timeout=6.0)
        check("START auto-dismiss after 3.2s", not s2["active"], "active=%s" % s2["active"])
        check("start auto-dismiss no residual hwnd", len(find_toast(pi.dwProcessId)) == 0)

        # 6) 真实事件链路：AUTOFISH_TEST_PAUSE 已由旧探针验证，这里核验日志齐备
        lines = get("/api/state")["logLines"]
        check("log has 屏幕上方提醒", any("已在屏幕上方提醒" in x for x in lines))
        check("log has 站位提醒", any("站位提醒" in x for x in lines))
        check("log has 脚本已停止", any("脚本已停止" in x for x in lines))
    finally:
        k.TerminateProcess(pi.hProcess, 0)
        k.WaitForSingleObject(pi.hProcess, 2000)
        k.CloseHandle(pi.hThread); k.CloseHandle(pi.hProcess)
        u.CloseDesktop(hd)
    print("RESULT", "OK" if not fails else "FAILED " + ",".join(fails))
    return 0 if not fails else 1

if __name__ == "__main__": sys.exit(main())
