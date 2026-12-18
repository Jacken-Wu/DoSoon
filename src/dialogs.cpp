#include "app.h"
#include <imm.h>
#include <future>
namespace {
void setDialogIcons(HWND w) {
    SendMessage(w, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(appIcon));
    SendMessage(w, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
}
Text value(HWND w, int id) {
    Text s(GetWindowTextLengthW(GetDlgItem(w, id)) + 1, 0);
    s.resize(GetDlgItemTextW(w, id, s.data(), int(s.size())));
    return s;
}
void set(HWND w, int id, const Text &text) {
    SetDlgItemTextW(w, id, text.c_str());
}
int option(const wchar_t *key, int fallback) {
    return _wtoi(db->get(key, num(fallback)).c_str());
}
void status(HWND w) {
    for (int i = 0; i < 2; ++i) {
        SendDlgItemMessage(w, 11 + i, HKM_SETHOTKEY, opt.hot[i], 0);
        set(w, 13 + i, opt.registered[i] ? L"已注册" : L"不可用，请重设");
    }
}
Provider savedProvider(int index) {
    auto p = preset(index);
    p.model = db->get(L"model." + num(p.index), p.model);
    if (p.index == 4)
        p.url = db->get(L"customUrl");
    return p;
}
Provider readProvider(HWND w) {
    auto p = preset(int(SendDlgItemMessage(w, 22, CB_GETCURSEL, 0, 0)));
    p.model = value(w, 23);
    if (p.index == 4)
        p.url = value(w, 26);
    return p;
}
void keyHint(HWND w) {
    auto p = readProvider(w);
    set(w, 24, L"");
    auto hint = !folder.empty() && !p.url.empty() && p.url.size() <= 512 && hasKey(p)
                    ? L"已保存，留空保持不变"
                : p.needsKey() ? L"保存在 Windows 凭据管理器"
                               : L"不需要认证时可留空";
    SendDlgItemMessage(w, 24, EM_SETCUEBANNER, FALSE, (LPARAM)hint);
}
void fillProvider(HWND w, int index) {
    auto p = savedProvider(index);
    SendDlgItemMessage(w, 22, CB_SETCURSEL, p.index, 0);
    set(w, 23, p.model);
    SendDlgItemMessage(w, 26, EM_SETREADONLY, p.index != 4, 0);
    set(w, 26, p.url);
    keyHint(w);
}
struct TestState {
    std::future<Text> pending;
};
INT_PTR CALLBACK config(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    try {
        if (msg == WM_INITDIALOG) {
            setDialogIcons(w);
            SetWindowLongPtr(w, DWLP_USER, lp);
            status(w);
            for (auto s : {L"右侧触发", L"左侧触发"})
                SendDlgItemMessage(w, 15, CB_ADDSTRING, 0, (LPARAM)s);
            for (auto &s : screens)
                SendDlgItemMessage(w, 16, CB_ADDSTRING, 0, (LPARAM)s.szDevice);
            SendDlgItemMessage(w, 15, CB_SETCURSEL, opt.left, 0);
            SendDlgItemMessage(w, 16, CB_SETCURSEL, opt.monitor, 0);
            for (auto label : {L"每 5 分钟提醒未完成任务", L"仅首次提醒（5 分钟后）", L"关闭主动提醒"})
                SendDlgItemMessage(w, 17, CB_ADDSTRING, 0, (LPARAM)label);
            SendDlgItemMessage(w, 17, CB_SETCURSEL, !opt.remind ? 2 : opt.repeat ? 0 : 1, 0);
            CheckDlgButton(w, 18, opt.sound);
            CheckDlgButton(w, 19, opt.privateCard);
            set(w, 20, num(opt.minutes));
            set(w, 21, num(opt.days));
            set(w, 25, opt.exclusions);
            for (int i = 0; i < 5; i++)
                SendDlgItemMessage(w, 22, CB_ADDSTRING, 0, (LPARAM)preset(i).name.c_str());
            SendDlgItemMessage(w, 24, EM_SETLIMITTEXT, 1200, 0);
            SendDlgItemMessage(w, 26, EM_SETLIMITTEXT, 512, 0);
            fillProvider(w, opt.provider.index);
            SendDlgItemMessage(w, 25, EM_SETCUEBANNER, FALSE,
                               (LPARAM)L"进程名，用分号分隔，如 WeChat.exe");
            return TRUE;
        }
        auto state = reinterpret_cast<TestState *>(GetWindowLongPtr(w, DWLP_USER));
        if (msg == WM_TIMER && wp == 1 && state) {
            if (state->pending.valid() &&
                state->pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                KillTimer(w, 1);
                for (int i : {22, 23, 24, 26, 27, IDOK})
                    EnableWindow(GetDlgItem(w, i), TRUE);
                set(w, 28, state->pending.get());
            }
            return TRUE;
        }
        if (msg != WM_COMMAND)
            return FALSE;
        if (LOWORD(wp) == IDCANCEL) {
            EndDialog(w, 0);
            return TRUE;
        }
        if (LOWORD(wp) == 22 && HIWORD(wp) == CBN_SELCHANGE) {
            fillProvider(w, int(SendDlgItemMessage(w, 22, CB_GETCURSEL, 0, 0)));
            return TRUE;
        }
        if ((LOWORD(wp) == 26 || LOWORD(wp) == 24 || LOWORD(wp) == 23) && HIWORD(wp) == EN_CHANGE) {
            if (LOWORD(wp) == 26)
                keyHint(w);
            set(w, 28, L"使用纯色测试图，可能产生费用。");
            return TRUE;
        }
        if (LOWORD(wp) == 27 && state) {
            auto p = readProvider(w);
            if (auto err = validate(p); !err.empty()) {
                set(w, 28, err);
                return TRUE;
            }
            std::packaged_task<Text()> test(
                [p, key = value(w, 24)]() mutable { return probe(p, std::move(key)); });
            state->pending = test.get_future();
            std::thread(std::move(test)).detach();
            for (int i : {22, 23, 24, 26, 27, IDOK})
                EnableWindow(GetDlgItem(w, i), FALSE);
            set(w, 28, L"正在测试图像请求…");
            SetTimer(w, 1, 150, nullptr);
            return TRUE;
        }
        if (LOWORD(wp) != IDOK)
            return FALSE;
        Options v = opt;
        v.minutes = GetDlgItemInt(w, 20, nullptr, FALSE);
        v.days = GetDlgItemInt(w, 21, nullptr, FALSE);
        if (v.minutes < 1 || v.minutes > 1440 || v.days < 0 || v.days > 3650 || value(w, 21).empty()) {
            error(L"稍后时间可设为 1–1440 分钟，原图保留 0–3650 天。");
            return TRUE;
        }
        v.left = SendDlgItemMessage(w, 15, CB_GETCURSEL, 0, 0) == 1;
        v.monitor = int(SendDlgItemMessage(w, 16, CB_GETCURSEL, 0, 0));
        if (v.monitor < 0 || v.monitor >= int(screens.size()))
            v.monitor = 0;
        auto mode = SendDlgItemMessage(w, 17, CB_GETCURSEL, 0, 0);
        v.remind = mode != 2;
        if (v.remind)
            v.repeat = mode == 0;
        v.sound = !!IsDlgButtonChecked(w, 18);
        v.privateCard = !!IsDlgButtonChecked(w, 19);
        v.provider = readProvider(w);
        if (auto err = validate(v.provider); !err.empty()) {
            error(err.c_str());
            return TRUE;
        }
        v.cloud = true;
        v.exclusions = value(w, 25);
        for (int i = 0; i < 2; i++)
            v.hot[i] = WORD(SendDlgItemMessage(w, 11 + i, HKM_GETHOTKEY, 0, 0));
        auto old = opt;
        opt = v;
        registerKeys();
        if (!opt.registered[0] || !opt.registered[1]) {
            status(w);
            opt = old;
            registerKeys();
            return TRUE;
        }
        auto key = value(w, 24);
        if (!saveKey(v.provider, key)) {
            opt = old;
            registerKeys();
            error(L"请填写有效密钥，以便保存在 Windows 凭据管理器中。");
            return TRUE;
        }
        bool switched = v.provider.url != old.provider.url || v.provider.index != old.provider.index ||
                        v.provider.model != old.provider.model;
        if (switched || v.exclusions != old.exclusions)
            ++generation;
        try {
            db->transaction([&] {
                db->set(L"hot1", num(v.hot[0]));
                db->set(L"hot2", num(v.hot[1]));
                db->set(L"left", num(v.left));
                db->set(L"display", screen().szDevice);
                db->set(L"minutes", num(v.minutes));
                db->set(L"days", num(v.days));
                db->set(L"remind", num(v.remind));
                db->set(L"sound", num(v.sound));
                db->set(L"privacy", num(v.privateCard));
                db->set(L"cloud", num(v.cloud));
                db->set(L"exclude", v.exclusions);
                db->set(L"repeat", num(v.repeat));
                db->set(L"provider", num(v.provider.index));
                db->set(L"model." + num(v.provider.index), v.provider.model);
                if (v.provider.index == 4)
                    db->set(L"customUrl", v.provider.url);
                // Never route queued captures to a different endpoint.
                if (switched)
                    db->cancelJobs();
                db->set(L"configured", L"1");
            });
        } catch (...) {
            opt = old;
            registerKeys();
            throw;
        }
        EndDialog(w, 1);
        return TRUE;
    } catch (...) {
        error(L"设置保存失败，请检查本地存储。");
        return TRUE;
    }
}
struct Input {
    Id task, step;
    bool add;
    Text text, app;
    bool screenshot = false;
};
bool composing = false;
LRESULT CALLBACK ime(HWND w, UINT m, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (m == WM_IME_STARTCOMPOSITION)
        composing = true;
    if (m == WM_IME_ENDCOMPOSITION)
        composing = false;
    if (m == WM_GETDLGCODE && lp && reinterpret_cast<MSG *>(lp)->wParam == VK_RETURN) {
        HIMC context = ImmGetContext(w);
        bool active =
            composing || (context && ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0) > 0);
        if (context)
            ImmReleaseContext(w, context);
        if (active)
            return DLGC_WANTALLKEYS;
    }
    return DefSubclassProc(w, m, wp, lp);
}
INT_PTR CALLBACK input(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        setDialogIcons(w);
        SetWindowLongPtr(w, DWLP_USER, lp);
        auto &p = *reinterpret_cast<Input *>(lp);
        if (p.screenshot) {
            set(w, 40, p.app);
            SendDlgItemMessage(w, 10, EM_SETCUEBANNER, TRUE,
                               (LPARAM)L"想做什么？可留空，让模型根据截图整理");
        }
        if (p.task)
            SetWindowTextW(w, p.add ? L"添加步骤" : L"编辑标题");
        set(w, 10, p.text);
        composing = false;
        HWND field = GetDlgItem(w, 10);
        SetWindowSubclass(field, ime, 1, 0);
        SendMessage(field, EM_SETLIMITTEXT, 4096, 0);
        SetFocus(field);
        SendMessage(field, EM_SETSEL, 0, -1);
        SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SetForegroundWindow(w);
        return FALSE;
    }
    if (msg == WM_COMMAND) {
        if (LOWORD(wp) == IDCANCEL) {
            EndDialog(w, 0);
            return TRUE;
        }
        if (LOWORD(wp) == IDOK && !composing) {
            auto &p = *reinterpret_cast<Input *>(GetWindowLongPtr(w, DWLP_USER));
            auto text = value(w, 10);
            if (p.screenshot) {
                p.text = text.find_first_not_of(L" \t\r\n") == Text::npos ? Text{} : text;
                EndDialog(w, 1);
                return TRUE;
            }
            if (text.find_first_not_of(L" \t\r\n") == Text::npos)
                return TRUE;
            try {
                if (!p.task)
                    db->save({0, now(), p.app, text, L""}, false);
                else if (p.add)
                    db->addStep(p.task, text);
                else
                    db->rename(p.task, text, p.step);
                EndDialog(w, 1);
            } catch (...) {
                error(L"未能保存，原文已保留。请检查磁盘空间后重试。");
            }
            return TRUE;
        }
    }
    return FALSE;
}
struct Preview {
    Text title;
    std::vector<Source> sources;
    int idx = 0;
    std::unique_ptr<Gdiplus::Image> image;
    void load(HWND w) {
        idx = int(SendDlgItemMessage(w, 31, CB_GETCURSEL, 0, 0));
        auto &s = sources.at(idx);
        image.reset();
        if (!s.file.empty())
            image.reset(Gdiplus::Image::FromFile(s.file.c_str()));
        bool valid = image && image->GetLastStatus() == Gdiplus::Ok;
        set(w, 32, s.note.empty() ? L"原图已清理或无法读取" : s.note);
        ShowWindow(GetDlgItem(w, 32), valid ? SW_HIDE : SW_SHOW);
        ShowWindow(GetDlgItem(w, 33), valid ? SW_SHOW : SW_HIDE);
        set(w, 35, s.note.empty() ? L"未填写截图备注" : s.note);
        for (int control : {35, 36})
            ShowWindow(GetDlgItem(w, control), valid ? SW_SHOW : SW_HIDE);
        EnableWindow(GetDlgItem(w, 34), !s.file.empty());
        redraw(GetDlgItem(w, 33));
    }
};
INT_PTR CALLBACK preview(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    try {
        if (msg == WM_INITDIALOG) {
            setDialogIcons(w);
            SetWindowLongPtr(w, DWLP_USER, lp);
            auto &p = *reinterpret_cast<Preview *>(lp);
            set(w, 30, p.title);
            for (auto &s : p.sources) {
                tm t{};
                localtime_s(&t, &s.created);
                wchar_t stamp[64];
                wcsftime(stamp, 64, L"    %Y-%m-%d  %H:%M", &t);
                SendDlgItemMessage(w, 31, CB_ADDSTRING, 0, (LPARAM)(s.app + stamp).c_str());
            }
            SendDlgItemMessage(w, 31, CB_SETCURSEL, 0, 0);
            p.load(w);
            return TRUE;
        }
        auto ptr = reinterpret_cast<Preview *>(GetWindowLongPtr(w, DWLP_USER));
        if (!ptr)
            return FALSE;
        auto &p = *ptr;
        if (msg == WM_DRAWITEM && wp == 33 && p.image) {
            auto item = reinterpret_cast<DRAWITEMSTRUCT *>(lp);
            auto r = item->rcItem;
            Gdiplus::Graphics g(item->hDC);
            g.Clear(Gdiplus::Color(242, 245, 244));
            auto x = p.image->GetWidth(), y = p.image->GetHeight();
            if (x && y) {
                double k = std::min(double(r.right) / x, double(r.bottom) / y);
                int a = int(k * x), b = int(k * y);
                g.DrawImage(p.image.get(), (r.right - a) / 2, (r.bottom - b) / 2, a, b);
            }
            return TRUE;
        }
        if (msg == WM_COMMAND) {
            if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
                EndDialog(w, 0);
                return TRUE;
            }
            if (LOWORD(wp) == 31 && HIWORD(wp) == CBN_SELCHANGE)
                p.load(w);
            if (LOWORD(wp) == 33 && HIWORD(wp) == STN_CLICKED)
                ShellExecuteW(w, L"open", p.sources.at(p.idx).file.c_str(), nullptr, nullptr, SW_SHOW);
            if (LOWORD(wp) == 34 &&
                MessageBoxW(w, L"所有关联任务将失去这张原图。已发送的请求无法撤回，确定删除？",
                            L"删除本地原图", MB_YESNO | MB_DEFBUTTON2) == IDYES) {
                p.image.reset();
                auto &s = p.sources.at(p.idx);
                ++generation;
                if (removeFile(s))
                    s.file.clear();
                else
                    error(L"删除失败，请关闭占用原图的程序后重试。");
                p.load(w);
            }
        }
    } catch (...) {
        error(L"无法读取或更新这条记录。");
    }
    return FALSE;
}
} // namespace
bool verifySettings() {
    // The real settings initializer runs against the in-memory smoke-test database.
    TestState test;
    auto w = CreateDialogParam(instance, MAKEINTRESOURCE(102), nullptr, config, (LPARAM)&test);
    if (!w)
        return false;
    bool ok = !GetWindow(w, GW_OWNER) && (GetWindowLongPtr(w, GWL_EXSTYLE) & WS_EX_APPWINDOW) &&
              SendDlgItemMessage(w, 17, CB_GETCURSEL, 0, 0) == 0 &&
              readProvider(w).model == L"deepseek-flash";
    for (int i = 1; i < 5; ++i) {
        set(w, 24, L"mock-key");
        SendDlgItemMessage(w, 22, CB_SETCURSEL, i, 0);
        SendMessage(w, WM_COMMAND, MAKEWPARAM(22, CBN_SELCHANGE), 0);
        auto p = readProvider(w);
        ok = ok && p.index == i && p.model == preset(i).model && value(w, 24).empty();
    }
    set(w, 24, L"mock-key");
    set(w, 26, L"http://127.0.0.1:11434/v1/chat/completions");
    ok = ok && value(w, 24).empty();
    DestroyWindow(w);
    return ok;
}
void loadOptions() {
    opt.hot[0] = WORD(option(L"hot1", opt.hot[0]));
    opt.hot[1] = WORD(option(L"hot2", opt.hot[1]));
    opt.left = !!option(L"left", 0);
    opt.minutes = option(L"minutes", 5);
    opt.days = option(L"days", 7);
    opt.remind = !!option(L"remind", 1);
    opt.sound = !!option(L"sound", 0);
    opt.privateCard = !!option(L"privacy", 0);
    opt.repeat = !!option(L"repeat", 1);
    opt.provider = savedProvider(option(L"provider", 0));
    opt.cloud = !!option(L"cloud", 0);
    opt.exclusions = db->get(L"exclude");
}
void settings() {
    Modal guard;
    closePanel();
    hideCard();
    TestState state;
    DialogBoxParam(instance, MAKEINTRESOURCE(102), nullptr, config, (LPARAM)&state);
    cleanImages();
    refresh();
}
bool annotate(Text &note, bool upload) {
    Modal guard;
    Text hint = upload ? L"确认后将选区和备注发送至 " + opt.provider.name + L"，优先按备注整理。"
                : opt.cloud ? L"来源已排除或无法识别。本次仅保存选区和备注。"
                            : L"尚未配置接口，本次仅保存选区和备注。";
    Input p{0, 0, false, {}, hint, true};
    if (DialogBoxParam(instance, MAKEINTRESOURCE(104), host, input, (LPARAM)&p) != 1)
        return false;
    note = std::move(p.text);
    return true;
}
void edit(Id task, Id step, bool add) {
    Modal guard;
    Input p{task, step, add, {}, sourceApp()};
    if (auto t = findTask(task); t && !add) {
        p.text = t->title;
        for (auto &s : t->steps)
            if (s.id == step)
                p.text = s.title;
    }
    previous = GetForegroundWindow();
    auto saved = DialogBoxParam(instance, MAKEINTRESOURCE(101), host, input, (LPARAM)&p);
    restore();
    if (saved == 1) {
        if (!task)
            feedback();
        if (add)
            folded.erase(task);
        refresh();
    }
}
void detail(const Task &t) {
    Modal guard;
    if (!opt.repeat)
        db->seen(t.id);
    Preview p{t.title, db->sources(t.id)};
    if (!p.sources.empty())
        DialogBoxParam(instance, MAKEINTRESOURCE(103), host, preview, (LPARAM)&p);
    refresh();
}
