#pragma once
#include "resource.h"
#include "store.h"
#include "sound.h"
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
#include <array>
#include <set>
#include <thread>
#include <filesystem>

inline HINSTANCE instance;
inline HICON appIcon, smallIcon;
inline HWND settingsWindow, host, panel, card, toast, overlay, previous;
inline Text folder;
inline std::unique_ptr<Store> db;
inline std::vector<Task> tasks;
inline Ids showing;
inline bool locked = false, paused = false, busy = false, capturing = false, entered = false;
inline int scroll = 0;
inline Id scrollTarget = 0;
inline std::set<Id> folded, expandedDone, selected;
inline Id selectionAnchor = 0;
inline bool isFolded(Id id, bool done) {
    return done ? !expandedDone.count(id) : folded.count(id) != 0;
}
inline Id confirm = 0;
inline bool showDone = false;
inline std::atomic<unsigned> generation{0};
inline std::vector<MONITORINFOEXW> screens;
inline constexpr WORD mods = (HOTKEYF_CONTROL | HOTKEYF_ALT) << 8;
// Values 0–5 are persisted. Legacy value 6 followed the sidebar.
enum class Anchor { TopLeft, TopRight, BottomLeft, BottomRight, TopCenter, BottomCenter, Left = 7, Right };
struct Placement {
    Anchor anchor;
    int monitor = 0;
    std::array<int, 4> margins{28, 28, 28, 28}; // top, bottom, left, right
};
inline constexpr int maxMargin = 400;
RECT windowBounds(RECT work, int width, int height, UINT dpi, const Placement &place, bool sidebar);
struct PositionEditor {
    Placement popup{Anchor::BottomRight}, sidebar{Anchor::Right};
    int page = 0;
    bool syncing = false;
    Text popupDevice, sidebarDevice;
    Placement &current() { return page == 2 ? sidebar : popup; }
    void init(HWND w);
    bool handle(HWND w, UINT msg, WPARAM wp, LPARAM lp);
};
struct Options {
    Placement popup{Anchor::BottomRight}, sidebar{Anchor::Right};
    bool left() const { return sidebar.anchor == Anchor::Left; }
    WORD hot[2] = {mods | 'S', mods | 'D'};
    bool registered[2] = {};
    int minutes = 5, days = 7;
    bool remind = true, sound = false, privateCard = false, cloud = false, repeat = true;
    TonePtr tone;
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
    return screens.at(opt.sidebar.monitor);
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
    MessageBoxW(nullptr, msg, L"DoSoon", MB_ICONERROR | MB_TOPMOST);
}
struct Modal {
    bool last = busy;
    Modal() { busy = true; }
    ~Modal() { busy = last; }
};
enum { Tray = WM_APP + 1, Saved, CloudDone, Refresh, Start, OpenList, DisplaysChanged };
enum { Edge = 1, Due, Timeout, ToastEnd, Cleanup, CloudWake, TitleClick };
void loadOptions();
void settings();
bool verifySettings();
void previewDialogs();
void snapshotDialog(HWND w, const wchar_t *name);
void checkSliderRepaints(HWND dialog);
bool verifyTargets(HWND view, PositionEditor &editor);
void edit(Id task = 0, Id step = 0, bool add = false);
void detail(const Task &t, Id step = 0);
struct DeletePlan {
    Ids roots;
    size_t total = 0;
    Text summary, details;
};
DeletePlan planDeletion(const std::set<Id> &ids);
bool confirmDeletion(const DeletePlan &plan);
bool verifyDeletionDialog(const DeletePlan &plan);
bool verifyCapture(bool preview);
void capture();
LRESULT overlayProc(HWND w, UINT msg, WPARAM wp, LPARAM lp);
void saveResult(LPARAM lp);
bool saving();
Text sourceApp();
void restore();
void refresh();
void position(HWND w, int width, int height);
void openPanel(bool fromCard = false);
void closePanel();
void hideCard();
void feedback();
int reminderHeight();
void cleanImages();
bool removeFile(const Source &src);
void paint(HWND w);
void updateHover(HWND w, POINT client);
void render(HWND w, HDC dc, RECT r, UINT dpi);
int benchmark();
void click(HWND w, UINT message, POINT p, WPARAM keys = 0);
Text panelTipAt(POINT p, RECT *bounds = nullptr);
void hidePanelTip();
void cancelDrag();
void dragTick();
void titleClick();
void trayMenu();
void command(int id);
void registerKeys();
void enumerate();
void startCloud();
