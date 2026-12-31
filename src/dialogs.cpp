#include <winrt/base.h>
#include "app.h"
#include "dialog_theme.h"
#include <imm.h>
#include <future>
#include <map>
#include <commdlg.h>
namespace {
void setDialogIcons(HWND w) {
    SendMessage(w, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(appIcon));
    SendMessage(w, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
    dialogTheme::apply(w);
}
Text value(HWND w, int id) {
    Text s(GetWindowTextLengthW(GetDlgItem(w, id)) + 1, 0);
    s.resize(GetDlgItemTextW(w, id, s.data(), int(s.size())));
    return s;
}
void set(HWND w, int id, const Text &text) {
    SetDlgItemTextW(w, id, text.c_str());
}
INT_PTR CALLBACK deletionDialog(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        const auto &plan = *reinterpret_cast<const DeletePlan *>(lp);
        setDialogIcons(w);
        set(w, IDC_DELETE_SUMMARY, plan.summary);
        set(w, IDC_DELETE_ITEMS, plan.details);
        set(w, IDOK, L"删除 " + num(plan.total) + L" 项");
        SetFocus(GetDlgItem(w, IDCANCEL));
        return FALSE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL))) {
        EndDialog(w, msg == WM_CLOSE ? IDCANCEL : LOWORD(wp));
        return TRUE;
    }
    return FALSE;
}
int option(const wchar_t *key, int fallback) {
    return _wtoi(db->get(key, num(fallback)).c_str());
}
void status(HWND w) {
    for (int i = 0; i < 2; ++i) {
        SendDlgItemMessage(w, 11 + i, HKM_SETHOTKEY, opt.hot[i], 0);
        set(w, 13 + i, folder.empty() ? L"仅预览" : opt.registered[i] ? L"已注册" : L"不可用，请重设");
    }
}
Text modelKey(const Provider &p) {
    // Prefix the URL length so model names containing punctuation stay unambiguous.
    return num(p.index) + L"." + num(p.url.size()) + L"." + p.url + p.model;
}
Provider savedProvider(int index) {
    auto p = preset(index);
    p.model = db->get(L"model." + num(p.index), p.model);
    if (p.index == 4)
        p.url = db->get(L"customUrl");
    p.prompt = db->get(L"prompt." + modelKey(p));
    p.effort = db->get(L"effort." + modelKey(p), p.effort);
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
struct ProbeResult {
    Text status;
    std::vector<Text> levels;
};
struct SettingsState {
    std::future<ProbeResult> pending;
    PositionEditor positions;
    TonePtr tone;
    std::future<TonePtr> decoding;
    bool previewing = false;
    std::map<Text, Text> edits;
    std::map<Text, std::vector<Text>> discovered;
    std::vector<Text> choices;
    Text setting(const Text &key, const Text &fallback = {}) const {
        auto it = edits.find(key);
        return it == edits.end() ? db->get(key, fallback) : it->second;
    }
    void stage(const Text &key, const Text &value, const Text &fallback = {}) {
        if (value == db->get(key, fallback))
            edits.erase(key);
        else
            edits[key] = value;
    }
    Text promptFor(const Provider &p) const { return setting(L"prompt." + modelKey(p)); }
    void stagePrompt(const Provider &p) { stage(L"prompt." + modelKey(p), p.prompt); }
    Text effortFor(const Provider &p) const { return setting(L"effort." + modelKey(p), p.effort); }
};
Text effortLabel(const Text &effort) {
    static const std::map<Text, Text> labels{
        {L"default", L"模型默认"}, {L"none", L"不思考"}, {L"on", L"开启思考"},
        {L"low", L"低"}, {L"medium", L"中"}, {L"high", L"高"}, {L"max", L"最高"}};
    auto it = labels.find(effort);
    return it == labels.end() ? effort : it->second;
}
void showPromptStatus(HWND w, SettingsState &state) {
    auto p = readProvider(w);
    bool valid = validate(p).empty();
    auto key = modelKey(p);
    auto known = state.discovered.find(key);
    auto &choices = state.choices;
    choices = known == state.discovered.end() ? effortOptions(p) : known->second;
    auto selectedEffort = state.effortFor(p);
    if (std::find(choices.begin(), choices.end(), selectedEffort) == choices.end()) {
        if (p.index == 1 && known == state.discovered.end())
            choices.push_back(selectedEffort);
        else if (known != state.discovered.end())
            state.stage(L"effort." + key, L"default", p.effort);
    }
    HWND combo = GetDlgItem(w, IDC_EFFORT);
    SendMessage(combo, CB_RESETCONTENT, 0, 0);
    size_t selectedIndex = 0;
    for (size_t i = 0; i < choices.size(); ++i) {
        auto label = effortLabel(choices[i]);
        SendMessage(combo, CB_ADDSTRING, 0, (LPARAM)label.c_str());
        if (choices[i] == selectedEffort)
            selectedIndex = i;
    }
    SendMessage(combo, CB_SETCURSEL, selectedIndex, 0);
    EnableWindow(combo, valid && choices.size() > 1 && !state.pending.valid());
    set(w, IDC_EFFORT_HINT, p.index == 1 && known == state.discovered.end() ? L"测试连接读取档位"
                           : choices.size() == 1 ? L"由模型决定"
                           : p.index == 3 ? L"始终开启思考"
                           : p.index == 4 ? L"需接口支持"
                           : p.index == 2 ? L"仅支持开关" : L"思考越多通常越慢");
    EnableWindow(GetDlgItem(w, IDC_PROMPT_EDIT), valid);
    set(w, IDC_PROMPT_STATUS, !valid ? L"请先填写模型和接口地址"
                              : state.promptFor(p).empty() ? L"当前模型使用默认提示词"
                                                           : L"当前模型使用自定义提示词");
}
Text readPrompt(HWND w) {
    auto text = value(w, IDC_PROMPT_TEXT);
    if (text.find_first_not_of(L" \t\r\n　") == Text::npos || text == defaultPrompt())
        return {};
    return text;
}
INT_PTR CALLBACK promptDialog(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        setDialogIcons(w);
        SetWindowLongPtr(w, DWLP_USER, lp);
        auto &p = *reinterpret_cast<Provider *>(lp);
        set(w, IDC_PROMPT_MODEL, p.name + L"  ·  " + p.model);
        set(w, IDC_PROMPT_TEXT, p.prompt.empty() ? defaultPrompt() : p.prompt);
        // Avoid the dialog manager selecting all text on first focus.
        SetFocus(GetDlgItem(w, IDC_PROMPT_TEXT));
        SendDlgItemMessageW(w, IDC_PROMPT_TEXT, EM_SETSEL, 0, 0);
        return FALSE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        EndDialog(w, IDCANCEL);
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDC_PROMPT_RESET) {
        set(w, IDC_PROMPT_TEXT, defaultPrompt());
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
        auto p = reinterpret_cast<Provider *>(GetWindowLongPtr(w, DWLP_USER));
        p->prompt = readPrompt(w);
        EndDialog(w, IDOK);
        return TRUE;
    }
    return FALSE;
}
void editPrompt(HWND w, SettingsState &state) {
    auto p = readProvider(w);
    p.prompt = state.promptFor(p);
    Modal guard;
    if (DialogBoxParam(instance, MAKEINTRESOURCE(IDD_PROMPT), w, promptDialog, (LPARAM)&p) != IDOK)
        return;
    state.stagePrompt(p);
    showPromptStatus(w, state);
}
void showTone(HWND w, const TonePtr &tone) {
    set(w, IDC_SOUND_NAME, tone ? tone->name : L"清跃 A（内置默认）");
    set(w, IDC_SOUND_INFO, toneDetails(tone));
    EnableWindow(GetDlgItem(w, IDC_SOUND_RESET), bool(tone));
}
void stopPreview(HWND w, SettingsState &state) {
    if (!state.previewing)
        return;
    KillTimer(w, 3);
    stopReminder();
    state.previewing = false;
    set(w, IDC_SOUND_PREVIEW, L"试听");
}
void chooseTone(HWND w, SettingsState &state) {
    stopPreview(w, state);
    Modal guard;
    std::vector<wchar_t> path(32768);
    OPENFILENAMEW pick{sizeof(pick)};
    pick.hwndOwner = w;
    auto title = L"选择本地提示音（" + toneLimits() + L"）";
    pick.lpstrTitle = title.c_str();
    pick.lpstrFilter = L"音频文件 (*.wav;*.mp3;*.m4a;*.flac)\0*.wav;*.mp3;*.m4a;*.flac\0";
    pick.lpstrFile = path.data();
    pick.nMaxFile = DWORD(path.size());
    pick.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetOpenFileNameW(&pick))
        return;
    std::packaged_task<TonePtr()> decode([file = Text(path.data())] {
        winrt::init_apartment();
        struct Apartment {
            ~Apartment() { winrt::uninit_apartment(); }
        } apartment;
        return importTone(file);
    });
    auto future = decode.get_future();
    std::thread(std::move(decode)).detach();
    state.decoding = std::move(future);
    for (int id : {IDC_SOUND_CHOOSE, IDC_SOUND_PREVIEW, IDC_SOUND_RESET, IDOK})
        EnableWindow(GetDlgItem(w, id), FALSE);
    set(w, IDC_SOUND_INFO, L"正在读取音频…");
    SetTimer(w, 2, 50, nullptr);
}
void finishImport(HWND w, SettingsState &state) {
    if (!state.decoding.valid() ||
        state.decoding.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    KillTimer(w, 2);
    Text failure;
    try {
        state.tone = state.decoding.get();
    } catch (ToneLimit limit) {
        failure = limit == ToneLimit::FileSize ? L"文件过大。" : L"音频过长。";
        failure += L"提示音" + toneLimits() + L"，请重新选择。";
    } catch (...) {
        failure = L"无法读取音频。请选择有效的单声道或双声道 WAV、MP3、M4A 或 FLAC 文件。";
    }
    showTone(w, state.tone);
    EnableWindow(GetDlgItem(w, IDC_SOUND_CHOOSE), TRUE);
    EnableWindow(GetDlgItem(w, IDC_SOUND_PREVIEW), TRUE);
    EnableWindow(GetDlgItem(w, IDOK), !state.pending.valid());
    if (!failure.empty())
        MessageBoxW(w, failure.c_str(), L"提示音导入失败", MB_OK | MB_ICONWARNING);
}
const wchar_t *marginNames[] = {L"Top", L"Bottom", L"Left", L"Right"};
void savePositions(const Placement &sidebar, const Placement &popup) {
    db->set(L"left", num(sidebar.anchor == Anchor::Left));
    db->set(L"reminderPosition", num(int(popup.anchor)));
    db->set(L"display", screens[sidebar.monitor].szDevice);
    db->set(L"popupDisplay", screens[popup.monitor].szDevice);
    for (int i = 0; i < 4; ++i) {
        db->set(Text(L"popup") + marginNames[i], num(popup.margins[i]));
        db->set(Text(L"sidebar") + marginNames[i], num(sidebar.margins[i]));
    }
}
void saveLocalOptions(const Options &v, const Options &old, const SettingsState &state) {
    savePositions(v.sidebar, v.popup);
    db->set(L"sound", num(v.sound));
    if (v.tone != old.tone)
        db->saveTone(v.tone);
    for (const auto &[key, value] : state.edits)
        db->set(key, value);
}
bool changed(const Placement &a, const Placement &b) {
    return a.anchor != b.anchor || a.monitor != b.monitor || a.margins != b.margins;
}
INT_PTR CALLBACK config(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    try {
        if (msg == WM_INITDIALOG) {
            setDialogIcons(w);
            SetWindowLongPtr(w, DWLP_USER, lp);
            status(w);
            auto &state = *reinterpret_cast<SettingsState *>(lp);
            state.positions.init(w);
            state.tone = opt.tone;
            showTone(w, state.tone);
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
            SendDlgItemMessage(w, 26, EM_SETCUEBANNER, FALSE, (LPARAM)L"完整的 Chat Completions 地址");
            fillProvider(w, opt.provider.index);
            showPromptStatus(w, state);
            SendDlgItemMessage(w, 25, EM_SETCUEBANNER, FALSE,
                               (LPARAM)L"进程名，用分号分隔，如 WeChat.exe");
            return TRUE;
        }
        auto state = reinterpret_cast<SettingsState *>(GetWindowLongPtr(w, DWLP_USER));
        if (msg == WM_SIZE && wp == SIZE_MINIMIZED && state)
            stopPreview(w, *state);
        if (msg == WM_DESTROY && state) {
            stopPreview(w, *state);
            state->tone.reset();
            state->decoding = {};
        }
        if (msg == WM_NCDESTROY && settingsWindow == w)
            settingsWindow = nullptr;
        if (state && state->positions.handle(w, msg, wp, lp))
            return TRUE;
        if (msg == WM_TIMER && state && wp == 2) {
            finishImport(w, *state);
            return TRUE;
        }
        if (msg == WM_TIMER && state && wp == 3) {
            stopPreview(w, *state);
            return TRUE;
        }
        if (msg == WM_TIMER && wp == 1 && state) {
            if (state->pending.valid() &&
                state->pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                KillTimer(w, 1);
                EnableWindow(GetDlgItem(w, IDOK), !state->decoding.valid());
                for (int i : {22, 23, 24, 26, 27})
                    EnableWindow(GetDlgItem(w, i), TRUE);
                auto result = state->pending.get();
                if (!result.levels.empty())
                    state->discovered[modelKey(readProvider(w))] = std::move(result.levels);
                showPromptStatus(w, *state);
                set(w, 28, result.status);
            }
            return TRUE;
        }
        if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
            DestroyWindow(w);
            return TRUE;
        }
        if (msg != WM_COMMAND || !state)
            return FALSE;
        if (LOWORD(wp) == IDC_SOUND_PREVIEW && HIWORD(wp) == BN_CLICKED) {
            if (state->previewing) {
                stopPreview(w, *state);
            } else if (playReminder(state->tone)) {
                set(w, IDC_SOUND_PREVIEW, L"停止");
                state->previewing = true;
                SetTimer(w, 3, toneDuration(state->tone) + 100, nullptr);
            } else {
                MessageBoxW(w, L"无法播放，请检查音频输出设备。", L"提示音", MB_OK | MB_ICONWARNING);
            }
            return TRUE;
        }
        if (LOWORD(wp) == IDC_SOUND_CHOOSE && HIWORD(wp) == BN_CLICKED) {
            chooseTone(w, *state);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_SOUND_RESET && HIWORD(wp) == BN_CLICKED) {
            stopPreview(w, *state);
            state->tone.reset();
            showTone(w, state->tone);
            return TRUE;
        }
        if (LOWORD(wp) == IDC_PROMPT_EDIT && HIWORD(wp) == BN_CLICKED) {
            editPrompt(w, *state);
            return TRUE;
        }
        if (LOWORD(wp) == 22 && HIWORD(wp) == CBN_SELCHANGE) {
            fillProvider(w, int(SendDlgItemMessage(w, 22, CB_GETCURSEL, 0, 0)));
            showPromptStatus(w, *state);
            return TRUE;
        }
        if ((LOWORD(wp) == 26 || LOWORD(wp) == 24 || LOWORD(wp) == 23) && HIWORD(wp) == EN_CHANGE) {
            if (LOWORD(wp) == 26)
                keyHint(w);
            if (LOWORD(wp) != 24)
                showPromptStatus(w, *state);
            set(w, 28, L"使用纯色测试图，可能产生费用。");
            return TRUE;
        }
        if (LOWORD(wp) == IDC_EFFORT && HIWORD(wp) == CBN_SELCHANGE) {
            auto p = readProvider(w);
            auto i = SendDlgItemMessage(w, IDC_EFFORT, CB_GETCURSEL, 0, 0);
            if (i != CB_ERR)
                state->stage(L"effort." + modelKey(p), state->choices.at(i), p.effort);
            set(w, 28, L"使用纯色测试图，可能产生费用。");
            return TRUE;
        }
        if (LOWORD(wp) == 27 && state) {
            auto p = readProvider(w);
            p.effort = state->effortFor(p);
            if (auto err = validate(p); !err.empty()) {
                set(w, 28, err);
                return TRUE;
            }
            std::packaged_task<ProbeResult()> test([p, key = value(w, 24)]() mutable {
                ProbeResult result;
                result.status = probe(p, std::move(key), &result.levels);
                return result;
            });
            state->pending = test.get_future();
            std::thread(std::move(test)).detach();
            for (int i : {22, 23, 24, 26, 27, IDC_EFFORT, IDOK})
                EnableWindow(GetDlgItem(w, i), FALSE);
            set(w, 28, L"正在测试图像请求…");
            SetTimer(w, 1, 150, nullptr);
            return TRUE;
        }
        if (LOWORD(wp) != IDOK)
            return FALSE;
        if (state->pending.valid() || state->decoding.valid())
            return TRUE;
        Options v = opt;
        v.tone = state->tone;
        v.minutes = GetDlgItemInt(w, 20, nullptr, FALSE);
        v.days = GetDlgItemInt(w, 21, nullptr, FALSE);
        if (v.minutes < 1 || v.minutes > 1440 || v.days < 0 || v.days > 3650 || value(w, 21).empty()) {
            error(L"稍后时间可设为 1–1440 分钟，原图保留 0–3650 天。");
            return TRUE;
        }
        v.sidebar = state->positions.sidebar;
        v.popup = state->positions.popup;
        auto mode = SendDlgItemMessage(w, 17, CB_GETCURSEL, 0, 0);
        v.remind = mode != 2;
        if (v.remind)
            v.repeat = mode == 0;
        v.sound = !!IsDlgButtonChecked(w, 18);
        v.privateCard = !!IsDlgButtonChecked(w, 19);
        v.provider = readProvider(w);
        v.provider.effort = state->effortFor(v.provider);
        v.provider.prompt = state->promptFor(v.provider);
        v.exclusions = value(w, 25);
        for (int i = 0; i < 2; ++i)
            v.hot[i] = WORD(SendDlgItemMessage(w, 11 + i, HKM_GETHOTKEY, 0, 0));
        bool switched = v.provider.url != opt.provider.url || v.provider.index != opt.provider.index ||
                        v.provider.model != opt.provider.model;
        // Local edits do not require cloud credentials or hotkey registration.
        bool localChanged = v.sound != opt.sound || v.tone != opt.tone || !state->edits.empty() ||
                            changed(v.sidebar, opt.sidebar) || changed(v.popup, opt.popup);
        if (localChanged && !switched &&
            !GetWindowTextLengthW(GetDlgItem(w, 24)) && v.exclusions == opt.exclusions &&
            v.minutes == opt.minutes && v.days == opt.days && v.remind == opt.remind &&
            v.repeat == opt.repeat && v.privateCard == opt.privateCard &&
            v.hot[0] == opt.hot[0] && v.hot[1] == opt.hot[1]) {
            db->transaction([&] { saveLocalOptions(v, opt, *state); });
            opt = v;
            DestroyWindow(w);
            closePanel();
            hideCard();
            return TRUE;
        }
        if (auto err = validate(v.provider); !err.empty()) {
            error(err.c_str());
            return TRUE;
        }
        v.cloud = true;
        auto old = opt;
        opt = v;
        registerKeys();
        if (!opt.registered[0] || !opt.registered[1]) {
            SendDlgItemMessage(w, 60, BM_CLICK, 0, 0);
            status(w);
            opt = old;
            registerKeys();
            return TRUE;
        }
        auto key = value(w, 24);
        if (!saveKey(v.provider, key)) {
            SendDlgItemMessage(w, 60, BM_CLICK, 0, 0);
            opt = old;
            registerKeys();
            error(L"请填写有效密钥，以便保存在 Windows 凭据管理器中。");
            return TRUE;
        }
        if (switched || v.exclusions != old.exclusions)
            ++generation;
        try {
            db->transaction([&] {
                db->set(L"hot1", num(v.hot[0]));
                db->set(L"hot2", num(v.hot[1]));
                saveLocalOptions(v, old, *state);
                db->set(L"minutes", num(v.minutes));
                db->set(L"days", num(v.days));
                db->set(L"remind", num(v.remind));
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
        DestroyWindow(w);
        closePanel();
        hideCard();
        cleanImages();
        refresh();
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
    bool previewOnly = false;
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
        if (p.task)
            SetWindowTextW(w, p.add ? L"DoSoon · 添加子任务" : L"DoSoon · 编辑标题");
        set(w, 10, p.text);
        composing = false;
        HWND field = GetDlgItem(w, 10);
        SetWindowSubclass(field, ime, 1, 0);
        SendMessage(field, EM_SETLIMITTEXT, 4096, 0);
        auto hint = !p.task ? L"记下稍后要做的事…" : p.add ? L"输入子任务…" : L"输入任务标题…";
        SendMessageW(field, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(hint));
        if (p.previewOnly)
            return FALSE;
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
            if (text.find_first_not_of(L" \t\r\n") == Text::npos)
                return TRUE;
            try {
                if (!p.task)
                    db->save({0, now(), p.app, text, L""}, false);
                else if (p.add)
                    db->addStep(p.task, text, p.step);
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
        // The source switch can replace one note field with an image and caption.
        InvalidateRect(w, nullptr, TRUE);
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
            SetFocus(GetDlgItem(w, 30));
            SendDlgItemMessageW(w, 30, EM_SETSEL, 0, 0);
            return FALSE;
        }
        auto ptr = reinterpret_cast<Preview *>(GetWindowLongPtr(w, DWLP_USER));
        if (!ptr)
            return FALSE;
        auto &p = *ptr;
        if (msg == WM_DRAWITEM && wp == 33 && p.image) {
            auto item = reinterpret_cast<DRAWITEMSTRUCT *>(lp);
            auto r = item->rcItem;
            Gdiplus::Graphics g(item->hDC);
            g.Clear(Gdiplus::Color(246, 246, 246));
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
bool verifyEffortSettings() {
    auto choose = [](int index, int action) {
        SettingsState state;
        auto w = CreateDialogParam(instance, MAKEINTRESOURCE(102), nullptr, config, (LPARAM)&state);
        if (!w)
            return false;
        settingsWindow = w;
        auto combo = GetDlgItem(w, IDC_EFFORT);
        bool ok = SendMessage(combo, CB_GETCOUNT, 0, 0) == 5 &&
                  state.choices.at(SendMessage(combo, CB_GETCURSEL, 0, 0)) == opt.provider.effort;
        SendMessage(combo, CB_SETCURSEL, index, 0);
        SendMessage(w, WM_COMMAND, MAKEWPARAM(IDC_EFFORT, CBN_SELCHANGE), (LPARAM)combo);
        set(w, 23, L"another-model");
        ok = ok && SendMessage(combo, CB_GETCURSEL, 0, 0) == 1;
        set(w, 23, opt.provider.model);
        ok = ok && SendMessage(combo, CB_GETCURSEL, 0, 0) == index;
        SendMessage(w, WM_COMMAND, action, 0);
        loadOptions();
        return ok && !settingsWindow && !opt.cloud;
    };
    return opt.provider.effort == L"none" && choose(3, IDOK) && opt.provider.effort == L"high" &&
           choose(1, IDCANCEL) && opt.provider.effort == L"high" &&
           choose(1, IDOK) && opt.provider.effort == L"none";
}
bool verifyPromptSettings() {
    auto p = opt.provider;
    auto editor = CreateDialogParam(instance, MAKEINTRESOURCE(IDD_PROMPT), host, promptDialog, (LPARAM)&p);
    if (!editor)
        return false;
    const Text custom = L"标题用动词开头。\r\n拆分独立任务。";
    bool ok = value(editor, IDC_PROMPT_TEXT) == defaultPrompt() && readPrompt(editor).empty();
    set(editor, IDC_PROMPT_TEXT, L" \r\n　");
    ok = ok && readPrompt(editor).empty();
    set(editor, IDC_PROMPT_TEXT, custom);
    p.prompt = readPrompt(editor);
    SendDlgItemMessage(editor, IDC_PROMPT_RESET, BM_CLICK, 0, 0);
    ok = ok && p.prompt == custom && value(editor, IDC_PROMPT_TEXT) == defaultPrompt();
    DestroyWindow(editor);
    auto apply = [&](const Text &prompt, int action) {
        SettingsState state;
        auto w = CreateDialogParam(instance, MAKEINTRESOURCE(102), nullptr, config, (LPARAM)&state);
        if (!w)
            return false;
        settingsWindow = w;
        auto current = readProvider(w);
        current.prompt = prompt;
        state.stagePrompt(current);
        set(w, 23, L"another-model");
        bool isolated = state.promptFor(readProvider(w)).empty();
        set(w, 23, current.model);
        bool restored = state.promptFor(readProvider(w)) == prompt;
        SendMessage(w, WM_COMMAND, action, 0);
        loadOptions();
        return isolated && restored && !settingsWindow && db->get(L"provider").empty();
    };
    return ok && apply(custom, IDOK) && opt.provider.prompt == custom &&
           apply({}, IDCANCEL) && opt.provider.prompt == custom &&
           apply({}, IDOK) && opt.provider.prompt.empty();
}
bool verifySoundSettings() {
    if (toneDuration(nullptr) != 925)
        return false;
    // Use an in-memory copy to exercise the same completion path as a file selection.
    auto res = FindResourceW(instance, MAKEINTRESOURCEW(IDW_REMINDER), L"WAVE");
    auto audio = static_cast<const BYTE *>(LockResource(LoadResource(instance, res)));
    auto tone = std::make_shared<Tone>();
    tone->name = L"我的 & 提醒.wav";
    tone->sourceBytes = SizeofResource(instance, res);
    tone->wav.assign(audio, audio + tone->sourceBytes);
    SettingsState sound;
    auto open = [&] {
        settingsWindow = CreateDialogParam(instance, MAKEINTRESOURCE(102), nullptr, config, (LPARAM)&sound);
        return settingsWindow;
    };
    auto dialog = open();
    if (!dialog)
        return false;
    std::promise<TonePtr> imported;
    sound.decoding = imported.get_future();
    imported.set_value(tone);
    SendMessage(dialog, WM_TIMER, 2, 0);
    bool ok = !opt.tone && value(dialog, IDC_SOUND_NAME) == tone->name &&
              value(dialog, IDC_SOUND_INFO) == toneDetails(tone) && !IsDlgButtonChecked(dialog, 18);
    CheckDlgButton(dialog, 18, BST_CHECKED);
    SendMessage(dialog, WM_COMMAND, IDOK, 0);
    loadOptions();
    if (!ok || settingsWindow || !opt.tone || !opt.sound || opt.tone->wav != tone->wav)
        return false;
    dialog = open();
    if (!dialog)
        return false;
    SendDlgItemMessage(dialog, IDC_SOUND_RESET, BM_CLICK, 0, 0);
    ok = !sound.tone && !IsWindowEnabled(GetDlgItem(dialog, IDC_SOUND_RESET));
    SendMessage(dialog, WM_COMMAND, IDCANCEL, 0);
    loadOptions();
    if (!ok || !opt.tone || opt.tone->name != tone->name)
        return false;
    dialog = open();
    if (!dialog)
        return false;
    SendDlgItemMessage(dialog, IDC_SOUND_RESET, BM_CLICK, 0, 0);
    SendMessage(dialog, WM_COMMAND, IDOK, 0);
    loadOptions();
    return !settingsWindow && !opt.tone && opt.sound && !db->loadTone() && db->get(L"provider").empty();
}
} // namespace
void previewDialogs() {
    // Hidden windows use the same controls and initializers as the real dialogs.
    auto show = [](int resource, DLGPROC proc, void *data, const wchar_t *name) {
        auto w = CreateDialogParamW(instance, MAKEINTRESOURCEW(resource), nullptr, proc, LPARAM(data));
        if (!w || IsWindowVisible(w))
            throw std::runtime_error("hidden dialog");
        try {
            snapshotDialog(w, name);
            if (resource == 102) {
                SendDlgItemMessageW(w, 61, BM_CLICK, 0, 0);
                snapshotDialog(w, L"settings-position.png");
                SendDlgItemMessageW(w, 62, BM_CLICK, 0, 0);
                SetDlgItemInt(w, 75, 203, FALSE);
                SetDlgItemInt(w, 76, 158, FALSE);
                snapshotDialog(w, L"settings-sidebar.png");
                checkSliderRepaints(w);
            }
        } catch (...) {
            DestroyWindow(w);
            throw;
        }
        DestroyWindow(w);
    };
    Input note{0, 0, false, L"整理会议纪要，发给设计组", L"速记", true};
    show(101, input, &note, L"text-entry.png");
    SettingsState state;
    show(102, config, &state, L"settings.png");
    auto p = opt.provider;
    show(IDD_PROMPT, promptDialog, &p, L"settings-prompt.png");
    Preview record{L"整理会议纪要", {{1, now(), L"速记", note.text, L""}}};
    show(103, preview, &record, L"detail.png");
}
DeletePlan planDeletion(const std::set<Id> &ids) {
    DeletePlan plan;
    size_t explicitCount = 0;
    // Walk the full preorder, including folded descendants omitted from the sidebar.
    for (auto &t : tasks) {
        int branchDepth = -1;
        auto visit = [&](Id id, int depth, const Text &title) {
            bool chosen = ids.count(id) != 0;
            if (depth <= branchDepth)
                branchDepth = -1;
            if (branchDepth < 0) {
                if (!chosen)
                    return;
                plan.roots.push_back(id);
                branchDepth = depth;
                if (!plan.details.empty())
                    plan.details += L"\r\n";
                if (depth)
                    plan.details += L"所属任务　" + t.title + L"\r\n";
            }
            ++plan.total;
            if (chosen)
                ++explicitCount;
            plan.details.append(std::min(8, depth - branchDepth), L'　');
            plan.details += chosen ? (depth ? L"选中子项　" : L"选中任务　") : L"随同删除　";
            plan.details += title + L"\r\n";
        };
        visit(t.id, 0, t.title);
        for (auto &s : t.steps)
            visit(s.id, s.depth, s.title);
    }
    if (!explicitCount || explicitCount != ids.size())
        return {};
    if (plan.total == explicitCount)
        plan.summary = explicitCount == 1 ? L"确定删除以下项目吗？"
                                         : L"确定删除选中的 " + num(explicitCount) + L" 项吗？";
    else
        plan.summary = L"已选 " + num(explicitCount) + L" 项，另含 " + num(plan.total - explicitCount) +
                       L" 个子项，共删除 " + num(plan.total) + L" 项。";
    return plan;
}
bool confirmDeletion(const DeletePlan &plan) {
    return !plan.roots.empty() &&
           DialogBoxParam(instance, MAKEINTRESOURCE(IDD_DELETE), panel, deletionDialog, (LPARAM)&plan) == IDOK;
}
bool verifyDeletionDialog(const DeletePlan &plan) {
    auto w = CreateDialogParam(instance, MAKEINTRESOURCE(IDD_DELETE), nullptr, deletionDialog, (LPARAM)&plan);
    if (!w)
        return false;
    bool ok = value(w, IDC_DELETE_SUMMARY) == plan.summary && value(w, IDC_DELETE_ITEMS) == plan.details &&
              value(w, IDOK) == L"删除 " + num(plan.total) + L" 项" &&
              LOWORD(SendMessage(w, DM_GETDEFID, 0, 0)) == IDCANCEL;
    DestroyWindow(w);
    return ok;
}
bool verifySettings() {
    // The real settings initializer runs against the in-memory smoke-test database.
    if (opt.popup.anchor != Anchor::BottomRight)
        return false;
    db->set(L"left", L"1");
    db->set(L"reminderPosition", L"99");
    loadOptions();
    if (opt.popup.anchor != Anchor::BottomLeft)
        return false;
    db->set(L"reminderPosition", L"6");
    loadOptions();
    SettingsState test;
    auto w = CreateDialogParam(instance, MAKEINTRESOURCE(102), nullptr, config, (LPARAM)&test);
    if (!w)
        return false;
    bool ok = !GetWindow(w, GW_OWNER) && (GetWindowLongPtr(w, GWL_EXSTYLE) & WS_EX_APPWINDOW) &&
              SendDlgItemMessage(w, 17, CB_GETCURSEL, 0, 0) == 0 &&
              GetDlgItem(w, IDC_SOUND_PREVIEW) && test.positions.popup.anchor == Anchor::Left &&
              readProvider(w).model == L"deepseek-flash";
    settingsWindow = w;
    ok = ok && !busy;
    auto &editor = test.positions;
    auto view = GetDlgItem(w, 64);
    auto actualScreens = screens;
    screens.resize(2);
    screens[0].rcWork = screens[0].rcMonitor = {0, 0, 2560, 1440};
    screens[1].rcWork = screens[1].rcMonitor = {-1130, -368, 0, 1440};
    wcscpy_s(screens[0].szDevice, L"DISPLAY1");
    wcscpy_s(screens[1].szDevice, L"DISPLAY2");
    editor.popup.monitor = editor.sidebar.monitor = 0;
    SendDlgItemMessage(w, 61, BM_CLICK, 0, 0);
    ok = ok && verifyTargets(view, editor);
    for (int i = 0; i < 5; ++i)
        SendMessage(view, WM_KEYDOWN, VK_RIGHT, 0);
    SetDlgItemInt(w, 78, 72, FALSE);
    ok = ok && editor.page == 1 && editor.popup.monitor == 1 && editor.popup.anchor == Anchor::Right &&
         editor.popup.margins[3] == 72 && SendDlgItemMessage(w, 74, TBM_GETPOS, 0, 0) == 72;
    SendDlgItemMessage(w, 62, BM_CLICK, 0, 0);
    ok = ok && verifyTargets(view, editor);
    SendDlgItemMessage(w, 74, TBM_SETPOS, TRUE, 48);
    SendMessage(w, WM_HSCROLL, TB_THUMBTRACK, (LPARAM)GetDlgItem(w, 74));
    ok = ok && editor.page == 2 && editor.sidebar.monitor == 0 && editor.sidebar.anchor == Anchor::Right &&
         GetDlgItemInt(w, 78, nullptr, FALSE) == 48 && editor.popup.margins[3] == 72;
    db->transaction([&] { savePositions(editor.sidebar, editor.popup); });
    loadOptions();
    ok = ok && db->get(L"popupDisplay") == L"DISPLAY2" && db->get(L"display") == L"DISPLAY1" &&
         opt.popup.margins[3] == 72 && opt.sidebar.margins[3] == 48 && opt.popup.anchor == Anchor::Right;
    SendDlgItemMessage(w, 80, BM_CLICK, 0, 0);
    ok = ok && editor.sidebar.margins[3] == 28 && editor.popup.margins[3] == 72;
    screens.resize(1);
    opt.sidebar.monitor = opt.popup.monitor = 0;
    SendMessage(w, DisplaysChanged, 0, 0);
    ok = ok && editor.popup.monitor == 0 && editor.sidebar.monitor == 0;
    screens = actualScreens;
    SendMessage(w, DisplaysChanged, 0, 0);
    SendDlgItemMessage(w, 60, BM_CLICK, 0, 0);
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
    SendMessage(w, WM_CLOSE, 0, 0);
    if (!ok || settingsWindow || opt.sidebar.margins[3] != 48)
        return false;
    SettingsState second;
    settingsWindow = CreateDialogParam(instance, MAKEINTRESOURCE(102), nullptr, config, (LPARAM)&second);
    if (!settingsWindow)
        return false;
    SendDlgItemMessage(settingsWindow, 61, BM_CLICK, 0, 0);
    SetDlgItemInt(settingsWindow, 78, 56, FALSE);
    SendMessage(settingsWindow, WM_COMMAND, IDOK, 0);
    bool saved = !settingsWindow && db->get(L"popupRight") == L"56" && db->get(L"provider").empty();
    if (settingsWindow)
        DestroyWindow(settingsWindow);
    return saved && verifySoundSettings() && verifyPromptSettings() && verifyEffortSettings();
}
void loadOptions() {
    opt.hot[0] = WORD(option(L"hot1", opt.hot[0]));
    opt.hot[1] = WORD(option(L"hot2", opt.hot[1]));
    opt.sidebar.anchor = option(L"left", 0) ? Anchor::Left : Anchor::Right;
    int anchor = option(L"reminderPosition", -1);
    if (anchor == 6)
        opt.popup.anchor = opt.sidebar.anchor;
    else if (anchor < 0 || anchor > int(Anchor::Right))
        opt.popup.anchor = opt.left() ? Anchor::BottomLeft : Anchor::BottomRight;
    else
        opt.popup.anchor = Anchor(anchor);
    for (int i = 0; i < 4; ++i) {
        auto margin = [&](Text key) { return std::clamp(option(key.c_str(), 28), 0, maxMargin); };
        opt.sidebar.margins[i] = margin(Text(L"sidebar") + marginNames[i]);
        opt.popup.margins[i] = margin(Text(L"popup") + marginNames[i]);
    }
    opt.minutes = option(L"minutes", 5);
    opt.days = option(L"days", 7);
    opt.remind = !!option(L"remind", 1);
    opt.sound = !!option(L"sound", 0);
    opt.tone = db->loadTone();
    if (opt.tone && !toneDuration(opt.tone))
        opt.tone.reset();
    opt.privateCard = !!option(L"privacy", 0);
    opt.repeat = !!option(L"repeat", 1);
    opt.provider = savedProvider(option(L"provider", 0));
    opt.cloud = !!option(L"cloud", 0);
    opt.exclusions = db->get(L"exclude");
}
void settings() {
    closePanel();
    hideCard();
    if (!settingsWindow) {
        static SettingsState state;
        state = {};
        settingsWindow = CreateDialogParam(instance, MAKEINTRESOURCE(102), nullptr, config, (LPARAM)&state);
        if (!settingsWindow) {
            error(L"无法打开设置窗口。");
            return;
        }
    }
    ShowWindow(settingsWindow, IsIconic(settingsWindow) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(settingsWindow);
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
    auto saved = DialogBoxParam(instance, MAKEINTRESOURCE(101), nullptr, input, (LPARAM)&p);
    restore();
    if (saved == 1) {
        if (!task)
            feedback();
        if (add)
            folded.erase(step ? step : task);
        refresh();
    }
}
void detail(const Task &t, Id step) {
    Modal guard;
    if (!opt.repeat)
        db->seen(t.id);
    Preview p{t.title, db->sources(step ? step : t.id)};
    for (auto &s : t.steps)
        if (s.id == step)
            p.title = s.title;
    if (!p.sources.empty())
        DialogBoxParam(instance, MAKEINTRESOURCE(103), nullptr, preview, (LPARAM)&p);
    refresh();
}
