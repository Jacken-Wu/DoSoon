#include "app.h"
#include "panel_icons.h"
#include "panel_tips.h"
#include <cmath>
namespace {
using panelart::Icon;
constexpr COLORREF gray(int value) {
    return RGB(value, value, value);
}
constexpr COLORREF ink = gray(21), muted = gray(112), white = gray(255), line = gray(228);
constexpr int headerHeight = 72, footerHeight = 64, listTop = headerHeight + 2;
constexpr int indent = 18, firstTitle = 42, rowGap = 6;
PanelTips tips;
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
    Setup,
    Count
};
struct Hit {
    RECT r{};
    Action action = None;
    Id task = 0, step = 0;
    Text tip;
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
POINT panelMouse{-1, -1}, cardMouse{-1, -1};
bool inList(int y, int height) {
    return y >= headerHeight && y < height - footerHeight;
}
Hit hitAt(HWND w, POINT p, int height) {
    const auto &hits = w == panel ? rows : buttons;
    for (auto it = hits.rbegin(); it != hits.rend(); ++it) {
        if ((it->task || it->action == Archive) && !inList(p.y, height))
            continue;
        if (PtInRect(&it->r, p))
            return *it;
    }
    return {};
}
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
    if (!inList(pointer.y, height) || moving.roots.empty())
        return result;
    for (auto it = bands.begin(); it != bands.end(); ++it) {
        int end = it->bottom + rowGap;
        if (it + 1 != bands.end())
            end = std::min(end, (it + 1)->top);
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
constexpr int cardHeader = 60, cardFooter = 68, cardRow = 46, nextLine = 23;
int reminderRowHeight(const Task &t) {
    return cardRow + (t.next().empty() ? 0 : nextLine);
}
struct Canvas {
    HDC dc;
    int width, height;
    POINT mouse{-1, -1};
    std::vector<Hit> &hits;
    std::unique_ptr<Gdiplus::Font> font[8];
    Id task = 0, step = 0;
    Canvas(HWND w, HDC dc, int width, int height)
        : dc(dc), width(width), height(height), hits(w == panel ? rows : buttons) {
        // A save notification can be painted while the reminder is still clickable.
        if (w != toast)
            hits.clear();
        if (w != toast)
            mouse = w == panel ? panelMouse : cardMouse;
        using namespace Gdiplus;
        FontFamily ui(L"Microsoft YaHei UI"), latin(L"Segoe UI");
        const FontFamily *brand = latin.IsAvailable() ? &latin : FontFamily::GenericSansSerif();
        const FontFamily *body = ui.IsAvailable() ? &ui : brand;
        const float sizes[] = {13, 15, 16, 23.5f, 15, 16, 13, 14};
        for (size_t i = 0; i < std::size(sizes); ++i) {
            bool english = i == 3 || i == 6;
            int style = english || i == 2 || i == 5 ? FontStyleBold : FontStyleRegular;
            if (i == 4 || i == 5)
                style |= FontStyleStrikeout;
            font[i] = std::make_unique<Font>(english ? brand : body, sizes[i], style, UnitPixel);
        }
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
    void label(const Text &s, int x, int y, int a, int b, int f = 1, COLORREF color = ink,
               int align = DT_LEFT) {
        using namespace Gdiplus;
        Graphics g(dc);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        StringFormat format(StringFormat::GenericTypographic());
        format.SetFormatFlags(StringFormatFlagsNoWrap);
        format.SetTrimming(StringTrimmingEllipsisCharacter);
        format.SetAlignment(align == DT_CENTER  ? StringAlignmentCenter
                            : align == DT_RIGHT ? StringAlignmentFar
                                                : StringAlignmentNear);
        format.SetLineAlignment(StringAlignmentCenter);
        SolidBrush brush(Color(GetRValue(color), GetGValue(color), GetBValue(color)));
        g.DrawString(s.c_str(), -1, font[f].get(), RectF(REAL(x), REAL(y), REAL(a), REAL(b)), &format,
                     &brush);
    }
    Gdiplus::RectF measure(const Text &s, int f, int span = 0) {
        using namespace Gdiplus;
        Graphics g(dc);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        RectF size;
        g.MeasureString(s.c_str(), -1, font[f].get(), RectF(0, 0, REAL(span), 0),
                        StringFormat::GenericTypographic(), &size);
        return size;
    }
    bool hit(Action action, int x, int y, int a, int b, Text tip = {}) {
        RECT r{x, y, x + a, y + b};
        hits.push_back({r, action, task, step, std::move(tip)});
        if ((task || action == Archive) && !inList(mouse.y, height))
            return false;
        return PtInRect(&r, mouse) != 0;
    }
    void iconButton(Action action, Icon icon, const wchar_t *tip, int cx, int cy, int side, int size) {
        int x = cx - side / 2, y = cy - side / 2;
        bool hot = hit(action, x, y, side, side, tip) && !dragging;
        bool primary = action == AddScreenshot || action == Ask;
        bool light = action == Close || action == Details || action == More;
        if (action != Toggle || hot) {
            auto fill = primary ? (hot ? gray(54) : ink) : hot ? gray(221) : gray(light ? 246 : 241);
            panelart::fillRound(dc, x, y, side, side, side / 4, fill);
        }
        auto color = primary ? white : action == Toggle ? gray(84) : light ? gray(61) : gray(31);
        panelart::drawIcon(dc, icon, cx, cy, size, color);
    }
    void brand(int active, int barHeight, int right, bool sidebar) {
        int nameWidth = int(std::ceil(measure(L"DoSoon", 3).Width));
        label(L"DoSoon", 18, -1, std::min(nameWidth + 3, right - 24), barHeight, 3);
        if (!active)
            return;
        Text count = num(active);
        int x = 18 + nameWidth + 10, y = barHeight / 2 - 12;
        int digits = std::max(10, int(std::ceil(measure(count, 6).Width)) + 2);
        int badge = digits + 36;
        if (x + badge >= right - 5)
            return;
        if (sidebar)
            hit(Count, x, y, badge, 24, count + L" 项待处理");
        panelart::fillRound(dc, x, y, badge, 24, 12, gray(242));
        panelart::drawIcon(dc, Icon::List, x + 15, y + 12, 15, gray(61));
        label(count, x + 26, y - 1, digits, 24, 6, gray(38), DT_CENTER);
    }
    void header(int active) {
        box(0, 0, width, headerHeight, white);
        box(0, headerHeight - 1, width, 1, line);
        brand(active, headerHeight, width - 141, true);
        iconButton(AddScreenshot, Icon::Crop, L"截图", width - 123, 36, 36, 21);
        iconButton(AddText, Icon::Type, L"文本", width - 80, 36, 36, 21);
        iconButton(Close, Icon::Close, L"关闭", width - 37, 36, 36, 19);
    }
    void reminderAction(Action action, Icon icon, const Text &caption, int x, int span) {
        constexpr int buttonHeight = 36, iconSize = 19, gap = 8;
        int y = height - (cardFooter + buttonHeight) / 2;
        bool primary = action == All;
        bool hot = hit(action, x, y, span, buttonHeight);
        auto fill = primary ? (hot ? gray(54) : ink) : (hot ? gray(220) : gray(241));
        auto fg = primary ? white : ink;
        panelart::fillRound(dc, x, y, span, buttonHeight, 9, fill);
        int textWidth = int(std::ceil(measure(caption, 7).Width));
        int inset = std::max(8, (span - iconSize - gap - textWidth) / 2);
        int textX = x + inset + iconSize + gap;
        panelart::drawIcon(dc, icon, x + inset + iconSize / 2, y + buttonHeight / 2, iconSize, fg);
        label(caption, textX, y, x + span - textX - 4, buttonHeight, 7, fg);
    }
    void reminder() {
        brand(int(showing.size()), cardHeader, width - 18, false);
        int y = cardHeader;
        if (opt.privateCard) {
            box(18, y, width - 36, 1, line);
            label(L"有 " + num(showing.size()) + L" 件待处理事项", 18, y, width - 36, cardRow, 2);
        } else {
            for (auto id : showing) {
                auto t = findTask(id);
                if (!t)
                    continue;
                box(18, y, width - 36, 1, line);
                auto status = progress(*t);
                int reserve = status.empty() ? 0 : int(std::ceil(measure(status, 0).Width)) + 15;
                label(t->title, 18, y + 5, width - 36 - reserve, 36, 2);
                if (reserve)
                    label(status, width - 18 - reserve, y + 5, reserve, 36, 0, muted, DT_RIGHT);
                auto next = t->next();
                if (!next.empty())
                    label(L"下一步  ·  " + next, 18, y + 35, width - 36, 22, 0, muted);
                y += reminderRowHeight(*t);
            }
        }
        box(18, height - cardFooter, width - 36, 1, line);
        constexpr int margin = 18, gap = 12;
        int span = (width - 2 * margin - gap) / 2;
        reminderAction(All, Icon::Open, L"查看全部", margin, span);
        reminderAction(Postpone, Icon::Clock, L"稍后 " + num(opt.minutes) + L" 分钟",
                       width - margin - span, span);
    }
    // Use the same typographic layout for wrapping, hit bounds and painting.
    void wrapped(const Text &s, int x, int y, int span, int f, COLORREF color) {
        using namespace Gdiplus;
        Graphics g(dc);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        RectF layout(REAL(x), REAL(y), REAL(span), 0);
        SolidBrush brush(Color(GetRValue(color), GetGValue(color), GetBValue(color)));
        g.DrawString(s.c_str(), -1, font[f].get(), layout, StringFormat::GenericTypographic(), &brush);
    }
    int node(const Task &t, const Step *s, int y) {
        task = t.id;
        step = s ? s->id : 0;
        Id id = s ? step : task;
        int depth = s ? s->depth : 0;
        bool branch = s ? s->branch : !t.steps.empty();
        bool done = (s ? s->done : t.done) != 0;
        int column = firstTitle + std::min(depth, 7) * indent;
        int x = column - 32;
        int titleX = column - (s && !branch ? 6 : 0);
        int end = width - 60 - (!s && branch ? 38 : 0);
        auto &title = s ? s->title : t.title;
        int f = (s ? 1 : 2) + (done ? 3 : 0);
        int span = std::max(37, end - titleX - 3);
        int textHeight = int(std::ceil(measure(title, f, span).Height));
        int head = std::max(s ? 40 : 44, textHeight + 14);
        int h = head + (s ? 0 : 32);
        bands.push_back({id, s ? s->parent : 0, y, y + h, x, depth, done, !s && (t.pending || t.failed)});
        if (y + h > headerHeight && y < height - footerHeight) {
            RECT bounds{6, y, width - 9, y + h};
            bool hot = !dragging && inList(mouse.y, height) && PtInRect(&bounds, mouse);
            bool highlighted = dragging ? moving.carried.count(id) != 0 : selected.count(id) != 0;
            if (done || hot || highlighted) {
                auto fill = highlighted ? gray(233) : hot ? gray(246) : gray(249);
                panelart::fillRound(dc, 6, y + 1, width - 15, h - 2, 7, fill);
            }
            if (hot || highlighted)
                box(6, y + 6, 3, h - 12, highlighted ? ink : gray(160), 3);
            if (depth > 7)
                label(L"第 " + num(depth + 1) + L" 层", x - 78, y + 4, 62, 28, 0, muted, DT_RIGHT);
            int cy = y + (s ? 20 : 23);
            if (s)
                panelart::branch(dc, column - 2 * indent, y, branch ? 8 : 17, cy - y, gray(205));
            if (branch) {
                bool collapsed = isFolded(id, done);
                iconButton(Toggle, collapsed ? Icon::ChevronRight : Icon::ChevronDown,
                           collapsed ? L"展开" : L"折叠", x + 14, cy, 28, 15);
            } else if (!s) {
                if (done)
                    panelart::drawIcon(dc, Icon::Check, x + 14, cy, 15, muted);
                else
                    panelart::fillRound(dc, x + 11, cy - 3, 6, 6, 3, gray(170));
            }
            hit(Title, titleX, y, end - titleX, head);
            int titleY = y + (head - textHeight) / 2 + (s ? 0 : 2);
            wrapped(title, titleX, titleY, span, f, done ? muted : ink);
            if (!s && branch)
                label(progress(t), end - 5, cy - 15, 50, 30, 0, gray(98), DT_CENTER);
            iconButton(Done, done ? Icon::Undo : Icon::Check, done ? L"撤销完成" : L"完成", width - 37,
                       cy, 28, 18);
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
                int meta = width - firstTitle - (t.image ? 100 : 60);
                hit(Details, firstTitle, y + head, meta, 28);
                label(info, firstTitle, y + head, meta, 28, 0, t.failed || t.unclear ? ink : muted);
                if (t.image)
                    iconButton(Details, Icon::Picture, L"查看原图", width - 78, y + head + 14, 28, 18);
                iconButton(More, Icon::More, L"更多", width - 37, y + head + 14, 28, 18);
            }
        }
        y += h;
        if (!s && confirm == task) {
            panelart::fillRound(dc, 18, y, width - 36, 38, 7, gray(245));
            label(L"还有 " + num(t.leaves() - t.progress()) + L" 步，全部完成？", 30, y, width - 130, 38,
                  0, ink);
            iconButton(Ask, Icon::Check, L"确认全部完成", width - 78, y + 19, 28, 18);
            iconButton(Abort, Icon::Cancel, L"取消", width - 37, y + 19, 28, 18);
            y += 42;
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
        y += rowGap;
        if (y >= headerHeight && y < height - footerHeight)
            box(18, y - 1, width - 36, 1, gray(235));
        return y;
    }
    void list() {
        bands.clear();
        int y = listTop - scroll;
        int saved = SaveDC(dc);
        int bottom = height - footerHeight;
        IntersectClipRect(dc, 0, headerHeight, width, bottom);
        int active = 0;
        for (auto &t : tasks)
            if (!t.done) {
                y = row(t, y);
                ++active;
            }
        if (!active) {
            label(L"现在没有待处理的事", 10, y + 22, width - 20, 34, 2, ink, DT_CENTER);
            label(L"点击右上角的截图图标或 T 添加任务", 10, y + 56, width - 20, 22, 0, muted, DT_CENTER);
            y += 110;
        }
        task = step = 0;
        if (y + 44 > headerHeight && y < bottom) {
            bool hot = hit(Archive, 0, y, width, 44);
            box(1, y, width - 2, 44, hot ? gray(235) : gray(247));
            box(1, y - 1, width - 2, 1, gray(234));
            panelart::drawIcon(dc, showDone ? Icon::ChevronDown : Icon::ChevronRight, 24, y + 22, 15,
                               gray(84));
            label(L"已完成  " + num(tasks.size() - active), firstTitle, y, width - 60, 44, 7, gray(96));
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
                auto brush = CreateSolidBrush(ink);
                RECT outline{drop.x, drop.y, width - 10, drop.bottom};
                FrameRect(dc, &outline, brush);
                InflateRect(&outline, -1, -1);
                FrameRect(dc, &outline, brush);
                DeleteObject(brush);
            } else {
                int bar = std::clamp(drop.y, listTop, std::max(listTop, bottom - 3));
                box(drop.x, bar - 1, width - drop.x - 12, 3, ink);
                box(drop.x, bar - 3, 7, 7, ink, 7);
            }
        }
        RestoreDC(dc, saved);
        limit = std::max(0, y + scroll - bottom + 4);
        if (limit > 0) {
            int track = std::max(20, bottom - headerHeight - 12);
            int thumb = std::max(20, track * track / (track + limit));
            box(width - 5, headerHeight + 6 + MulDiv(scroll, track - thumb, limit), 3, thumb, gray(188),
                3);
        }
        task = step = 0;
        header(active);
        box(0, bottom, width, footerHeight, white);
        if (dragging || !selected.empty())
            label(dragging ? drop.hint : L"已选 " + num(selected.size()) + L" 项", 18, height - 53,
                  width - 80, 36, 0, muted);
        iconButton(Setup, Icon::Settings, L"设置", width - 37, height - 35, 36, 19);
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
int reminderHeight() {
    int height = cardHeader + cardFooter;
    if (opt.privateCard)
        return height + cardRow;
    for (auto id : showing)
        if (auto t = findTask(id))
            height += reminderRowHeight(*t);
    return height;
}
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
    FillRect(dc, &r, HBRUSH(GetStockObject(w == toast ? BLACK_BRUSH : WHITE_BRUSH)));
    int width = MulDiv(r.right, 96, dpi), height = MulDiv(r.bottom, 96, dpi);
    SetMapMode(dc, MM_ANISOTROPIC);
    SetWindowExtEx(dc, 96, 96, nullptr);
    SetViewportExtEx(dc, dpi, dpi, nullptr);
    Canvas c(w, dc, width, height);
    if (w == panel) {
        c.list();
        int previousScroll = scroll;
        if (scrollTarget) {
            for (auto &band : bands)
                if (band.id == scrollTarget)
                    scroll += band.top - listTop;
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
        c.label(L"记下了", 0, 0, width, height, 2, white, DT_CENTER);
    if (w != toast) {
        RECT border{0, 0, width, height};
        auto b = CreateSolidBrush(gray(220));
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
    tips.hide();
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
    int delta = pointer.y < headerHeight + 26 ? -16 : pointer.y > height - footerHeight - 26 ? 16 : 0;
    if (delta) {
        scroll = std::clamp(scroll + delta, 0, limit);
        redraw(panel);
    }
}
void hidePanelTip() {
    tips.hide();
}
void updateHover(HWND w, POINT client) {
    auto dpi = GetDpiForWindow(w);
    RECT r{};
    GetClientRect(w, &r);
    int width = MulDiv(r.right, 96, dpi), height = MulDiv(r.bottom, 96, dpi);
    POINT next{MulDiv(client.x, 96, dpi), MulDiv(client.y, 96, dpi)};
    auto &last = w == panel ? panelMouse : cardMouse;
    // Row backgrounds cover more than the title's click target. Moving between
    // the title, metadata and whitespace keeps the same row highlighted.
    auto target = [&](POINT p) {
        Id row = 0;
        if (w == panel && inList(p.y, height) && p.x >= 6 && p.x < width - 9) {
            for (const auto &b : bands)
                if (p.y >= b.top && p.y < b.bottom) {
                    row = b.id;
                    break;
                }
        }
        auto h = hitAt(w, p, height);
        if (h.action == Title || h.action == Count || (h.action == Details && h.tip.empty()))
            h.action = None;
        return std::make_pair(row, h.action);
    };
    if (target(last) != target(next))
        redraw(w);
    last = next;
}
Text panelTipAt(POINT p, RECT *bounds) {
    auto dpi = GetDpiForWindow(panel);
    RECT r{};
    GetClientRect(panel, &r);
    auto h = hitAt(panel, {MulDiv(p.x, 96, dpi), MulDiv(p.y, 96, dpi)}, MulDiv(r.bottom, 96, dpi));
    if (bounds)
        *bounds = h.r;
    return h.tip;
}
// Off-screen interaction tests need actual row positions after text wrapping and folding.
RECT panelRowBounds(Id id) {
    for (auto &b : bands) {
        if (b.id == id) {
            RECT r{};
            GetClientRect(panel, &r);
            return {b.x, b.top, MulDiv(r.right, 96, GetDpiForWindow(panel)) - 9, b.bottom};
        }
    }
    throw std::runtime_error("missing panel row");
}
void click(HWND w, UINT message, POINT p, WPARAM keys) {
    if (w == panel) {
        if (message == WM_MOUSEMOVE && GetCapture() != panel) {
            if (!busy && !(keys & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) {
                RECT bounds{};
                auto text = panelTipAt(p, &bounds);
                tips.move(w, p, text, bounds);
            } else
                tips.hide();
            return;
        }
        tips.hide();
    }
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
    Hit h = hitAt(w, p, MulDiv(r.bottom, 96, dpi));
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
        if (!h.task && w == panel && inList(p.y, MulDiv(r.bottom, 96, dpi))) {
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
    case Count:
        return;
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
