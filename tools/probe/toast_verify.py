"""隐藏桌面验证「屏幕上方提示（鱼桶满 / 没鱼饵）」恢复情况。
不触碰用户桌面：CreateDesktopW + SetThreadDesktop，引擎与提示窗口都在隔离桌面。
用法: python toast_verify.py <AutofishEngine.exe> [截图路径] [--emit]
"""
import ctypes, ctypes.wintypes as wt, sys, os, time, json, tempfile, subprocess, urllib.request

u = ctypes.WinDLL("user32", use_last_error=True)
k = ctypes.WinDLL("kernel32", use_last_error=True)
g = ctypes.WinDLL("gdi32", use_last_error=True)

PORT = 5196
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

def wait_toast(active, timeout=3.0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        try:
            if get("/api/toast")["active"] == active: return get("/api/toast")
        except Exception: pass
        time.sleep(0.06)
    return get("/api/toast")

def main():
    engine = os.path.abspath(sys.argv[1])
    shot = sys.argv[2] if len(sys.argv) > 2 and not sys.argv[2].startswith("--") else None
    emit_mode = "--emit" in sys.argv
    desk = "AutoFishToastProbe_%d" % os.getpid()
    hd = u.CreateDesktopW(desk, None, None, 0, 0x10000000, None)
    if not hd: print("CreateDesktop failed", ctypes.get_last_error()); return 2
    if not u.SetThreadDesktop(hd): print("SetThreadDesktop failed", ctypes.get_last_error()); return 2
    data = os.path.join(tempfile.gettempdir(), "af_toast_data")
    os.makedirs(data, exist_ok=True)
    os.environ["AUTOFISH_DATA_DIR"] = data
    os.environ["AUTOFISH_ENGINE_PORT"] = str(PORT)
    os.environ.pop("AUTOFISH_TEST_FISH", None)
    if emit_mode:
        os.environ["AUTOFISH_TEST_PAUSE"] = "no_bait"
    else:
        os.environ.pop("AUTOFISH_TEST_PAUSE", None)
    si = STARTUPINFOW(); si.cb = ctypes.sizeof(STARTUPINFOW); si.lpDesktop = desk
    pi = PROCESS_INFORMATION()
    cmdline = ctypes.create_unicode_buffer('"%s"' % engine)
    ok = k.CreateProcessW(engine, cmdline, None, None, False, 0x08000000, None,
                          os.path.dirname(engine), ctypes.byref(si), ctypes.byref(pi))
    if not ok: print("CreateProcess failed", ctypes.get_last_error()); return 2
    print("engine pid", pi.dwProcessId, "emit_mode", emit_mode)
    fails = []
    def check(name, cond, extra=""):
        print(("PASS " if cond else "FAIL ") + name + ("  " + extra if extra else ""))
        if not cond: fails.append(name)
    try:
        for _ in range(60):
            try: get("/api/ping"); break
            except Exception: time.sleep(0.15)
        st = get("/api/state")
        check("state has pauseSeq/pauseReason", "pauseSeq" in st and "pauseReason" in st,
              "seq=%s reason=%r" % (st.get("pauseSeq"), st.get("pauseReason")))
        hotkey = st["config"].get("hotkey_start")
        print("config hotkey_start =", hotkey)

        if emit_mode:
            s = wait_toast(True, 5.0)
            check("real emit paused -> toast", s["active"] and s["title"] == "鱼饵不足",
                  "title=%r shown=%s" % (s["title"], s["shown"]))
            st2 = get("/api/state")
            check("real emit updates state", st2["pauseSeq"] == 1 and st2["pauseReason"] == "no_bait",
                  "seq=%s reason=%r" % (st2["pauseSeq"], st2["pauseReason"]))
        else:
            r = post("/api/toast/test", {"reason": "bucket_full"})
            s = wait_toast(True)
            check("bucket_full shows toast", s["active"] and s["title"] == "鱼桶满了",
                  "title=%r shown=%s seq=%s" % (s["title"], s["shown"], s["seq"]))
            check("body has hotkey restart hint", "重新开始" in s["body"] and "按 " in s["body"],
                  "body=%r hotkey=%s" % (s["body"], hotkey))
            wins = find_toast(pi.dwProcessId)
            check("toast hwnd on hidden desktop", len(wins) == 1, "hwnds=%s" % [hex(x) for x in wins])
            if wins:
                h = wins[0]
                ex = u.GetWindowLongW(h, -20)  # GWL_EXSTYLE
                WS_EX_TOPMOST, WS_EX_TOOLWINDOW, WS_EX_LAYERED, WS_EX_NOACTIVATE = 0x8, 0x80, 0x80000, 0x08000000
                check("topmost+toolwindow+layered+noactivate",
                      all(ex & f for f in (WS_EX_TOPMOST, WS_EX_TOOLWINDOW, WS_EX_LAYERED, WS_EX_NOACTIVATE)),
                      "exstyle=0x%08X" % (ex & 0xFFFFFFFF))
                rc = wt.RECT(); u.GetWindowRect(h, ctypes.byref(rc))
                sw = u.GetSystemMetrics(0)
                centered = abs((rc.left + rc.right) / 2 - sw / 2) <= 2
                check("screen-top centered 560x132", rc.top == 18 and centered and
                      rc.right - rc.left == 560 and rc.bottom - rc.top == 132,
                      "rect=(%d,%d,%d,%d) screen=%d" % (rc.left, rc.top, rc.right, rc.bottom, sw))
                if shot: grab(h, shot)
                # 点击关闭
                u.SendMessageW(h, 0x0201, 1, 0)  # WM_LBUTTONDOWN
                s2 = wait_toast(False)
                check("click closes toast", not s2["active"])
            # 没鱼饵提示
            post("/api/toast/test", {"reason": "no_bait"})
            s3 = wait_toast(True)
            check("no_bait shows toast", s3["active"] and s3["title"] == "鱼饵不足",
                  "title=%r shown=%s" % (s3["title"], s3["shown"]))
            st3 = get("/api/state")
            check("state pause seq increments", st3["pauseSeq"] == 2 and st3["pauseReason"] == "no_bait",
                  "seq=%s reason=%r" % (st3["pauseSeq"], st3["pauseReason"]))
            post("/api/toast/hide")
            s4 = wait_toast(False)
            check("api hide closes toast", not s4["active"], "shown=%s" % s4["shown"])
            check("no toast window left", len(find_toast(pi.dwProcessId)) == 0)
        lines = get("/api/state")["logLines"]
        check("log has 屏幕上方提醒", any("已在屏幕上方提醒" in x for x in lines),
              next((x for x in lines if "已在屏幕上方提醒" in x), ""))
    finally:
        k.TerminateProcess(pi.hProcess, 0)
        k.WaitForSingleObject(pi.hProcess, 2000)
        k.CloseHandle(pi.hThread); k.CloseHandle(pi.hProcess)
        u.CloseDesktop(hd)
    print("RESULT", "OK" if not fails else "FAILED " + ",".join(fails))
    return 0 if not fails else 1

if __name__ == "__main__": sys.exit(main())
