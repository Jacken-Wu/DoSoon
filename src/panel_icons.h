#pragma once
#include <windows.h>
#include <gdiplus.h>
#include <algorithm>
#include <initializer_list>

namespace panelart {
// Every themed client paints its own background. Present a completed frame in
// one blit so a hover transition never exposes the intermediate white fill.
template <typename Draw> inline void paintClient(HWND w, UINT msg, WPARAM wp, Draw draw) {
    if (msg != WM_PAINT) {
        // WM_PRINT[CLIENT] already targets a caller-owned, possibly offset DC.
        draw(HDC(wp));
        return;
    }
    PAINTSTRUCT ps{};
    auto dc = BeginPaint(w, &ps);
    RECT r{};
    GetClientRect(w, &r);
    if (dc && !IsRectEmpty(&ps.rcPaint)) {
        auto mem = CreateCompatibleDC(dc);
        auto bitmap = mem ? CreateCompatibleBitmap(dc, r.right, r.bottom) : nullptr;
        auto old = bitmap ? SelectObject(mem, bitmap) : nullptr;
        if (old) {
            draw(mem);
            BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
        } else {
            draw(dc);
        }
        if (bitmap)
            DeleteObject(bitmap);
        if (mem)
            DeleteDC(mem);
    }
    EndPaint(w, &ps);
}

enum class Icon {
    Crop,
    Type,
    Close,
    Check,
    Picture,
    More,
    Settings,
    ChevronDown,
    ChevronRight,
    List,
    Undo,
    Open,
    Clock,
    Cancel
};

// The memory DC already maps 96 logical units per inch to device pixels.
// Keep its transform and the list's clip when switching to GDI+.
template <typename Draw> inline void paintVector(HDC dc, COLORREF color, Draw draw) {
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetPageUnit(UnitPixel);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    draw(g, Color(GetRValue(color), GetGValue(color), GetBValue(color)));
}

inline void roundedRect(Gdiplus::GraphicsPath &path, float x, float y, float w, float h, float radius) {
    float d = std::min({2 * radius, w, h});
    if (d <= 0) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

inline void fillRound(HDC dc, int x, int y, int width, int height, int radius, COLORREF color) {
    using namespace Gdiplus;
    paintVector(dc, color, [&](Graphics &g, Color c) {
        GraphicsPath path;
        roundedRect(path, REAL(x), REAL(y), REAL(width), REAL(height), REAL(radius));
        SolidBrush brush(c);
        g.FillPath(&brush, &path);
    });
}

inline void branch(HDC dc, int x, int y, int length, int height, COLORREF color) {
    using namespace Gdiplus;
    paintVector(dc, color, [&](Graphics &g, Color c) {
        Pen pen(c, 1.3f);
        pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        int r = std::min({6, length, height}), bottom = y + height;
        GraphicsPath path;
        path.AddLine(x, y, x, bottom - r);
        path.AddArc(x, bottom - 2 * r, 2 * r, 2 * r, 180, -90);
        path.AddLine(x + r, bottom, x + length, bottom);
        g.DrawPath(&pen, &path);
    });
}

// The SVG artwork uses a 24-unit grid, except the list in the 18-unit badge.
inline void glyph(Gdiplus::Graphics &g, Icon icon, Gdiplus::Color color) {
    using namespace Gdiplus;
    SolidBrush brush(color);
    Pen pen(color, 2.f);
    pen.SetLineJoin(LineJoinRound);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    auto stroke = [&](std::initializer_list<PointF> points) {
        g.DrawLines(&pen, points.begin(), int(points.size()));
    };
    auto dot = [&](float x, float y, float r) { g.FillEllipse(&brush, x - r, y - r, 2 * r, 2 * r); };
    switch (icon) {
    case Icon::Crop:
        pen.SetWidth(2.25f);
        stroke({{6, 2}, {6, 18}, {22, 18}});
        stroke({{2, 6}, {6, 6}});
        stroke({{9.5f, 6}, {18, 6}, {18, 14.5f}});
        stroke({{18, 18}, {18, 22}});
        break;
    case Icon::Type: {
        GraphicsPath t;
        t.AddLine(2.9f, 3.f, 21.1f, 3.f);
        t.AddLine(21.45f, 8.45f, 20.08f, 8.45f);
        t.AddBezier(20.08f, 8.45f, 19.52f, 5.58f, 18.9f, 4.8f, 16.4f, 4.8f);
        t.AddLine(13.7f, 4.8f, 13.7f, 17.7f);
        t.AddBezier(13.7f, 17.7f, 13.7f, 19.13f, 14.16f, 19.5f, 16.8f, 19.65f);
        t.AddLine(16.8f, 21.f, 7.2f, 21.f);
        t.AddBezier(7.2f, 19.65f, 9.84f, 19.5f, 10.3f, 19.13f, 10.3f, 17.7f);
        t.AddLine(10.3f, 4.8f, 7.6f, 4.8f);
        t.AddBezier(7.6f, 4.8f, 5.1f, 4.8f, 4.48f, 5.58f, 3.92f, 8.45f);
        t.AddLine(2.55f, 8.45f, 2.9f, 3.f);
        t.CloseFigure();
        g.FillPath(&brush, &t);
        break;
    }
    case Icon::Close:
    case Icon::Cancel:
        stroke({{5.5f, 5.5f}, {18.5f, 18.5f}});
        stroke({{18.5f, 5.5f}, {5.5f, 18.5f}});
        break;
    case Icon::Check:
        pen.SetWidth(2.4f);
        stroke({{4.4f, 12.4f}, {9.25f, 17.25f}, {19.7f, 6.8f}});
        break;
    case Icon::Picture: {
        pen.SetWidth(1.85f);
        GraphicsPath frame;
        roundedRect(frame, 2.5f, 3.5f, 19, 17, 3.2f);
        g.DrawPath(&pen, &frame);
        dot(8, 9, 1.7f);
        stroke({{4.2f, 20}, {9.6f, 14.5f}, {12.05f, 16.85f}, {17.8f, 11}, {21.5f, 14.8f}});
        break;
    }
    case Icon::More:
        for (float x : {4.5f, 12.f, 19.5f})
            dot(x, 12, 1.9f);
        break;
    case Icon::Settings: {
        pen.SetWidth(1.85f);
        // Repeat a pair of teeth around the hub in quarter turns.
        PointF gear[32] = {{10.25f, 1.75f}, {13.75f, 1.75f}, {14.37f, 4.2f},  {15.85f, 4.81f},
                           {18.02f, 3.52f}, {20.48f, 5.98f}, {19.19f, 8.15f}, {19.8f, 9.63f}};
        for (int i = 8; i < 32; ++i)
            gear[i] = PointF(24 - gear[i - 8].Y, gear[i - 8].X);
        g.DrawPolygon(&pen, gear, 32);
        g.DrawEllipse(&pen, 8.5f, 8.5f, 7.f, 7.f);
        break;
    }
    case Icon::ChevronRight:
    case Icon::ChevronDown:
        pen.SetWidth(2.5f);
        if (icon == Icon::ChevronRight)
            stroke({{9, 5.5f}, {15.5f, 12}, {9, 18.5f}});
        else
            stroke({{5.5f, 9}, {12, 15.5f}, {18.5f, 9}});
        break;
    case Icon::List:
        pen.SetWidth(1.65f);
        for (float y : {4.f, 9.f, 14.f}) {
            dot(2.2f, y, 1.35f);
            stroke({{6.5f, y}, {y == 14 ? 13.f : 16.5f, y}});
        }
        break;
    case Icon::Undo:
        stroke({{9, 4}, {3.5f, 9.5f}, {9, 15}});
        g.DrawLine(&pen, 3.5f, 9.5f, 15.5f, 9.5f);
        g.DrawArc(&pen, 10.5f, 9.5f, 10.f, 10.f, -90, 180);
        g.DrawLine(&pen, 15.5f, 19.5f, 10.f, 19.5f);
        break;
    case Icon::Open:
        stroke({{5, 19}, {18.5f, 5.5f}});
        stroke({{7, 5.5f}, {18.5f, 5.5f}, {18.5f, 17}});
        break;
    case Icon::Clock:
        g.DrawEllipse(&pen, 2.5f, 2.5f, 19.f, 19.f);
        stroke({{12, 6.5f}, {12, 12}, {16, 14.5f}});
        break;
    }
}

inline void drawIcon(HDC dc, Icon icon, int cx, int cy, int size, COLORREF color) {
    paintVector(dc, color, [&](Gdiplus::Graphics &g, Gdiplus::Color c) {
        float side = float(size), factor = side / (icon == Icon::List ? 18.f : 24.f);
        g.TranslateTransform(float(cx) - side / 2, float(cy) - side / 2);
        g.ScaleTransform(factor, factor);
        glyph(g, icon, c);
    });
}
} // namespace panelart
