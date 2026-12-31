#include <winrt/base.h>
#include "app.h"

#pragma comment(                                                                                        \
    linker,                                                                                             \
    "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
namespace {
UINT recreated = RegisterWindowMessageW(L"TaskbarCreated");
NOTIFYICONDATAW icon{};
Id earliest = 0;
ULONGLONG hovered = 0, leftAt = 0, lastTick = 0;
DWORD remaining = 0;
bool cloudBusy = false, wasDown = false, wasEscape = false;
bool measuring = false;
bool openedByEdge = false, waitForLeave = false, timerTest = false;
constexpr auto startup = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr auto className = L"DoSoon.Native.1";
constexpr auto toastClass = L"DoSoon.Toast.1";

// Explorer can keep showing the old icon when a build replaces the same EXE.
// Notify just this file and its image-list entry, without clearing other icons.
void refreshFileIcon() {
    wchar_t path[MAX_PATH]{};
    auto n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!n || n >= MAX_PATH)
        return;
    // Our EXE's only icon group is at index zero. SHGFI_ICONLOCATION can
    // return an empty filename even when the system image index is valid.
    SHFILEINFOW image{};
    if (SHGetFileInfoW(path, 0, &image, sizeof(image), SHGFI_SYSICONINDEX) && image.iIcon > 0)
        SHUpdateImageW(path, 0, 0, image.iIcon);
    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, path, nullptr);
}

void updateTray(DWORD mode) {
    int n = 0;
    for (auto &t : tasks)
        if (!t.done)
            n++;
    auto tip = L"DoSoon · " + num(n) + L" 件未完成" + (paused ? L" · 已暂停" : L"");
    wcscpy_s(icon.szTip, tip.c_str());
    Shell_NotifyIconW(mode, &icon);
}
bool fullScreen(int monitor) {
    auto w = GetForegroundWindow();
    if (!w || w == GetDesktopWindow() || w == GetShellWindow() || w == overlay)
        return false;
    wchar_t name[64]{};
    GetClassNameW(w, name, 64);
    if (!wcscmp(name, L"WorkerW") || !wcscmp(name, L"Progman"))
        return false;
    auto r = screens[monitor].rcMonitor;
    RECT f{};
    RECT client{};
    if (!GetClientRect(w, &client))
        return false;
    MapWindowPoints(w, nullptr, reinterpret_cast<POINT *>(&client), 2);
    return GetWindowRect(w, &f) && f.left <= r.left && f.top <= r.top && f.right >= r.right &&
           f.bottom >= r.bottom && client.left <= r.left && client.top <= r.top &&
           client.right >= r.right && client.bottom >= r.bottom;
}
void wake(int id, Id seconds) {
    SetTimer(host, id, UINT(std::clamp<Id>(seconds * 1000, 50, 3600000)), nullptr);
}
void arm() {
    KillTimer(host, Due);
    if (locked || paused)
        return;
    Id at = now(), next = 0;
    for (auto &t : tasks)
        if (!t.done && t.due && (opt.remind || t.later && t.due > at)) {
            Id due = std::max(earliest, t.due);
            if (!next || next > due)
                next = due;
        }
    if (next)
        wake(Due, next - at);
}
bool editingSettings() {
    return settingsWindow && !IsIconic(settingsWindow);
}
void due() {
    KillTimer(host, Due);
    if (locked || paused)
        return;
    if (busy || capturing || editingSettings() || fullScreen(opt.popup.monitor) ||
        visible(card) || visible(panel)) {
        if (visible(panel))
            redraw(panel);
        wake(Due, 1);
        return;
    }
    if (!opt.remind) {
        arm();
        return;
    }
    LASTINPUTINFO li{sizeof(li)};
    GetLastInputInfo(&li);
    auto at = now();
    auto batch = schedule(tasks, at, (GetTickCount() - li.dwTime) / 1000, earliest, opt.repeat);
    if (batch.ids.empty()) {
        if (batch.wake)
            wake(Due, batch.wake - at);
        return;
    }
    Id next = opt.repeat ? at + 300 : 0;
    db->shown(batch.ids, next);
    showing = batch.ids;
    for (auto id : showing)
        if (auto t = findTask(id)) {
            t->due = next;
            t->seen = at;
            t->later = false;
        }
    remaining = 10000;
    lastTick = GetTickCount64();
    if (timerTest) {
        PostQuitMessage(showing.size() == 1 && db->list(at).at(0).due == at + 300 ? 0 : 11);
        return;
    }
    ShowWindow(toast, SW_HIDE);
    position(card, 360, reminderHeight());
    if (opt.sound && !playReminder(opt.tone) && opt.tone)
        playReminder(nullptr);
    SetTimer(host, Timeout, 100, nullptr);
}
bool down(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}
bool inEdgeBand(POINT p, RECT r, bool left) {
    auto pad = (r.bottom - r.top) / 10;
    return p.x >= r.left && p.x < r.right && (left ? p.x - r.left < 4 : r.right - p.x <= 4) &&
           p.y >= r.top + pad && p.y < r.bottom - pad;
}
void edge() {
    if (locked || capturing || busy || ((paused || editingSettings()) && !visible(panel)))
        return;
    auto tick = GetTickCount64();
    bool dragging = down(VK_LBUTTON) || down(VK_RBUTTON) || down(VK_MBUTTON);
    bool esc = down(VK_ESCAPE);
    if (GetCapture() == panel) {
        if (esc || !dragging)
            cancelDrag();
        else
            dragTick();
        wasEscape = esc;
        leftAt = 0;
        return;
    }
    auto r = screen().rcMonitor;
    POINT p{};
    if (!GetCursorPos(&p))
        return;
    bool edgeHit = inEdgeBand(p, r, opt.left());
    if (!edgeHit)
        waitForLeave = false;
    if (visible(panel)) {
        if (inside(panel) || (openedByEdge && edgeHit && !dragging)) {
            entered = true;
            leftAt = 0;
        } else if ((dragging && !wasDown) || (entered && leftAt && tick - leftAt >= 400))
            closePanel();
        else if (entered && !leftAt)
            leftAt = tick;
        if (esc && !wasEscape)
            closePanel();
    } else if (!paused && !dragging && !visible(card)) {
        bool hit = edgeHit && !waitForLeave;
        if (hit) {
            POINT outside{opt.left() ? r.left - 1 : r.right, p.y};
            hit = !MonitorFromPoint(outside, MONITOR_DEFAULTTONULL) && !fullScreen(opt.sidebar.monitor);
        }
        if (!hit)
            hovered = 0;
        else if (!hovered)
            hovered = tick;
        else if (tick - hovered >= 100) {
            hovered = 0;
            if (!measuring) {
                openPanel();
                openedByEdge = true;
                entered = true;
            }
        }
    } else
        hovered = 0;
    wasDown = dragging;
    wasEscape = esc;
}
bool autoRun() {
    DWORD cb = 0;
    return RegGetValueW(HKEY_CURRENT_USER, startup, L"DoSoon", RRF_RT_REG_SZ, nullptr, nullptr, &cb) ==
           ERROR_SUCCESS;
}
void toggleStartup() {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, startup, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) {
        error(L"无法访问开机启动设置。");
        return;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    Text value = L"\"" + Text(path) + L"\"";
    auto rc = autoRun() ? RegDeleteValueW(k, L"DoSoon")
                        : RegSetValueExW(k, L"DoSoon", 0, REG_SZ, (BYTE *)value.c_str(),
                                         DWORD(2 * (value.size() + 1)));
    RegCloseKey(k);
    if (rc != ERROR_SUCCESS)
        error(L"开机启动设置未保存。");
}
void timer(UINT_PTR id) {
    switch (id) {
    case Edge:
        edge();
        break;
    case Due:
        due();
        break;
    case Timeout: {
        auto tick = GetTickCount64();
        auto elapsed = tick - lastTick;
        lastTick = tick;
        if (!inside(card) && !busy) {
            if (elapsed >= remaining)
                hideCard();
            else
                remaining -= DWORD(elapsed);
        }
        break;
    }
    case ToastEnd:
        ShowWindow(toast, SW_HIDE);
        KillTimer(host, ToastEnd);
        break;
    case Cleanup:
        if (!busy) {
            cleanImages();
            refresh();
        }
        break;
    case CloudWake:
        KillTimer(host, CloudWake);
        startCloud();
        break;
    case TitleClick:
        titleClick();
        break;
    }
}
LRESULT dispatch(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (w == overlay && overlay)
        return overlayProc(w, msg, wp, lp);
    if (w == host && host) {
        if (msg == recreated) {
            updateTray(NIM_ADD);
            return 0;
        }
        switch (msg) {
        case Tray:
            if (!busy && !capturing) {
                if (lp == WM_RBUTTONUP)
                    trayMenu();
                else if (lp == WM_LBUTTONDBLCLK)
                    settings();
            }
            return 0;
        case WM_HOTKEY:
            if (!busy && !capturing)
                command(int(wp));
            return 0;
        case WM_TIMER:
            timer(wp);
            return 0;
        case Saved:
            saveResult(lp);
            return 0;
        case CloudDone: {
            if (busy || visible(panel) || capturing || visible(card)) {
                // Apply results only after the user finishes interacting with existing rows.
                SetTimer(host, CloudWake, 500, nullptr);
                SetPropW(host, L"Result", reinterpret_cast<HANDLE>(lp));
                return 0;
            }
            std::unique_ptr<Result> result(reinterpret_cast<Result *>(lp));
            cloudBusy = false;
            if (opt.cloud && !excluded(result->job.app, opt.exclusions)) {
                if (result->success)
                    db->resolve(result->job, result->plans);
                else
                    db->fail(result->job, result->temporary);
            }
            refresh();
            return 0;
        }
        case WM_DISPLAYCHANGE:
            if (capturing)
                SendMessage(overlay, WM_KEYDOWN, VK_ESCAPE, 0);
            closePanel();
            hideCard();
            enumerate();
            if (settingsWindow)
                SendMessage(settingsWindow, DisplaysChanged, 0, 0);
            return 0;
        case WM_TIMECHANGE:
        case WM_POWERBROADCAST:
            arm();
            return TRUE;
        case WM_WTSSESSION_CHANGE:
            if (wp == WTS_SESSION_LOCK) {
                locked = true;
                closePanel();
                hideCard();
                KillTimer(host, Edge);
                KillTimer(host, Due);
                if (capturing)
                    SendMessage(overlay, WM_KEYDOWN, VK_ESCAPE, 0);
            } else if (wp == WTS_SESSION_UNLOCK) {
                locked = false;
                SetTimer(host, Edge, 50, nullptr);
                refresh();
            }
            return 0;
        case WM_CLOSE:
            if (!busy)
                command(8);
            return 0;
        case OpenList:
            if (!busy && !capturing)
                openPanel();
            return 0;
        case Refresh:
            refresh();
            return 0;
        }
    }
    if (w == panel || w == card || w == toast) {
        switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return TRUE;
        case WM_PAINT:
            paint(w);
            return 0;
        case WM_CLOSE:
            if (w == panel)
                closePanel();
            else if (w == card)
                hideCard();
            return 0;
        case WM_MOUSEMOVE: {
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (w != toast) {
                TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, w, 0};
                TrackMouseEvent(&t);
                if (w == panel) {
                    entered = true;
                    click(w, msg, point, wp);
                }
                updateHover(w, point);
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
        case WM_CANCELMODE:
            if (w == panel)
                cancelDrag();
            return 0;
        case WM_MOUSELEAVE:
            if (w == panel)
                hidePanelTip();
            if (w != toast)
                updateHover(w, {-1, -1});
            return 0;
        case WM_MOVE:
        case WM_SHOWWINDOW:
            if (w != toast) {
                POINT p{-1, -1};
                if (visible(w) && GetCursorPos(&p))
                    ScreenToClient(w, &p);
                updateHover(w, p);
            }
            if (w == panel)
                hidePanelTip();
            break;
        case WM_RBUTTONDOWN:
            if (w == panel)
                hidePanelTip();
            break;
        case WM_MOUSEWHEEL:
            if (w == panel) {
                hidePanelTip();
                scroll = std::max(0, scroll - GET_WHEEL_DELTA_WPARAM(wp) * 72 / WHEEL_DELTA);
                redraw(w);
            }
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONUP:
            if (!busy && w != toast)
                click(w, msg, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, wp);
            return 0;
        }
    }
    return DefWindowProc(w, msg, wp, lp);
}
LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    try {
        return dispatch(w, msg, wp, lp);
    } catch (...) {
        Modal guard;
        error(L"操作未能完成，请检查数据目录权限与磁盘空间。");
        return 0;
    }
}
HWND window(DWORD extra, const wchar_t *type = className) {
    auto w = CreateWindowExW(WS_EX_TOOLWINDOW | extra, type, L"DoSoon", WS_POPUP, 0, 0, 0,
                             0, nullptr, nullptr, instance, nullptr);
    if (!w)
        throw std::runtime_error("window");
    return w;
}
} // namespace

void enumerate() {
    screens.clear();
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR m, HDC, LPRECT, LPARAM) -> BOOL {
            MONITORINFOEXW s{};
            s.cbSize = sizeof(s);
            if (GetMonitorInfoW(m, &s))
                screens.push_back(s);
            return TRUE;
        },
        0);
    opt.sidebar.monitor = 0;
    auto device = db->get(L"display");
    for (int i = 0; i < int(screens.size()); ++i) {
        auto &r = screens[i].rcMonitor;
        auto best = screen().rcMonitor;
        if (device == screens[i].szDevice) {
            opt.sidebar.monitor = i;
            break;
        }
        if (opt.left() ? r.left < best.left : r.right > best.right)
            opt.sidebar.monitor = i;
    }
    opt.popup.monitor = opt.sidebar.monitor;
    auto popupDevice = db->get(L"popupDisplay");
    for (int i = 0; i < int(screens.size()); ++i)
        if (popupDevice == screens[i].szDevice)
            opt.popup.monitor = i;
}
void position(HWND w, int width, int height) {
    auto &place = w == panel ? opt.sidebar : opt.popup;
    auto r = screens[place.monitor].rcWork;
    UINT dx = 96, dy = 96;
    GetDpiForMonitor(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dx, &dy);
    auto pos = windowBounds(r, width, height, dx, place, w == panel);
    int b = pos.bottom - pos.top;
    if (w == toast && visible(card)) {
        RECT bounds{};
        GetWindowRect(card, &bounds);
        int gap = scale(12, dy);
        if (bounds.top - gap - b >= r.top)
            pos.top = bounds.top - gap - b;
        else if (bounds.bottom + gap + b <= r.bottom)
            pos.top = bounds.bottom + gap;
        else
            return;
    }
    SetWindowPos(w, HWND_TOPMOST, pos.left, pos.top, pos.right - pos.left, b,
                 SWP_SHOWWINDOW | SWP_NOACTIVATE);
    redraw(w);
    UpdateWindow(w);
}
void openPanel(bool fromCard) {
    if (locked)
        return;
    if (!visible(panel))
        openedByEdge = false;
    scrollTarget = fromCard && !showing.empty() ? showing.front() : 0;
    expandedDone.clear();
    hideCard();
    entered = false;
    leftAt = 0;
    scroll = 0;
    confirm = 0;
    tasks = db->list(now());
    position(panel, 408, 760);
    entered = inside(panel);
}
void closePanel() {
    if (!visible(panel))
        return;
    KillTimer(host, TitleClick);
    cancelDrag();
    ShowWindow(panel, SW_HIDE);
    waitForLeave = true;
    if (openedByEdge && opt.repeat && opt.remind) {
        db->restartAfterHover(now());
        tasks = db->list(now());
    }
    openedByEdge = false;
    selected.clear();
    selectionAnchor = 0;
    hovered = leftAt = 0;
    confirm = 0;
    arm();
}
void hideCard() {
    if (!visible(card))
        return;
    KillTimer(host, Timeout);
    if (opt.sound)
        stopReminder();
    ShowWindow(card, SW_HIDE);
    showing.clear();
    earliest = now() + 30;
    arm();
}
void feedback() {
    if (!locked && !capturing) {
        position(toast, 140, 48);
        SetTimer(host, ToastEnd, 1200, nullptr);
    }
}
bool removeFile(const Source &s) {
    // Only the application's own PNG files are eligible for local retention cleanup.
    auto path = std::filesystem::path(s.file);
    if (folder.empty() || path.extension() != L".png" ||
        path != std::filesystem::path(folder) / path.filename())
        return false;
    if (!DeleteFileW(s.file.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
        return false;
    db->forget(s.id);
    return true;
}
void cleanImages() {
    for (auto &s : db->expired(now() - opt.days * 86400LL))
        removeFile(s);
}
void startCloud() {
    if (auto ptr = RemovePropW(host, L"Result")) {
        PostMessage(host, CloudDone, 0, reinterpret_cast<LPARAM>(ptr));
        return;
    }
    if (!opt.cloud || cloudBusy)
        return;
    auto j = db->job();
    if (!j.task)
        return;
    if (excluded(j.app, opt.exclusions)) {
        db->fail(j, false);
        PostMessage(host, Refresh, 0, 0);
        return;
    }
    if (j.after > now()) {
        wake(CloudWake, j.after - now());
        return;
    }
    auto ticket = generation.load();
    std::thread([j, ticket, provider = opt.provider] {
        auto result = new Result(request(j, provider, generation, ticket));
        if (!PostMessage(host, CloudDone, 0, reinterpret_cast<LPARAM>(result)))
            delete result;
    }).detach();
    cloudBusy = true;
}
void refresh() {
    hidePanelTip();
    db->syncReminders(opt.repeat, now());
    tasks = db->list(now());
    // Manual choices apply only while the node stays in the same completion state.
    auto syncFold = [](Id id, Id done) { (done ? folded : expandedDone).erase(id); };
    for (auto &t : tasks) {
        syncFold(t.id, t.done);
        for (auto &s : t.steps)
            syncFold(s.id, s.done);
    }
    updateTray(NIM_MODIFY);
    if (visible(panel))
        redraw(panel);
    arm();
    startCloud();
}
void registerKeys() {
    for (int i = 0; i < 2; ++i)
        UnregisterHotKey(host, i + 1);
    for (int i = 0; i < 2; ++i) {
        auto key = opt.hot[i];
        int modsKey = HIBYTE(key);
        int flags = MOD_NOREPEAT | ((modsKey & HOTKEYF_SHIFT) ? MOD_SHIFT : 0) |
                    ((modsKey & HOTKEYF_CONTROL) ? MOD_CONTROL : 0) |
                    ((modsKey & HOTKEYF_ALT) ? MOD_ALT : 0);
        opt.registered[i] = LOBYTE(key) && RegisterHotKey(host, i + 1, flags, LOBYTE(key));
    }
}
void command(int id) {
    switch (id) {
    case 1:
        capture();
        break;
    case 2:
        edit();
        break;
    case 3:
        openPanel();
        break;
    case 4:
        paused = !paused;
        if (paused) {
            closePanel();
            hideCard();
        }
        refresh();
        break;
    case 5:
        settings();
        break;
    case 6:
        toggleStartup();
        break;
    case 8:
        if (saving()) {
            error(L"正在保存截图，请稍后再退出。");
            return;
        }
        if (settingsWindow && MessageBoxW(settingsWindow, L"退出会放弃尚未保存的设置。确定退出？",
                                          L"DoSoon", MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
            return;
        ++generation;
        PostQuitMessage(0);
        break;
    }
}
static HMENU makeTrayMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, 0, 5, L"设置");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, 0, 3, L"打开清单");
    AppendMenuW(menu, 0, 1, L"框选截图");
    AppendMenuW(menu, 0, 2, L"速记一行");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, paused ? MF_CHECKED : 0, 4, L"暂停边缘触发与提醒");
    AppendMenuW(menu, autoRun() ? MF_CHECKED : 0, 6, L"开机启动");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, 0, 8, L"退出");
    return menu;
}
void trayMenu() {
    int id;
    {
        Modal guard;
        HMENU menu = makeTrayMenu();
        auto old = GetForegroundWindow();
        SetForegroundWindow(host);
        POINT p;
        GetCursorPos(&p);
        id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_BOTTOMALIGN,
                            p.x, p.y, 0, host, nullptr);
        DestroyMenu(menu);
        PostMessage(host, WM_NULL, 0, 0);
        if (old)
            SetForegroundWindow(old);
    }
    command(id);
}
int WINAPI wWinMain(HINSTANCE h, HINSTANCE, PWSTR args, int) {
    instance = h;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (wcscmp(args, L"--refresh-icon") == 0) {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        refreshFileIcon();
        return 0;
    }
    bool bench = wcscmp(args, L"--benchmark") == 0 || wcscmp(args, L"--preview") == 0;
    timerTest = wcscmp(args, L"--reminder-test") == 0;
    bool smoke = timerTest || bench || wcscmp(args, L"--smoke-test") == 0;
    HANDLE mutex = nullptr;
    if (!smoke) {
        mutex = CreateMutexW(nullptr, FALSE, L"Local\\DoSoon.1");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            auto w = FindWindowW(className, L"DoSoon.Host");
            if (w)
                PostMessage(w, OpenList, 0, 0);
            return 0;
        }
    }
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    INITCOMMONCONTROLSEX init{sizeof(init), ICC_STANDARD_CLASSES | ICC_HOTKEY_CLASS | ICC_BAR_CLASSES};
    InitCommonControlsEx(&init);
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartupInput gdiplus;
    Gdiplus::GdiplusStartup(&token, &gdiplus, nullptr);
    int result = 0;
    try {
        if (smoke)
            db = std::make_unique<Store>(L":memory:");
        else {
            PWSTR local = nullptr;
            if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
                throw std::runtime_error("local");
            folder = Text(local) + L"\\DoSoon\\";
            CoTaskMemFree(local);
            std::filesystem::create_directories(folder);
            db = std::make_unique<Store>(folder + L"DoSoon.db");
        }
        loadOptions();
        enumerate();
        if (FAILED(LoadIconMetric(h, MAKEINTRESOURCE(IDI_DOSOON), LIM_LARGE, &appIcon)) ||
            FAILED(LoadIconMetric(h, MAKEINTRESOURCE(IDI_DOSOON), LIM_SMALL, &smallIcon)))
            throw std::runtime_error("icon");
        WNDCLASSW wc{};
        wc.hIcon = appIcon;
        wc.hInstance = h;
        wc.lpszClassName = className;
        wc.lpfnWndProc = proc;
        wc.style = CS_DBLCLKS | CS_DROPSHADOW;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        wc.style = 0;
        wc.lpszClassName = toastClass;
        RegisterClassW(&wc);
        host = window(0);
        SetWindowTextW(host, smoke ? L"DoSoon.Test" : L"DoSoon.Host");
        panel = window(WS_EX_NOACTIVATE);
        card = window(WS_EX_NOACTIVATE);
        toast = window(WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, toastClass);
        overlay = window(0);
        SetWindowLongPtr(overlay, GWL_STYLE, GetWindowLongPtr(overlay, GWL_STYLE) | WS_CLIPCHILDREN);
        if (timerTest) {
            // Use the actual timer and message pump, but suppress presentation and persistent data.
            db->save({0, now() - 60, L"测试", L"五分钟提醒", L""}, false);
            db->restartAfterHover(now());
            tasks = db->list(now());
            auto start = GetTickCount64();
            arm();
            SetTimer(host, 77, 315000, nullptr);
            MSG msg{};
            while (GetMessage(&msg, nullptr, 0, 0) > 0) {
                if (msg.message == WM_TIMER && msg.wParam == 77) {
                    result = 12;
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            auto elapsed = GetTickCount64() - start;
            if (!result)
                result = (msg.wParam || elapsed < 298000 || elapsed > 310000) ? 13 : 0;
        } else if (bench) {
            measuring = true;
            if (wcscmp(args, L"--preview") == 0)
                SetEnvironmentVariableW(L"DOSOON_PREVIEW", L"1");
            SetTimer(host, Edge, 50, nullptr);
            result = benchmark();
        } else if (smoke) {
            for (int i = 0; i < 100; i++)
                db->save({0, now(), L"速记", L"测试 " + num(i), L""}, false);
            tasks = db->list(now());
            showing = {1, 2, 3};
            for (auto w : {panel, card, toast}) {
                SetWindowPos(w, nullptr, 0, 0, 408, 640, SWP_NOACTIVATE | SWP_NOZORDER);
                SendMessage(w, WM_PAINT, 0, 0);
            }
            RECT testRect{-1600, -100, 0, 900};
            if (!inEdgeBand({-4, 0}, testRect, false) || inEdgeBand({-5, 0}, testRect, false) ||
                !inEdgeBand({-1600, 799}, testRect, true) || inEdgeBand({-1600, 800}, testRect, true))
                result = 7;
            auto placed = [&](Anchor where, int x, int y) {
                auto pos = windowBounds(testRect, 360, 200, 144, {where, 0, {0, 0, 0, 0}}, false);
                return pos.left == x && pos.top == y && pos.right == x + 540 && pos.bottom == y + 300;
            };
            if (!placed(Anchor::TopLeft, -1600, -100) || !placed(Anchor::TopRight, -540, -100) ||
                !placed(Anchor::BottomLeft, -1600, 600) || !placed(Anchor::BottomRight, -540, 600) ||
                !placed(Anchor::TopCenter, -1070, -100) || !placed(Anchor::BottomCenter, -1070, 600) ||
                !placed(Anchor::Left, -1600, 250) || !placed(Anchor::Right, -540, 250))
                result = 9;
            auto inset = windowBounds(testRect, 408, 760, 144, {Anchor::Right, 0, {20, 40, 0, 64}}, true);
            auto large = windowBounds({0, 0, 640, 480}, 360, 311, 144,
                                      {Anchor::BottomLeft, 0, {0, 400, 400, 0}}, false);
            if (inset.top != -70 || inset.right != -96 || inset.bottom != 840 ||
                large.right != 640 || large.top != 0 || large.left != 100)
                result = 10;
            SendMessage(host, Tray, 0, WM_LBUTTONUP);
            if (visible(panel) || settingsWindow)
                result = 14;
            HMENU menu = makeTrayMenu();
            const UINT expected[] = {5, 0, 3, 1, 2, 0, 4, 6, 0, 8};
            wchar_t first[32]{};
            GetMenuStringW(menu, 0, first, 32, MF_BYPOSITION);
            if (GetMenuItemCount(menu) != int(std::size(expected)) || wcscmp(first, L"设置"))
                result = 15;
            for (int i = 0; i < int(std::size(expected)); ++i) {
                if (expected[i] ? GetMenuItemID(menu, i) != expected[i]
                                : !(GetMenuState(menu, i, MF_BYPOSITION) & MF_SEPARATOR))
                    result = 15;
            }
            DestroyMenu(menu);
            for (int sound : {IDW_REMINDER, IDW_COMPLETE}) {
                auto wave = FindResourceW(h, MAKEINTRESOURCEW(sound), L"WAVE");
                if (!wave || SizeofResource(h, wave) <= 44)
                    result = 16;
            }
            if (!verifySettings())
                result = 8;
            if (!verifyCapture(false))
                result = 25;
            for (int i : {101, 102, 103, IDD_PROMPT}) {
                auto dialog = CreateDialogW(h, MAKEINTRESOURCE(i), nullptr, nullptr);
                if (!dialog || !GetDlgItem(dialog, IDOK))
                    result = 2;
                if (i == 102 && (!GetDlgItem(dialog, 11) || !GetDlgItem(dialog, 12)))
                    result = 3;
                if (!(GetWindowLongPtr(dialog, GWL_EXSTYLE) & WS_EX_APPWINDOW) ||
                    !(GetWindowLongPtr(dialog, GWL_STYLE) & WS_MINIMIZEBOX) ||
                    (i == 102 && !GetDlgItem(dialog, 27)))
                    result = 5;
                if (dialog)
                    DestroyWindow(dialog);
            }
        } else {
            icon.cbSize = sizeof(icon);
            icon.hWnd = host;
            icon.uID = 1;
            icon.uFlags = NIF_MESSAGE | NIF_TIP | NIF_ICON;
            icon.uCallbackMessage = Tray;
            icon.hIcon = smallIcon;
            updateTray(NIM_ADD);
            WTSRegisterSessionNotification(host, NOTIFY_FOR_THIS_SESSION);
            registerKeys();
            SetTimer(host, Edge, 50, nullptr);
            SetTimer(host, Cleanup, 3600000, nullptr);
            cleanImages();
            refresh();
            if (db->get(L"provider").empty() || !opt.registered[0] || !opt.registered[1])
                settings();
            MSG msg;
            while (GetMessage(&msg, nullptr, 0, 0) > 0) {
                if (settingsWindow && IsDialogMessage(settingsWindow, &msg))
                    continue;
                TranslateMessage(&msg);
                DispatchMessage(&msg);
            }
            if (settingsWindow)
                DestroyWindow(settingsWindow);
            WTSUnRegisterSessionNotification(host);
            Shell_NotifyIconW(NIM_DELETE, &icon);
        }
        for (auto w : {overlay, panel, card, toast, host})
            DestroyWindow(w);
        UnregisterClassW(toastClass, h);
        UnregisterClassW(className, h);
    } catch (...) {
        if (!smoke)
            error(L"DoSoon 启动失败。请检查本地数据目录、数据库权限和可用空间。");
        result = 1;
    }
    if (smallIcon)
        DestroyIcon(smallIcon);
    if (appIcon)
        DestroyIcon(appIcon);
    stopReminder();
    db.reset();
    Gdiplus::GdiplusShutdown(token);
    if (mutex)
        CloseHandle(mutex);
    return result;
}
