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
    Archive,
    AddText,
    AddScreenshot,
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
    Id id() const { return step ? step : task; }
};
struct Band {
    Id id, parent;
    int top, bottom, x, depth;
    bool done, pending;
};
struct Landing {
    Id id = 0;
    Drop where = Drop::Inside;
    int x = 0, y = 0, bottom = 0;
    Text hint = L"移到目标行  ·  Esc 取消";
};
std::vector<Band> bands;
std::vector<Hit> rows, buttons;
Hit pressed, waiting;
WPARAM selectionKeys = 0;
int limit = 0;
bool dragging = false;
POINT start{}, pointer{};
constexpr int indent = 19, firstTitle = 38;
void selectNode(Id id, WPARAM keys) {
    if (keys & MK_SHIFT) {
        auto find = [](Id node) {
            return std::find_if(bands.begin(), bands.end(), [node](auto &b) { return b.id == node; });
        };
        auto first = find(selectionAnchor), last = find(id);
        if (last == bands.end())
            return;
        if (first == bands.end()) {
            selectionAnchor = id;
            first = last;
        }
        if (first > last)
            std::swap(first, last);
        if (!(keys & MK_CONTROL))
            selected.clear();
        for (; first <= last; ++first)
            selected.insert(first->id);
    } else {
        if (!selected.erase(id))
            selected.insert(id);
        selectionAnchor = id;
    }
    redraw(panel);
}
struct Branches {
    std::vector<Band> roots;
    std::set<Id> carried;
};
Branches moving;
Branches branches(Id origin) {
    Branches result;
    bool group = selected.count(origin) != 0;
    int depth = -1;
    // Bands include off-screen rows but omit descendants of collapsed nodes.
    for (auto &b : bands) {
        if (depth < 0 || b.depth <= depth) {
            depth = -1;
            if (group ? !selected.count(b.id) : b.id != origin)
                continue;
            result.roots.push_back(b);
            depth = b.depth;
        }
        result.carried.insert(b.id);
    }
    return result;
}
Landing landing(int height) {
    Landing result;
    if (pointer.y < 72 || pointer.y >= height - 32 || moving.roots.empty())
        return result;
    for (auto it = bands.begin(); it != bands.end(); ++it) {
        int end = it + 1 == bands.end() ? it->bottom + 3 : std::min(it->bottom + 3, (it + 1)->top);
        if (pointer.y < it->top || pointer.y >= end)
            continue;
        // In the indentation gutter, select the nearest title column. A shallower
        // insertion belongs after the whole ancestor branch, never between its children.
        int column = std::max(0, int(pointer.x) - firstTitle + indent / 2) / indent;
        int edge = std::min(18, (it->bottom - it->top) / 4);
        auto where = pointer.y < it->top + edge ? Drop::Before
                     : pointer.y >= it->bottom - edge ? Drop::After : Drop::Inside;
        if (column < it->depth && column < 7) {
            while (it != bands.begin() && it->depth > column)
                --it;
            where = Drop::After;
        } else if (column == it->depth && where == Drop::Inside && column <= 7) {
            where = pointer.y < (it->top + it->bottom) / 2 ? Drop::Before : Drop::After;
        }
        auto &b = *it;
        if (moving.carried.count(b.id)) {
            result.hint = L"不能拖到自身或其子任务上";
            return result;
        }
        Id parent = where == Drop::Inside ? b.id : b.parent;
        for (auto &from : moving.roots) {
            if (where != Drop::Inside && b.done != from.done &&
                ((!parent && !from.parent) || (from.done && where == Drop::Before) ||
                 (!from.done && where == Drop::After))) {
                result.hint = L"请在相同完成状态的任务之间排序";
                return result;
            }
            if (from.parent != parent && (from.pending || (where == Drop::Inside && b.pending))) {
                result.hint = L"请先完成截图整理或编辑标题";
                return result;
            }
        }
        int y = b.top;
        if (where == Drop::After) {
            y = b.bottom;
            for (auto next = it + 1; next != bands.end() && next->depth > b.depth; ++next)
                y = next->bottom;
        }
        int level = b.depth + (where == Drop::Inside ? 2 : 1);
        Text hint = L"第 " + num(level) + L" 层  ·  ";
        hint += where == Drop::Inside ? L"放入该项" : where == Drop::Before ? L"插在前面" : L"排在分支后";
        hint += moving.roots.size() > 1 ? L"  ·  移动 " + num(moving.roots.size()) + L" 个分支"
                                        : L"  ·  左右调整层级";
        return {b.id, where, b.x, y, b.bottom, hint};
    }
    return result;
}
Text progress(const Task &t) {
    return t.steps.empty() ? L"" : num(t.progress()) + L"/" + num(t.leaves());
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
    HFONT font[6]{};
    Id task = 0, step = 0;
    Canvas(HWND w, HDC dc, int width, int height)
        : dc(dc), width(width), height(height), hits(w == panel ? rows : buttons) {
        hits.clear();
        GetCursorPos(&mouse);
        ScreenToClient(w, &mouse);
        DPtoLP(dc, &mouse, 1);
        SetBkMode(dc, TRANSPARENT);
        int sizes[] = {13, 15, 16, 22, 15, 16};
        for (size_t i = 0; i < std::size(sizes); ++i)
            font[i] = CreateFontW(-sizes[i], 0, 0, 0, i == 2 || i == 3 || i == 5 ? 600 : 400,
                                  0, 0, i >= 4, DEFAULT_CHARSET, 0, 0,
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
    // Measure and paint the same runs, including long filenames without spaces.
    int wrapped(const Text &s, int x, int y, int span, int f, COLORREF color, bool draw) {
        auto old = SelectObject(dc, font[f]);
        TEXTMETRICW tm{};
        GetTextMetricsW(dc, &tm);
        int lineHeight = tm.tmHeight + 3, h = 0;
        SetTextColor(dc, color);
        for (size_t at = 0; at < s.size();) {
            int fit = 0, left = int(s.size() - at);
            SIZE extent{};
            GetTextExtentExPointW(dc, s.data() + at, left, span - 3, &fit, nullptr, &extent);
            fit = std::max(1, fit);
            if (fit < left) {
                if (IS_HIGH_SURROGATE(s[at + fit - 1]))
                    fit = std::max(1, fit - 1);
                else if (iswalnum(s[at + fit]) && s[at + fit] < 128) {
                    int cut = fit;
                    while (cut > fit / 2 && s[at + cut - 1] != L' ')
                        --cut;
                    if (cut > fit / 2)
                        fit = cut;
                }
            }
            if (draw && y + h + lineHeight > 72 && y + h < height - 32)
                TextOutW(dc, x, y + h, s.data() + at, fit);
            h += lineHeight;
            at += fit;
        }
        SelectObject(dc, old);
        return h;
    }
    int node(const Task &t, const Step *s, int y) {
        task = t.id;
        step = s ? s->id : 0;
        Id id = s ? step : task;
        int depth = s ? s->depth : 0;
        bool branch = s ? s->branch : !t.steps.empty();
        bool done = (s ? s->done : t.done) != 0;
        int x = firstTitle - 30 + std::min(depth, 7) * indent;
        int end = width - 86 - (!s && branch ? 48 : 0);
        auto &title = s ? s->title : t.title;
        int f = (s ? 1 : 2) + (done ? 3 : 0);
        int span = std::max(40, end - x - 30);
        int textHeight = wrapped(title, x + 30, y, span, f, ink, false);
        int head = std::max(s ? 36 : 40, textHeight + 14);
        int h = head + (s ? 0 : 32);
        bands.push_back({id, s ? s->parent : 0, y, y + h, x, depth, done, !s && (t.pending || t.failed)});
        if (y + h > 72 && y < height - 32) {
            RECT bounds{6, y, width - 9, y + h};
            bool hot = !dragging && PtInRect(&bounds, mouse);
            bool highlighted = dragging ? moving.carried.count(id) != 0 : selected.count(id) != 0;
            if (done || hot || highlighted) {
                auto fill = hot ? RGB(219, 242, 235) : highlighted ? pale : RGB(240, 243, 246);
                box(6, y + 1, width - 15, h - 2, fill, 10);
            }
            if (hot || highlighted)
                box(6, y + 6, 3, h - 12, green, 3);
            if (depth > 7)
                label(L"第 " + num(depth + 1) + L" 层", x - 78, y + 4, 62, 28, 0, muted, DT_RIGHT);
            if (s)
                box(x - 7, y, 1, h, line);
            if (branch)
                button(isFolded(id, done) ? L"▸" : L"▾", Toggle, x, y + 5, 28, 28, false, true);
            else if (s || done)
                label(done ? L"✓" : L"·", x, y + 3, 28, 30, 2, green, DT_CENTER);
            else
                box(x + 11, y + 17, 7, 7, line, 7);
            hit(Title, x + 29, y, end - x - 29, head);
            wrapped(title, x + 30, y + (head - textHeight) / 2, span, f,
                    done ? RGB(96, 112, 128) : hot ? green : ink, true);
            if (!s && branch)
                label(progress(t), end, y + 5, 48, 30, 0, green, DT_CENTER);
            button(done ? L"撤销" : L"完成", Done, width - 76, y + 5, 58, 28, false, !!s);
            if (!s) {
                Text info = t.app + L" · " + age(t.created);
                if (t.pending)
                    info = L"正在整理 · " + t.app;
                else if (t.failed)
                    info = L"整理失败 · 右键重试";
                else if (t.unclear)
                    info = L"待确认 · " + t.app;
                else if (t.later && t.due > now())
                    info += L" · " + num((t.due - now() + 59) / 60) + L" 分钟后提醒";
                int meta = width - 96 - (t.image ? 56 : 0);
                hit(Details, 38, y + head, meta, 28);
                label(info, 38, y + head, meta, 28, 0, t.failed || t.unclear ? orange : muted);
                if (t.image)
                    button(L"原图", Details, 38 + meta, y + head, 50, 28, false, true);
                button(L"•••", More, width - 50, y + head, 32, 28, false, true);
            }
        }
        y += h;
        if (!s && confirm == task) {
            box(18, y, width - 36, 36, RGB(255, 245, 228), 10);
            label(L"还有 " + num(t.leaves() - t.progress()) + L" 步，全部完成？", 30, y,
                  width - 174, 36, 0, orange);
            button(L"确认", Ask, width - 142, y + 4, 56, 28, true);
            button(L"取消", Abort, width - 82, y + 4, 56, 28, false, true);
            y += 40;
        }
        return y;
    }
    int row(const Task &t, int y) {
        y = node(t, nullptr, y);
        if (!isFolded(task, t.done != 0)) {
            int hidden = 0;
            for (auto &s : t.steps) {
                if (hidden && s.depth > hidden)
                    continue;
                y = node(t, &s, y);
                hidden = s.branch && isFolded(s.id, s.done != 0) ? s.depth : 0;
            }
        }
        if (y >= 72 && y < height - 32)
            box(18, y, width - 36, 1, line);
        return y + 3;
    }
    void list() {
        bands.clear();
        int y = 74 - scroll;
        int saved = SaveDC(dc);
        IntersectClipRect(dc, 0, 72, width, height - 32);
        int active = 0;
        for (auto &t : tasks)
            if (!t.done) {
                y = row(t, y);
                ++active;
            }
        if (!active) {
            label(L"现在没有待处理的事", 10, y + 22, width - 20, 34, 2, ink, DT_CENTER);
            label(L"点击右上角「截图」或「文本」添加任务", 10, y + 56, width - 20, 22, 0, muted, DT_CENTER);
            y += 110;
        }
        task = step = 0;
        if (y + 44 > 72 && y < height - 32) {
            bool hot = hit(Archive, 0, y, width, 44);
            box(1, y, width - 2, 43, hot ? pale : fog);
            label(Text(showDone ? L"▾    " : L"▸    ") + L"已完成   " + num(tasks.size() - active),
                  19, y, width - 38, 44, 1, muted);
        }
        y += 44;
        if (showDone)
            for (auto &t : tasks)
                if (t.done)
                    y = row(t, y);
        // Collapsing or deleting a branch must not leave invisible items selected.
        if (!selected.empty() || selectionAnchor) {
            std::set<Id> visibleSelection;
            bool foundAnchor = false;
            for (auto &b : bands) {
                if (selected.count(b.id))
                    visibleSelection.insert(b.id);
                foundAnchor |= b.id == selectionAnchor;
            }
            selected.swap(visibleSelection);
            if (!foundAnchor)
                selectionAnchor = 0;
        }
        auto drop = dragging && pointer.x >= 0 && pointer.x < width ? landing(height) : Landing{};
        if (drop.id) {
            if (drop.where == Drop::Inside) {
                auto brush = CreateSolidBrush(green);
                RECT outline{drop.x, drop.y, width - 10, drop.bottom};
                FrameRect(dc, &outline, brush);
                InflateRect(&outline, -1, -1);
                FrameRect(dc, &outline, brush);
                DeleteObject(brush);
            } else {
                int bar = std::clamp(drop.y, 74, std::max(74, height - 35));
                box(drop.x, bar - 1, width - drop.x - 12, 3, green);
                box(drop.x, bar - 3, 7, 7, green, 7);
            }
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
        label(L"待处理  " + num(active), 105, 18, width - 295, 34, 1, green);
        button(L"截图", AddScreenshot, width - 185, 18, 58, 36, true);
        button(L"文本", AddText, width - 119, 18, 58, 36);
        button(L"×", Close, width - 54, 18, 36, 36, false, true);
        box(0, height - 32, width, 32, fog);
        label(dragging ? drop.hint : selected.empty() ? L"拖动排序或分层    Ctrl 多选    Shift 连选"
                               : L"已选 " + num(selected.size()) + L" 项    拖动所选项一起移动",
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
    auto group = branches(h.id());
    bool batchDelete = selected.size() > 1 && selected.count(h.id());
    auto item = [&](int i, const wchar_t *s) { AppendMenuW(menu, MF_STRING, i, s); };
    item(1, L"查看原始记录");
    item(2, h.step ? L"编辑步骤" : L"编辑标题");
    item(3, L"添加子任务");
    item(4, L"同级上移");
    item(5, L"同级下移");
    if (h.step) {
        item(6, L"拆为独立任务");
    } else {
        if (t->failed && opt.cloud)
            item(8, L"重试截图整理");
        item(9, selected.count(h.task) ? L"取消选择" : L"选择以合并");
        if (group.roots.size() > 1 &&
            std::all_of(group.roots.begin(), group.roots.end(), [](auto &b) { return !b.parent; }))
            item(10, L"合并所选，使用此标题");
    }
    Text deleteLabel = batchDelete ? L"删除所选 " + num(selected.size()) + L" 项…"
                                   : h.step ? L"删除步骤…" : L"删除任务…";
    item(7, deleteLabel.c_str());
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(host);
    int action = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, host, nullptr);
    DestroyMenu(menu);
    PostMessage(host, WM_NULL, 0, 0);
    switch (action) {
    case 1:
        detail(*t, h.step);
        return;
    case 2:
        edit(h.task, h.step);
        return;
    case 3:
        edit(h.task, h.step, true);
        return;
    case 4:
    case 5:
        db->moveStep(h.task, h.step, action == 4 ? -1 : 1);
        break;
    case 6:
        db->split(h.task, h.step);
        break;
    case 7: {
        auto plan = planDeletion(batchDelete ? selected : std::set<Id>{h.id()});
        if (!confirmDeletion(plan))
            return;
        db->eraseMany(plan.roots, plan.total);
        if (selected.count(h.id())) {
            selected.clear();
            selectionAnchor = 0;
        }
        confirm = 0;
        cleanImages();
        break;
    }
    case 8:
        db->retry(h.task);
        break;
    case 9:
        selectNode(h.task, MK_CONTROL);
        break;
    case 10: {
        Ids ids{h.task};
        for (auto &b : group.roots)
            if (b.id != h.task)
                ids.push_back(b.id);
        db->merge(ids);
        selected.clear();
        selectionAnchor = 0;
        folded.erase(h.task);
        break;
    }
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
        int previousScroll = scroll;
        if (scrollTarget) {
            for (auto &band : bands)
                if (band.id == scrollTarget)
                    scroll += band.top - 74;
            scrollTarget = 0;
        }
        scroll = std::clamp(scroll, 0, limit);
        if (scroll != previousScroll) {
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
            detail(*t, h.step);
}
void cancelDrag() {
    pressed = {};
    dragging = false;
    moving = {};
    if (GetCapture() == panel)
        ReleaseCapture();
    redraw(panel);
}
void dragTick() {
    if (!dragging)
        return;
    RECT r{};
    GetClientRect(panel, &r);
    int height = MulDiv(r.bottom, 96, GetDpiForWindow(panel));
    int delta = pointer.y < 98 ? -16 : pointer.y > height - 58 ? 16 : 0;
    if (delta) {
        scroll = std::clamp(scroll + delta, 0, limit);
        redraw(panel);
    }
}
void click(HWND w, UINT message, POINT p, WPARAM keys) {
    auto &hits = w == panel ? rows : buttons;
    auto dpi = GetDpiForWindow(w);
    p = {MulDiv(p.x, 96, dpi), MulDiv(p.y, 96, dpi)};
    RECT r;
    GetClientRect(w, &r);
    if (w == panel && GetCapture() == panel) {
        pointer = p;
        int height = MulDiv(r.bottom, 96, dpi);
        bool insideList = p.x >= 0 && p.x < MulDiv(r.right, 96, dpi);
        if (message == WM_MOUSEMOVE) {
            if (!dragging && (abs(p.x - start.x) >= 5 || abs(p.y - start.y) >= 5)) {
                dragging = true;
                moving = branches(pressed.id());
            }
            if (dragging)
                SetCursor(LoadCursor(nullptr, insideList && landing(height).id ? IDC_SIZEALL : IDC_NO));
            redraw(panel);
            return;
        }
        auto origin = pressed;
        bool wasDrag = dragging;
        Landing drop;
        if (dragging && insideList)
            drop = landing(height);
        Ids sources;
        if (drop.id)
            for (auto &b : moving.roots)
                sources.push_back(b.id);
        cancelDrag();
        if (message != WM_LBUTTONUP)
            return;
        if (wasDrag) {
            if (drop.id && db->moveMany(sources, drop.id, drop.where)) {
                if (drop.where == Drop::Inside)
                    folded.erase(drop.id);
                if (!selected.count(origin.id()))
                    selected.clear();
                selectionAnchor = origin.id();
                confirm = 0;
                refresh();
            }
            return;
        }
        pressed = origin;
    }
    Hit h;
    for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
        if (w == panel && it->task && (p.y < 72 || p.y >= MulDiv(r.bottom, 96, dpi) - 32))
            continue;
        if (PtInRect(&it->r, p)) {
            h = *it;
            break;
        }
    }
    // Windows may classify a quick press after Ctrl/Shift selection as a double click.
    bool selecting = (keys & (MK_CONTROL | MK_SHIFT)) || (h.action == Title && selected.count(h.id()));
    if (message == WM_LBUTTONDOWN || (message == WM_LBUTTONDBLCLK && selecting)) {
        pressed = h;
        selectionKeys = w == panel ? keys & (MK_CONTROL | MK_SHIFT) : 0;
        if (w == panel && h.action == Title) {
            start = pointer = p;
            SetCapture(panel);
        }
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
    if (t && selectionKeys) {
        selectNode(h.id(), selectionKeys);
        return;
    }
    bool completed = false;
    switch (h.action) {
    case Title:
        selected.clear();
        selectionAnchor = h.id();
        redraw(panel);
        waiting = h;
        SetTimer(host, TitleClick, GetDoubleClickTime(), nullptr);
        return;
    case Toggle: {
        bool done = h.step ? std::any_of(t->steps.begin(), t->steps.end(),
                                         [&](auto &s) { return s.id == h.step && s.done; })
                           : t->done != 0;
        auto &overrides = done ? expandedDone : folded;
        if (!overrides.erase(h.id()))
            overrides.insert(h.id());
        break;
    }
    case Done:
        if (h.step) {
            for (auto &s : t->steps)
                if (s.id == h.step) {
                    db->check(h.task, h.step, !s.done);
                    completed = !s.done;
                    break;
                }
        } else if (!t->done && !t->next().empty()) {
            confirm = t->id;
            redraw(panel);
            return;
        } else {
            db->complete(h.task, !t->done);
            completed = !t->done;
        }
        break;
    case Ask:
        if (confirm == h.task) {
            db->complete(h.task, true);
            completed = true;
        }
        break;
    case Abort:
        break;
    case Details:
        detail(*t);
        return;
    case More:
        context(h);
        return;
    case Archive:
        showDone = !showDone;
        break;
    case AddScreenshot:
        capture();
        return;
    case AddText:
        edit();
        return;
    case Setup:
        settings();
        return;
    case Close:
        closePanel();
        return;
    case All:
        openPanel(true);
        return;
    case Postpone:
        db->defer(showing, now() + 60 * opt.minutes);
        hideCard();
        break;
    default:
        selected.clear();
        selectionAnchor = 0;
        break;
    }
    confirm = 0;
    if (completed) {
        playCompletion();
        if (opt.days == 0)
            cleanImages();
    }
    refresh();
}
