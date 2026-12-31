#pragma once
#include <windows.h>
#include <commctrl.h>
#include <string>

// The panel is owner-drawn and never takes focus. Its own hit test selects the
// current tool; the common control handles hover timing and screen placement.
class PanelTips {
    HWND window = nullptr;
    TOOLINFOW tool{};
    RECT target{};
    std::wstring text;

  public:
    void hide() {
        if (text.empty())
            return;
        SendMessageW(window, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        text.clear();
    }

    void move(HWND owner, POINT client, const std::wstring &caption, RECT bounds = {}) {
        if (caption.empty()) {
            hide();
            return;
        }
        if (!window) {
            // An owned popup is destroyed with the panel.
            window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, nullptr,
                                     WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, owner, nullptr,
                                     GetModuleHandleW(nullptr), nullptr);
            if (!window)
                return;
            tool.cbSize = sizeof(tool);
            tool.hwnd = owner;
            tool.uId = 1;
            tool.uFlags = TTF_TRANSPARENT;
        }
        // Two adjacent rows can have the same caption. Reset the hover timer on each new target.
        if (text != caption || !EqualRect(&target, &bounds)) {
            hide();
            target = bounds;
            text = caption;
            tool.lpszText = text.data();
            GetClientRect(owner, &tool.rect);
            if (!SendMessageW(window, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool))) {
                text.clear();
                return;
            }
        }
        // Relay real client pixels, not the 96-DPI coordinates used for drawing.
        MSG event{owner, WM_MOUSEMOVE, 0, MAKELPARAM(client.x, client.y), DWORD(GetMessageTime()),
                  client};
        ClientToScreen(owner, &event.pt);
        SendMessageW(window, TTM_RELAYEVENT, WPARAM(GetMessageExtraInfo()),
                     reinterpret_cast<LPARAM>(&event));
    }
};
