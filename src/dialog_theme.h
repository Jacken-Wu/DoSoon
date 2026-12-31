#pragma once
#include "panel_icons.h"

// Keep edit, combo and button semantics (IME, keyboard navigation, default
// actions and accessibility) in the native controls. Only change their faces.
namespace dialogTheme {
constexpr COLORREF gray(int value) {
    return RGB(value, value, value);
}
inline RECT bounds(HWND w) {
    RECT r{};
    GetWindowRect(w, &r);
    MapWindowPoints(nullptr, GetParent(w), reinterpret_cast<POINT *>(&r), 2);
    return r;
}
inline int duHeight(HWND w, int height) {
    RECT r{0, 0, 0, height};
    MapDialogRect(GetParent(w), &r);
    return r.bottom;
}
inline bool isField(int id) {
    return id == 10 || id == 11 || id == 12 || id == 20 || id == 21 || id == 23 || id == 24 ||
           id == 25 || id == 26 || id == 30 || id == 32 || id == 35 || (id >= 75 && id <= 78) ||
           id == IDC_PROMPT_TEXT || id == IDC_DELETE_ITEMS;
}
inline bool heading(int id) {
    return id == IDC_BRAND || id == IDC_KEYS_HEADING || id == IDC_REMINDER_HEADING ||
           id == IDC_PROVIDER_HEADING || id == 66 || id == IDC_PROMPT_MODEL || id == IDC_DELETE_SUMMARY;
}
inline bool muted(int id) {
    return id == 13 || id == 14 || id == 28 || id == 36 || id == 65 || id == 79 ||
           id == IDC_EFFORT_HINT || id == IDC_SOUND_INFO || id == IDC_PROMPT_STATUS ||
           id == IDC_DATA_HINT;
}
inline void outline(HDC dc, RECT r, int radius, bool focus) {
    panelart::paintVector(dc, focus ? gray(30) : gray(212), [&](Gdiplus::Graphics &g, Gdiplus::Color c) {
        Gdiplus::GraphicsPath path;
        panelart::roundedRect(path, r.left + .75f, r.top + .75f, r.right - r.left - 1.5f,
                              r.bottom - r.top - 1.5f, float(radius));
        Gdiplus::Pen pen(c, focus ? 1.6f : 1.f);
        g.DrawPath(&pen, &path);
    });
}
inline int vPadding(HWND w) {
    auto dpi = GetDpiForWindow(w);
    if (GetWindowLongPtrW(w, GWL_STYLE) & ES_MULTILINE)
        return scale(6, dpi);
    auto dc = GetDC(w);
    auto old = SelectObject(dc, HFONT(SendMessageW(w, WM_GETFONT, 0, 0)));
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(w, dc);
    return std::max(1, (duHeight(w, GetDlgCtrlID(w) == 10 ? 24 : 18) - int(tm.tmHeight) - 2) / 2);
}
inline RECT fieldBox(HWND w) {
    auto r = bounds(w);
    InflateRect(&r, scale(8, GetDpiForWindow(w)), vPadding(w));
    return r;
}
inline void background(HWND w, HDC dc) {
    RECT client{};
    GetClientRect(w, &client);
    FillRect(dc, &client, HBRUSH(GetStockObject(WHITE_BRUSH)));
    auto dpi = GetDpiForWindow(w);
    if (GetDlgItem(w, IDC_BRAND)) {
        bool page = (GetWindowLongPtrW(GetDlgItem(w, 64), GWL_STYLE) & WS_VISIBLE) != 0;
        RECT layout{16, 41, page ? 367 : 260, 271};
        MapDialogRect(w, &layout);
        auto brush = HBRUSH(GetStockObject(DC_BRUSH));
        auto oldColor = SetDCBrushColor(dc, gray(231));
        for (auto y : {layout.top, layout.bottom}) {
            RECT line{layout.left, y, client.right - layout.left, y + 1};
            FillRect(dc, &line, brush);
        }
        RECT divider{layout.right, layout.top + scale(16, dpi), layout.right + 1,
                     layout.bottom - scale(16, dpi)};
        FillRect(dc, &divider, brush);
        SetDCBrushColor(dc, oldColor);
    }
    for (HWND c = GetWindow(w, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
        if (isField(GetDlgCtrlID(c)) && (GetWindowLongPtrW(c, GWL_STYLE) & WS_VISIBLE))
            outline(dc, fieldBox(c), scale(7, dpi), GetFocus() == c);
}

// The hotkey common control has no WM_PRINT implementation. Render its actual
// HKM_GETHOTKEY value when idle, leaving key recording and caret to the control.
inline Text shortcut(HWND w) {
    auto hot = WORD(SendMessageW(w, HKM_GETHOTKEY, 0, 0));
    if (!LOBYTE(hot))
        return L"未设置";
    Text text;
    auto modsKey = HIBYTE(hot);
    if (modsKey & HOTKEYF_CONTROL)
        text += L"Ctrl + ";
    if (modsKey & HOTKEYF_ALT)
        text += L"Alt + ";
    if (modsKey & HOTKEYF_SHIFT)
        text += L"Shift + ";
    wchar_t name[80]{};
    UINT scan = MapVirtualKeyW(LOBYTE(hot), MAPVK_VK_TO_VSC);
    if (modsKey & HOTKEYF_EXT)
        scan |= 0x100;
    GetKeyNameTextW(LONG(scan << 16), name, int(std::size(name)));
    return text + name;
}
enum class Face { Button, Combo, Heading, Label, Hotkey };
inline void paintControl(HWND w, HDC dc, Face kind, bool hovered) {
    using namespace panelart;
    auto id = GetDlgCtrlID(w);
    auto dpi = GetDpiForWindow(w);
    RECT r{};
    GetClientRect(w, &r);
    FillRect(dc, &r, HBRUSH(GetStockObject(WHITE_BRUSH)));
    int h = r.bottom, width = r.right;
    bool enabled = IsWindowEnabled(w), focus = GetFocus() == w;
    bool hot = enabled && hovered;
    bool active = kind == Face::Button && (SendMessageW(w, BM_GETSTATE, 0, 0) & BST_PUSHED);
    bool checkbox = id == 18 || id == 19;
    bool tab = id >= 60 && id <= 62;
    bool checked = (checkbox || tab) && SendMessageW(w, BM_GETCHECK, 0, 0) == BST_CHECKED;
    bool deletion = GetDlgItem(GetParent(w), IDC_DELETE_ITEMS) != nullptr;
    bool primary = tab ? checked : (deletion ? id == IDCANCEL : id == IDOK);
    int color = enabled ? muted(id) ? 105 : 27 : 144;
    UINT align = DT_LEFT;
    if (kind == Face::Combo) {
        outline(dc, r, scale(7, dpi), focus || hot);
        drawIcon(dc, Icon::ChevronDown, width - scale(15, dpi), h / 2, scale(14, dpi), gray(color));
        r.left += scale(9, dpi);
        r.right -= scale(30, dpi);
    } else if (checkbox) {
        int side = scale(16, dpi), y = (h - side) / 2;
        if (checked) {
            fillRound(dc, 0, y, side, side, scale(4, dpi), gray(active ? 68 : 22));
            drawIcon(dc, Icon::Check, side / 2, h / 2, scale(14, dpi), gray(255));
        } else
            outline(dc, {0, y, side, y + side}, scale(4, dpi), hot || focus);
        r.left += side + scale(7, dpi);
    } else if (kind == Face::Button) {
        int shade = primary ? (active ? 66 : hot ? 46 : 20) : active ? 215 : hot ? 231 : tab ? 255 : 242;
        fillRound(dc, 0, 0, width, h, scale(8, dpi), gray(enabled ? shade : 248));
        if (primary && enabled)
            color = 255;
        align = DT_CENTER;
    }
    if (id == IDOK && GetDlgItem(GetParent(w), 10)) {
        drawIcon(dc, Icon::Check, width / 2, h / 2, scale(21, dpi), gray(color));
    } else {
        wchar_t text[512]{};
        if (kind == Face::Hotkey)
            wcscpy_s(text, shortcut(w).c_str());
        else
            GetWindowTextW(w, text, int(std::size(text)));
        using namespace Gdiplus;
        Graphics g(dc);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        bool brand = id == IDC_BRAND;
        FontFamily family(brand ? L"Segoe UI" : L"Microsoft YaHei UI");
        int size = brand ? 23 : kind == Face::Heading ? 16 : 14;
        Font font(
            family.IsAvailable() ? &family : FontFamily::GenericSansSerif(), REAL(scale(size, dpi)),
            kind == Face::Heading || (primary && tab) ? FontStyleBold : FontStyleRegular, UnitPixel);
        SolidBrush brush{Color(BYTE(color), BYTE(color), BYTE(color))};
        StringFormat fmt(StringFormat::GenericTypographic());
        bool wrap = kind == Face::Label && !(GetWindowLongPtrW(w, GWL_STYLE) & SS_CENTERIMAGE);
        fmt.SetFormatFlags(wrap ? 0 : StringFormatFlagsNoWrap);
        fmt.SetTrimming(StringTrimmingEllipsisCharacter);
        fmt.SetLineAlignment(wrap ? StringAlignmentNear : StringAlignmentCenter);
        fmt.SetAlignment(align == DT_CENTER ? StringAlignmentCenter : StringAlignmentNear);
        g.DrawString(text, -1, &font, RectF(REAL(r.left), 0, REAL(r.right - r.left), REAL(h)), &fmt,
                     &brush);
    }
    if (focus && IsWindowVisible(w) && !(SendMessageW(w, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
        InflateRect(&r, -3, -3);
        DrawFocusRect(dc, &r);
    }
}

inline LRESULT CALLBACK faceProc(HWND w, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
    // Keep the hover state on the individual control, including across repaints.
    constexpr DWORD_PTR hoverBit = 1 << 8;
    auto kind = Face(data & ~hoverBit);
    bool hot = (data & hoverBit) != 0;
    if (kind == Face::Hotkey && GetFocus() == w && msg != WM_KILLFOCUS)
        return DefSubclassProc(w, msg, wp, lp);
    if (msg == WM_ERASEBKGND)
        return TRUE;
    if (msg == WM_PAINT || msg == WM_PRINT || msg == WM_PRINTCLIENT) {
        panelart::paintClient(w, msg, wp, [&](HDC dc) { paintControl(w, dc, kind, hot); });
        return 0;
    }
    if ((kind == Face::Button || kind == Face::Combo) &&
        (msg == WM_MOUSEMOVE || msg == WM_MOUSELEAVE || (msg == WM_SHOWWINDOW && !wp))) {
        RECT r{};
        GetClientRect(w, &r);
        bool over = msg == WM_MOUSEMOVE && PtInRect(&r, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (over != hot) {
            if (over) {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, w, 0};
                TrackMouseEvent(&track);
            }
            SetWindowSubclass(w, faceProc, id, DWORD_PTR(kind) | (over ? hoverBit : 0));
            redraw(w);
        }
        // The native control must still handle dragging and clicks. Its own
        // mouse-over painting would compete with our custom button face.
        if (msg != WM_SHOWWINDOW && GetCapture() != w && !(wp & MK_LBUTTON))
            return 0;
    }
    auto result = DefSubclassProc(w, msg, wp, lp);
    if (msg == WM_ENABLE || msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == BM_SETCHECK ||
        msg == BM_SETSTATE || msg == CB_SETCURSEL || msg == WM_SETTEXT || msg == WM_KEYUP ||
        msg == WM_LBUTTONUP || msg == HKM_SETHOTKEY)
        if (IsWindow(w))
            redraw(w);
    return result;
}
inline LRESULT CALLBACK dialogProc(HWND w, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_ERASEBKGND)
        return TRUE;
    if (msg == WM_PAINT || msg == WM_PRINTCLIENT || (msg == WM_PRINT && !(lp & PRF_CHILDREN))) {
        panelart::paintClient(w, msg, wp, [&](HDC dc) { background(w, dc); });
        return TRUE;
    }
    if (msg == WM_CTLCOLORDLG || msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLOREDIT ||
        msg == WM_CTLCOLORBTN || msg == WM_CTLCOLORLISTBOX) {
        auto dc = HDC(wp);
        SetBkColor(dc, gray(255));
        SetTextColor(dc, muted(GetDlgCtrlID(HWND(lp))) ? gray(105) : gray(33));
        return LRESULT(GetStockObject(WHITE_BRUSH));
    }
    if (msg == WM_COMMAND && lp && isField(LOWORD(wp)) &&
        (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS)) {
        auto r = fieldBox(HWND(lp));
        InvalidateRect(w, &r, FALSE);
    }
    if (msg == WM_LBUTTONDOWN) {
        for (auto c = GetWindow(w, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
            if (!isField(GetDlgCtrlID(c)) || !IsWindowVisible(c) || !IsWindowEnabled(c))
                continue;
            auto r = fieldBox(c);
            if (PtInRect(&r, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)})) {
                SetFocus(c);
                return 0;
            }
        }
    }
    return DefSubclassProc(w, msg, wp, lp);
}
inline void apply(HWND w) {
    HIGHCONTRASTW hc{sizeof(hc)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
        (hc.dwFlags & HCF_HIGHCONTRASTON))
        return;
    SetWindowLongPtrW(w, GWL_STYLE, GetWindowLongPtrW(w, GWL_STYLE) | WS_CLIPCHILDREN);
    SetWindowSubclass(w, dialogProc, 1, 0);
    for (auto c = GetWindow(w, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        int id = GetDlgCtrlID(c);
        auto dpi = GetDpiForWindow(c);
        wchar_t name[48]{};
        GetClassNameW(c, name, int(std::size(name)));
        if (isField(id)) {
            auto r = bounds(c);
            InflateRect(&r, -scale(8, dpi), -vPadding(c));
            SetWindowLongPtrW(c, GWL_STYLE, GetWindowLongPtrW(c, GWL_STYLE) & ~WS_BORDER);
            SetWindowLongPtrW(c, GWL_EXSTYLE, GetWindowLongPtrW(c, GWL_EXSTYLE) & ~WS_EX_CLIENTEDGE);
            SetWindowPos(c, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER);
            if (id == 11 || id == 12)
                SetWindowSubclass(c, faceProc, 1, DWORD_PTR(Face::Hotkey));
        } else if (heading(id)) {
            SetWindowSubclass(c, faceProc, 1, DWORD_PTR(Face::Heading));
        } else if (!_wcsicmp(name, L"Static") && id != 33 && id != 64) {
            SetWindowSubclass(c, faceProc, 1, DWORD_PTR(Face::Label));
        } else if (!_wcsicmp(name, L"Button")) {
            if (id == IDOK && GetDlgItem(w, 10)) {
                auto r = bounds(c);
                int side = r.bottom - r.top;
                SetWindowPos(c, nullptr, r.right - side, r.top, side, side,
                             SWP_NOACTIVATE | SWP_NOZORDER);
            }
            SetWindowSubclass(c, faceProc, 1, DWORD_PTR(Face::Button));
        } else if (!_wcsicmp(name, L"ComboBox")) {
            SendMessageW(c, CB_SETITEMHEIGHT, WPARAM(-1), duHeight(c, 18) - scale(6, dpi));
            SetWindowSubclass(c, faceProc, 1, DWORD_PTR(Face::Combo));
        }
    }
}
} // namespace dialogTheme
