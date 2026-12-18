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
    db->addStep(id, L"确认仿真参数");
    db->addStep(id, L"发送修改后的模型");
    db->check(id, 1, true);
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
    showing = {1, 2, 3};
    auto panelDpi = GetDpiForWindow(panel);
    SetWindowPos(panel, nullptr, 0, 0, scale(408, panelDpi), scale(760, panelDpi),
                 SWP_NOACTIVATE | SWP_NOZORDER);
    snapshot(panel, 408, 760, L"sidebar.png", report);
    snapshot(card, 360, 261, L"reminder.png", report);
    // Exercise the actual hit targets. The render above used 144 dpi, so pass physical points.
    auto tap = [](HWND w, int x, int y) {
        auto dpi = GetDpiForWindow(w);
        POINT p{scale(x, dpi), scale(y, dpi)};
        click(w, WM_LBUTTONDOWN, p);
        click(w, WM_LBUTTONUP, p);
    };
    tap(panel, 350, 94);
    if (confirm != 1 || findTask(1)->done)
        return 4;
    tap(panel, 22, 94);
    if (!folded.count(1) || findTask(1)->done)
        return 5;
    tap(card, 255, 223);
    if (!findTask(1)->later || !findTask(2)->later || !findTask(3)->later || findTask(9)->later)
        return 6;
    report << "button tests OK" << std::endl;
    auto baseline = memory();
    crops(report);
    if (GetEnvironmentVariableW(L"DOSOON_COOLDOWN", nullptr, 0)) {
        pump(60);
        report << "baseline MiB " << baseline << " after 60 s MiB " << memory() << std::endl;
    }
    return 0;
}
