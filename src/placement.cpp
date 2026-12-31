#include "app.h"
#include "panel_icons.h"

namespace {
struct Target {
    Anchor anchor;
    int x, y; // -1 = start, 0 = center, 1 = end
    const wchar_t *label;
};
constexpr Target targets[] = {
    {Anchor::TopLeft, -1, -1, L"左上角"}, {Anchor::TopCenter, 0, -1, L"正上方"},
    {Anchor::TopRight, 1, -1, L"右上角"}, {Anchor::Left, -1, 0, L"左侧"},
    {Anchor::Right, 1, 0, L"右侧"},        {Anchor::BottomLeft, -1, 1, L"左下角"},
    {Anchor::BottomCenter, 0, 1, L"正下方"}, {Anchor::BottomRight, 1, 1, L"右下角"}};
const Target &target(Anchor anchor) {
    for (auto &t : targets)
        if (t.anchor == anchor)
            return t;
    return targets[7];
}
int origin(int free, int start, int end, int alignment) {
    int offset = alignment < 0 ? start : alignment > 0 ? free - end : (free + start - end) / 2;
    return std::clamp(offset, 0, free);
}
} // namespace

RECT windowBounds(RECT work, int width, int height, UINT dpi, const Placement &place, bool sidebar) {
    auto &t = target(place.anchor);
    auto [top, bottom, left, right] = place.margins;
    int w = work.right - work.left, h = work.bottom - work.top;
    int a = std::min(scale(width, dpi), w), b = std::min(scale(height, dpi), h);
    // Keep room for the sidebar header, task list and footer even with large insets.
    if (sidebar)
        b = std::min(b, std::max(scale(340, dpi), h - scale(top + bottom, dpi)));
    LONG x = work.left + origin(w - a, scale(left, dpi), scale(right, dpi), t.x);
    LONG y = work.top + origin(h - b, scale(top, dpi), scale(bottom, dpi), t.y);
    return {x, y, x + a, y + b};
}

namespace {
Text number(int i) {
    Text device = screens[i].szDevice;
    auto last = device.find_last_not_of(L"0123456789");
    return last + 1 < device.size() ? device.substr(last + 1) : num(i + 1);
}
void refreshEditor(HWND w, PositionEditor &editor) {
    auto &p = editor.current();
    editor.syncing = true;
    for (int i = 0; i < 4; ++i) {
        SendDlgItemMessage(w, 71 + i, TBM_SETPOS, TRUE, p.margins[i]);
        SetDlgItemInt(w, 75 + i, p.margins[i], FALSE);
    }
    editor.syncing = false;
    Text status = L"显示器 " + number(p.monitor) + L"   ·   " + target(p.anchor).label;
    if (editor.page == 2)
        status += L"触发   ·   双屏接缝不触发";
    else
        status += L"   ·   提醒卡和「记下了」共用";
    SetDlgItemTextW(w, 65, status.c_str());
    redraw(GetDlgItem(w, 64));
}
void switchPage(HWND w, PositionEditor &editor, int page) {
    editor.page = page;
    CheckRadioButton(w, 60, 62, 60 + page);
    editor.syncing = true;
    for (auto child = GetWindow(w, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        int id = GetDlgCtrlID(child);
        if (id == IDOK || id == IDCANCEL || id == IDC_BRAND || (id >= 60 && id <= 62))
            continue;
        bool placement = id >= 63 && id <= 80;
        ShowWindow(child, (placement == (page != 0)) ? SW_SHOWNA : SW_HIDE);
    }
    editor.syncing = false;
    if (page) {
        SetDlgItemTextW(w, 63,
                        page == 2 ? L"点击左右虚线框，选择侧栏的屏幕与触发边缘。"
                                  : L"点击虚线框选择位置，黑色区域显示偏移后的提示窗。");
        refreshEditor(w, editor);
    }
    InvalidateRect(w, nullptr, TRUE);
}
struct Choice {
    int monitor;
    Anchor anchor;
    RECT box;
};
struct Display {
    RECT box;
    int index;
    std::vector<Choice> choices;
};
std::vector<Display> layout(HWND view, bool sidebar) {
    RECT client{};
    GetClientRect(view, &client);
    int n = int(screens.size()), gap = scale(12, GetDpiForWindow(view));
    int cols = std::min(n, 3), rows = (n + cols - 1) / cols;
    int cellW = (client.right - gap) / cols, cellH = (client.bottom - gap) / rows;
    std::vector<int> order;
    for (int i = 0; i < n; ++i)
        order.push_back(i);
    std::sort(order.begin(), order.end(), [](int a, int b) {
        auto &x = screens[a].rcMonitor, &y = screens[b].rcMonitor;
        return x.left != y.left ? x.left < y.left : x.top < y.top;
    });
    std::vector<Display> result;
    // Scale the row as a group. Keep small monitors large enough for the hit targets.
    double factor = 1;
    int cursor = 0;
    for (int k = 0; k < n; ++k) {
        int i = order[k];
        RECT r = screens[i].rcMonitor;
        if (k % cols == 0) {
            int span = 0, tallest = 1, last = std::min(n, k + cols);
            for (int j = k; j < last; ++j) {
                auto &m = screens[order[j]].rcMonitor;
                span += m.right - m.left;
                tallest = std::max(tallest, int(m.bottom - m.top));
            }
            factor = std::min(double(client.right - gap * (last - k + 1)) / span,
                              double(cellH - 3 * gap) / tallest);
            for (int j = k; j < last; ++j) {
                auto &m = screens[order[j]].rcMonitor;
                if (factor * std::min(m.right - m.left, m.bottom - m.top) < 7 * gap)
                    factor = 0;
            }
            cursor = (client.right - int(span * factor) - (last - k - 1) * gap) / 2;
        }
        double ratio = double(r.right - r.left) / (r.bottom - r.top);
        int h = factor ? int(factor * (r.bottom - r.top))
                       : std::max(1, std::min(cellH - 3 * gap, int((cellW - gap) / ratio)));
        int w = std::max(1, int(h * ratio));
        int x = factor ? cursor : gap + k % cols * cellW + (cellW - gap - w) / 2;
        cursor += w + gap;
        int y = gap + k / cols * cellH + (cellH - 3 * gap - h) / 2;
        Display d{{x, y, x + w, y + h}, i, {}};
        int pad = std::min({gap / 2, w / 16, h / 16});
        int a = std::min(w / 4, gap * 4), b = sidebar ? h * 2 / 3 : std::min(h / 4, gap * 2);
        if (sidebar)
            a = std::min(w / 5, gap * 3);
        for (auto &t : targets) {
            if (sidebar && t.y != 0)
                continue;
            int l = x + origin(w - a, pad, pad, t.x), top = y + origin(h - b, pad, pad, t.y);
            d.choices.push_back({i, t.anchor, {l, top, l + a, top + b}});
        }
        result.push_back(std::move(d));
    }
    return result;
}
void choose(HWND view, PositionEditor &editor, const Choice &c) {
    auto &p = editor.current();
    p.monitor = c.monitor;
    p.anchor = c.anchor;
    (editor.page == 2 ? editor.sidebarDevice : editor.popupDevice) = screens[c.monitor].szDevice;
    refreshEditor(GetParent(view), editor);
}
void paintView(HWND view, HDC dc, PositionEditor &editor) {
    RECT client{};
    GetClientRect(view, &client);
    int unit = scale(12, GetDpiForWindow(view));
    bool sidebar = editor.page == 2;
    auto &p = editor.current();
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    SolidBrush white(Color(255, 255, 255)), background(Color(246, 246, 246));
    g.FillRectangle(&white, 0, 0, int(client.right), int(client.bottom));
    GraphicsPath canvas;
    panelart::roundedRect(canvas, 0, 0, REAL(client.right), REAL(client.bottom), REAL(unit));
    g.FillPath(&background, &canvas);
    StringFormat format;
    format.SetAlignment(StringAlignmentCenter);
    format.SetLineAlignment(StringAlignmentCenter);
    FontFamily family(L"Segoe UI");
    Font large(&family, REAL(unit * 2.25f), FontStyleBold, UnitPixel);
    Font normal(&family, REAL(unit), FontStyleRegular, UnitPixel);
    SolidBrush ink(Color(24, 24, 24)), muted(Color(101, 101, 101));
    Pen outline(Color(24, 24, 24), REAL(unit) / 7), idle(Color(194, 194, 194), REAL(unit) / 9);
    Pen dash(Color(155, 155, 155), std::max(1.f, unit / 11.f));
    dash.SetDashStyle(DashStyleDash);
    for (auto &d : layout(view, sidebar)) {
        auto &s = screens[d.index];
        auto r = d.box, m = s.rcMonitor;
        int x = r.left, y = r.top, w = r.right - x, h = r.bottom - y;
        int mw = m.right - m.left, mh = m.bottom - m.top;
        bool isCurrent = p.monitor == d.index;
        GraphicsPath monitor;
        panelart::roundedRect(monitor, REAL(x), REAL(y), REAL(w), REAL(h), unit * .6f);
        g.FillPath(&white, &monitor);
        g.DrawPath(isCurrent ? &outline : &idle, &monitor);
        for (auto &c : d.choices) {
            if (isCurrent && c.anchor == p.anchor)
                continue;
            auto a = c.box;
            GraphicsPath candidate;
            panelart::roundedRect(candidate, REAL(a.left), REAL(a.top), REAL(a.right - a.left),
                                  REAL(a.bottom - a.top), unit / 4.f);
            g.DrawPath(&dash, &candidate);
        }
        if (isCurrent) {
            UINT dpi = 96, dy = 96;
            GetDpiForMonitor(MonitorFromRect(&m, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dpi, &dy);
            auto b = windowBounds(s.rcWork, sidebar ? 408 : 360, sidebar ? 760 : 220, dpi, p, sidebar);
            Rect bounds(x + MulDiv(b.left - m.left, w, mw), y + MulDiv(b.top - m.top, h, mh),
                        MulDiv(b.right - b.left, w, mw), MulDiv(b.bottom - b.top, h, mh));
            GraphicsPath position;
            panelart::roundedRect(position, REAL(bounds.X), REAL(bounds.Y), REAL(bounds.Width),
                                  REAL(bounds.Height), unit / 4.f);
            g.FillPath(&ink, &position);
            if (bounds.Width > unit && bounds.Height > unit) {
                float left = bounds.X + unit * .45f, top = bounds.Y + unit * .5f;
                float span = bounds.Width - unit * .9f;
                g.FillRectangle(&white, left, top, span * .55f, unit * .16f);
                g.FillRectangle(&white, left, top + unit * .36f, span, unit * .09f);
            }
        }
        g.DrawString(number(d.index).c_str(), -1, h > 6 * unit ? &large : &normal,
                     PointF(x + w / 2.f, y + h / 2.f), &format, isCurrent ? &ink : &muted);
        auto text = num(mw) + L" × " + num(mh);
        g.DrawString(text.c_str(), -1, &normal, PointF(x + w / 2.f, y + h + unit * 1.35f), &format,
                     &muted);
    }
    if (GetFocus() == view)
        g.DrawPath(&idle, &canvas);
}
void paintSlider(HWND w, HDC dc) {
    RECT client{}, thumb{};
    GetClientRect(w, &client);
    SendMessageW(w, TBM_GETTHUMBRECT, 0, LPARAM(&thumb));
    UINT dpi = GetDpiForWindow(w);
    int x = (thumb.left + thumb.right) / 2, y = (thumb.top + thumb.bottom) / 2;
    int radius = scale(6, dpi), pad = std::max(radius, int(thumb.right - thumb.left) / 2);
    int weight = scale(3, dpi);
    FillRect(dc, &client, HBRUSH(GetStockObject(WHITE_BRUSH)));
    panelart::fillRound(dc, pad, y - weight / 2, client.right - 2 * pad, weight, weight,
                        RGB(225, 225, 225));
    if (x > pad)
        panelart::fillRound(dc, pad, y - weight / 2, x - pad, weight, weight, RGB(30, 30, 30));
    if (GetFocus() == w) {
        int outer = radius + scale(3, dpi);
        panelart::fillRound(dc, x - outer, y - outer, 2 * outer, 2 * outer, outer, RGB(218, 218, 218));
    }
    panelart::fillRound(dc, x - radius, y - radius, 2 * radius, 2 * radius, radius, RGB(24, 24, 24));
}
// Retain the native trackbar's keyboard, mouse and accessibility behavior.
LRESULT CALLBACK sliderProc(HWND w, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_ERASEBKGND)
        return 1;
    if ((msg == WM_MOUSEMOVE || msg == WM_MOUSELEAVE) && GetCapture() != w && !(wp & MK_LBUTTON))
        return 0;
    if (msg == WM_PAINT || msg == WM_PRINTCLIENT || msg == WM_PRINT) {
        // The native trackbar often invalidates only the old and new thumb
        // bounds. Our filled rail and focus ring extend beyond those bounds.
        // Expand the update region before BeginPaint clips the final blit.
        if (msg == WM_PAINT)
            redraw(w);
        panelart::paintClient(w, msg, wp, [&](HDC dc) { paintSlider(w, dc); });
        return 0;
    }
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS)
        redraw(w);
    return DefSubclassProc(w, msg, wp, lp);
}
LRESULT CALLBACK previewProc(HWND view, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    auto &editor = *reinterpret_cast<PositionEditor *>(data);
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    case WM_PRINT:
    case WM_PRINTCLIENT:
        panelart::paintClient(view, msg, wp, [&](HDC dc) { paintView(view, dc, editor); });
        return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        redraw(view);
        break;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS;
    case WM_KEYDOWN:
        if (wp >= VK_LEFT && wp <= VK_DOWN) {
            std::vector<Choice> choices;
            for (auto &d : layout(view, editor.page == 2))
                choices.insert(choices.end(), d.choices.begin(), d.choices.end());
            int count = int(choices.size());
            for (int i = 0; i < count; ++i)
                if (choices[i].monitor == editor.current().monitor && choices[i].anchor == editor.current().anchor) {
                    choose(view, editor, choices[(i + (wp == VK_LEFT || wp == VK_UP ? count - 1 : 1)) % count]);
                    break;
                }
            return 0;
        }
        break;
    case WM_LBUTTONDOWN:
        SetFocus(view);
        for (auto &d : layout(view, editor.page == 2))
            for (auto &c : d.choices)
                if (PtInRect(&c.box, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)})) {
                    choose(view, editor, c);
                    return 0;
                }
        return 0;
    case WM_SETCURSOR:
        SetCursor(LoadCursor(nullptr, IDC_HAND));
        return TRUE;
    }
    return DefSubclassProc(view, msg, wp, lp);
}
} // namespace

void PositionEditor::init(HWND w) {
    popup = opt.popup;
    sidebar = opt.sidebar;
    popupDevice = screens[popup.monitor].szDevice;
    sidebarDevice = screens[sidebar.monitor].szDevice;
    SetWindowSubclass(GetDlgItem(w, 64), previewProc, 1, reinterpret_cast<DWORD_PTR>(this));
    for (int i = 0; i < 4; ++i) {
        HWND slider = GetDlgItem(w, 71 + i);
        SendMessageW(slider, TBM_SETRANGE, FALSE, MAKELPARAM(0, maxMargin));
        // Windows places the thumb near the top even in a tall row. Center the
        // actual control in that row so the pointer and the painted knob agree.
        SendMessageW(slider, TBM_SETTHUMBLENGTH, scale(22, GetDpiForWindow(w)), 0);
        RECT r{}, thumb{};
        GetWindowRect(slider, &r);
        MapWindowPoints(nullptr, w, reinterpret_cast<POINT *>(&r), 2);
        SendMessageW(slider, TBM_GETTHUMBRECT, 0, LPARAM(&thumb));
        int h = thumb.top + thumb.bottom;
        if (h > 0 && h < r.bottom - r.top)
            SetWindowPos(slider, nullptr, r.left, (r.bottom + r.top - h) / 2, r.right - r.left, h,
                         SWP_NOACTIVATE | SWP_NOZORDER);
        SetWindowSubclass(slider, sliderProc, 1, 0);
        SendDlgItemMessage(w, 75 + i, EM_SETLIMITTEXT, 3, 0);
    }
    switchPage(w, *this, 0);
}
bool PositionEditor::handle(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (syncing)
        return false;
    if (msg == DisplaysChanged) {
        popup.monitor = opt.popup.monitor;
        sidebar.monitor = opt.sidebar.monitor;
        for (int i = 0; i < int(screens.size()); ++i) {
            if (popupDevice == screens[i].szDevice)
                popup.monitor = i;
            if (sidebarDevice == screens[i].szDevice)
                sidebar.monitor = i;
        }
        refreshEditor(w, *this);
        return true;
    }
    if (msg == WM_HSCROLL && lp) {
        int i = GetDlgCtrlID((HWND)lp) - 71;
        if (i < 0 || i > 3)
            return false;
        auto &margin = current().margins[i];
        int value = int(SendMessage((HWND)lp, TBM_GETPOS, 0, 0));
        if (value != margin) {
            margin = value;
            syncing = true;
            SetDlgItemInt(w, 75 + i, value, FALSE);
            syncing = false;
            redraw(GetDlgItem(w, 64));
        }
        return true;
    }
    if (msg != WM_COMMAND)
        return false;
    int id = LOWORD(wp);
    if (id >= 60 && id <= 62 && HIWORD(wp) == BN_CLICKED) {
        switchPage(w, *this, id - 60);
        return true;
    }
    if (id == 80 && HIWORD(wp) == BN_CLICKED) {
        current().margins.fill(28);
        refreshEditor(w, *this);
        return true;
    }
    if (id >= 75 && id <= 78 && (HIWORD(wp) == EN_CHANGE || HIWORD(wp) == EN_KILLFOCUS)) {
        int i = id - 75;
        int v = int(GetDlgItemInt(w, id, nullptr, FALSE));
        current().margins[i] = std::clamp(v, 0, maxMargin);
        if (v > maxMargin || HIWORD(wp) == EN_KILLFOCUS) {
            syncing = true;
            SetDlgItemInt(w, id, current().margins[i], FALSE);
            syncing = false;
        }
        SendDlgItemMessage(w, 71 + i, TBM_SETPOS, TRUE, current().margins[i]);
        redraw(GetDlgItem(w, 64));
        return true;
    }
    return false;
}

// Exercise the same click targets that were drawn, independent of the dialog DPI.
bool verifyTargets(HWND view, PositionEditor &editor) {
    bool sidebar = editor.page == 2;
    // The painted knobs must remain inside the system trackbars' drag targets.
    for (int id = 71; id <= 74; ++id) {
        HWND slider = GetDlgItem(GetParent(view), id);
        RECT thumb{}, client{};
        GetClientRect(slider, &client);
        SendMessageW(slider, TBM_GETTHUMBRECT, 0, LPARAM(&thumb));
        if (!PtInRect(&thumb, {(thumb.left + thumb.right) / 2, client.bottom / 2}))
            return false;
    }
    auto items = layout(view, sidebar);
    for (auto &display : items) {
        if (display.choices.size() != (sidebar ? 2u : 8u))
            return false;
        for (auto &c : display.choices) {
            auto r = c.box;
            SendMessage(view, WM_LBUTTONDOWN, MK_LBUTTON,
                        MAKELPARAM((r.left + r.right) / 2, (r.top + r.bottom) / 2));
            if (editor.current().monitor != c.monitor || editor.current().anchor != c.anchor)
                return false;
        }
    }
    return true;
}
