#include "app.h"
namespace {
struct Surface {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ old = nullptr;
    void clear() {
        if (dc) {
            SelectObject(dc, old);
            DeleteDC(dc);
        }
        if (bitmap)
            DeleteObject(bitmap);
        dc = nullptr;
        bitmap = nullptr;
    }
    ~Surface() { clear(); }
    bool copy(HDC from, int x, int y, int width, int height, DWORD mode) {
        clear();
        dc = CreateCompatibleDC(from);
        bitmap = CreateCompatibleBitmap(from, width, height);
        if (!dc || !bitmap)
            return false;
        old = SelectObject(dc, bitmap);
        return old && BitBlt(dc, 0, 0, width, height, from, x, y, mode);
    }
    HBITMAP take() {
        HBITMAP result = bitmap;
        bitmap = nullptr;
        clear();
        return result;
    }
} frozen;
struct Pending {
    HBITMAP bitmap;
    Source src;
    bool upload, encoded = false;
    unsigned ticket = 0;
    ~Pending() { DeleteObject(bitmap); }
};
int count = 0;
POINT anchor{}, cursor{};
bool dragging = false, allowed = false;
unsigned captureGeneration = 0;
Text app;
RECT selection() {
    return {std::min(anchor.x, cursor.x), std::min(anchor.y, cursor.y), std::max(anchor.x, cursor.x),
            std::max(anchor.y, cursor.y)};
}
void cancel() {
    capturing = dragging = false;
    ReleaseCapture();
    ShowWindow(overlay, SW_HIDE);
    frozen.clear();
    restore();
}
void writeCrop(Pending *p) {
    try {
        static const CLSID png = {
            0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
        auto temp = p->src.file + L".tmp";
        Gdiplus::Bitmap cropped(p->bitmap, nullptr);
        p->encoded = cropped.Save(temp.c_str(), &png, nullptr) == Gdiplus::Ok &&
                     MoveFileExW(temp.c_str(), p->src.file.c_str(), MOVEFILE_WRITE_THROUGH);
        if (!p->encoded)
            DeleteFileW(temp.c_str());
    } catch (...) {
        p->encoded = false;
    }
}
void encode(Pending *p) {
    writeCrop(p);
    PostMessage(host, Saved, 0, (LPARAM)p);
}
void startSave(Pending *p) {
    try {
        std::thread(encode, p).detach();
    } catch (...) {
        encode(p);
    }
}
void finish() {
    auto r = selection();
    Surface crop;
    if (r.right == r.left || r.bottom == r.top) {
        cancel();
        return;
    }
    if (!crop.copy(frozen.dc, r.left, r.top, r.right - r.left, r.bottom - r.top, SRCCOPY)) {
        dragging = false;
        ReleaseCapture();
        error(L"裁剪失败，请重新框选。");
        return;
    }
    HWND target = previous;
    cancel();
    Text note;
    bool accepted = annotate(note, allowed);
    if (IsWindow(target))
        SetForegroundWindow(target);
    if (!accepted)
        return;
    GUID guid{};
    CoCreateGuid(&guid);
    wchar_t name[64]{};
    StringFromGUID2(guid, name, 64);
    ++count;
    startSave(new Pending{
        crop.take(), {0, now(), app, note, folder + name + L".png"}, allowed, false, captureGeneration});
}
} // namespace
bool saving() {
    return count > 0;
}
bool testCrop(HDC frame, const Text &path, int width, int height) {
    Surface crop;
    if (!crop.copy(frame, 50, 40, width, height, SRCCOPY))
        return false;
    Pending p{crop.take(), {0, now(), L"测试", L"", path}, false};
    writeCrop(&p);
    return p.encoded;
}
void saveResult(LPARAM lp) {
    std::unique_ptr<Pending> p(reinterpret_cast<Pending *>(lp));
    for (;;) {
        if (p->encoded) {
            try {
                db->save(p->src, p->upload && p->ticket == generation && opt.cloud &&
                                     !excluded(p->src.app, opt.exclusions));
                break;
            } catch (...) {
            }
        }
        Modal guard;
        if (MessageBoxW(nullptr,
                        L"截图未保存。临时选区仍在内存中，请检查磁盘后重试。取消将丢弃本次选区。",
                        L"待会儿 · 保存失败", MB_RETRYCANCEL | MB_TOPMOST | MB_ICONERROR) != IDRETRY) {
            if (p->encoded)
                DeleteFileW(p->src.file.c_str());
            --count;
            return;
        }
        if (!p->encoded) {
            startSave(p.release());
            return;
        }
    }
    --count;
    feedback();
    refresh();
}
Text sourceApp() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    wchar_t path[2048];
    DWORD len = 2048;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h)
        return L"未知";
    bool ok = !!QueryFullProcessImageNameW(h, 0, path, &len);
    CloseHandle(h);
    return ok ? std::filesystem::path(path).stem().wstring() : L"未知";
}
void restore() {
    if (IsWindow(previous))
        SetForegroundWindow(previous);
    previous = nullptr;
}
void capture() {
    previous = GetForegroundWindow();
    app = sourceApp();
    allowed = opt.cloud && !excluded(app, opt.exclusions);
    captureGeneration = generation.load();
    POINT pt;
    GetCursorPos(&pt);
    MONITORINFO m{sizeof(m)};
    GetMonitorInfo(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &m);
    RECT r = m.rcMonitor;
    closePanel();
    hideCard();
    ShowWindow(toast, SW_HIDE);
    HDC desktop = GetDC(nullptr);
    bool ok =
        frozen.copy(desktop, r.left, r.top, r.right - r.left, r.bottom - r.top, SRCCOPY | CAPTUREBLT);
    ReleaseDC(nullptr, desktop);
    if (!ok) {
        frozen.clear();
        error(L"无法冻结当前屏幕，请重试。");
        return;
    }
    capturing = true;
    SetWindowPos(overlay, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_SHOWWINDOW);
    SetForegroundWindow(overlay);
    SetFocus(overlay);
    redraw(overlay);
    UpdateWindow(overlay);
}
LRESULT overlayProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    RECT bounds;
    GetClientRect(w, &bounds);
    pt.x = std::clamp(pt.x, 0L, bounds.right);
    pt.y = std::clamp(pt.y, 0L, bounds.bottom);
    switch (msg) {
    case WM_SETCURSOR:
        SetCursor(LoadCursor(nullptr, IDC_CROSS));
        return TRUE;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE)
            cancel();
        return 0;
    case WM_ACTIVATE:
        if (!LOWORD(wp) && capturing) {
            previous = nullptr;
            cancel();
        }
        return 0;
    case WM_RBUTTONDOWN:
        cancel();
        return 0;
    case WM_LBUTTONDOWN:
        anchor = cursor = pt;
        dragging = true;
        SetCapture(w);
        redraw(w);
        return 0;
    case WM_MOUSEMOVE:
        if (dragging) {
            cursor = pt;
            redraw(w);
        }
        return 0;
    case WM_LBUTTONUP:
        if (dragging) {
            cursor = pt;
            finish();
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        auto dc = BeginPaint(w, &ps);
        if (frozen.dc) {
            BitBlt(dc, 0, 0, bounds.right, bounds.bottom, frozen.dc, 0, 0, SRCCOPY);
            if (dragging) {
                RECT r = selection();
                HBRUSH b = CreateSolidBrush(RGB(0, 200, 149));
                FrameRect(dc, &r, b);
                InflateRect(&r, 1, 1);
                FrameRect(dc, &r, b);
                DeleteObject(b);
            } else {
                SetBkColor(dc, RGB(22, 52, 51));
                SetTextColor(dc, RGB(255, 255, 255));
                Text tip = L"   拖动框选    ·    松手填写备注    ·    Esc 取消   ";
                TextOutW(dc, 24, 24, tip.c_str(), int(tip.size()));
            }
        }
        EndPaint(w, &ps);
        return 0;
    }
    }
    return DefWindowProc(w, msg, wp, lp);
}
