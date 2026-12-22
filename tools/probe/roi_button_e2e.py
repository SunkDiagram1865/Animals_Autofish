"""端到端：隐藏桌面造假『猛兽派对』窗口 + 引擎 + 主程序，验证「检测到游戏窗口时点识别框不再误报」。
用法: python roi_button_e2e.py <engine_exe> <app_exe> <dialog_log_path> [png]
"""
import ctypes, ctypes.wintypes as wt, sys, os, time, json, urllib.request

u = ctypes.WinDLL("user32", use_last_error=True)
k = ctypes.WinDLL("kernel32", use_last_error=True)
g = ctypes.WinDLL("gdi32", use_last_error=True)


class WNDCLASSW(ctypes.Structure):
    _fields_ = [("style", wt.UINT), ("lpfnWndProc", ctypes.c_void_p), ("cbClsExtra", ctypes.c_int),
                ("cbWndExtra", ctypes.c_int), ("hInstance", wt.HINSTANCE), ("hIcon", wt.HICON),
                ("hCursor", wt.HANDLE), ("hbrBackground", wt.HANDLE), ("lpszMenuName", wt.LPCWSTR),
                ("lpszClassName", wt.LPCWSTR)]


WNDPROC = ctypes.WINFUNCTYPE(ctypes.c_longlong, wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM)
u.DefWindowProcW.restype = ctypes.c_longlong
u.DefWindowProcW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]


@WNDPROC
def wndproc(h, m, w, l):
    return u.DefWindowProcW(h, m, w, l)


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
u.PrintWindow.argtypes = [wt.HWND, wt.HDC, wt.UINT]
u.GetWindowTextW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]


class STARTUPINFOW(ctypes.Structure):
    _fields_ = [("cb", wt.DWORD), ("lpReserved", wt.LPWSTR), ("lpDesktop", wt.LPWSTR),
                ("lpTitle", wt.LPWSTR), ("dwX", wt.DWORD), ("dwY", wt.DWORD),
                ("dwXSize", wt.DWORD), ("dwYSize", wt.DWORD), ("dwXCountChars", wt.DWORD),
                ("dwYCountChars", wt.DWORD), ("dwFillAttribute", wt.DWORD), ("dwFlags", wt.DWORD),
                ("wShowWindow", wt.WORD), ("cbReserved2", wt.WORD), ("lpReserved2", ctypes.POINTER(ctypes.c_byte)),
                ("hStdInput", wt.HANDLE), ("hStdOutput", wt.HANDLE), ("hStdError", wt.HANDLE)]


class PROCESS_INFORMATION(ctypes.Structure):
    _fields_ = [("hProcess", wt.HANDLE), ("hThread", wt.HANDLE), ("dwProcessId", wt.DWORD), ("dwThreadId", wt.DWORD)]


class BIH(ctypes.Structure):
    _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG), ("biPlanes", wt.WORD),
                ("biBitCount", wt.WORD), ("biCompression", wt.DWORD), ("biSizeImage", wt.DWORD),
                ("biXPelsPerMeter", wt.LONG), ("biYPelsPerMeter", wt.LONG), ("biClrUsed", wt.DWORD),
                ("biClrImportant", wt.DWORD)]


PORT = int(os.environ.get("AUTOFISH_ENGINE_PORT", "5191"))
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
        u.TranslateMessage(ctypes.byref(msg))
        u.DispatchMessageW(ctypes.byref(msg))


def start(exe, args, desk, cwd):
    si = STARTUPINFOW()
    si.cb = ctypes.sizeof(STARTUPINFOW)
    si.lpDesktop = desk
    pi = PROCESS_INFORMATION()
    cmd = ('"%s" %s' % (exe, args)).strip()
    ok = k.CreateProcessW(exe, ctypes.create_unicode_buffer(cmd), None, None, False,
                          0x08000000, None, cwd, ctypes.byref(si), ctypes.byref(pi))
    return (pi if ok else None)


def grab(h, out):
    r = wt.RECT()
    u.GetWindowRect(h, ctypes.byref(r))
    w, hgt = r.right - r.left, r.bottom - r.top
    hdc = u.GetDC(0)
    mem = g.CreateCompatibleDC(hdc)
    bmp = g.CreateCompatibleBitmap(hdc, w, hgt)
    g.SelectObject(mem, bmp)
    ok = u.PrintWindow(h, mem, 2)
    bi = BIH()
    bi.biSize = ctypes.sizeof(BIH)
    bi.biWidth, bi.biHeight = w, hgt
    bi.biPlanes, bi.biBitCount, bi.biCompression = 1, 32, 0
    stride = ((w * 32 + 31) // 32) * 4
    sz = stride * hgt
    bi.biSizeImage = sz
    buf = ctypes.create_string_buffer(sz)
    g.GetDIBits(mem, bmp, 0, hgt, buf, ctypes.byref(bi), 0)
    import struct
    fhdr = struct.pack("<2sIHHI", b"BM", 14 + ctypes.sizeof(BIH) + sz, 0, 0, 14 + ctypes.sizeof(BIH))
    ihdr = struct.pack("<IiiHHIIiiII", bi.biSize, bi.biWidth, bi.biHeight, bi.biPlanes, bi.biBitCount,
                       bi.biCompression, bi.biSizeImage, bi.biXPelsPerMeter, bi.biYPelsPerMeter,
                       bi.biClrUsed, bi.biClrImportant)
    open(out, "wb").write(fhdr + ihdr + buf.raw)
    g.DeleteObject(bmp)
    g.DeleteDC(mem)
    u.ReleaseDC(0, hdc)
    return ok, w, hgt


def main():
    engine, app = sys.argv[1], sys.argv[2]
    logpath = sys.argv[3]
    shot = sys.argv[4] if len(sys.argv) > 4 else None

    desk = "AutoFishBtn_%d" % os.getpid()
    hd = u.CreateDesktopW(desk, None, None, 0, 0x10000000, None)
    if not hd or not u.SetThreadDesktop(hd):
        print("desktop failed")
        return 2

    g.CreateSolidBrush.restype = wt.HANDLE
    brush = g.CreateSolidBrush(0x000080FF)
    wc = WNDCLASSW()
    wc.lpfnWndProc = ctypes.cast(wndproc, ctypes.c_void_p)
    wc.hInstance = k.GetModuleHandleW(None)
    wc.lpszClassName = "FakeGameBtn"
    wc.hbrBackground = brush
    u.RegisterClassW(ctypes.byref(wc))
    hwnd = u.CreateWindowExW(0, "FakeGameBtn", "猛兽派对", 0x00CF0000,
                             60, 40, 1280, 720, None, None, wc.hInstance, None)
    u.ShowWindow(hwnd, 5)
    u.UpdateWindow(hwnd)
    pump()
    print("fake game hwnd", hex(hwnd))

    try:
        if os.path.exists(logpath):
            os.remove(logpath)
    except Exception:
        pass

    eng = start(engine, "", desk, os.path.dirname(engine))
    if not eng:
        print("engine start failed")
        return 2
    for _ in range(40):
        try:
            get("/api/ping")
            break
        except Exception:
            time.sleep(0.2)
    print("engine up")

    # 先自证：POST 立即返回的 active 与随后 GET 的 active（复现原误报根因）
    t0 = time.time()
    r = post("/api/roi/overlay", {"enabled": True})
    print("POST immediate active=%s message=%r (t=%.0fms)" % (r.get("active"), r.get("message"), (time.time() - t0) * 1000))
    waited = None
    for i in range(20):
        s = get("/api/roi/overlay")
        if s.get("active") and s.get("width", 0) > 0:
            waited = (i + 1) * 100
            print("GET active=True size=%sx%s after ~%dms" % (s.get("width"), s.get("height"), waited))
            break
        time.sleep(0.1)
    if waited is None:
        print("overlay never activated")
    post("/api/roi/overlay", {"enabled": False})
    time.sleep(0.3)

    proc = start(app, "--dialog=roi", desk, os.path.dirname(app))
    if not proc:
        print("app start failed")
        return 2
    print("app pid", proc.dwProcessId)
    time.sleep(11)

    try:
        print("dialog log:", open(logpath, encoding="utf-8-sig").read().strip())
    except Exception as e:
        print("dialog log missing:", e)

    if shot:
        best = None

        @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
        def cb(h, l):
            nonlocal best
            p = wt.DWORD()
            u.GetWindowThreadProcessId(h, ctypes.byref(p))
            if p.value == proc.dwProcessId and u.IsWindowVisible(h):
                rc = wt.RECT()
                u.GetWindowRect(h, ctypes.byref(rc))
                a = (rc.right - rc.left) * (rc.bottom - rc.top)
                if best is None or a > best[0]:
                    best = (a, h, rc.right - rc.left, rc.bottom - rc.top)
            return True

        u.EnumWindows(cb, 0)
        if best:
            print("grab main", grab(best[1], shot), "rect size", best[2], best[3])

    k.TerminateProcess(proc.hProcess, 0)
    k.CloseHandle(proc.hThread)
    k.CloseHandle(proc.hProcess)
    k.TerminateProcess(eng.hProcess, 0)
    k.CloseHandle(eng.hThread)
    k.CloseHandle(eng.hProcess)
    u.CloseDesktop(hd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
