#include "CardAgentApp.h"

#include <WiFi.h>

namespace {

constexpr uint16_t kBgColor          = 0x0000;
constexpr uint16_t kPanelColor       = 0x0841;
constexpr uint16_t kAccentColor      = 0x1C9F;
constexpr uint16_t kTerminalBarColor = 0x1082;
constexpr uint16_t kLinuxGreen       = 0x0600;
constexpr uint16_t kWarnColor        = 0xFD20;
constexpr uint16_t kOkColor          = 0x07E0;
constexpr uint16_t kMutedColor       = 0x7BEF;
constexpr int kTextCellsWide         = 28;

const char* kMenuItems[] = {
    "BLE pairing",
    "Wi-Fi profile",
    "Display options",
    "About CardAgent",
};

}  // namespace

void CardAgentApp::setup()
{
    auto cfg = M5.config();
    M5Cardputer.begin(cfg, true);
    Serial.begin(115200);

    settingsStore_.begin();
    settings_ = settingsStore_.load();

    createCanvas();
    applySettings();
    transport_.begin("CardAgent", settings_.bleEnabled);
    beginBootSequence();
}

void CardAgentApp::createCanvas()
{
    canvas_.createSprite(M5Cardputer.Display.width(), M5Cardputer.Display.height());
    canvas_.setFont(&fonts::efontCN_16);
    canvas_.setTextSize(1);
    canvas_.setTextWrap(false);
    canvas_.setTextScroll(false);
}

void CardAgentApp::beginBootSequence()
{
    buildBootEntries();
    screen_            = settings_.bootAnimation ? AppScreen::Splash : AppScreen::BootLog;
    screenStartedMs_   = millis();
    nextBootRevealMs_  = screenStartedMs_ + 100;
    nextBootEntryIndex_ = 0;
    visibleBootEntries_.clear();
    bootCompletedMs_   = 0;
}

void CardAgentApp::buildBootEntries()
{
    bootEntries_.clear();
    bootEntries_.push_back(BootEntry("[  OK  ] init display pipeline", kOkColor));
    bootEntries_.push_back(BootEntry("[  OK  ] load Chinese font atlas", kOkColor));
    bootEntries_.push_back(BootEntry("[  OK  ] keyboard debounce filter", kOkColor));
    bootEntries_.push_back(BootEntry("[  OK  ] USB serial duplex bridge", kOkColor));
    bootEntries_.push_back(BootEntry(
        std::string("[  ") + (settings_.bleEnabled ? "OK" : "--") + "  ] BLE UART service",
        settings_.bleEnabled ? kOkColor : kMutedColor));
    bootEntries_.push_back(BootEntry(
        std::string("[  ") + (settings_.wifiEnabled ? "OK" : "--") + "  ] Wi-Fi profile module",
        settings_.wifiEnabled ? kOkColor : kMutedColor));
    bootEntries_.push_back(BootEntry("[  OK  ] settings storage mounted", kOkColor));
    bootEntries_.push_back(BootEntry("[  OK  ] runtime ready -> REPL", kOkColor));
}

void CardAgentApp::applySettings()
{
    M5Cardputer.Display.setBrightness(settings_.brightness);
    transport_.setBleEnabled(settings_.bleEnabled);

    if (settings_.wifiEnabled) {
        WiFi.mode(WIFI_STA);
        WiFi.disconnect();
    } else {
        WiFi.mode(WIFI_OFF);
        WiFi.disconnect(true, false);
        wifiNetworks_.clear();
    }
}

void CardAgentApp::saveSettings()
{
    settingsStore_.save(settings_);
    applySettings();
}

void CardAgentApp::setStatus(const std::string& text, uint32_t durationMs)
{
    statusText_  = text;
    statusUntilMs_ = millis() + durationMs;
}

void CardAgentApp::pollIncomingMessages()
{
    std::string message;
    while (transport_.popIncoming(message)) {
        appendChat(message, false);
    }
}

void CardAgentApp::appendChat(const std::string& text, bool outgoing)
{
    if (text.empty()) {
        return;
    }

    chat_.push_back(ChatMessage(text, outgoing));
    while (chat_.size() > kMaxChatLines) {
        chat_.pop_front();
    }
}

void CardAgentApp::submitInput()
{
    if (inputBuffer_.empty()) {
        return;
    }

    transport_.sendMessage(inputBuffer_);
    appendChat(inputBuffer_, true);
    inputBuffer_.clear();
}

size_t CardAgentApp::utf8CharLength(uint8_t lead) const
{
    if ((lead & 0x80) == 0) {
        return 1;
    }
    if ((lead & 0xE0) == 0xC0) {
        return 2;
    }
    if ((lead & 0xF0) == 0xE0) {
        return 3;
    }
    if ((lead & 0xF8) == 0xF0) {
        return 4;
    }
    return 1;
}

int CardAgentApp::utf8DisplayCells(const std::string& text) const
{
    int cells = 0;
    for (size_t i = 0; i < text.size();) {
        const uint8_t lead = static_cast<uint8_t>(text[i]);
        const size_t len   = utf8CharLength(lead);
        cells += (lead < 0x80) ? 1 : 2;
        i += len;
    }
    return cells;
}

std::string CardAgentApp::trimToCells(const std::string& text, int maxCells) const
{
    if (utf8DisplayCells(text) <= maxCells) {
        return text;
    }

    std::string result;
    int cells = 0;
    for (size_t i = 0; i < text.size();) {
        const uint8_t lead = static_cast<uint8_t>(text[i]);
        const size_t len   = utf8CharLength(lead);
        const int charCells = (lead < 0x80) ? 1 : 2;
        if (cells + charCells > maxCells - 1) {
            break;
        }
        result.append(text.substr(i, len));
        cells += charCells;
        i += len;
    }
    result.push_back('~');
    return result;
}

void CardAgentApp::popUtf8(std::string& text)
{
    if (text.empty()) {
        return;
    }

    size_t index = text.size() - 1;
    while (index > 0 && (static_cast<uint8_t>(text[index]) & 0xC0) == 0x80) {
        --index;
    }
    text.erase(index);
}

void CardAgentApp::scanWifiNetworks()
{
    if (!settings_.wifiEnabled) {
        setStatus("Wi-Fi 当前已关闭");
        return;
    }

    statusText_ = "扫描 Wi-Fi 中...";
    renderCurrentScreen(millis());
    delay(30);

    wifiNetworks_.clear();
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    const int networkCount = WiFi.scanNetworks();
    for (int i = 0; i < networkCount; ++i) {
        WifiNetworkInfo info;
        info.ssid     = WiFi.SSID(i).c_str();
        info.rssi     = WiFi.RSSI(i);
        info.channel  = WiFi.channel(i);
        info.authMode = static_cast<uint8_t>(WiFi.encryptionType(i));
        wifiNetworks_.push_back(info);
    }
    WiFi.scanDelete();
    setStatus("扫描完成: " + std::to_string(wifiNetworks_.size()) + " 个网络", 1800);
}

void CardAgentApp::updateSplash(uint32_t now)
{
    const uint32_t duration = settings_.bootAnimation ? 1600 : 250;
    if (now - screenStartedMs_ >= duration) {
        screen_          = AppScreen::BootLog;
        screenStartedMs_ = now;
        nextBootRevealMs_ = now + 120;
    }
}

void CardAgentApp::updateBootLog(uint32_t now)
{
    if (nextBootEntryIndex_ < bootEntries_.size() && now >= nextBootRevealMs_) {
        visibleBootEntries_.push_back(bootEntries_[nextBootEntryIndex_++]);
        nextBootRevealMs_ = now + 160;
        if (nextBootEntryIndex_ == bootEntries_.size()) {
            bootCompletedMs_ = now;
        }
    }

    if (bootCompletedMs_ != 0 && now - bootCompletedMs_ > 700) {
        screen_          = AppScreen::Terminal;
        screenStartedMs_ = now;
    }
}

void CardAgentApp::updateTerminal(const FrameInput& input)
{
    if (input.menu) {
        screen_          = AppScreen::SettingsMenu;
        screenStartedMs_ = millis();
        return;
    }

    if (input.confirm) {
        submitInput();
    }

    if (input.backspace) {
        popUtf8(inputBuffer_);
    }

    if (!input.text.empty()) {
        for (char c : input.text) {
            if (inputBuffer_.size() < 160) {
                inputBuffer_.push_back(c);
            }
        }
    }
}

void CardAgentApp::updateSettingsMenu(const FrameInput& input)
{
    const int maxIndex = static_cast<int>(sizeof(kMenuItems) / sizeof(kMenuItems[0])) - 1;
    if (input.up) {
        settingsMenuIndex_ = (settingsMenuIndex_ - 1 + maxIndex + 1) % (maxIndex + 1);
    }
    if (input.down) {
        settingsMenuIndex_ = (settingsMenuIndex_ + 1) % (maxIndex + 1);
    }
    if (input.menu || input.left) {
        screen_ = AppScreen::Terminal;
        return;
    }
    if (input.confirm || input.right) {
        switch (settingsMenuIndex_) {
            case 0:
                screen_ = AppScreen::SettingsBle;
                break;
            case 1:
                screen_ = AppScreen::SettingsWifi;
                break;
            case 2:
                screen_ = AppScreen::SettingsDisplay;
                break;
            case 3:
                screen_ = AppScreen::SettingsAbout;
                break;
        }
    }
}

void CardAgentApp::updateBleSettings(const FrameInput& input)
{
    const int maxIndex = 3;
    if (input.up) {
        blePageIndex_ = (blePageIndex_ - 1 + maxIndex + 1) % (maxIndex + 1);
    }
    if (input.down) {
        blePageIndex_ = (blePageIndex_ + 1) % (maxIndex + 1);
    }
    if (input.menu || input.left) {
        screen_ = AppScreen::SettingsMenu;
        return;
    }

    if (!(input.confirm || input.right)) {
        return;
    }

    if (blePageIndex_ == 0) {
        settings_.bleEnabled = !settings_.bleEnabled;
        saveSettings();
        setStatus(settings_.bleEnabled ? "BLE 服务已开启" : "BLE 服务已关闭");
    } else if (blePageIndex_ == 1) {
        transport_.setAdvertising(!transport_.advertisingEnabled());
        setStatus(transport_.advertisingEnabled() ? "BLE 广播已开启" : "BLE 广播已停止");
    } else if (blePageIndex_ == 2) {
        if (transport_.bleConnected()) {
            transport_.sendMessage("cardagent-probe");
            setStatus("已发送 BLE 测试包");
        } else {
            setStatus("当前没有 BLE 连接");
        }
    } else if (blePageIndex_ == 3) {
        screen_ = AppScreen::SettingsMenu;
    }
}

void CardAgentApp::updateWifiSettings(const FrameInput& input)
{
    const int dynamicLastIndex = 3 + static_cast<int>(wifiNetworks_.size());
    if (input.up) {
        wifiPageIndex_ = (wifiPageIndex_ - 1 + dynamicLastIndex + 1) % (dynamicLastIndex + 1);
    }
    if (input.down) {
        wifiPageIndex_ = (wifiPageIndex_ + 1) % (dynamicLastIndex + 1);
    }
    if (input.menu || input.left) {
        screen_ = AppScreen::SettingsMenu;
        return;
    }

    if (!(input.confirm || input.right)) {
        return;
    }

    if (wifiPageIndex_ == 0) {
        settings_.wifiEnabled = !settings_.wifiEnabled;
        saveSettings();
        setStatus(settings_.wifiEnabled ? "Wi-Fi 已开启" : "Wi-Fi 已关闭");
    } else if (wifiPageIndex_ == 1) {
        scanWifiNetworks();
    } else if (wifiPageIndex_ == 2) {
        settings_.preferredSsid.clear();
        saveSettings();
        setStatus("已清空首选网络");
    } else if (wifiPageIndex_ == dynamicLastIndex) {
        screen_ = AppScreen::SettingsMenu;
    } else {
        const int networkIndex = wifiPageIndex_ - 3;
        if (networkIndex >= 0 && networkIndex < static_cast<int>(wifiNetworks_.size())) {
            settings_.preferredSsid = wifiNetworks_[networkIndex].ssid;
            saveSettings();
            setStatus("已保存首选网络");
        }
    }
}

void CardAgentApp::updateDisplaySettings(const FrameInput& input)
{
    const int maxIndex = 4;
    if (input.up) {
        displayPageIndex_ = (displayPageIndex_ - 1 + maxIndex + 1) % (maxIndex + 1);
    }
    if (input.down) {
        displayPageIndex_ = (displayPageIndex_ + 1) % (maxIndex + 1);
    }
    if (input.menu || input.left) {
        if (displayPageIndex_ == 0 && input.left) {
            settings_.brightness = settings_.brightness > 40 ? settings_.brightness - 10 : 30;
            saveSettings();
            setStatus("亮度已降低", 600);
            return;
        }
        screen_ = AppScreen::SettingsMenu;
        return;
    }

    if (displayPageIndex_ == 0) {
        if (input.right) {
            settings_.brightness = settings_.brightness < 245 ? settings_.brightness + 10 : 255;
            saveSettings();
            setStatus("亮度已提高", 600);
        }
        return;
    }

    if (!(input.confirm || input.right)) {
        return;
    }

    if (displayPageIndex_ == 1) {
        settings_.bootAnimation = !settings_.bootAnimation;
        saveSettings();
        setStatus(settings_.bootAnimation ? "启动动画已开启" : "启动动画已关闭");
    } else if (displayPageIndex_ == 2) {
        saveSettings();
        setStatus("显示设置已保存");
    } else if (displayPageIndex_ == 3) {
        settings_.brightness    = 180;
        settings_.bootAnimation = true;
        saveSettings();
        setStatus("显示设置已恢复默认");
    } else if (displayPageIndex_ == 4) {
        screen_ = AppScreen::SettingsMenu;
    }
}

void CardAgentApp::updateAboutScreen(const FrameInput& input)
{
    if (input.menu || input.left || input.confirm || input.right) {
        screen_ = AppScreen::SettingsMenu;
    }
}

const char* CardAgentApp::onOffLabel(bool enabled) const
{
    return enabled ? "ON" : "OFF";
}

std::string CardAgentApp::wifiAuthLabel(uint8_t authMode) const
{
    switch (authMode) {
        case WIFI_AUTH_OPEN:
            return "OPEN";
        case WIFI_AUTH_WEP:
            return "WEP";
        case WIFI_AUTH_WPA_PSK:
            return "WPA";
        case WIFI_AUTH_WPA2_PSK:
            return "WPA2";
        case WIFI_AUTH_WPA_WPA2_PSK:
            return "WPA+WPA2";
        case WIFI_AUTH_WPA3_PSK:
            return "WPA3";
        case WIFI_AUTH_WPA2_WPA3_PSK:
            return "WPA2+WPA3";
        default:
            return "OTHER";
    }
}

void CardAgentApp::drawPageFrame(const char* title, const char* hint)
{
    canvas_.fillScreen(kPanelColor);
    canvas_.fillRect(0, 0, canvas_.width(), 18, kAccentColor);
    canvas_.setTextColor(TFT_BLACK, kAccentColor);
    canvas_.setCursor(4, 2);
    canvas_.print(title);

    canvas_.fillRect(0, canvas_.height() - 16, canvas_.width(), 16, 0x10A2);
    canvas_.setTextColor(TFT_WHITE, 0x10A2);
    canvas_.setCursor(4, canvas_.height() - 14);
    canvas_.print(hint);
}

void CardAgentApp::drawSelectableRow(
    int y, const std::string& label, const std::string& value, bool selected)
{
    const uint16_t bg = selected ? kAccentColor : kPanelColor;
    const uint16_t fg = selected ? TFT_BLACK : TFT_WHITE;
    canvas_.fillRoundRect(4, y - 2, canvas_.width() - 8, 18, 3, bg);
    canvas_.setTextColor(fg, bg);
    canvas_.setCursor(8, y);
    canvas_.print(trimToCells(label, 18).c_str());
    canvas_.setCursor(140, y);
    canvas_.print(trimToCells(value, 11).c_str());
}

void CardAgentApp::drawFooterStatus()
{
    if (statusUntilMs_ < millis()) {
        statusText_.clear();
    }
    if (statusText_.empty()) {
        return;
    }

    canvas_.fillRect(0, canvas_.height() - 32, canvas_.width(), 16, 0x0000);
    canvas_.setTextColor(TFT_CYAN, 0x0000);
    canvas_.setCursor(4, canvas_.height() - 30);
    canvas_.print(trimToCells(statusText_, kTextCellsWide).c_str());
}

void CardAgentApp::drawStatusBar()
{
    canvas_.fillRect(0, 0, canvas_.width(), 12, 0x0000);
    canvas_.setTextColor(transport_.bleConnected() ? TFT_GREENYELLOW : kMutedColor, 0x0000);
    canvas_.setCursor(4, 0);
    canvas_.print("BLE");
    canvas_.setTextColor(settings_.wifiEnabled ? TFT_CYAN : kMutedColor, 0x0000);
    canvas_.setCursor(42, 0);
    canvas_.print("WiFi");
    canvas_.setTextColor(TFT_DARKGREY, 0x0000);
    canvas_.setCursor(86, 0);
    canvas_.print("` menu");
}

void CardAgentApp::drawSplash(uint32_t now)
{
    canvas_.fillScreen(0x0000);
    const int phase = ((now - screenStartedMs_) / 80) % 12;
    for (int i = 0; i < 12; ++i) {
        const int y = 24 + i * 10;
        const uint16_t color = (i <= phase) ? 0x03EF : 0x0841;
        canvas_.fillRect(18, y, 204 - i * 6, 4, color);
    }

    canvas_.setTextColor(TFT_WHITE, 0x0000);
    canvas_.setCursor(44, 54);
    canvas_.print("CARDAGENT");
    canvas_.setTextColor(TFT_CYAN, 0x0000);
    canvas_.setCursor(34, 76);
    canvas_.print("MCU dialogue runtime");

    const int progress = std::min<int>(200, ((now - screenStartedMs_) * 200) / 1600);
    canvas_.drawRoundRect(20, 112, 200, 12, 4, 0x39E7);
    canvas_.fillRoundRect(22, 114, progress - 4 > 0 ? progress - 4 : 0, 8, 3, TFT_GREENYELLOW);
    canvas_.setTextColor(kMutedColor, 0x0000);
    canvas_.setCursor(54, 130);
    canvas_.print("boot sequence engaged");
}

void CardAgentApp::drawBootLog()
{
    canvas_.fillScreen(0x0000);
    canvas_.setTextColor(kLinuxGreen, 0x0000);
    canvas_.setCursor(4, 2);
    canvas_.print("CardAgent kernel 0.1.0");

    int y = 18;
    const size_t start = visibleBootEntries_.size() > 12 ? visibleBootEntries_.size() - 12 : 0;
    for (size_t i = start; i < visibleBootEntries_.size(); ++i) {
        canvas_.setCursor(4, y);
        canvas_.setTextColor(visibleBootEntries_[i].color, 0x0000);
        canvas_.print(trimToCells(visibleBootEntries_[i].text, kTextCellsWide).c_str());
        y += 16;
    }

    canvas_.setTextColor(TFT_DARKGREEN, 0x0000);
    canvas_.setCursor(4, canvas_.height() - 14);
    if (bootCompletedMs_ == 0) {
        canvas_.print("running self-check...");
    } else {
        canvas_.print("handoff to repl...");
    }
}

void CardAgentApp::drawTerminal()
{
    canvas_.fillScreen(kBgColor);
    drawStatusBar();

    int y = 18;
    for (const auto& message : chat_) {
        canvas_.setCursor(4, y);
        canvas_.setTextColor(message.outgoing ? TFT_CYAN : TFT_WHITE, kBgColor);
        canvas_.print(trimToCells(message.text, kTextCellsWide).c_str());
        y += 16;
    }

    canvas_.fillRect(0, canvas_.height() - 18, canvas_.width(), 18, kTerminalBarColor);
    canvas_.setTextColor(TFT_WHITE, kTerminalBarColor);
    canvas_.setCursor(4, canvas_.height() - 14);
    std::string prompt = trimToCells(inputBuffer_, 25);
    if (cursorVisible_) {
        prompt.push_back('_');
    }
    canvas_.print(prompt.c_str());
}

void CardAgentApp::drawSettingsMenu()
{
    drawPageFrame("Settings", "; up  . down  / open  , back");
    for (int i = 0; i < 4; ++i) {
        drawSelectableRow(30 + i * 20, kMenuItems[i], "enter", i == settingsMenuIndex_);
    }
    drawFooterStatus();
}

void CardAgentApp::drawBleSettings()
{
    drawPageFrame("BLE pairing", ";/. move  / toggle  , back");
    drawSelectableRow(30, "BLE service", onOffLabel(settings_.bleEnabled), blePageIndex_ == 0);
    drawSelectableRow(50, "Advertising", onOffLabel(transport_.advertisingEnabled()), blePageIndex_ == 1);
    drawSelectableRow(70, "Link status", transport_.bleConnected() ? "CONNECTED" : "IDLE", blePageIndex_ == 2);
    drawSelectableRow(90, "Back", "menu", blePageIndex_ == 3);
    drawFooterStatus();
}

void CardAgentApp::drawWifiSettings()
{
    drawPageFrame("Wi-Fi profile", ";/. move  / action  , back");
    drawSelectableRow(30, "Wi-Fi radio", onOffLabel(settings_.wifiEnabled), wifiPageIndex_ == 0);
    drawSelectableRow(50, "Rescan", std::to_string(wifiNetworks_.size()) + " AP", wifiPageIndex_ == 1);
    drawSelectableRow(70, "Preferred", settings_.preferredSsid.empty() ? "unset" : trimToCells(settings_.preferredSsid, 11), wifiPageIndex_ == 2);

    int startIndex = 0;
    if (wifiPageIndex_ > 6) {
        startIndex = wifiPageIndex_ - 6;
    }

    int y = 90;
    for (int i = startIndex; i < static_cast<int>(wifiNetworks_.size()) && y <= 130; ++i) {
        std::string label = wifiNetworks_[i].ssid.empty() ? "<hidden>" : wifiNetworks_[i].ssid;
        std::string value = std::to_string(wifiNetworks_[i].rssi) + "dB";
        drawSelectableRow(y, label, value, wifiPageIndex_ == i + 3);
        y += 20;
    }

    drawFooterStatus();
}

void CardAgentApp::drawDisplaySettings()
{
    drawPageFrame("Display options", ";/. move  / change  , back");
    drawSelectableRow(30, "Brightness", std::to_string(settings_.brightness), displayPageIndex_ == 0);
    drawSelectableRow(50, "Boot animation", onOffLabel(settings_.bootAnimation), displayPageIndex_ == 1);
    drawSelectableRow(70, "Save now", "write", displayPageIndex_ == 2);
    drawSelectableRow(90, "Restore defaults", "reset", displayPageIndex_ == 3);
    drawSelectableRow(110, "Back", "menu", displayPageIndex_ == 4);
    drawFooterStatus();
}

void CardAgentApp::drawAboutScreen()
{
    drawPageFrame("About CardAgent", "` or , to return");
    canvas_.setTextColor(TFT_WHITE, kPanelColor);
    canvas_.setCursor(8, 28);
    canvas_.print("Device : M5Cardputer");
    canvas_.setCursor(8, 44);
    canvas_.print("Heap   : ");
    canvas_.print(ESP.getFreeHeap());
    canvas_.setCursor(8, 60);
    canvas_.print("TX/RX  : ");
    canvas_.print(transport_.txCount());
    canvas_.print("/");
    canvas_.print(transport_.serialRxCount() + transport_.bleRxCount());
    canvas_.setCursor(8, 76);
    canvas_.print("BLE RX : ");
    canvas_.print(transport_.bleRxCount());
    canvas_.setCursor(8, 92);
    canvas_.print("SER RX : ");
    canvas_.print(transport_.serialRxCount());
    canvas_.setCursor(8, 108);
    canvas_.print("Pref SSID:");
    canvas_.setCursor(8, 124);
    canvas_.print(trimToCells(settings_.preferredSsid.empty() ? "none" : settings_.preferredSsid, 24).c_str());
}

void CardAgentApp::renderCurrentScreen(uint32_t now)
{
    switch (screen_) {
        case AppScreen::Splash:
            drawSplash(now);
            break;
        case AppScreen::BootLog:
            drawBootLog();
            break;
        case AppScreen::Terminal:
            drawTerminal();
            break;
        case AppScreen::SettingsMenu:
            drawSettingsMenu();
            break;
        case AppScreen::SettingsBle:
            drawBleSettings();
            break;
        case AppScreen::SettingsWifi:
            drawWifiSettings();
            break;
        case AppScreen::SettingsDisplay:
            drawDisplaySettings();
            break;
        case AppScreen::SettingsAbout:
            drawAboutScreen();
            break;
    }

    canvas_.pushSprite(0, 0);
}

void CardAgentApp::loop()
{
    M5Cardputer.update();
    transport_.update();
    pollIncomingMessages();

    const uint32_t now = millis();
    if (now - lastCursorToggleMs_ >= kCursorBlinkMs) {
        cursorVisible_      = !cursorVisible_;
        lastCursorToggleMs_ = now;
    }

    const FrameInput input = inputManager_.capture(M5Cardputer.Keyboard.keysState(), screen_);

    switch (screen_) {
        case AppScreen::Splash:
            updateSplash(now);
            break;
        case AppScreen::BootLog:
            updateBootLog(now);
            break;
        case AppScreen::Terminal:
            updateTerminal(input);
            break;
        case AppScreen::SettingsMenu:
            updateSettingsMenu(input);
            break;
        case AppScreen::SettingsBle:
            updateBleSettings(input);
            break;
        case AppScreen::SettingsWifi:
            updateWifiSettings(input);
            break;
        case AppScreen::SettingsDisplay:
            updateDisplaySettings(input);
            break;
        case AppScreen::SettingsAbout:
            updateAboutScreen(input);
            break;
    }

    if (now - lastFrameMs_ >= kFrameIntervalMs) {
        renderCurrentScreen(now);
        lastFrameMs_ = now;
    }
}
