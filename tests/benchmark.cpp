#include "app.h"
#include <chrono>
#include <fstream>
#include <psapi.h>
#include <iomanip>
bool testCrop(HDC frame, const Text &path, int width, int height);
RECT panelRowBounds(Id id);
namespace {
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point t) {
    return std::chrono::duration<double>(Clock::now() - t).count();
}
double cpu() {
    FILETIME start, end, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &start, &end, &kernel, &user);
    auto seconds = [](FILETIME t) { return (t.dwHighDateTime * 4294967296. + t.dwLowDateTime) / 1.e7; };
    return seconds(kernel) + seconds(user);
}
double memory() {
    PROCESS_MEMORY_COUNTERS_EX2 p{};
    p.cb = sizeof(p);
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&p),
                                 sizeof(p)))
        return -1;
    return p.PrivateWorkingSetSize / 1048576.;
}
void pump(int seconds) {
    auto t = Clock::now();
    while (elapsed(t) < seconds) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}
bool checkPanelTips(UINT dpi) {
    auto hover = [&](int x) {
        SendMessageW(panel, WM_MOUSEMOVE, 0, MAKELPARAM(scale(x, dpi), scale(36, dpi)));
    };
    hover(140);
    HWND tip = nullptr;
    EnumThreadWindows(
        GetCurrentThreadId(),
        [](HWND w, LPARAM out) -> BOOL {
            wchar_t name[64]{};
            GetClassNameW(w, name, 64);
            if (GetWindow(w, GW_OWNER) != panel || wcscmp(name, TOOLTIPS_CLASSW))
                return TRUE;
            *reinterpret_cast<HWND *>(out) = w;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&tip));
    if (!tip)
        return false;
    auto caption = [&] {
        wchar_t buffer[256]{};
        TOOLINFOW info{};
        info.cbSize = sizeof(info);
        info.lpszText = buffer;
        SendMessageW(tip, TTM_ENUMTOOLSW, 0, reinterpret_cast<LPARAM>(&info));
        return Text(buffer);
    };
    bool ok = caption() == L"100 项待处理";
    hover(285);
    ok = ok && caption() == L"截图";
    SendMessageW(panel, WM_MOUSELEAVE, 0, 0);
    return ok && SendMessageW(tip, TTM_GETTOOLCOUNT, 0, 0) == 0;
}
bool saveFrame(HBITMAP frame, const wchar_t *name) {
    const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    Gdiplus::Bitmap image(frame, nullptr);
    return image.Save(name, &png, nullptr) == Gdiplus::Ok;
}
void snapshot(HWND w, int width, int height, const Text &name, std::ofstream &report, UINT dpi = 144,
              bool measure = true) {
    RECT r{0, 0, scale(width, dpi), scale(height, dpi)};
    HDC dc = GetDC(nullptr), out = CreateCompatibleDC(dc);
    auto frame = CreateCompatibleBitmap(dc, r.right, r.bottom);
    auto old = SelectObject(out, frame);
    std::vector<double> times;
    for (int i = 0; i < (measure ? 100 : 1); ++i) {
        auto t = Clock::now();
        if (measure && w == panel)
            tasks = db->list(now());
        render(w, out, r, dpi);
        GdiFlush();
        times.push_back(elapsed(t) * 1000);
    }
    if (measure) {
        std::sort(times.begin(), times.end());
        report << "render p95 ms " << times[94] << " private MiB " << memory() << std::endl;
    } else if (w == panel) {
        // Check the physical bitmap as well as logical hit targets at each scale.
        auto grayAt = [&](int x, int y) {
            return GetRValue(GetPixel(out, scale(x, dpi), scale(y, dpi)));
        };
        if (grayAt(273, 26) > 40 || grayAt(315, 26) >= 254 || grayAt(359, 713) >= 254 ||
            grayAt(25, 725) != 255)
            throw std::runtime_error("sidebar button alignment");
    } else if (w == toast) {
        bool white = false;
        for (int y = 0; y < r.bottom; ++y)
            for (int x = 0; x < r.right; ++x) {
                auto pixel = GetPixel(out, x, y);
                if (pixel == RGB(255, 255, 255))
                    white = true;
                if (pixel &&
                    (abs(2 * x - r.right) > scale(54, dpi) || abs(2 * y - r.bottom) > scale(24, dpi)))
                    throw std::runtime_error("decoration outside toast caption");
            }
        if (!white || (GetClassLongPtrW(w, GCL_STYLE) & CS_DROPSHADOW))
            throw std::runtime_error("plain white toast text");
        report << "plain black toast OK" << std::endl;
    }
    if (w == card) {
        // Both ends of each button share the same fill and hover target.
        auto sample = [&](int x) { return GetPixel(out, scale(x, dpi), scale(height - 34, dpi)); };
        auto left = sample(26), right = sample(334);
        if (left != sample(166) || right != sample(194) || GetRValue(left) > 40 ||
            GetRValue(right) >= 255 || sample(180) != RGB(255, 255, 255))
            throw std::runtime_error("reminder button backgrounds");
        for (int x : {26, 166, 194, 334}) {
            auto d = GetDpiForWindow(w);
            SendMessageW(w, WM_MOUSEMOVE, 0, MAKELPARAM(scale(x, d), scale(height - 34, d)));
            render(w, out, r, dpi);
            if ((sample(26) != left) != (x < 180) || (sample(334) != right) != (x > 180))
                throw std::runtime_error("reminder hover bounds");
        }
        SendMessageW(w, WM_MOUSELEAVE, 0, 0);
        render(w, out, r, dpi);
        report << "reminder button bounds at " << dpi << " dpi OK" << std::endl;
    }
    SelectObject(out, old);
    bool ok = saveFrame(frame, name.c_str());
    DeleteObject(frame);
    DeleteDC(out);
    ReleaseDC(nullptr, dc);
    if (!ok)
        throw std::runtime_error("render");
}
void crops(std::ofstream &report) {
    // No desktop pixels are read. The source is a synthetic 4K frame.
    HDC desktop = GetDC(nullptr);
    std::vector<double> times;
    auto path = std::filesystem::current_path() / (L"synthetic-" + num(GetCurrentProcessId()));
    if (!std::filesystem::create_directory(path))
        throw std::runtime_error("directory");
    double peak = memory();
    auto count = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    {
        Store test((path / L"test.db").wstring());
        for (int i = 0; i < 50; ++i) {
            auto name = (path / (num(i) + L".png")).wstring();
            HDC dc = CreateCompatibleDC(desktop);
            auto image = CreateCompatibleBitmap(desktop, 3840, 2160);
            auto old = SelectObject(dc, image);
            RECT r{0, 0, 3840, 2160};
            FillRect(dc, &r, GetSysColorBrush(COLOR_WINDOW));
            for (int y = 0; y < 600; y += 24)
                TextOutW(dc, 60, y, L"DoSoon 任务测试", 11);
            GdiFlush();
            peak = std::max(peak, memory());
            auto start = Clock::now();
            if (!testCrop(dc, name, 960, 540))
                throw std::runtime_error("crop");
            SelectObject(dc, old);
            DeleteObject(image);
            DeleteDC(dc);
            test.save({0, now(), L"合成", L"", name}, false);
            times.push_back(elapsed(start) * 1000);
        }
    }
    ReleaseDC(nullptr, desktop);
    {
        Store test((path / L"test.db").wstring());
        auto rows = test.list(now());
        if (rows.size() != 50)
            throw std::runtime_error("rows");
        for (auto &row : rows) {
            auto file = test.sources(row.id).at(0).file;
            {
                Gdiplus::Bitmap img(file.c_str());
                if (img.GetWidth() != 960 || img.GetHeight() != 540)
                    throw std::runtime_error("PNG");
            }
            std::filesystem::remove(file);
        }
    }
    std::filesystem::remove(path / L"test.db");
    std::filesystem::remove(path);
    std::sort(times.begin(), times.end());
    report << "50 crops OK. p95 ms " << times[47] << " peak sampled MiB " << peak << " GDI start "
           << count << " end " << GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) << " after MiB "
           << memory() << std::endl;
}
} // namespace
// Dispatch real hover messages without moving the user's cursor. Repeated moves
// within the same control should not enqueue more paints.
static bool stableHover(HWND w, int x, int y) {
    SendMessageW(w, WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
    ValidateRect(w, nullptr);
    for (int i = 0; i < 32; ++i)
        SendMessageW(w, WM_MOUSEMOVE, 0, MAKELPARAM(x + i % 3, y + i % 2));
    return !GetUpdateRect(w, nullptr, FALSE);
}
// Print the actual client and controls without showing dialogs or capturing desktop pixels.
void snapshotDialog(HWND w, const wchar_t *name) {
    RECT area{};
    if (!GetClientRect(w, &area) || IsRectEmpty(&area))
        throw std::runtime_error("dialog size");
    HDC screenDC = GetDC(nullptr), out = CreateCompatibleDC(screenDC);
    auto frame = CreateCompatibleBitmap(screenDC, area.right, area.bottom);
    auto old = SelectObject(out, frame);
    auto button = GetDlgItem(w, IDOK);
    auto sample = [&] {
        SendMessageW(button, WM_PRINTCLIENT, WPARAM(out), PRF_CLIENT);
        int pad = scale(10, GetDpiForWindow(button));
        return GetPixel(out, pad, pad);
    };
    if (button && (GetWindowLongPtrW(w, GWL_STYLE) & WS_CLIPCHILDREN)) {
        auto idle = sample();
        bool steady = stableHover(button, 12, 12);
        auto hot = sample();
        SendMessageW(button, WM_MOUSELEAVE, 0, 0);
        if (!steady || idle == hot || sample() != idle)
            throw std::runtime_error("dialog hover transition");
    }
    FillRect(out, &area, GetSysColorBrush(COLOR_WINDOW));
    constexpr LPARAM body = PRF_CLIENT | PRF_ERASEBKGND;
    SendMessageW(w, WM_PRINT, WPARAM(out), body);
    // IsWindowVisible would also test the hidden parent. Only print the selected settings page.
    auto first = GetWindow(w, GW_CHILD);
    for (HWND c = GetWindow(first, GW_HWNDLAST); c; c = GetWindow(c, GW_HWNDPREV)) {
        if (!(GetWindowLongPtr(c, GWL_STYLE) & WS_VISIBLE))
            continue;
        wchar_t type[48]{};
        GetClassNameW(c, type, int(std::size(type)));
        if ((GetWindowLongPtrW(w, GWL_STYLE) & WS_CLIPCHILDREN) && IsWindowEnabled(c) &&
            (!_wcsicmp(type, L"Button") || !_wcsicmp(type, L"ComboBox") || !_wcsicmp(type, L"Static") ||
             !_wcsicmp(type, TRACKBAR_CLASSW))) {
            if (!stableHover(c, 8, 8))
                throw std::runtime_error("repeated control hover repaint");
            SendMessageW(c, WM_MOUSELEAVE, 0, 0);
        }
        RECT bounds{};
        GetWindowRect(c, &bounds);
        MapWindowPoints(nullptr, w, reinterpret_cast<POINT *>(&bounds), 2);
        int state = SaveDC(out);
        IntersectClipRect(out, bounds.left, bounds.top, bounds.right, bounds.bottom);
        SetViewportOrgEx(out, bounds.left, bounds.top, nullptr);
        SendMessageW(c, WM_PRINT, WPARAM(out), body | PRF_NONCLIENT | PRF_CHILDREN);
        RestoreDC(out, state);
    }
    SelectObject(out, old);
    bool ok = saveFrame(frame, name);
    DeleteObject(frame);
    DeleteDC(out);
    ReleaseDC(nullptr, screenDC);
    if (!ok)
        throw std::runtime_error("dialog preview");
}
// A WM_PRINT snapshot alone cannot detect stale pixels from a clipped WM_PAINT.
// Give the test dialog its own transparent, non-interactive surface. Compare
// the slider's actual client pixels to a full paint after each value change.
void checkSliderRepaints(HWND dialog) {
    auto style = GetWindowLongPtrW(dialog, GWL_EXSTYLE) & ~WS_EX_APPWINDOW;
    SetWindowLongPtrW(dialog, GWL_EXSTYLE,
                      style | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_LAYERED);
    if (!SetLayeredWindowAttributes(dialog, 0, 0, LWA_ALPHA))
        throw std::runtime_error("slider test surface");
    ShowWindow(dialog, SW_SHOWNOACTIVATE);
    RedrawWindow(dialog, nullptr, nullptr, RDW_ALLCHILDREN | RDW_INVALIDATE | RDW_UPDATENOW);
    auto slider = GetDlgItem(dialog, 71);
    RECT r{};
    GetClientRect(slider, &r);
    auto dc = GetDC(slider);
    auto copy = CreateCompatibleDC(dc);
    auto bitmap = CreateCompatibleBitmap(dc, 2 * r.right, r.bottom);
    auto old = SelectObject(copy, bitmap);
    auto matches = [&] {
        UpdateWindow(slider);
        if (!BitBlt(copy, 0, 0, r.right, r.bottom, dc, 0, 0, SRCCOPY))
            return false;
        SetViewportOrgEx(copy, r.right, 0, nullptr);
        SendMessageW(slider, WM_PRINTCLIENT, WPARAM(copy), PRF_CLIENT);
        SetViewportOrgEx(copy, 0, 0, nullptr);
        for (int y = 0; y < r.bottom; ++y)
            for (int x = 0; x < r.right; ++x)
                if (GetPixel(copy, x, y) != GetPixel(copy, x + r.right, y))
                    return false;
        return true;
    };
    bool ok = old && matches();
    for (int v : {28, 203, 158, 0, 400}) {
        SetDlgItemInt(dialog, 75, v, FALSE);
        ok = ok && SendMessageW(slider, TBM_GETPOS, 0, 0) == v && matches();
    }
    SendDlgItemMessageW(dialog, 80, BM_CLICK, 0, 0);
    ok = ok && SendMessageW(slider, TBM_GETPOS, 0, 0) == 28 && matches();
    SelectObject(copy, old);
    DeleteObject(bitmap);
    DeleteDC(copy);
    ReleaseDC(slider, dc);
    ShowWindow(dialog, SW_HIDE);
    if (!ok)
        throw std::runtime_error("slider repaint mismatch");
}
int benchmark() {
    std::ofstream report("benchmark.txt");
    report << std::fixed << std::setprecision(4);
    auto rect = screen().rcMonitor;
    UINT dpi = 96, dy = 96;
    GetDpiForMonitor(MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dpi, &dy);
    report << "screen " << rect.right - rect.left << " x " << rect.bottom - rect.top << " dpi " << dpi
           << std::endl;
    pump(3);
    auto t = Clock::now();
    auto c = cpu();
    double peak = 0;
    for (int i = 0; i < 10 && !GetEnvironmentVariableW(L"DOSOON_PREVIEW", nullptr, 0); ++i) {
        pump(60);
        double mem = memory();
        peak = std::max(peak, mem);
        report << "idle s " << elapsed(t) << " CPU % "
               << (cpu() - c) * 100 / elapsed(t) / GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)
               << " private MiB " << mem << " max sampled " << peak << std::endl;
    }
    KillTimer(host, Edge);
    auto id = db->save({0, now() - 600, L"微信", L"", L"demo.png"}, false);
    db->rename(id, L"交付修改后的模型");
    auto first = db->addStep(id, L"确认仿真参数");
    auto phase = db->addStep(id, L"验证并交付");
    db->addStep(id, L"检查模型在不同工况下的仿真结果，并整理成一份便于对照的报告", phase);
    db->addStep(id, L"发送修改后的模型", phase);
    db->check(id, first, true);
    for (int i = 1; i < 100; i++) {
        Id task = db->save({0, now() - 120 + i, L"速记",
                            i == 1   ? L"取快递"
                            : i == 2 ? L"预约会议室"
                                     : L"核对第 " + num(i) + L" 份报告",
                            L""},
                           false);
        if (i > 2 && i < 8)
            db->defer({task}, now() + 300);
    }
    auto list = db->list(now());
    showing = {id, list[1].id, list[2].id};
    auto panelDpi = GetDpiForWindow(panel);
    SetWindowPos(panel, nullptr, 0, 0, scale(408, panelDpi), scale(760, panelDpi),
                 SWP_NOACTIVATE | SWP_NOZORDER);
    snapshot(panel, 408, 760, L"sidebar.png", report);
    opt.privateCard = true;
    int minutes = opt.minutes;
    opt.minutes = 1440;
    snapshot(card, 360, reminderHeight(), L"reminder-private.png", report, 120, false);
    opt.privateCard = false;
    opt.minutes = minutes;
    showing.resize(1);
    snapshot(card, 360, reminderHeight(), L"reminder-single.png", report, 120, false);
    showing = {id, list[1].id, list[2].id};
    snapshot(card, 360, reminderHeight(), L"reminder.png", report);
    snapshot(toast, 140, 48, L"saved.png", report, 120, false);
    // Exercise the actual hit targets. The render above used 144 dpi, so pass physical points.
    auto tap = [](HWND w, int x, int y, WPARAM keys = 0) {
        auto dpi = GetDpiForWindow(w);
        POINT p{scale(x, dpi), scale(y, dpi)};
        click(w, WM_LBUTTONDOWN, p, keys);
        click(w, WM_LBUTTONUP, p, keys);
    };
    auto tip = [&](int x, int y) { return panelTipAt({scale(x, panelDpi), scale(y, panelDpi)}); };
    auto repaint = [&] {
        RECT bounds{};
        GetClientRect(panel, &bounds);
        auto dc = GetDC(panel);
        render(panel, dc, bounds, panelDpi);
        ReleaseDC(panel, dc);
    };
    if (tip(140, 36) != L"100 项待处理" || tip(285, 36) != L"截图" || tip(328, 36) != L"文本" ||
        tip(371, 36) != L"关闭" || tip(371, 725) != L"设置" || tip(371, 97) != L"完成" ||
        tip(330, 132) != L"查看原图" || tip(371, 132) != L"更多" || !tip(371, 700).empty())
        return 42;
    if (!checkPanelTips(panelDpi))
        return 45;
    report << "native sidebar tooltips OK" << std::endl;
    if (!stableHover(panel, scale(285, panelDpi), scale(36, panelDpi)) ||
        !stableHover(card, scale(34, GetDpiForWindow(card)),
                     scale(reminderHeight() - 34, GetDpiForWindow(card))))
        return 48;
    for (auto w : {panel, card})
        SendMessageW(w, WM_MOUSELEAVE, 0, 0);
    report << "stable hover on sidebar and reminder OK" << std::endl;
    tap(panel, 371, 97);
    if (confirm != 1 || findTask(1)->done)
        return 4;
    repaint();
    if (tip(330, 169) != L"确认全部完成" || tip(371, 169) != L"取消")
        return 46;
    tap(panel, 371, 169);
    if (confirm || findTask(1)->done)
        return 47;
    repaint();
    tap(panel, 22, 94);
    if (!folded.count(1) || findTask(1)->done)
        return 5;
    // An intervening save toast must not invalidate the reminder's hit targets.
    tap(card, 255, reminderHeight() - 34);
    if (!findTask(id)->later || !findTask(list[1].id)->later || !findTask(list[2].id)->later ||
        findTask(list[8].id)->later)
        return 6;
    report << "button tests OK" << std::endl;
    if (findTask(id)->steps.back().id != first)
        return 23;
    db->check(id, first, false);
    tasks = db->list(now());
    if (findTask(id)->steps.front().id != first)
        return 24;
    folded.clear();
    auto drag = [&](Id source, Id target, int toX = 115, int offset = 0) {
        repaint();
        int fromY = panelRowBounds(source).top + 20;
        auto dest = panelRowBounds(target);
        int toY = (dest.top + dest.bottom) / 2 + offset;
        POINT from{scale(115, panelDpi), scale(fromY, panelDpi)};
        POINT to{scale(toX, panelDpi), scale(toY, panelDpi)};
        click(panel, WM_LBUTTONDOWN, from);
        click(panel, WM_MOUSEMOVE, to);
        click(panel, WM_LBUTTONUP, to);
    };
    // A root over a third-level row can join the second level by moving left.
    auto reportStep = findTask(id)->steps[2].id;
    drag(list[1].id, reportStep, 60);
    if (findTask(list[1].id) || findTask(id)->steps.back().id != list[1].id ||
        findTask(id)->steps.back().depth != 1)
        return 20;
    drag(list[1].id, reportStep, 78, 4);
    if (findTask(id)->steps[3].id != list[1].id || findTask(id)->steps[3].depth != 2)
        return 21;
    drag(list[1].id, reportStep, 42);
    if (tasks[1].id != list[1].id || findTask(id)->steps.size() != 4)
        return 22;
    drag(phase, list[1].id); // Move the entire phase into the next task.
    if (findTask(id)->steps.size() != 1 || findTask(list[1].id)->steps.size() != 3)
        return 17;
    drag(phase, id, 42, -9); // Lift the phase above the original task.
    if (tasks.front().id != phase || tasks.front().steps.size() != 2)
        return 18;
    drag(phase, reportStep); // Cannot drop a task inside itself.
    if (tasks.front().id != phase || tasks.front().steps.size() != 2)
        return 19;
    report << "drag tests OK" << std::endl;
    // Completing the last action folds its ancestors. The arrow can still reveal them.
    auto children = findTask(phase)->steps;
    db->check(phase, children.front().id, true);
    db->check(phase, children.back().id, true);
    refresh();
    if (!isFolded(phase, findTask(phase)->done != 0))
        return 26;
    db->complete(phase, false);
    refresh();
    if (isFolded(phase, findTask(phase)->done != 0))
        return 27;
    db->check(phase, children.front().id, false);
    db->move(phase, id, Drop::Inside);
    db->check(id, phase, true);
    refresh();
    repaint();
    tap(panel, 42, panelRowBounds(phase).top + 20);
    if (!expandedDone.count(phase) || isFolded(phase, true))
        return 28;
    db->check(id, phase, false);
    refresh();
    if (expandedDone.count(phase) || isFolded(phase, false))
        return 29;
    report << "completion folding OK" << std::endl;
    folded.insert(id);
    repaint();
    auto select = [&](Id row, WPARAM keys) { tap(panel, 115, panelRowBounds(row).top + 20, keys); };
    select(list[2].id, MK_CONTROL);
    select(id, MK_SHIFT);
    if (selected != std::set<Id>{id, list[1].id, list[2].id})
        return 30;
    select(list[1].id, MK_SHIFT);
    if (selected != std::set<Id>{list[1].id, list[2].id})
        return 31;
    select(list[4].id, MK_SHIFT | MK_CONTROL);
    if (selected != std::set<Id>{list[1].id, list[2].id, list[3].id, list[4].id})
        return 32;
    select(list[2].id, MK_CONTROL);
    select(list[4].id, MK_CONTROL);
    drag(list[3].id, id); // Drag from the last selected row into the folded first task.
    auto &steps = findTask(id)->steps;
    if (folded.count(id) || steps.size() != 6 || steps[4].id != list[1].id || steps[5].id != list[3].id)
        return 33;
    folded.insert(phase);
    repaint();
    select(first, MK_CONTROL);
    select(list[1].id, MK_SHIFT);
    if (selected != std::set<Id>{first, phase, list[1].id})
        return 34;
    drag(first, list[3].id, 60, 5); // Align with the last sibling's title, skipping hidden descendants.
    auto &after = findTask(id)->steps;
    if (after.size() != 6 || after[0].id != list[3].id || after[1].id != first ||
        after[2].id != phase || after[3].parent != phase || after[5].id != list[1].id ||
        after[1].parent != id || after[2].parent != id || after[5].parent != id)
        return 35;
    repaint();
    select(id, MK_SHIFT);
    if (selected != std::set<Id>{id, list[3].id, first})
        return 36;
    drag(first, phase); // No part of the selection may move into its own subtree.
    if (!findTask(id) || findTask(id)->steps[1].parent != id || selected.size() != 3)
        return 37;
    drag(first, list[2].id); // Dragging a selected child carries its selected parent once.
    auto dest = findTask(list[2].id);
    if (findTask(id) || !dest || dest->steps.size() != 7 || dest->steps[0].id != id ||
        dest->steps[1].parent != id || dest->steps[2].parent != id)
        return 38;
    report << "range selection and group drag OK" << std::endl;
    auto single = planDeletion({first});
    if (single.roots != Ids{first} || single.total != 1 ||
        single.details.find(L"确认仿真参数") == Text::npos ||
        single.details.find(dest->title) == Text::npos || !verifyDeletionDialog(single))
        return 39;
    auto batch = planDeletion({phase, children.front().id, list[4].id});
    if (batch.roots != Ids{phase, list[4].id} || batch.total != 4 ||
        batch.summary.find(L"已选 3 项") == Text::npos ||
        batch.details.find(children.back().title) == Text::npos ||
        batch.details.find(L"随同删除") == Text::npos || !verifyDeletionDialog(batch))
        return 40;
    db->eraseMany(batch.roots, batch.total);
    refresh();
    if (findTask(list[4].id) || findTask(list[2].id)->steps.size() != 4)
        return 41;
    report << "single and batch deletion dialogs OK" << std::endl;
    selected.clear();
    selectionAnchor = 0;
    folded.clear();
    // Open the archive and undo the most recently completed row through its icon.
    Id older = list[5].id, latest = list[6].id;
    db->complete(older, true);
    db->complete(latest, true);
    refresh();
    scroll = 100000;
    repaint();
    tap(panel, 115, 668);
    if (!showDone)
        return 51;
    scroll = 100000;
    repaint();
    auto newest = panelRowBounds(latest);
    if (newest.bottom > panelRowBounds(older).top || tip(371, newest.top + 23) != L"撤销完成")
        return 52;
    tap(panel, 371, newest.top + 23);
    if (findTask(latest)->done || !findTask(older)->done)
        return 53;
    showDone = false;
    scroll = 0;
    report << "newest completed row and undo OK" << std::endl;
    tasks.clear();
    repaint();
    if (!tip(140, 36).empty() || tip(371, 725) != L"设置")
        return 43;
    Task sample{};
    sample.id = 1;
    sample.created = now() - 75;
    sample.app = L"ChatGPT";
    sample.title = L"修改 DoSoon 界面 UI 风格";
    sample.image = true;
    sample.steps.push_back({2, 0, L"配色", sample.id});
    tasks.push_back(sample);
    for (int i = 0; i < 11; ++i) {
        Task done{};
        done.id = 3 + i;
        done.done = now();
        done.title = L"已完成的任务";
        tasks.push_back(done);
    }
    for (UINT sampleDpi : {96, 120, 144}) {
        snapshot(panel, 408, 760, L"sidebar-" + num(sampleDpi) + L".png", report, sampleDpi, false);
        if (tip(140, 36) != L"1 项待处理" || tip(371, 170) != L"完成" || tip(371, 725) != L"设置")
            return 44;
    }
    report << "sidebar badge, icons and layout at 100/125/150% OK" << std::endl;
    tasks.front().title = Text(240, L'W') + L".txt";
    repaint();
    if (panelRowBounds(1).bottom < 235)
        return 48;
    tasks.front().done = now();
    showDone = true;
    repaint();
    if (!tip(140, 36).empty() || tip(371, panelRowBounds(1).top + 23) != L"撤销完成")
        return 49;
    scroll = 100000;
    repaint();
    if (panelRowBounds(tasks.back().id).bottom > 696 || !tip(371, 703).empty() ||
        tip(371, 725) != L"设置" || tip(285, 36) != L"截图")
        return 50;
    showDone = false;
    scroll = 0;
    report << "long titles, completed rows and scroll boundaries OK" << std::endl;
    if (!verifyCapture(true))
        return 25;
    report << "capture editor OK" << std::endl;
    previewDialogs();
    report << "dialog previews, control hover and slider repaints OK" << std::endl;
    auto baseline = memory();
    crops(report);
    if (GetEnvironmentVariableW(L"DOSOON_COOLDOWN", nullptr, 0)) {
        pump(60);
        report << "baseline MiB " << baseline << " after 60 s MiB " << memory() << std::endl;
    }
    return 0;
}
