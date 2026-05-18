#include "InputManager.h"

#include <cstring>

namespace {

constexpr int kAsciiBase = 1000;

bool containsMappedChar(const std::vector<char>& word, const char* options)
{
    for (char c : word) {
        for (const char* option = options; *option != '\0'; ++option) {
            if (c == *option) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace

bool InputManager::consumeKey(KeyTracker& tracker, bool pressed, uint32_t now)
{
    if (!pressed) {
        tracker.down = false;
        return false;
    }

    if (!tracker.down && now - tracker.lastFired >= kDebounceMs) {
        tracker.down      = true;
        tracker.lastFired = now;
        return true;
    }

    return false;
}

bool InputManager::isMenuChar(char c) const
{
    return c == '`' || c == '~';
}

bool InputManager::isUpChar(char c) const
{
    return c == ';' || c == ':';
}

bool InputManager::isLeftChar(char c) const
{
    return c == ',' || c == '<';
}

bool InputManager::isDownChar(char c) const
{
    return c == '.' || c == '>';
}

bool InputManager::isRightChar(char c) const
{
    return c == '/' || c == '?';
}

bool InputManager::shouldUseFnPaging(AppScreen screen) const
{
    return screen == AppScreen::Terminal;
}

FrameInput InputManager::capture(
    const Keyboard_Class::KeysState& status, AppScreen screen, HomePanel activePanel)
{
    FrameInput input;
    const uint32_t now = millis();
    const bool terminalPanelNav = screen == AppScreen::Terminal && activePanel != HomePanel::Chat;
    const bool navMode = screen != AppScreen::Terminal || terminalPanelNav;
    const bool fnPaging = shouldUseFnPaging(screen);

    const bool rawLeft  = containsMappedChar(status.word, ",<");
    const bool rawRight = containsMappedChar(status.word, "/?");

    input.menu      = consumeKey(menuTracker_, containsMappedChar(status.word, "`~"), now);
    input.confirm   = consumeKey(confirmTracker_, status.enter, now);
    input.backspace = consumeKey(backspaceTracker_, status.del, now);
    input.up        = consumeKey(upTracker_, navMode && containsMappedChar(status.word, ";:"), now);
    input.left      = consumeKey(leftTracker_, navMode && rawLeft && !status.fn, now);
    input.down      = consumeKey(downTracker_, navMode && containsMappedChar(status.word, ".>"), now);
    input.right     = consumeKey(rightTracker_, navMode && rawRight && !status.fn, now);
    input.panelPrev = consumeKey(panelPrevTracker_, fnPaging && status.fn && rawLeft, now);
    input.panelNext = consumeKey(panelNextTracker_, fnPaging && status.fn && rawRight, now);

    bool currentAscii[128];
    std::memset(currentAscii, 0, sizeof(currentAscii));

    for (char c : status.word) {
        const uint8_t code = static_cast<uint8_t>(c);
        if (code >= 128) {
            continue;
        }
        currentAscii[code] = true;
    }

    for (size_t code = 0; code < asciiTrackers_.size(); ++code) {
        if (!currentAscii[code]) {
            asciiTrackers_[code].down = false;
            continue;
        }

        const char c = static_cast<char>(code);
        const bool reserved = isMenuChar(c) ||
                              (navMode && (isUpChar(c) || isLeftChar(c) || isDownChar(c) || isRightChar(c))) ||
                              (fnPaging && status.fn && (isLeftChar(c) || isRightChar(c)));
        if (reserved) {
            continue;
        }

        if (consumeKey(asciiTrackers_[code], true, now)) {
            input.text.push_back(c);
        }
    }

    return input;
}
