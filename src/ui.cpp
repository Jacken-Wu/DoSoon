#include "app.h"
namespace {
constexpr COLORREF ink = RGB(27, 48, 51), muted = RGB(92, 111, 116), green = RGB(0, 107, 92),
                   white = RGB(255, 255, 255), pale = RGB(226, 245, 238), line = RGB(227, 235, 234),
                   fog = RGB(246, 249, 248), orange = RGB(159, 83, 22);
enum Action {
    None,
    Title,
    Toggle,
    Done,
    Ask,
    Abort,
    Later,
    Group,
    Archive,
    Add,
    Close,
    All,
    Postpone,
    Details,
    More,
    Setup
};
struct Hit {
    RECT r{};
    Action action = None;
    Id task = 0, step = 0;
};
std::vector<Hit> rows, buttons;
Hit pressed, waiting;
int limit = 0;
Text progress(const Task &t) {
    return t.steps.empty() ? L"" : num(t.progress()) + L"/" + num(t.steps.size());
}
Text age(Id created) {
    auto d = now() - created;
    if (d < 60)
        return L"刚刚";
    if (d < 3600)
        return num(d / 60) + L" 分钟前";
    if (d < 86400)
        return num(d / 3600) + L" 小时前";
    return num(d / 86400) + L" 天前";
}
struct Canvas {
    HDC dc;
    int width, height;
    POINT mouse;
    std::vector<Hit> &hits;
    HFONT font[4]{};
    Id task = 0, step = 0;
    Canvas(HWND w, HDC dc, int width, int height)
        : dc(dc), width(width), height(height), hits(w == panel ? rows : buttons) {
        hits.clear();
        GetCursorPos(&mouse);
        ScreenToClient(w, &mouse);
        DPtoLP(dc, &mouse, 1);
        SetBkMode(dc, TRANSPARENT);
        int sizes[] = {13, 15, 16, 22};
        for (int i = 0; i < 4; i++)
            font[i] = CreateFontW(-sizes[i], 0, 0, 0, i > 1 ? 600 : 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                                  CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
    }
    ~Canvas() {
        for (auto f : font)
            DeleteObject(f);
    }
    void box(int x, int y, int a, int b, COLORREF color, int radius = 0) {
        auto brush = CreateSolidBrush(color);
        auto old = SelectObject(dc, brush);
        auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, x, y, x + a + 1, y + b + 1, radius, radius);
        SelectObject(dc, pen);
        SelectObject(dc, old);
        DeleteObject(brush);
    }
    void label(Text s, int x, int y, int a, int b, int f = 1, COLORREF color = ink,
               int align = DT_LEFT) {
        RECT r{x, y, x + a, y + b};
        SetTextColor(dc, color);
        auto old = SelectObject(dc, font[f]);
        DrawTextW(dc, s.c_str(), -1, &r,
                  align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(dc, old);
    }
    bool hit(Action action, int x, int y, int a, int b) {
        RECT r{x, y, x + a, y + b};
        hits.push_back({r, action, task, step});
        return PtInRect(&r, mouse) != 0;
    }
    void button(Text s, Action action, int x, int y, int a, int b, bool solid = false,
                bool subtle = false) {
        bool hot = hit(action, x, y, a, b);
        if (!subtle || hot)
            box(x, y, a, b, solid ? (hot ? RGB(0, 85, 72) : green) : (hot ? RGB(205, 237, 227) : pale),
                12);
        label(s, x, y, a, b, b >= 34 ? 1 : 0, solid ? white : green, DT_CENTER);
    }
    void reminder() {
        label(L"待会儿    ·    " + num(showing.size()) + L" 件事", 20, 10, width - 40, 32, 2, green);
        int y = 52;
        for (Id id : showing)
            if (auto t = findTask(id)) {
                box(20, y - 5, width - 40, 1, line);
                label(opt.privateCard ? L"有一件待处理事项" : t->title, 20, y, width - 86, 28, 2);
                if (!opt.privateCard) {
                    label(progress(*t), width - 66, y, 46, 28, 0, green, DT_RIGHT);
                    if (!t->next().empty()) {
                        label(L"下一步  ·  " + t->next(), 20, y + 28, width - 40, 23, 0, muted);
                        y += 25;
                    }
                }
                y += 40;
            }
        int half = (width - 48) / 2;
        button(L"查看全部", All, 18, height - 54, half, 36, true);
        button(L"稍后  " + num(opt.minutes) + L" 分钟", Postpone, 28 + half, height - 54, half, 36);
    }
    int row(const Task &t, int y, int group) {
        task = t.id;
        step = 0;
        bool open = !folded.count(task);
        bool expanded = open && !t.steps.empty();
        int h = 76 + (expanded ? int(t.steps.size()) * 36 + 4 : 0) + (confirm == task ? 40 : 0);
        if (y + h <= 72 || y >= height - 32)
            return y + h;
        if (selected.count(task))
            box(6, y, width - 12, h - 1, pale, 10);
        if (!t.steps.empty())
            button(open ? L"▾" : L"▸", Toggle, 8, y + 10, 28, 28, false, true);
        else
            box(19, y + 21, 7, 7, t.done ? green : line, 7);
        int end = width - (t.steps.empty() ? 90 : 133);
        auto hot = hit(Title, 38, y + 8, end - 38, 32);
        label(t.title, 38, y + 8, end - 38, 32, 2, hot ? green : t.done ? muted : ink);
        if (!t.steps.empty())
            label(progress(t), end, y + 8, 45, 32, 0, green, DT_CENTER);
        button(t.done ? L"撤销" : L"完成", Done, width - 76, y + 10, 58, 28);
        Text info = t.app + L" · " + age(t.created);
        if (group == 1)
            info = num((t.due - now() + 59) / 60) + L" 分钟后提醒";
        if (t.pending)
            info = L"正在整理 · " + t.app;
        if (t.failed)
            info = L"整理失败 · 右键重试";
        if (t.unclear)
            info = L"待确认 · " + t.app;
        int meta = width - 38 - (t.image ? 54 : 0) - (t.done ? 60 : 128);
        hit(Details, 38, y + 40, meta, 28);
        label(info, 38, y + 40, meta, 28, 0, t.failed || t.unclear ? orange : muted);
        if (t.image)
            button(L"原图", Details, 38 + meta, y + 40, 50, 28, false, true);
        if (!t.done)
            button(group == 1 ? L"恢复" : L"+" + num(opt.minutes) + L" 分", Later, width - 124, y + 40,
                   72, 28, false, true);
        button(L"•••", More, width - 50, y + 40, 32, 28, false, true);
        int sy = y + 74;
        if (confirm == task) {
            box(18, sy, width - 36, 36, RGB(255, 245, 228), 10);
            label(L"还有 " + num(t.steps.size() - t.progress()) + L" 步，全部完成？", 30, sy,
                  width - 174, 36, 0, orange);
            button(L"确认", Ask, width - 142, sy + 4, 56, 28, true);
            button(L"取消", Abort, width - 82, sy + 4, 56, 28, false, true);
            sy += 40;
        }
        if (expanded)
            for (auto &s : t.steps) {
                step = s.id;
                label(s.done ? L"✓" : L"·", 38, sy, 22, 32, 2, green, DT_CENTER);
                hit(Title, 64, sy, width - 148, 32);
                label(s.title, 64, sy, width - 148, 32, 1, s.done ? muted : ink);
                button(s.done ? L"撤销" : L"完成", Done, width - 76, sy + 2, 58, 28, false, true);
                sy += 36;
            }
        box(18, y + h - 1, width - 36, 1, line);
        return y + h;
    }
    void list() {
        std::vector<const Task *> groups[3];
        for (auto &t : tasks)
            groups[t.done ? 2 : t.later && t.due > now() ? 1 : 0].push_back(&t);
        auto &active = groups[0];
        std::stable_partition(active.begin(), active.end(), [](auto t) {
            return std::find(priority.begin(), priority.end(), t->id) != priority.end();
        });
        int y = 74 - scroll;
        int saved = SaveDC(dc);
        IntersectClipRect(dc, 0, 72, width, height - 32);
        for (int i = 0; i < 3; i++) {
            if (i) {
                task = step = 0;
                bool open = i == 1 ? showLater : showDone;
                if (y + 44 > 72 && y < height - 32) {
                    bool hot = hit(i == 1 ? Group : Archive, 0, y, width, 44);
                    box(1, y, width - 2, 43, hot ? pale : fog);
                    label(Text(open ? L"▾    " : L"▸    ") + (i == 1 ? L"稍后   " : L"已完成   ") +
                              num(groups[i].size()),
                          19, y, width - 38, 44, 1, muted);
                }
                y += 44;
                if (!open)
                    continue;
            } else if (active.empty()) {
                label(L"现在没有待处理的事", 10, y + 22, width - 20, 34, 2, ink, DT_CENTER);
                label(L"点击右上角 ＋ 记一件事", 10, y + 56, width - 20, 22, 0, muted, DT_CENTER);
                y += 110;
            }
            for (auto t : groups[i])
                y = row(*t, y, i);
        }
        RestoreDC(dc, saved);
        limit = std::max(0, y + scroll - height + 36);
        if (limit > 0) {
            int track = height - 116, thumb = std::max(20, track * track / (track + limit));
            box(width - 5, 78 + MulDiv(scroll, track - thumb, limit), 3, thumb, RGB(173, 198, 190), 3);
        }
        task = step = 0;
        box(0, 0, width, 72, white);
        box(0, 71, width, 1, line);
        label(L"待会儿", 20, 15, 96, 38, 3);
        label(L"待处理  " + num(active.size()), 110, 18, width - 235, 34, 1, green);
        button(L"＋", Add, width - 100, 18, 38, 36, true);
        button(L"×", Close, width - 54, 18, 36, 36, false, true);
        box(0, height - 32, width, 32, fog);
        label(selected.empty() ? L"右键管理步骤    Ctrl + 单击多选"
                               : L"已选 " + num(selected.size()) + L" 项    右键合并",
              18, height - 32, width - 100, 32, 0, muted);
        button(L"设置", Setup, width - 70, height - 30, 54, 28, false, true);
    }
};

void context(Hit h) {
    Modal guard;
    auto t = findTask(h.task);
    if (!t)
        return;
    HMENU menu = CreatePopupMenu();
    auto item = [&](int i, const wchar_t *s) { AppendMenuW(menu, MF_STRING, i, s); };
    item(1, L"查看原始记录");
    item(2, h.step ? L"编辑步骤" : L"编辑标题");
    item(3, L"添加步骤");
    if (h.step) {
        item(4, L"上移步骤");
        item(5, L"下移步骤");
        item(6, L"拆为独立任务");
        item(7, L"删除步骤");
    } else {
        if (t->failed && opt.cloud)
            item(8, L"重试截图整理");
        item(9, selected.count(h.task) ? L"取消选择" : L"选择以合并");
        if (selected.size() > 1 && selected.count(h.task))
            item(10, L"合并所选，使用此标题");
        item(11, L"删除任务");
    }
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(host);
    int action = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, host, nullptr);
    DestroyMenu(menu);
    PostMessage(host, WM_NULL, 0, 0);
    switch (action) {
    case 1:
        detail(*t);
        return;
    case 2:
        edit(h.task, h.step);
        return;
    case 3:
        edit(h.task, 0, true);
        return;
    case 4:
    case 5:
        db->moveStep(h.task, h.step, action == 4 ? -1 : 1);
        break;
    case 6:
        db->split(h.task, h.step);
        break;
    case 7:
        if (MessageBoxW(nullptr, L"删除这一步？", L"待会儿", MB_YESNO | MB_TOPMOST | MB_DEFBUTTON2) ==
            IDYES)
            db->removeStep(h.task, h.step);
        break;
    case 8:
        db->retry(h.task);
        break;
    case 9:
        if (!selected.erase(h.task))
            selected.insert(h.task);
        break;
    case 10: {
        Ids ids{h.task};
        for (auto id : selected)
            if (id != h.task)
                ids.push_back(id);
        db->merge(ids);
        selected.clear();
        folded.erase(h.task);
        break;
    }
    case 11:
        if (MessageBoxW(nullptr, L"删除任务及其步骤？未被其他任务使用的原图也将清理。", L"待会儿",
                        MB_YESNO | MB_TOPMOST | MB_DEFBUTTON2) == IDYES) {
            db->erase(h.task);
            selected.erase(h.task);
            cleanImages();
        }
        break;
    }
    refresh();
}
} // namespace
void paint(HWND w) {
    PAINTSTRUCT ps;
    HDC screenDC = BeginPaint(w, &ps);
    RECT r;
    GetClientRect(w, &r);
    try {
        render(w, screenDC, r, GetDpiForWindow(w));
    } catch (...) {
        EndPaint(w, &ps);
        throw;
    }
    EndPaint(w, &ps);
}
void render(HWND w, HDC screenDC, RECT r, UINT dpi) {
    auto dc = CreateCompatibleDC(screenDC);
    auto bmp = CreateCompatibleBitmap(screenDC, r.right, r.bottom);
    auto old = SelectObject(dc, bmp);
    int width = MulDiv(r.right, 96, dpi), height = MulDiv(r.bottom, 96, dpi);
    SetMapMode(dc, MM_ANISOTROPIC);
    SetWindowExtEx(dc, 96, 96, nullptr);
    SetViewportExtEx(dc, dpi, dpi, nullptr);
    Canvas c(w, dc, width, height);
    c.box(0, 0, width, height, w == toast ? green : white);
    if (w == panel) {
        c.list();
        if (scroll > limit) {
            scroll = limit;
            c.box(0, 0, width, height, white);
            rows.clear();
            c.list();
        }
    } else if (w == card)
        c.reminder();
    else
        c.label(L"✓   已记下", 0, 0, width, height, 2, white, DT_CENTER);
    if (w != toast) {
        RECT border{0, 0, width, height};
        auto b = CreateSolidBrush(line);
        FrameRect(dc, &border, b);
        DeleteObject(b);
    }
    SetMapMode(dc, MM_TEXT);
    BitBlt(screenDC, 0, 0, r.right, r.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
}
void titleClick() {
    KillTimer(host, TitleClick);
    auto h = waiting;
    waiting = {};
    if (!busy && visible(panel))
        if (auto t = findTask(h.task))
            detail(*t);
}
void click(HWND w, UINT message, POINT p) {
    auto &hits = w == panel ? rows : buttons;
    auto dpi = GetDpiForWindow(w);
    p = {MulDiv(p.x, 96, dpi), MulDiv(p.y, 96, dpi)};
    RECT r;
    GetClientRect(w, &r);
    Hit h;
    for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
        if (w == panel && it->task && (p.y < 72 || p.y >= MulDiv(r.bottom, 96, dpi) - 32))
            continue;
        if (PtInRect(&it->r, p)) {
            h = *it;
            break;
        }
    }
    if (message == WM_LBUTTONDOWN) {
        pressed = h;
        KillTimer(host, TitleClick);
        return;
    }
    if (message == WM_LBUTTONDBLCLK) {
        KillTimer(host, TitleClick);
        pressed = {};
        if (h.action == Title)
            edit(h.task, h.step);
        return;
    }
    if (message == WM_RBUTTONUP) {
        KillTimer(host, TitleClick);
        if (!h.task && w == panel && p.y >= 72 && p.y < MulDiv(r.bottom, 96, dpi) - 32) {
            for (auto &row : rows)
                if (row.task && p.y >= row.r.top && p.y < row.r.bottom) {
                    h = row;
                    break;
                }
        }
        if (h.task)
            context(h);
        return;
    }
    if (h.action != pressed.action || h.task != pressed.task || h.step != pressed.step)
        return;
    pressed = {};
    auto t = findTask(h.task);
    if (h.task && !t)
        return;
    if (t && (GetKeyState(VK_CONTROL) & 0x8000)) {
        if (!selected.erase(t->id))
            selected.insert(t->id);
        redraw(panel);
        return;
    }
    switch (h.action) {
    case Title:
        waiting = h;
        SetTimer(host, TitleClick, GetDoubleClickTime(), nullptr);
        return;
    case Toggle:
        if (!folded.erase(h.task))
            folded.insert(h.task);
        break;
    case Later:
        db->defer({h.task}, t->later && t->due > now() ? 0 : now() + 60 * opt.minutes);
        break;
    case Done:
        if (h.step) {
            for (auto &s : t->steps)
                if (s.id == h.step)
                    db->check(h.task, h.step, !s.done);
        } else if (!t->done && !t->next().empty()) {
            confirm = t->id;
            redraw(panel);
            return;
        } else
            db->complete(h.task, !t->done);
        break;
    case Ask:
        if (confirm == h.task)
            db->complete(h.task, true);
        break;
    case Abort:
        break;
    case Details:
        detail(*t);
        return;
    case More:
        context(h);
        return;
    case Group:
        showLater = !showLater;
        break;
    case Archive:
        showDone = !showDone;
        break;
    case Add:
        edit();
        return;
    case Setup:
        settings();
        return;
    case Close:
        closePanel();
        return;
    case All:
        priority = showing;
        hideCard();
        openPanel(true);
        return;
    case Postpone:
        db->defer(showing, now() + 60 * opt.minutes);
        hideCard();
        break;
    default:
        selected.clear();
        break;
    }
    confirm = 0;
    if ((h.action == Done || h.action == Ask) && opt.days == 0)
        cleanImages();
    refresh();
}
