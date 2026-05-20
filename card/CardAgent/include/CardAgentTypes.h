#pragma once

#include <Arduino.h>

#include <string>
#include <vector>

enum class AppScreen {
    Splash,
    BootLog,
    Terminal,
    TextViewer,
    SettingsMenu,
    SettingsBle,
    SettingsWifi,
    SettingsDisplay,
    SettingsAbout,
};

enum class HomePanel {
    Chat = 0,
    Monitor = 1,
    Files = 2,
};

struct AppSettings {
    uint8_t brightness      = 180;
    bool bootAnimation      = true;
    bool bleEnabled         = true;
    bool wifiEnabled        = false;
    std::string preferredSsid;
    std::string wifiPassword;
};

struct ChatMessage {
    std::string text;
    bool outgoing = false;

    ChatMessage() = default;
    ChatMessage(std::string value, bool isOutgoing) : text(std::move(value)), outgoing(isOutgoing)
    {
    }
};

struct WifiNetworkInfo {
    std::string ssid;
    int32_t rssi     = 0;
    uint8_t channel  = 0;
    uint8_t authMode = 0;
};

struct FrameInput {
    bool menu      = false;
    bool confirm   = false;
    bool backspace = false;
    bool up        = false;
    bool left      = false;
    bool down      = false;
    bool right     = false;
    bool panelPrev = false;
    bool panelNext = false;
    std::string text;
};
