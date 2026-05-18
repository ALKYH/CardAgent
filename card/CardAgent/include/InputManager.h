#pragma once

#include "CardAgentTypes.h"
#include "M5Cardputer.h"

#include <array>

class InputManager {
public:
    FrameInput capture(
        const Keyboard_Class::KeysState& status, AppScreen screen, HomePanel activePanel);

private:
    struct KeyTracker {
        bool down          = false;
        uint32_t lastFired = 0;
    };

    static constexpr uint32_t kDebounceMs = 70;

    std::array<KeyTracker, 128> asciiTrackers_{};
    KeyTracker menuTracker_;
    KeyTracker confirmTracker_;
    KeyTracker backspaceTracker_;
    KeyTracker upTracker_;
    KeyTracker leftTracker_;
    KeyTracker downTracker_;
    KeyTracker rightTracker_;
    KeyTracker panelPrevTracker_;
    KeyTracker panelNextTracker_;

    bool consumeKey(KeyTracker& tracker, bool pressed, uint32_t now);
    bool isMenuChar(char c) const;
    bool isUpChar(char c) const;
    bool isLeftChar(char c) const;
    bool isDownChar(char c) const;
    bool isRightChar(char c) const;
    bool shouldUseFnPaging(AppScreen screen) const;
};
