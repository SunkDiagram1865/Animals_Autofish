# 隐藏桌面启动 Autofish 并测量「识别框调试」对话框相对主窗口的位置（诊断偏左问题）。
# 用法: python dialog_pos.py <exe> "<args>" <delay> [png]
import ctypes, ctypes.wintypes as wt, sys, time, os, struct

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
gdi32 = ctypes.WinDLL("gdi32", use_last_error=True)


class SI(ctypes.Structure):
    _fields_ = [("cb", wt.DWORD), ("lpReserved", wt.LPWSTR), ("lpDesktop", wt.LPWSTR), ("lpTitle", wt.LPWSTR),
                ("dwX", wt.DWORD), ("dwY", wt.DWORD), ("dwXSize", wt.DWORD), ("dwYSize", wt.DWORD),
                ("dwXCountChars", wt.DWORD), ("dwYCountChars", wt.DWORD), ("dwFillAttribute", wt.DWORD),
                ("dwFlags", wt.DWORD), ("wShowWindow", wt.WORD), ("cbReserved2", wt.WORD),
                ("lpReserved2", ctypes.c_void_p), ("hStdInput", wt.HANDLE), ("hStdOutput", wt.HANDLE),
                ("hStdError", wt.HANDLE)]


class PI(ctypes.Structure):
    _fields_ = [("hProcess", wt.HANDLE), ("hThread", wt.HANDLE), ("dwProcessId", wt.DWORD), ("dwThreadId", wt.DWORD)]


class BIH(ctypes.Structure):
    _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG), ("biPlanes", wt.WORD),
                ("biBitCount", wt.WORD), ("biCompression", wt.DWORD), ("biSizeImage", wt.DWORD),
                ("biXPelsPerMeter", wt.LONG), ("biYPelsPerMeter", wt.LONG), ("biClrUsed", wt.DWORD),
                ("biClrImportant", wt.DWORD)]


user32.CreateDesktopW.restype = wt.HANDLE
user32.CreateDesktopW.argtypes = [wt.LPCWSTR, wt.LPCWSTR, ctypes.c_void_p, wt.DWORD, wt.DWORD, ctypes.c_void_p]
user32.PrintWindow.argtypes = [wt.HWND, wt.HDC, wt.UINT]
user32.SetThreadDesktop.argtypes = [wt.HANDLE]
user32.GetClassNameW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
user32.GetWindowTextW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]


def windows(pid):
    res = []

    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def cb(h, l):
        p = wt.DWORD()
        user32.GetWindowThreadProcessId(h, ctypes.byref(p))
        if p.value == pid:
            r = wt.RECT()
            user32.GetWindowRect(h, ctypes.byref(r))
            cls = ctypes.create_unicode_buffer(128)
            user32.GetClassNameW(h, cls, 128)
            title = ctypes.create_unicode_buffer(256)
            user32.GetWindowTextW(h, title, 256)
            res.append({
                "hwnd": h, "cls": cls.value, "title": title.value,
                "x": r.left, "y": r.top, "w": r.right - r.left, "h": r.bottom - r.top,
                "visible": bool(user32.IsWindowVisible(h)),
            })
        return True

    user32.EnumWindows(cb, 0)
    return res


def grab(h, out):
    r = wt.RECT()
    user32.GetWindowRect(h, ctypes.byref(r))
    w, hgt = r.right - r.left, r.bottom - r.top
    hdc = user32.GetDC(0)
    mem = gdi32.CreateCompatibleDC(hdc)
    bmp = gdi32.CreateCompatibleBitmap(hdc, w, hgt)
    gdi32.SelectObject(mem, bmp)
    ok = user32.PrintWindow(h, mem, 2)
    bi = BIH()
    bi.biSize = ctypes.sizeof(BIH)
    bi.biWidth, bi.biHeight = w, hgt
    bi.biPlanes, bi.biBitCount, bi.biCompression = 1, 32, 0
    stride = ((w * 32 + 31) // 32) * 4
    sz = stride * hgt
    bi.biSizeImage = sz
    buf = ctypes.create_string_buffer(sz)
    gdi32.GetDIBits(mem, bmp, 0, hgt, buf, ctypes.byref(bi), 0)
    fhdr = struct.pack("<2sIHHI", b"BM", 14 + ctypes.sizeof(BIH) + sz, 0, 0, 14 + ctypes.sizeof(BIH))
    ihdr = struct.pack("<IiiHHIIiiII", bi.biSize, bi.biWidth, bi.biHeight, bi.biPlanes, bi.biBitCount,
                       bi.biCompression, bi.biSizeImage, bi.biXPelsPerMeter, bi.biYPelsPerMeter,
                       bi.biClrUsed, bi.biClrImportant)
    open(out, "wb").write(fhdr + ihdr + buf.raw)
    gdi32.DeleteObject(bmp)
    gdi32.DeleteDC(mem)
    user32.ReleaseDC(0, hdc)
    return ok, w, hgt


def main():
    exe = sys.argv[1]
    args = sys.argv[2] if len(sys.argv) > 2 else ""
    delay = float(sys.argv[3]) if len(sys.argv) > 3 else 6.0
    out = sys.argv[4] if len(sys.argv) > 4 else None

    desk = "AutoFishPos_%d" % os.getpid()
    hd = user32.CreateDesktopW(desk, None, None, 0, 0x10000000, None)
    user32.SetThreadDesktop(hd)
    si = SI()
    si.cb = ctypes.sizeof(SI)
    si.lpDesktop = desk
    pi = PI()
    ok = kernel32.CreateProcessW(exe, ctypes.create_unicode_buffer(('"%s" %s' % (exe, args)).strip()),
                                 None, None, False, 0x08000000, None, os.path.dirname(exe),
                                 ctypes.byref(si), ctypes.byref(pi))
    if not ok:
        print("CreateProcess failed")
        return 2
    time.sleep(delay)
    ws = windows(pi.dwProcessId)
    for w in ws:
        print("win hwnd=%s vis=%d cls=%-40s title=%-20r rect=(%d,%d %dx%d)" % (
            hex(w["hwnd"]), w["visible"], w["cls"], w["title"], w["x"], w["y"], w["w"], w["h"]))

    main_win = [w for w in ws if w["visible"] and w["w"] > 400 and "WinUI" in w["cls"] or (w["visible"] and w["w"] > 400)]
    main_win = [w for w in ws if w["visible"] and w["w"] > 400]
    if main_win:
        m = max(main_win, key=lambda w: w["w"] * w["h"])
        print("MAIN  rect=(%d,%d %dx%d) center=(%.1f,%.1f)" % (
            m["x"], m["y"], m["w"], m["h"], m["x"] + m["w"] / 2, m["y"] + m["h"] / 2))
        for w in ws:
            if w is m or not w["visible"] or w["w"] < 60:
                continue
            print("OTHER center=(%.1f,%.1f) size=%dx%d  dx=%+.1f dy=%+.1f  cls=%s" % (
                w["x"] + w["w"] / 2, w["y"] + w["h"] / 2, w["w"], w["h"],
                (w["x"] + w["w"] / 2) - (m["x"] + m["w"] / 2),
                (w["y"] + w["h"] / 2) - (m["y"] + m["h"] / 2), w["cls"]))
        if out:
            print("grab", grab(m["hwnd"], out))
    for w in ws:
        user32.PostMessageW(w["hwnd"], 0x0010, 0, 0)
    time.sleep(1)
    kernel32.TerminateProcess(pi.hProcess, 0)
    kernel32.CloseHandle(pi.hThread)
    kernel32.CloseHandle(pi.hProcess)
    user32.CloseDesktop(hd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
