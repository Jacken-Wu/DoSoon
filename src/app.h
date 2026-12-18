#pragma once
#include "resource.h"
#include "store.h"
#include "cloud.h"
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wtsapi32.h>
#include <shellscalingapi.h>
#include <memory>
#include <set>
#include <thread>
#include <filesystem>

inline HINSTANCE instance;
inline HICON appIcon, smallIcon;
inline HWND host, panel, card, toast, overlay, previous;
inline Text folder;
inline std::unique_ptr<Store> db;
inline std::vector<Task> tasks;
inline Ids showing, priority;
inline bool locked = false, paused = false, busy = false, capturing = false, entered = false;
inline int scroll = 0;
inline std::set<Id> folded, selected;
inline Id confirm = 0;
inline bool showLater = false, showDone = false;
inline std::atomic<unsigned> generation{0};
inline std::vector<MONITORINFOEXW> screens;
inline constexpr WORD mods = (HOTKEYF_CONTROL | HOTKEYF_ALT) << 8;
struct Options {
    WORD hot[2] = {mods | 'S', mods | 'D'};
    bool registered[2] = {};
    int monitor = 0, minutes = 5, days = 7;
    bool left = false, remind = true, sound = false, privateCard = false, cloud = false, repeat = true;
    Provider provider;
    Text exclusions;
};
inline Options opt;
inline bool visible(HWND w) {
    return IsWindowVisible(w) != FALSE;
}
inline Task *findTask(Id id) {
    for (auto &t : tasks)
        if (t.id == id)
            return &t;
    return nullptr;
}
inline MONITORINFOEXW screen() {
    return screens.at(opt.monitor);
}
inline int scale(int x, UINT dpi) {
    return MulDiv(x, dpi, 96);
}
inline void redraw(HWND w) {
    InvalidateRect(w, nullptr, FALSE);
}
inline bool inside(HWND w) {
    POINT p;
    RECT r;
    GetCursorPos(&p);
    GetWindowRect(w, &r);
    return PtInRect(&r, p) != 0;
}
inline void error(const wchar_t *msg) {
    MessageBoxW(nullptr, msg, L"待会儿 · DoSoon", MB_ICONERROR | MB_TOPMOST);
}
struct Modal {
    bool last = busy;
    Modal() { busy = true; }
    ~Modal() { busy = last; }
};
enum { Tray = WM_APP + 1, Saved, CloudDone, Refresh, Start, OpenList };
enum { Edge = 1, Due, Timeout, ToastEnd, Cleanup, CloudWake, TitleClick };
void loadOptions();
void settings();
bool verifySettings();
void edit(Id task = 0, Id step = 0, bool add = false);
void detail(const Task &t);
bool annotate(Text &note, bool upload);
void capture();
LRESULT overlayProc(HWND w, UINT msg, WPARAM wp, LPARAM lp);
void saveResult(LPARAM lp);
bool saving();
Text sourceApp();
void restore();
void refresh();
void position(HWND w, int width, int height, int offset = 0);
void openPanel(bool fromCard = false);
void closePanel();
void hideCard();
void feedback();
void cleanImages();
bool removeFile(const Source &src);
void paint(HWND w);
void render(HWND w, HDC dc, RECT r, UINT dpi);
int benchmark();
void click(HWND w, UINT message, POINT p);
void titleClick();
void trayMenu();
void command(int id);
void registerKeys();
void enumerate();
void startCloud();
