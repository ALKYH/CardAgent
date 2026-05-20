#pragma once

#include "CardAgentTypes.h"
#include "InputManager.h"
#include "SettingsStore.h"
#include "TransportManager.h"
#include "UiPrimitives.h"

#include "M5Cardputer.h"

#include <FS.h>
#include <SD.h>
#include <array>
#include <memory>
#include <deque>
#include <string>
#include <vector>

class CardAgentApp {
public:
    void setup();
    void loop();

private:
    static constexpr uint32_t kFrameIntervalMs = 33;
    static constexpr uint32_t kCursorBlinkMs   = 500;
    static constexpr size_t kMaxChatLines      = 12;
    static constexpr int kHomePanelCount       = 3;

    struct BootEntry {
        std::string text;
        uint16_t color = TFT_GREEN;

        BootEntry() = default;
        BootEntry(std::string value, uint16_t tint) : text(std::move(value)), color(tint)
        {
        }
    };

    LGFX_Sprite canvas_ = LGFX_Sprite(&M5Cardputer.Display);
    CardAgentUi ui_{canvas_};
    InputManager inputManager_;
    SettingsStore settingsStore_;
    TransportManager transport_;
    AppSettings settings_;

    AppScreen screen_               = AppScreen::Splash;
    std::deque<ChatMessage> chat_;
    std::string inputBuffer_;
    bool cursorVisible_             = true;
    uint32_t lastCursorToggleMs_    = 0;
    uint32_t lastFrameMs_           = 0;
    uint32_t screenStartedMs_       = 0;

    std::vector<BootEntry> bootEntries_;
    std::vector<BootEntry> visibleBootEntries_;
    size_t nextBootEntryIndex_      = 0;
    uint32_t nextBootRevealMs_      = 0;
    uint32_t bootCompletedMs_       = 0;

    int settingsMenuIndex_          = 0;
    int blePageIndex_               = 0;
    int wifiPageIndex_              = 0;
    int displayPageIndex_           = 0;
    int aboutScrollIndex_           = 0;

    std::vector<WifiNetworkInfo> wifiNetworks_;
    std::string statusText_;
    uint32_t statusUntilMs_         = 0;
    std::string wifiPasswordDraft_;
    bool wifiNetworkPopupVisible_   = false;
    int wifiNetworkPopupIndex_      = 0;
    SmoothValue pageOffset_;
    SmoothValue monitorCursor_;
    SmoothValue fileCursor_;
    SmoothValue fileScroll_;
    HomePanel activeHomePanel_      = HomePanel::Chat;
    int monitorSelectionIndex_      = 0;
    int fileSelectionIndex_         = 0;
    bool sdMounted_                 = false;
    std::string currentPath_        = "/";
    std::vector<std::string> fileEntries_;
    std::vector<bool> fileEntryDir_;
    std::string filePanelTitle_     = "/";
    MarqueeText filePathMarquee_;
    MarqueeText textViewerTitleMarquee_;
    std::string overlayHint_;
    uint32_t overlayHintUntilMs_    = 0;
    std::string textViewerTitle_;
    std::vector<std::string> textViewerLines_;
    int textViewerScrollIndex_      = 0;
    SmoothValue textViewerScroll_;
    SmoothValue settingsMenuScroll_;
    SmoothValue blePageScroll_;
    SmoothValue wifiPageScroll_;
    SmoothValue displayPageScroll_;
    SmoothValue aboutScroll_;
    static constexpr size_t kPttSampleRate = 8000;
    static constexpr size_t kPttChunkSamples = 160;
    static constexpr size_t kPttMaxSeconds = 4;
    static constexpr size_t kPttBufferSamples = kPttSampleRate * kPttMaxSeconds;
    std::unique_ptr<int16_t[]> pttBuffer_;
    std::array<uint8_t, kPttChunkSamples> pttEncodedBuffer_{};
    size_t pttSamplesCaptured_      = 0;
    size_t pttFlushChunkSamples_    = 160;
    bool pttActive_                 = false;
    bool pttButtonDown_             = false;
    bool micReady_                  = false;
    bool speakerReady_              = false;
    bool playingIncomingAudio_      = false;
    uint32_t lastPairingHintMs_     = 0;
    bool wifiRuntimeReady_          = false;
    uint32_t lastPttBufferAttemptMs_ = 0;

    void createCanvas();
    void beginBootSequence();
    void buildBootEntries();
    void applySettings();
    void saveSettings();
    void setStatus(const std::string& text, uint32_t durationMs = 1500);
    void pollIncomingMessages();
    void appendChat(const std::string& text, bool outgoing);
    void submitInput();
    void popUtf8(std::string& text);
    fs::FS* settingsStorage();
    void scanWifiNetworks();
    void openWifiNetworkPopup();
    void closeWifiNetworkPopup();
    void selectWifiNetwork(int networkIndex);
    void mountSdCard();
    void refreshFileEntries();
    void openSelectedFileEntry();
    void navigateToParentDirectory();
    void openTextViewer(const std::string& path);
    void setActiveHomePanel(HomePanel panel);
    void updateHomePanelAnimations();
    void showHomeOverlayHint(const std::string& text, uint32_t durationMs = 1800);
    void setupAudioStack();
    void updatePtt();
    void beginPtt();
    void continuePttCapture();
    void endPttAndSend();
    void releasePttBuffers();
    bool ensurePttBuffersAllocated(bool reportFailure);
    void updatePttBuffers();
    void playSystemToneStep(uint16_t frequency, uint16_t durationMs, uint16_t pauseMs = 0, bool stopAfter = true);
    void playPttSentTone();
    void playPttReceiveTone();
    void playIncomingAudio();
    void ensureMicReady();
    void ensureSpeakerReady();

    void updateSplash(uint32_t now);
    void updateBootLog(uint32_t now);
    void updateTerminal(const FrameInput& input);
    void updateTextViewer(const FrameInput& input);
    void updateSettingsMenu(const FrameInput& input);
    void updateBleSettings(const FrameInput& input);
    void updateWifiSettings(const FrameInput& input);
    void updateDisplaySettings(const FrameInput& input);
    void updateAboutScreen(const FrameInput& input);

    void renderCurrentScreen(uint32_t now);
    void drawSplash(uint32_t now);
    void drawBootLog();
    void drawTerminal();
    void drawTextViewer(uint32_t now);
    void drawHomePanelFrame(int panelIndex, int x, int y, int w, int h, const char* title, bool active);
    void drawChatPanel(int x, int y, int w, int h);
    void drawMonitorPanel(int x, int y, int w, int h);
    void drawFilesPanel(int x, int y, int w, int h, uint32_t now);
    void drawSettingsMenu();
    void drawBleSettings();
    void drawWifiSettings();
    void drawDisplaySettings();
    void drawAboutScreen();
    void drawWifiNetworkPopup();

    void drawPageFrame(const char* title, const char* hint = nullptr);
    void drawStatusBar();
    void drawSelectableRow(int y, const std::string& label, const std::string& value, bool selected, uint32_t now = 0);
    void drawHomeOverlayHint();
    void drawScrollableTextBlock(
        int x,
        int y,
        int w,
        uint32_t now,
        const std::string& text,
        const MarqueeText& marquee,
        uint16_t color,
        uint16_t bg);
    void syncSelectionScroll(int selectionIndex, int itemCount, int visibleRows, SmoothValue& scroll, bool immediate = false);
    int scrollWindowStart(int scrollIndex, int itemCount, int visibleRows) const;
    void updateScrollOnlyPage(const FrameInput& input, int itemCount, int visibleRows, int& scrollIndex, SmoothValue& scroll);

    std::string statusFooterText(const char* hint) const;
    std::string wifiAuthLabel(uint8_t authMode) const;
    std::string formatBlePasskey(uint32_t passkey) const;
    const char* onOffLabel(bool enabled) const;
};
