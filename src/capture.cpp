#include "app.h"
#include "panel_icons.h"
#include "panel_tips.h"
namespace {
PanelTips toolTips;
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
    bool allocate(HDC from, int width, int height) {
        clear();
        dc = CreateCompatibleDC(from);
        bitmap = CreateCompatibleBitmap(from, width, height);
        if (!dc || !bitmap)
            return false;
        old = SelectObject(dc, bitmap);
        return old != nullptr;
    }
    bool copy(HDC from, int x, int y, int width, int height, DWORD mode) {
        return allocate(from, width, height) && BitBlt(dc, 0, 0, width, height, from, x, y, mode);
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
bool allowed = false;
unsigned captureGeneration = 0;
Text app;

enum EdgeMask { West = 1, East = 2, North = 4, South = 8 };
enum class Drag { Idle, Select, Resize, Move, Ink };
enum class Tool { None, Pen, Cancel, Confirm, Bar };
struct Stroke {
    std::vector<Gdiplus::Point> points;
    bool rectangle = false;
};
struct Editor {
    UINT dpi = 96;
    RECT bounds{}, crop{}, original{}, bar{}, field{};
    POINT anchor{};
    Drag drag = Drag::Idle;
    Tool hover = Tool::None, pressed = Tool::None;
    int edges = 0;
    bool pen = false, composing = false;
    HWND note = nullptr;
    HFONT font = nullptr;
    std::vector<Stroke> ink;

    int px(int size) const { return scale(size, dpi); }
    bool ready() const { return !IsRectEmpty(&crop) && drag == Drag::Idle; }
    void layout() {
        int gap = px(10), h = px(52);
        int width = std::min(px(438), std::max(1, int(bounds.right) - 2 * gap));
        int left = std::clamp(int(crop.right) - width, 0, int(bounds.right) - width);
        int top = crop.bottom + gap;
        if (top + h > bounds.bottom)
            top = crop.top >= h + gap ? crop.top - gap - h : std::max(0, int(crop.bottom) - gap - h);
        bar = {left, top, left + width, top + h};
        field = {bar.left + px(62), top + px(15), bar.right - px(106), top + px(37)};
    }
    RECT button(Tool tool) const {
        int left =
            tool == Tool::Pen ? bar.left + px(8) : bar.right - px(tool == Tool::Confirm ? 44 : 88);
        return {left, bar.top + px(8), left + px(36), bar.top + px(44)};
    }
    Tool toolAt(POINT p) const {
        if (!ready() || !PtInRect(&bar, p))
            return Tool::None;
        for (auto tool : {Tool::Pen, Tool::Cancel, Tool::Confirm}) {
            auto rect = button(tool);
            if (PtInRect(&rect, p))
                return tool;
        }
        return Tool::Bar;
    }
    void setHover(HWND w, Tool tool) {
        if (tool == Tool::Bar)
            tool = Tool::None;
        if (tool == hover)
            return;
        for (auto changed : {hover, tool}) {
            if (changed != Tool::None) {
                auto rect = button(changed);
                InvalidateRect(w, &rect, FALSE);
            }
        }
        hover = tool;
    }
    int edgeAt(POINT p) const {
        if (IsRectEmpty(&crop))
            return 0;
        RECT outer = crop;
        int radius = px(7);
        InflateRect(&outer, radius, radius);
        if (!PtInRect(&outer, p))
            return 0;
        int x = std::min(radius, int(crop.right - crop.left) / 3);
        int y = std::min(radius, int(crop.bottom - crop.top) / 3);
        return (p.x <= crop.left + x ? West : p.x >= crop.right - x ? East : 0) |
               (p.y <= crop.top + y ? North : p.y >= crop.bottom - y ? South : 0);
    }
    LPCWSTR cursorAt(POINT p) const {
        if (toolAt(p) != Tool::None)
            return toolAt(p) == Tool::Bar ? IDC_ARROW : IDC_HAND;
        if (drag == Drag::Ink || drag == Drag::Select)
            return IDC_CROSS;
        if (drag == Drag::Move)
            return IDC_SIZEALL;
        switch (drag == Drag::Resize ? edges : edgeAt(p)) {
        case North | West:
        case South | East: return IDC_SIZENWSE;
        case North | East:
        case South | West: return IDC_SIZENESW;
        case North:
        case South: return IDC_SIZENS;
        case West:
        case East: return IDC_SIZEWE;
        }
        return !pen && PtInRect(&crop, p) ? IDC_SIZEALL : IDC_CROSS;
    }
    void begin(POINT p, bool rectangle) {
        anchor = p;
        original = crop;
        edges = edgeAt(p);
        if (edges)
            drag = Drag::Resize;
        else if (!PtInRect(&crop, p)) {
            drag = Drag::Select;
            crop = {p.x, p.y, p.x, p.y};
        } else if (pen) {
            drag = Drag::Ink;
            ink.push_back({{{int(p.x), int(p.y)}}, rectangle});
        } else
            drag = Drag::Move;
    }
    void update(POINT p) {
        auto dx = p.x - anchor.x, dy = p.y - anchor.y;
        switch (drag) {
        case Drag::Select:
            crop = {std::min(anchor.x, p.x), std::min(anchor.y, p.y),
                    std::max(anchor.x, p.x), std::max(anchor.y, p.y)};
            break;
        case Drag::Resize:
            if (edges & West)
                crop.left = std::clamp(original.left + dx, 0L, original.right - 1);
            if (edges & East)
                crop.right = std::clamp(original.right + dx, original.left + 1, bounds.right);
            if (edges & North)
                crop.top = std::clamp(original.top + dy, 0L, original.bottom - 1);
            if (edges & South)
                crop.bottom = std::clamp(original.bottom + dy, original.top + 1, bounds.bottom);
            break;
        case Drag::Move:
            crop = original;
            OffsetRect(&crop, std::clamp(dx, -original.left, bounds.right - original.right),
                       std::clamp(dy, -original.top, bounds.bottom - original.bottom));
            break;
        case Drag::Ink: {
            auto &stroke = ink.back();
            auto &points = stroke.points;
            int x = std::clamp(p.x, crop.left, crop.right - 1);
            int y = std::clamp(p.y, crop.top, crop.bottom - 1);
            if (points.back().X != x || points.back().Y != y) {
                if (stroke.rectangle && points.size() == 2)
                    points.pop_back();
                points.emplace_back(x, y);
            }
            break;
        }
        case Drag::Idle:
            break;
        }
    }
    void end() {
        if (drag == Drag::Select) {
            if (IsRectEmpty(&crop))
                crop = original;
            else {
                ink.clear();
                pen = false;
            }
        }
        drag = Drag::Idle;
        if (ready())
            layout();
    }
} editor;
Surface shaded;

void cancel() {
    toolTips.hide();
    capturing = false;
    if (GetCapture() == overlay)
        ReleaseCapture();
    ShowWindow(overlay, SW_HIDE);
    if (editor.note)
        DestroyWindow(editor.note);
    if (editor.font)
        DeleteObject(editor.font);
    editor = {};
    frozen.clear();
    shaded.clear();
    restore();
}
bool shadeScreen() {
    const auto &r = editor.bounds;
    if (!shaded.copy(frozen.dc, 0, 0, r.right, r.bottom, SRCCOPY))
        return false;
    Gdiplus::Graphics g(shaded.dc);
    Gdiplus::SolidBrush veil(Gdiplus::Color(112, 0, 0, 0));
    return g.FillRectangle(&veil, 0, 0, int(r.right), int(r.bottom)) == Gdiplus::Ok;
}

// Keep marks in frozen-screen coordinates. The selection clips them both in preview and export.
void drawInk(HDC dc, int originX, int originY) {
    if (editor.ink.empty() || editor.drag == Drag::Select)
        return;
    using namespace Gdiplus;
    const auto &r = editor.crop;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.TranslateTransform(REAL(-originX), REAL(-originY));
    g.SetClip(Rect(r.left, r.top, r.right - r.left, r.bottom - r.top));
    int weight = editor.px(3);
    Color color(240, 56, 62);
    Pen pen(color, REAL(weight));
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    pen.SetLineJoin(LineJoinRound);
    SolidBrush dot(color);
    for (auto &stroke : editor.ink) {
        auto &points = stroke.points;
        auto a = points.front(), b = points.back();
        if (points.size() == 1)
            g.FillEllipse(&dot, a.X - weight / 2, a.Y - weight / 2, weight, weight);
        else if (stroke.rectangle)
            g.DrawRectangle(&pen, std::min(a.X, b.X), std::min(a.Y, b.Y), abs(b.X - a.X), abs(b.Y - a.Y));
        else
            g.DrawLines(&pen, points.data(), int(points.size()));
    }
}

void rounded(Gdiplus::Graphics &g, Gdiplus::Color color, int x, int y, int w, int h, int radius) {
    Gdiplus::GraphicsPath path;
    panelart::roundedRect(path, float(x), float(y), float(w), float(h), float(radius));
    Gdiplus::SolidBrush brush(color);
    g.FillPath(&brush, &path);
}
// Pencil path from assets/capture-icons.svg on the same 24-unit grid as the sidebar.
void pencil(Gdiplus::Graphics &g, Gdiplus::Color color) {
    using namespace Gdiplus;
    Pen pen(color, 2.f);
    pen.SetLineJoin(LineJoinRound);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    GraphicsPath path;
    path.AddLine(3.f, 21.f, 4.5f, 15.5f);
    path.AddLine(4.5f, 15.5f, 16.5f, 3.5f);
    path.AddBezier(16.5f, 3.5f, 17.4f, 2.6f, 18.6f, 2.6f, 19.5f, 3.5f);
    path.AddLine(19.5f, 3.5f, 20.5f, 4.5f);
    path.AddBezier(20.5f, 4.5f, 21.4f, 5.4f, 21.4f, 6.6f, 20.5f, 7.5f);
    path.AddLine(20.5f, 7.5f, 8.5f, 19.5f);
    path.CloseFigure();
    g.DrawPath(&pen, &path);
    g.DrawLine(&pen, 14, 6, 18, 10);
}
void drawTools(Gdiplus::Graphics &g) {
    using namespace Gdiplus;
    const RECT &bar = editor.bar;
    auto px = [](int n) { return editor.px(n); };
    int x = bar.left, y = bar.top, w = bar.right - x, h = bar.bottom - y;
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    rounded(g, Color(35, 0, 0, 0), x - 1, y + px(2), w + 2, h + 1, px(14));
    rounded(g, Color(255, 255, 255), x, y, w, h, px(14));
    GraphicsPath field;
    panelart::roundedRect(field, REAL(x + px(52)), REAL(y + px(8)), REAL(w - px(148)), REAL(px(36)),
                          REAL(px(9)));
    Pen outline(Color(214, 214, 214), REAL(px(1)));
    g.DrawPath(&outline, &field);
    for (Tool tool : {Tool::Pen, Tool::Cancel, Tool::Confirm}) {
        auto b = editor.button(tool);
        bool hot = editor.hover == tool;
        bool dark = tool == Tool::Confirm || (tool == Tool::Pen && editor.pen);
        BYTE bg = dark ? (hot ? 54 : 21) : (hot ? 221 : 241);
        rounded(g, Color(bg, bg, bg), b.left, b.top, b.right - b.left, b.bottom - b.top, px(9));
        auto state = g.Save();
        REAL size = REAL(px(tool == Tool::Cancel ? 19 : 21));
        g.TranslateTransform((b.left + b.right - size) / 2, (b.top + b.bottom - size) / 2);
        g.ScaleTransform(size / 24, size / 24);
        auto fg = dark ? Color(255, 255, 255) : Color(31, 31, 31);
        if (tool == Tool::Pen)
            pencil(g, fg);
        else
            panelart::glyph(g, tool == Tool::Confirm ? panelart::Icon::Check : panelart::Icon::Cancel,
                            fg);
        g.Restore(state);
    }
}
// A button hover only changes the opaque interior of the toolbar. Composite the
// small patch once so the frozen desktop never flashes through between paint calls.
bool paintToolPatch(HDC dc, const RECT &dirty) {
    if (!editor.ready() || IsRectEmpty(&dirty))
        return false;
    auto interior = editor.bar;
    InflateRect(&interior, -editor.px(8), -editor.px(8));
    RECT overlap{};
    if (!IntersectRect(&overlap, &interior, &dirty) || !EqualRect(&overlap, &dirty))
        return false;
    int width = dirty.right - dirty.left, height = dirty.bottom - dirty.top;
    Surface patch;
    if (!patch.allocate(dc, width, height))
        return false;
    {
        Gdiplus::Graphics g(patch.dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.TranslateTransform(float(-dirty.left), float(-dirty.top));
        drawTools(g);
    }
    return BitBlt(dc, dirty.left, dirty.top, width, height, patch.dc, 0, 0, SRCCOPY) != FALSE;
}
void paintEditor(HDC dc) {
    using namespace Gdiplus;
    auto &e = editor;
    auto r = e.crop;
    bool hasCrop = !IsRectEmpty(&r);
    int saved = SaveDC(dc);
    if (hasCrop)
        ExcludeClipRect(dc, r.left, r.top, r.right, r.bottom);
    BitBlt(dc, 0, 0, e.bounds.right, e.bounds.bottom, shaded.dc, 0, 0, SRCCOPY);
    RestoreDC(dc, saved);
    if (!hasCrop) {
        if (e.drag != Drag::Idle)
            return;
        Text hint = L"拖动框选   ·   Esc 取消   ·   ";
        hint += allowed ? L"确认后发送选区和备注至 " + opt.provider.name : L"本次仅保存到本机";
        auto old = SelectObject(dc, e.font);
        SIZE size{};
        GetTextExtentPoint32W(dc, hint.c_str(), int(hint.size()), &size);
        int margin = e.px(22);
        {
            Graphics g(dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            rounded(g, Color(238, 21, 21, 21), margin, margin, size.cx + e.px(28), size.cy + e.px(18),
                    e.px(10));
        }
        SetTextColor(dc, RGB(255, 255, 255));
        SetBkMode(dc, TRANSPARENT);
        TextOutW(dc, margin + e.px(14), margin + e.px(9), hint.c_str(), int(hint.size()));
        SelectObject(dc, old);
        return;
    }
    BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, frozen.dc, r.left, r.top, SRCCOPY);
    drawInk(dc, 0, 0);
    Graphics g(dc);
    // Paired lines keep the selection visible against dark and light screens.
    Pen edge(Color(255, 255, 255), REAL(e.px(3)));
    Pen border(Color(21, 21, 21), REAL(e.px(1)));
    g.DrawRectangle(&edge, int(r.left), int(r.top), int(r.right - r.left), int(r.bottom - r.top));
    g.DrawRectangle(&border, int(r.left), int(r.top), int(r.right - r.left), int(r.bottom - r.top));
    if (e.drag == Drag::Select)
        return;
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    SolidBrush white(Color(255, 255, 255));
    int radius = e.px(4);
    int midX = (r.left + r.right) / 2, midY = (r.top + r.bottom) / 2;
    for (int x : {int(r.left), midX, int(r.right)})
        for (int y : {int(r.top), midY, int(r.bottom)}) {
            if (x == midX && y == midY)
                continue;
            g.FillEllipse(&white, x - radius, y - radius, 2 * radius, 2 * radius);
            g.DrawEllipse(&border, x - radius, y - radius, 2 * radius, 2 * radius);
        }
    if (e.ready())
        drawTools(g);
}
void writeCrop(Pending *p, DWORD flags = MOVEFILE_WRITE_THROUGH) {
    try {
        static const CLSID png = {
            0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
        auto temp = p->src.file + L".tmp";
        Gdiplus::Bitmap cropped(p->bitmap, nullptr);
        p->encoded = cropped.Save(temp.c_str(), &png, nullptr) == Gdiplus::Ok &&
                     MoveFileExW(temp.c_str(), p->src.file.c_str(), flags);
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
bool copySelection(Surface &crop) {
    auto r = editor.crop;
    if (IsRectEmpty(&r) ||
        !crop.copy(frozen.dc, r.left, r.top, r.right - r.left, r.bottom - r.top, SRCCOPY))
        return false;
    drawInk(crop.dc, r.left, r.top);
    return true;
}
void finish() {
    if (!capturing || !editor.ready() || editor.composing)
        return;
    Surface crop;
    if (!copySelection(crop)) {
        cancel();
        error(L"裁剪失败，请重新框选。");
        return;
    }
    Text note(GetWindowTextLengthW(editor.note) + 1, 0);
    note.resize(GetWindowTextW(editor.note, note.data(), int(note.size())));
    if (note.find_first_not_of(L" \t\r\n　") == Text::npos)
        note.clear();
    cancel();
    GUID guid{};
    CoCreateGuid(&guid);
    wchar_t name[64]{};
    StringFromGUID2(guid, name, 64);
    ++count;
    startSave(new Pending{
        crop.take(), {0, now(), app, note, folder + name + L".png"}, allowed, false, captureGeneration});
}
LRESULT CALLBACK noteProc(HWND w, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_IME_STARTCOMPOSITION)
        editor.composing = true;
    if (msg == WM_IME_ENDCOMPOSITION)
        editor.composing = false;
    if (msg == WM_KEYDOWN && !editor.composing && (wp == VK_RETURN || wp == VK_ESCAPE)) {
        if (!(lp & (1L << 30)))
            PostMessage(overlay, WM_KEYDOWN, wp, 0);
        return 0;
    }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE))
        return 0;
    return DefSubclassProc(w, msg, wp, lp);
}
bool prepareEditor(UINT dpi, int width, int height) {
    editor.dpi = dpi;
    editor.bounds = {0, 0, width, height};
    if (!shadeScreen())
        return false;
    editor.font = CreateFontW(-editor.px(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              0, 0, ANTIALIASED_QUALITY, 0, L"Microsoft YaHei UI");
    editor.note = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL,
                                  0, 0, 0, 0, overlay, nullptr, instance, nullptr);
    if (!editor.note || !editor.font || !SetWindowSubclass(editor.note, noteProc, 1, 0))
        return false;
    Text cue = allowed ? L"备注（可选） · 发送至 " + opt.provider.name : L"备注（可选） · 仅存本机";
    SendMessage(editor.note, WM_SETFONT, (WPARAM)editor.font, FALSE);
    SendMessage(editor.note, EM_SETLIMITTEXT, 4096, 0);
    SendMessage(editor.note, EM_SETCUEBANNER, TRUE, (LPARAM)cue.c_str());
    return true;
}
void showNote() {
    if (!editor.ready())
        return;
    const auto &f = editor.field;
    SetWindowPos(editor.note, nullptr, f.left, f.top, std::max(1L, f.right - f.left),
                 f.bottom - f.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (!editor.pen)
        SetFocus(editor.note);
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
                        L"DoSoon · 保存失败", MB_RETRYCANCEL | MB_TOPMOST | MB_ICONERROR) != IDRETRY) {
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
    int width = r.right - r.left, height = r.bottom - r.top;
    SetWindowPos(overlay, HWND_TOPMOST, r.left, r.top, width, height, SWP_NOACTIVATE);
    if (!prepareEditor(GetDpiForWindow(overlay), width, height)) {
        cancel();
        error(L"无法准备截图编辑器，请重试。");
        return;
    }
    capturing = true;
    ShowWindow(overlay, SW_SHOW);
    SetForegroundWindow(overlay);
    SetFocus(overlay);
    redraw(overlay);
    UpdateWindow(overlay);
}
LRESULT overlayProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto &e = editor;
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    // RECT's bottom/right bounds are exclusive. Include the outermost screen pixels.
    pt.x = pt.x >= e.bounds.right - 1 ? e.bounds.right : std::max(0L, pt.x);
    pt.y = pt.y >= e.bounds.bottom - 1 ? e.bounds.bottom : std::max(0L, pt.y);
    switch (msg) {
    case WM_SETCURSOR:
        if ((HWND)wp != w)
            break;
        GetCursorPos(&pt);
        ScreenToClient(w, &pt);
        SetCursor(LoadCursor(nullptr, e.cursorAt(pt)));
        return TRUE;
    case WM_CTLCOLOREDIT:
        SetBkColor((HDC)wp, RGB(255, 255, 255));
        SetTextColor((HDC)wp, RGB(21, 21, 21));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    case WM_KEYDOWN:
        if (!capturing)
            return 0;
        if (wp == VK_ESCAPE)
            cancel();
        else if (wp == VK_RETURN)
            finish();
        else if (wp == 'Z' && (GetKeyState(VK_CONTROL) & 0x8000) && e.ready() && !e.ink.empty()) {
            e.ink.pop_back();
            redraw(w);
        }
        return 0;
    case WM_ACTIVATE:
        if (!LOWORD(wp) && capturing) {
            previous = nullptr;
            cancel();
        }
        return 0;
    case WM_CLOSE:
    case WM_RBUTTONDOWN:
        if (capturing)
            cancel();
        return 0;
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONDOWN:
        if (!capturing)
            return 0;
        toolTips.hide();
        e.pressed = e.toolAt(pt);
        SetCapture(w);
        if (e.pressed == Tool::None) {
            SetFocus(w);
            ShowWindow(e.note, SW_HIDE);
            e.begin(pt, (wp & MK_SHIFT) != 0);
            e.hover = Tool::None;
            redraw(w);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (e.drag != Drag::Idle) {
            e.update(pt);
            redraw(w);
        } else {
            auto tool = e.toolAt(pt);
            e.setHover(w, tool);
            if (tool == Tool::None || tool == Tool::Bar || GetCapture() == w) {
                toolTips.hide();
                return 0;
            }
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, w, 0};
            TrackMouseEvent(&track);
            auto tip = tool == Tool::Confirm  ? L"确认截图"
                       : tool == Tool::Cancel ? L"取消截图"
                       : e.pen                ? L"关闭画笔"
                                              : L"画笔";
            toolTips.move(w, pt, tip, e.button(tool));
        }
        return 0;
    case WM_MOUSELEAVE:
        toolTips.hide();
        e.setHover(w, Tool::None);
        return 0;
    case WM_LBUTTONUP: {
        if (!capturing || GetCapture() != w)
            return 0;
        auto pressed = e.pressed;
        e.pressed = Tool::None;
        if (e.drag != Drag::Idle) {
            e.update(pt);
            e.end();
            ReleaseCapture();
            showNote();
        } else {
            ReleaseCapture();
            if (pressed != e.toolAt(pt))
                return 0;
            if (pressed == Tool::Cancel) {
                cancel();
                return 0;
            }
            if (pressed == Tool::Confirm) {
                finish();
                return 0;
            }
            if (pressed == Tool::Pen) {
                e.pen = !e.pen;
                SetFocus(e.pen ? w : e.note);
                auto rect = e.button(Tool::Pen);
                InvalidateRect(w, &rect, FALSE);
            }
            return 0;
        }
        redraw(w);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (capturing && e.drag != Drag::Idle) {
            e.end();
            showNote();
            redraw(w);
        }
        e.pressed = Tool::None;
        return 0;
    case WM_ERASEBKGND:
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        auto dc = BeginPaint(w, &ps);
        if (capturing && frozen.dc && shaded.dc && !paintToolPatch(dc, ps.rcPaint))
            paintEditor(dc);
        EndPaint(w, &ps);
        return 0;
    }
    }
    return DefWindowProc(w, msg, wp, lp);
}

bool verifyCapture(bool preview) {
    // Independent synthetic frame. No desktop pixels, user database or network calls.
    const int width = 960, height = 540;
    auto screenDC = GetDC(nullptr);
    Surface view;
    bool ok = frozen.allocate(screenDC, width, height) && view.allocate(screenDC, width, height);
    ReleaseDC(nullptr, screenDC);
    if (!ok)
        return false;
    RECT frame{0, 0, width, height};
    FillRect(frozen.dc, &frame, (HBRUSH)GetStockObject(WHITE_BRUSH));
    {
        using namespace Gdiplus;
        Graphics g(frozen.dc);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        FontFamily ui(L"Microsoft YaHei UI");
        auto text = [&](float y, const wchar_t *s, float size, int style, BYTE shade) {
            Font font(ui.IsAvailable() ? &ui : FontFamily::GenericSansSerif(), size, style, UnitPixel);
            SolidBrush brush(Color(shade, shade, shade));
            g.DrawString(s, -1, &font, PointF(128, y), StringFormat::GenericTypographic(), &brush);
        };
        text(48, L"DoSoon    /    截图与标注", 17, FontStyleRegular, 100);
        text(154, L"截图编辑", 26, FontStyleBold, 21);
        text(221, L"拖动四边和四角调整大小，拖动选区内部移动位置。", 19, FontStyleRegular, 49);
        text(271, L"开启画笔后可自由圈画，按住 Shift 拖动画框。", 19, FontStyleRegular, 49);
        text(321, L"在下方输入备注，按 Enter 确认。", 19, FontStyleRegular, 49);
    }
    if (!prepareEditor(120, width, height)) {
        cancel();
        return false;
    }
    auto &e = editor;
    auto drag = [&](POINT a, POINT b, bool rectangle = false) {
        e.begin(a, rectangle);
        e.update(b);
        e.end();
    };
    drag({792, 380}, {80, 120});
    auto r = e.crop;
    ok = e.ready() && r.left == 80 && r.top == 120 && r.right == 792 && r.bottom == 380;
    for (int side : {int(West), int(East), int(North), int(South), West | North, West | South,
                     East | North, East | South}) {
        e.crop = r;
        POINT p{side & West ? r.left : side & East ? r.right : 400,
                side & North ? r.top : side & South ? r.bottom : 220};
        drag(p, {p.x + 11, p.y + 12});
        ok = ok && e.edges == side && e.crop.left == r.left + (side & West ? 11 : 0) &&
             e.crop.right == r.right + (side & East ? 11 : 0) &&
             e.crop.top == r.top + (side & North ? 12 : 0) &&
             e.crop.bottom == r.bottom + (side & South ? 12 : 0);
    }
    e.crop = r;
    drag({250, 200}, {900, 520});
    ok = ok && e.crop.right == width && e.crop.bottom == height && e.bar.bottom < e.crop.top;
    drag({450, 350}, {282, 190});
    ok = ok && EqualRect(&r, &e.crop) && e.bar.top > r.bottom && e.bar.right == r.right;
    e.pen = true;
    drag({326, 264}, {527, 303}, true);
    e.begin({128, 194}, false);
    e.update({173, 191});
    e.update({233, 193});
    e.end();
    ok = ok && e.toolAt({e.bar.left + 25, e.bar.top + 20}) == Tool::Pen &&
         e.toolAt({e.bar.right - 25, e.bar.top + 20}) == Tool::Confirm &&
         e.toolAt({e.bar.right - 80, e.bar.top + 20}) == Tool::Cancel;
    paintEditor(view.dc);
    auto confirmButton = e.button(Tool::Confirm);
    auto buttonColor = [&] {
        return GetPixel(view.dc, confirmButton.left + e.px(8), confirmButton.top + e.px(8));
    };
    e.hover = Tool::Confirm;
    ok = ok && paintToolPatch(view.dc, confirmButton) && buttonColor() == RGB(54, 54, 54);
    e.hover = Tool::None;
    ok = ok && paintToolPatch(view.dc, confirmButton) && buttonColor() == RGB(21, 21, 21);
    // Red marks must match in the editor and export, with no white halo on dark content.
    constexpr COLORREF sourceColor = RGB(48, 116, 202);
    SetPixelV(frozen.dc, 105, 140, sourceColor);
    RECT dark{312, 272, 340, 287};
    FillRect(frozen.dc, &dark, (HBRUSH)GetStockObject(BLACK_BRUSH));
    Surface crop;
    auto pixel = [&](int x, int y) { return GetPixel(crop.dc, x - r.left, y - r.top); };
    ok = ok && copySelection(crop) && GetPixel(view.dc, 20, 20) == RGB(143, 143, 143) &&
         GetPixel(view.dc, 99, 140) == RGB(255, 255, 255) &&
         GetPixel(crop.dc, 0, 0) == RGB(255, 255, 255) && pixel(105, 140) == sourceColor &&
         pixel(323, 280) == RGB(0, 0, 0) && pixel(326, 280) == RGB(240, 56, 62) &&
         pixel(173, 191) == RGB(240, 56, 62) && GetPixel(view.dc, 326, 280) == pixel(326, 280) &&
         GetPixel(view.dc, 173, 191) == pixel(173, 191);
    if (preview) {
        auto f = e.field;
        SetWindowPos(e.note, nullptr, f.left, f.top, f.right - f.left, f.bottom - f.top,
                     SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
        SetWindowTextW(e.note, L"确认画笔框选与备注");
        int saved = SaveDC(view.dc);
        SetViewportOrgEx(view.dc, f.left, f.top, nullptr);
        SendMessage(e.note, WM_PRINTCLIENT, (WPARAM)view.dc, PRF_CLIENT);
        RestoreDC(view.dc, saved);
        Pending p{view.take(), {0, now(), L"测试", L"", L"capture-preview.png"}, false};
        writeCrop(&p, MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING);
        ok = ok && p.encoded;
    }
    cancel();
    return ok && !editor.note && !frozen.dc && !shaded.dc;
}
