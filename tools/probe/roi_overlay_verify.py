"""在隐藏桌面造一个假『猛兽派对』窗口，验证 ROI 覆盖层激活/尺寸/拖动/截图。
用法: roi_overlay_verify.exe 由 python 调用，脚本自行管理桌面、窗口、引擎与截图。"""
import ctypes, ctypes.wintypes as wt, sys, os, time, json, subprocess, urllib.request

u = ctypes.WinDLL("user32", use_last_error=True)
k = ctypes.WinDLL("kernel32", use_last_error=True)

class WNDCLASSW(ctypes.Structure):
    _fields_ = [("style", wt.UINT), ("lpfnWndProc", ctypes.c_void_p), ("cbClsExtra", ctypes.c_int),
               ("cbWndExtra", ctypes.c_int), ("hInstance", wt.HINSTANCE), ("hIcon", wt.HICON),
               ("hCursor", wt.HANDLE), ("hbrBackground", wt.HANDLE), ("lpszMenuName", wt.LPCWSTR),
               ("lpszClassName", wt.LPCWSTR)]

WNDPROC = ctypes.WINFUNCTYPE(ctypes.c_longlong, wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM)
u.DefWindowProcW.restype = ctypes.c_longlong
u.DefWindowProcW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
@WNDPROC
def wndproc(h, m, w, l): return u.DefWindowProcW(h, m, w, l)

u.CreateDesktopW.restype = wt.HANDLE
u.CreateDesktopW.argtypes = [wt.LPCWSTR, wt.LPCWSTR, ctypes.c_void_p, wt.DWORD, wt.DWORD, ctypes.c_void_p]
u.SetThreadDesktop.argtypes = [wt.HANDLE]
u.RegisterClassW.argtypes = [ctypes.POINTER(WNDCLASSW)]
u.CreateWindowExW.restype = wt.HWND
u.CreateWindowExW.argtypes = [wt.DWORD, wt.LPCWSTR, wt.LPCWSTR, wt.DWORD,
                               ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                               wt.HWND, wt.HANDLE, wt.HINSTANCE, ctypes.c_void_p]
u.ShowWindow.argtypes = [wt.HWND, ctypes.c_int]
u.UpdateWindow.argtypes = [wt.HWND]

class STARTUPINFOW(ctypes.Structure):
    _fields_ = [("cb", wt.DWORD), ("lpReserved", wt.LPWSTR), ("lpDesktop", wt.LPWSTR),
                ("lpTitle", wt.LPWSTR), ("dwX", wt.DWORD), ("dwY", wt.DWORD),
                ("dwXSize", wt.DWORD), ("dwYSize", wt.DWORD), ("dwXCountChars", wt.DWORD),
                ("dwYCountChars", wt.DWORD), ("dwFillAttribute", wt.DWORD), ("dwFlags", wt.DWORD),
                ("wShowWindow", wt.WORD), ("cbReserved2", wt.WORD), ("lpReserved2", ctypes.POINTER(ctypes.c_byte)),
                ("hStdInput", wt.HANDLE), ("hStdOutput", wt.HANDLE), ("hStdError", wt.HANDLE)]
class PROCESS_INFORMATION(ctypes.Structure):
    _fields_ = [("hProcess", wt.HANDLE), ("hThread", wt.HANDLE), ("dwProcessId", wt.DWORD), ("dwThreadId", wt.DWORD)]

PORT = 5193
BASE = "http://127.0.0.1:%d" % PORT

def get(path):
    return json.load(urllib.request.urlopen(BASE + path, timeout=5))
def post(path, obj):
    r = urllib.request.Request(BASE + path, data=json.dumps(obj).encode(),
                               headers={"Content-Type": "application/json"}, method="POST")
    return json.load(urllib.request.urlopen(r, timeout=5))

def pump():
    msg = wt.MSG()
    while u.PeekMessageW(ctypes.byref(msg), None, 0, 0, 1):
        u.TranslateMessage(ctypes.byref(msg)); u.DispatchMessageW(ctypes.byref(msg))

def main():
    engine = sys.argv[1]
    shot = sys.argv[2] if len(sys.argv) > 2 else None
    desk = "AutoFishRoiProbe_%d" % os.getpid()
    hd = u.CreateDesktopW(desk, None, None, 0, 0x10000000, None)
    if not hd: print("CreateDesktop failed", ctypes.get_last_error()); return 2
    if not u.SetThreadDesktop(hd): print("SetThreadDesktop failed", ctypes.get_last_error()); return 2
    g0 = ctypes.WinDLL("gdi32", use_last_error=True)
    g0.CreateSolidBrush.restype = wt.HANDLE
    brush = g0.CreateSolidBrush(0x000080FF)  # 橙色背景（BGR），便于截图确认覆盖层
    wc = WNDCLASSW(); wc.lpfnWndProc = ctypes.cast(wndproc, ctypes.c_void_p)
    wc.hInstance = k.GetModuleHandleW(None); wc.lpszClassName = "FakeGameProbe"
    wc.hbrBackground = brush
    u.RegisterClassW(ctypes.byref(wc))
    hwnd = u.CreateWindowExW(0, "FakeGameProbe", "猛兽派对", 0x00CF0000,
                             60, 40, 1280, 720, None, None, wc.hInstance, None)
    u.ShowWindow(hwnd, 5); u.UpdateWindow(hwnd)
    print("fake hwnd", hex(hwnd))
    pump()
    # 诊断：当前桌面能枚举到哪些顶层窗口
    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def diag(h, l):
        if u.IsWindowVisible(h):
            b = ctypes.create_unicode_buffer(256); u.GetWindowTextW(h, b, 256)
            rc = wt.RECT(); u.GetClientRect(h, ctypes.byref(rc))
            if rc.right - rc.left >= 200:
                print("  visible hwnd=%s title=%r client=%dx%d" %
                      (hex(h), b.value, rc.right - rc.left, rc.bottom - rc.top))
        return True
    print("diag windows on hidden desktop:")
    u.EnumWindows(diag, 0)

    # 引擎也必须在同一隐藏桌面，否则看不到这个窗口；环境变量继承父进程（os.environ 已设）
    si = STARTUPINFOW(); si.cb = ctypes.sizeof(STARTUPINFOW); si.lpDesktop = desk
    pi = PROCESS_INFORMATION()
    cmdline = ctypes.create_unicode_buffer('"%s"' % engine)
    ok = k.CreateProcessW(engine, cmdline, None, None, False, 0x08000000, None,
                          os.path.dirname(engine), ctypes.byref(si), ctypes.byref(pi))
    if not ok: print("CreateProcess failed", ctypes.get_last_error()); return 2
    print("engine pid", pi.dwProcessId)
    try:
        for i in range(40):
            try: get("/api/ping"); break
            except Exception: time.sleep(0.2)
        print("overlay on =", post("/api/roi/overlay", {"enabled": True}))
        time.sleep(0.6)
        s = get("/api/roi/overlay")
        print("STATE active=%s size=%dx%d edited=%s seq=%s keys=%d" %
              (s["active"], s["width"], s["height"], s["edited"], s["editSeq"], len(s["roi"])))
        print("ROI exclaim =", s["roi"].get("exclaim"))
        print("drag move =", post("/api/roi/overlay/drag", {"key": "exclaim", "handle": -1, "dx": 0.05, "dy": 0.03}))
        time.sleep(0.4)
        s2 = get("/api/roi/overlay")
        print("AFTER move edited=%s seq=%s exclaim=%s" % (s2["edited"], s2["editSeq"], s2["roi"].get("exclaim")))
        print("drag handle4 =", post("/api/roi/overlay/drag", {"key": "catch_banner", "handle": 4, "dx": 0.03, "dy": 0.04}))
        time.sleep(0.4)
        s3 = get("/api/roi/overlay")
        print("AFTER resize seq=%s catch_banner=%s" % (s3["editSeq"], s3["roi"].get("catch_banner")))
        # 真实窗口消息路径：向覆盖层窗口发 WM_LBUTTONDOWN/MOUSEMOVE/LBUTTONUP 模拟鼠标拖动
        ovh = []
        @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
        def findov(h, l):
            p = wt.DWORD(); u.GetWindowThreadProcessId(h, ctypes.byref(p))
            if p.value == pi.dwProcessId:
                cn = ctypes.create_unicode_buffer(256); u.GetClassNameW(h, cn, 256)
                if cn.value == "AutoFishRoiOverlay": ovh.append(h)
            return True
        u.EnumWindows(findov, 0)
        if ovh:
            WM_LBUTTONDOWN, WM_MOUSEMOVE, WM_LBUTTONUP = 0x0201, 0x0200, 0x0202
            u.SendMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
            def mouse(msg, x, y):
                u.SendMessageW(ovh[0], msg, 1, (int(y) << 16) | (int(x) & 0xFFFF))
            before = get("/api/roi/overlay")["roi"].get("exclaim")
            # exclaim 框中心（0.5,0.455 比例）按下，拖到 +20,+15 像素
            cx, cy = 0.5 * s3["width"], 0.455 * s3["height"]
            mouse(WM_LBUTTONDOWN, cx, cy)
            mouse(WM_MOUSEMOVE, cx + 20, cy + 15)
            mouse(WM_LBUTTONUP, cx + 20, cy + 15)
            time.sleep(0.3)
            after = get("/api/roi/overlay")["roi"].get("exclaim")
            print("REAL mouse move exclaim %s -> %s" % (before, after))
            # 右下把手（handle 4）拖动缩放 sys_msg
            b2 = get("/api/roi/overlay")["roi"].get("sys_msg")
            hx, hy = 0.75 * s3["width"], 0.36 * s3["height"]
            mouse(WM_LBUTTONDOWN, hx, hy)
            mouse(WM_MOUSEMOVE, hx + 30, hy + 20)
            mouse(WM_LBUTTONUP, hx + 30, hy + 20)
            time.sleep(0.3)
            a2 = get("/api/roi/overlay")["roi"].get("sys_msg")
            print("REAL handle resize sys_msg %s -> %s" % (b2, a2))
        # 模拟面板「保存并关闭」：把覆盖层最新 ROI 写回配置，再从引擎 /api/state 读回
        print("save config ok =", post("/api/config", {"roi": s3["roi"]}).get("ok"))
        state = get("/api/state")
        print("state config roi exclaim =", state["config"]["roi"].get("exclaim"))
        print("state config roi catch_banner =", state["config"]["roi"].get("catch_banner"))
        # 模拟「恢复默认」：面板 POST 默认 roi 到覆盖层
        defaults = {"exclaim": [0.4, 0.33, 0.6, 0.58], "catch_banner": [0.3, 0.02, 0.7, 0.2],
                    "sys_msg": [0.25, 0.27, 0.75, 0.36], "extend_dialog": [0.36, 0.33, 0.64, 0.6],
                    "bottom_hint": [0.35, 0.74, 0.65, 0.97]}
        print("reset preview =", post("/api/roi/overlay", {"enabled": True, "roi": defaults}))
        time.sleep(0.3)
        s4 = get("/api/roi/overlay")
        print("AFTER reset edited=%s exclaim=%s" % (s4["edited"], s4["roi"].get("exclaim")))
        if shot:
            # 抓覆盖层窗口自身（PrintWindow 对 ULW 分层窗口可用）
            g = ctypes.WinDLL("gdi32", use_last_error=True)
            u.PrintWindow.argtypes = [wt.HWND, wt.HDC, wt.UINT]
            found = []
            @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
            def cb(h, l):
                p = wt.DWORD(); u.GetWindowThreadProcessId(h, ctypes.byref(p))
                if p.value == pi.dwProcessId:
                    cn = ctypes.create_unicode_buffer(256); u.GetClassNameW(h, cn, 256)
                    if cn.value == "AutoFishRoiOverlay": found.append(h)
                return True
            u.EnumWindows(cb, 0)
            print("overlay hwnds", [hex(x) for x in found])
            if found:
                ov = found[0]
                rc = wt.RECT(); u.GetWindowRect(ov, ctypes.byref(rc))
                w = rc.right - rc.left; h = rc.bottom - rc.top
                hdc = u.GetDC(None)
                mdc = g.CreateCompatibleDC(hdc); bmp = g.CreateCompatibleBitmap(hdc, w, h)
                g.SelectObject(mdc, bmp)
                ok = u.PrintWindow(ov, mdc, 2)
                class BITMAPINFOHEADER(ctypes.Structure):
                    _fields_ = [("biSize", wt.DWORD), ("biWidth", ctypes.c_long), ("biHeight", ctypes.c_long),
                                ("biPlanes", wt.WORD), ("biBitCount", wt.WORD), ("biCompression", wt.DWORD),
                                ("biSizeImage", wt.DWORD), ("biXPelsPerMeter", ctypes.c_long),
                                ("biYPelsPerMeter", ctypes.c_long), ("biClrUsed", wt.DWORD), ("biClrImportant", wt.DWORD)]
                bi = BITMAPINFOHEADER(); bi.biSize = ctypes.sizeof(bi); bi.biWidth = w; bi.biHeight = -h
                bi.biPlanes = 1; bi.biBitCount = 32; bi.biCompression = 0
                buf = ctypes.create_string_buffer(w * h * 4)
                g.GetDIBits(mdc, bmp, 0, h, buf, ctypes.byref(bi), 0)
                from PIL import Image
                im = Image.frombuffer("RGBA", (w, h), buf, "raw", "BGRA", 0, 1).convert("RGB")
                im.save(shot)
                print("shot ->", shot, "PrintWindow ok=", ok, "size=", (w, h))
                g.DeleteObject(bmp); g.DeleteDC(mdc); u.ReleaseDC(None, hdc)
        print("overlay off =", post("/api/roi/overlay", {"enabled": False}))
    finally:
        k.TerminateProcess(pi.hProcess, 0)
        k.WaitForSingleObject(pi.hProcess, 2000)
        k.CloseHandle(pi.hThread); k.CloseHandle(pi.hProcess)
        u.DestroyWindow(hwnd); u.CloseDesktop(hd)
    return 0

if __name__ == "__main__": sys.exit(main())
