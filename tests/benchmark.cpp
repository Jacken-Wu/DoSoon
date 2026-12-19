#include "app.h"
#include <chrono>
#include <fstream>
#include <psapi.h>
#include <iomanip>
bool testCrop(HDC frame, const Text &path, int width, int height);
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
void snapshot(HWND w, int width, int height, const Text &name, std::ofstream &report) {
    UINT dpi = 144;
    RECT r{0, 0, scale(width, dpi), scale(height, dpi)};
    HDC dc = GetDC(nullptr), out = CreateCompatibleDC(dc);
    auto frame = CreateCompatibleBitmap(dc, r.right, r.bottom);
    auto old = SelectObject(out, frame);
    std::vector<double> times;
    for (int i = 0; i < 100; ++i) {
        auto t = Clock::now();
        if (w == panel)
            tasks = db->list(now());
        render(w, out, r, dpi);
        GdiFlush();
        times.push_back(elapsed(t) * 1000);
    }
    std::sort(times.begin(), times.end());
    report << "render p95 ms " << times[94] << " private MiB " << memory() << std::endl;
    SelectObject(out, old);
    {
        const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
        Gdiplus::Bitmap b(frame, nullptr);
        if (b.Save(name.c_str(), &png, nullptr) != Gdiplus::Ok)
            throw std::runtime_error("render");
    }
    DeleteObject(frame);
    DeleteDC(out);
    ReleaseDC(nullptr, dc);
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
    snapshot(card, 360, 261, L"reminder.png", report);
    // Exercise the actual hit targets. The render above used 144 dpi, so pass physical points.
    auto tap = [](HWND w, int x, int y, WPARAM keys = 0) {
        auto dpi = GetDpiForWindow(w);
        POINT p{scale(x, dpi), scale(y, dpi)};
        click(w, WM_LBUTTONDOWN, p, keys);
        click(w, WM_LBUTTONUP, p, keys);
    };
    tap(panel, 350, 94);
    if (confirm != 1 || findTask(1)->done)
        return 4;
    tap(panel, 22, 94);
    if (!folded.count(1) || findTask(1)->done)
        return 5;
    tap(card, 255, 223);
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
    auto drag = [&](int fromY, int toY, int toX = 115) {
        RECT bounds{};
        GetClientRect(panel, &bounds);
        auto dc = GetDC(panel);
        render(panel, dc, bounds, panelDpi);
        ReleaseDC(panel, dc);
        POINT from{scale(115, panelDpi), scale(fromY, panelDpi)};
        POINT to{scale(toX, panelDpi), scale(toY, panelDpi)};
        click(panel, WM_LBUTTONDOWN, from);
        click(panel, WM_MOUSEMOVE, to);
        click(panel, WM_LBUTTONUP, to);
    };
    // A root over a third-level row can join the second level by moving left.
    drag(333, 245, 57);
    if (findTask(list[1].id) || findTask(id)->steps.back().id != list[1].id ||
        findTask(id)->steps.back().depth != 1)
        return 20;
    drag(333, 260, 76);
    if (findTask(id)->steps[3].id != list[1].id || findTask(id)->steps[3].depth != 2)
        return 21;
    drag(290, 245, 38);
    if (tasks[1].id != list[1].id || findTask(id)->steps.size() != 4)
        return 22;
    drag(199, 350); // Move the entire phase into the next task.
    if (findTask(id)->steps.size() != 1 || findTask(list[1].id)->steps.size() != 3)
        return 17;
    drag(275, 80); // Lift the phase above the original task.
    if (tasks.front().id != phase || tasks.front().steps.size() != 2)
        return 18;
    drag(90, 155); // Cannot drop a task inside itself.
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
    auto repaint = [&] {
        RECT bounds{};
        GetClientRect(panel, &bounds);
        auto dc = GetDC(panel);
        render(panel, dc, bounds, panelDpi);
        ReleaseDC(panel, dc);
    };
    repaint();
    tap(panel, 41, 199);
    if (!expandedDone.count(phase) || isFolded(phase, true))
        return 28;
    db->check(id, phase, false);
    refresh();
    if (expandedDone.count(phase) || isFolded(phase, false))
        return 29;
    report << "completion folding OK" << std::endl;
    folded.insert(id);
    repaint();
    tap(panel, 115, 244, MK_CONTROL);
    tap(panel, 115, 94, MK_SHIFT);
    if (selected != std::set<Id>{id, list[1].id, list[2].id})
        return 30;
    tap(panel, 115, 169, MK_SHIFT);
    if (selected != std::set<Id>{list[1].id, list[2].id})
        return 31;
    tap(panel, 115, 394, MK_SHIFT | MK_CONTROL);
    if (selected != std::set<Id>{list[1].id, list[2].id, list[3].id, list[4].id})
        return 32;
    tap(panel, 115, 244, MK_CONTROL);
    tap(panel, 115, 394, MK_CONTROL);
    drag(319, 105); // Drag from the last selected row into the folded first task.
    auto &steps = findTask(id)->steps;
    if (folded.count(id) || steps.size() != 6 || steps[4].id != list[1].id || steps[5].id != list[3].id)
        return 33;
    folded.insert(phase);
    repaint();
    tap(panel, 115, 164, MK_CONTROL);
    tap(panel, 115, 235, MK_SHIFT);
    if (selected != std::set<Id>{first, phase, list[1].id})
        return 34;
    drag(164, 286, 57); // Align with the last sibling's title, skipping the hidden descendants.
    auto &after = findTask(id)->steps;
    if (after.size() != 6 || after[0].id != list[3].id || after[1].id != first ||
        after[2].id != phase || after[3].parent != phase || after[5].id != list[1].id ||
        after[1].parent != id || after[2].parent != id || after[5].parent != id)
        return 35;
    repaint();
    tap(panel, 115, 94, MK_SHIFT);
    if (selected != std::set<Id>{id, list[3].id, first})
        return 36;
    drag(199, 235); // No part of the selection may move into its own subtree.
    if (!findTask(id) || findTask(id)->steps[1].parent != id || selected.size() != 3)
        return 37;
    drag(199, 335); // Dragging a selected child carries its selected parent once.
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
    if (!verifyCapture(true))
        return 25;
    report << "capture editor OK" << std::endl;
    auto baseline = memory();
    crops(report);
    if (GetEnvironmentVariableW(L"DOSOON_COOLDOWN", nullptr, 0)) {
        pump(60);
        report << "baseline MiB " << baseline << " after 60 s MiB " << memory() << std::endl;
    }
    return 0;
}
