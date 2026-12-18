#include "app.h"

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
        status += L"触发     双屏接缝不触发";
    else
        status += L"     提醒卡与「已记下」共用";
    SetDlgItemTextW(w, 65, status.c_str());
    redraw(GetDlgItem(w, 64));
}
void switchPage(HWND w, PositionEditor &editor, int page) {
    editor.page = page;
    CheckRadioButton(w, 60, 62, 60 + page);
    editor.syncing = true;
    for (auto child = GetWindow(w, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        int id = GetDlgCtrlID(child);
        if (id == IDOK || id == IDCANCEL || (id >= 60 && id <= 62))
            continue;
        bool placement = id >= 63 && id <= 80;
        ShowWindow(child, (placement == (page != 0)) ? SW_SHOWNA : SW_HIDE);
    }
    editor.syncing = false;
    if (page) {
        SetDlgItemTextW(w, 63, page == 2 ? L"点击左右虚线框，选择侧栏的屏幕与触发边缘。"
                                         : L"点击虚线框选择提示窗位置，绿色区域预览实际偏移。");
        refreshEditor(w, editor);
    }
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
    g.Clear(Color(244, 248, 247));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    StringFormat format;
    format.SetAlignment(StringAlignmentCenter);
    format.SetLineAlignment(StringAlignmentCenter);
    FontFamily family(L"Microsoft YaHei UI");
    Font large(&family, REAL(unit * 2), FontStyleBold, UnitPixel);
    Font normal(&family, REAL(unit), FontStyleRegular, UnitPixel);
    SolidBrush ink(Color(41, 75, 73)), green(Color(0, 112, 93));
    SolidBrush active(Color(218, 241, 233)), inactive(Color(227, 234, 236));
    SolidBrush preview(Color(145, 0, 135, 109));
    Pen outline(Color(0, 112, 93), REAL(unit) / 6), dash(Color(76, 111, 117), REAL(unit) / 8);
    dash.SetDashStyle(DashStyleDash);
    for (auto &d : layout(view, sidebar)) {
        auto &s = screens[d.index];
        auto r = d.box, m = s.rcMonitor;
        int x = r.left, y = r.top, w = r.right - x, h = r.bottom - y;
        int mw = m.right - m.left, mh = m.bottom - m.top;
        bool isCurrent = p.monitor == d.index;
        g.FillRectangle(isCurrent ? &active : &inactive, x, y, w, h);
        if (isCurrent) {
            UINT dpi = 96, dy = 96;
            GetDpiForMonitor(MonitorFromRect(&m, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dpi, &dy);
            auto b = windowBounds(s.rcWork, sidebar ? 408 : 360, sidebar ? 760 : 220, dpi, p, sidebar);
            Rect bounds(x + MulDiv(b.left - m.left, w, mw), y + MulDiv(b.top - m.top, h, mh),
                        MulDiv(b.right - b.left, w, mw), MulDiv(b.bottom - b.top, h, mh));
            g.FillRectangle(&preview, bounds);
            g.DrawRectangle(&outline, bounds);
        }
        for (auto &c : d.choices) {
            if (isCurrent && c.anchor == p.anchor)
                continue;
            auto a = c.box;
            g.DrawRectangle(&dash, int(a.left), int(a.top), int(a.right - a.left), int(a.bottom - a.top));
        }
        g.DrawString(number(d.index).c_str(), -1, h > 6 * unit ? &large : &normal,
                     PointF(x + w / 2.f, y + h / 2.f), &format, isCurrent ? &green : &ink);
        auto text = num(mw) + L" × " + num(mh);
        g.DrawString(text.c_str(), -1, &normal, PointF(x + w / 2.f, REAL(y + h + unit)), &format, &ink);
    }
    if (GetFocus() == view)
        g.DrawRectangle(&outline, 1, 1, int(client.right - 2), int(client.bottom - 2));
}
LRESULT CALLBACK previewProc(HWND view, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    auto &editor = *reinterpret_cast<PositionEditor *>(data);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(view, &ps);
        RECT r{};
        GetClientRect(view, &r);
        auto mem = CreateCompatibleDC(dc);
        auto image = CreateCompatibleBitmap(dc, r.right, r.bottom);
        auto old = SelectObject(mem, image);
        paintView(view, mem, editor);
        BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(image);
        DeleteDC(mem);
        EndPaint(view, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        paintView(view, (HDC)wp, editor);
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
        SendDlgItemMessage(w, 71 + i, TBM_SETRANGE, FALSE, MAKELPARAM(0, maxMargin));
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
        current().margins[i] = int(SendMessage((HWND)lp, TBM_GETPOS, 0, 0));
        refreshEditor(w, *this);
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
