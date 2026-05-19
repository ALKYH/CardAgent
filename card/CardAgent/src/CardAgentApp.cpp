#include "CardAgentApp.h"

#include <WiFi.h>
#include <SPI.h>

#include <cstdio>

namespace {

constexpr int kTextCellsWide         = 28;
constexpr const char* kPttMimeTypeMuLaw = "audio/g711-ulaw;rate=8000;channels=1";
constexpr const char* kPttMimeTypePcm16 = "audio/pcm-s16le";

constexpr int kSdSpiSckPin  = 40;
constexpr int kSdSpiMisoPin = 39;
constexpr int kSdSpiMosiPin = 14;
constexpr int kSdSpiCsPin   = 12;

const char* kMenuItems[] = {
    "BLE pairing",
    "Wi-Fi profile",
    "Display options",
    "About CardAgent",
};

const char* kHomePanelTitles[] = {
    "Messages",
    "Monitor",
    "Files",
};

std::string joinPath(const std::string& left, const std::string& right)
{
    if (left == "/") {
        return "/" + right;
    }
    return left + "/" + right;
}

uint8_t pcm16ToMuLawSample(int16_t sample)
{
    constexpr int16_t kBias = 0x84;
    constexpr int16_t kClip = 32635;
    static const uint8_t kExponentLookup[256] = {
        0, 0, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3,
        4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
        5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
        5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5,
        6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
        6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
        6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
        6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6,
        7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
        7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
        7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
        7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
        7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
        7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
        7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
        7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7,
    };

    uint8_t sign = 0;
    if (sample < 0) {
        sign = 0x80;
        sample = static_cast<int16_t>(-sample);
        if (sample < 0) {
            sample = kClip;
        }
    }
    if (sample > kClip) {
        sample = kClip;
    }

    sample = static_cast<int16_t>(sample + kBias);
    const uint8_t exponent = kExponentLookup[(sample >> 7) & 0xFF];
    const uint8_t mantissa = static_cast<uint8_t>((sample >> (exponent + 3)) & 0x0F);
    return static_cast<uint8_t>(~(sign | (exponent << 4) | mantissa));
}

int16_t muLawToPcm16Sample(uint8_t value)
{
    value = static_cast<uint8_t>(~value);
    const int sign = value & 0x80;
    const int exponent = (value >> 4) & 0x07;
    const int mantissa = value & 0x0F;
    int sample = ((mantissa << 3) + 0x84) << exponent;
    sample -= 0x84;
    return static_cast<int16_t>(sign ? -sample : sample);
}

bool isMimeTypeMuLaw(const std::string& mimeType)
{
    return mimeType.rfind("audio/g711-ulaw", 0) == 0 || mimeType.rfind("audio/basic", 0) == 0;
}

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
    setupAudioStack();
    transport_.begin("CardAgent", settings_.bleEnabled);
    mountSdCard();
    refreshFileEntries();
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

void CardAgentApp::setupAudioStack()
{
    pttBuffer_.reset(new int16_t[kPttBufferSamples]);
    pttEncodedBuffer_.reserve(kPttBufferSamples);
    ensureMicReady();
}

void CardAgentApp::ensureMicReady()
{
    if (playingIncomingAudio_ || pttActive_) {
        return;
    }
    if (speakerReady_) {
        M5Cardputer.Speaker.end();
        speakerReady_ = false;
    }
    if (!micReady_) {
        micReady_ = M5Cardputer.Mic.begin();
    }
}

void CardAgentApp::ensureSpeakerReady()
{
    if (micReady_) {
        while (M5Cardputer.Mic.isRecording()) {
            delay(1);
        }
        M5Cardputer.Mic.end();
        micReady_ = false;
    }
    if (!speakerReady_) {
        speakerReady_ = M5Cardputer.Speaker.begin();
        M5Cardputer.Speaker.setVolume(180);
    }
}

void CardAgentApp::beginPtt()
{
    if (pttActive_ || pttBuffer_ == nullptr) {
        return;
    }
    if (!transport_.bleEnabled() || !transport_.bleConnected() || !transport_.sessionReady()) {
        setStatus("BLE语音链路未就绪", 1100);
        return;
    }
    ensureMicReady();
    if (!micReady_ || !M5Cardputer.Mic.isEnabled()) {
        setStatus("麦克风不可用", 900);
        return;
    }
    pttSamplesCaptured_ = 0;
    pttEncodedBuffer_.clear();
    if (!transport_.beginAudioStream("ptt.ulaw", kPttMimeTypeMuLaw, kPttSampleRate, 1)) {
        setStatus("语音流初始化失败", 1000);
        return;
    }
    pttActive_ = true;
    setStatus("PTT 发送中...", 400);
}

void CardAgentApp::continuePttCapture()
{
    if (!pttActive_ || pttBuffer_ == nullptr || !micReady_) {
        return;
    }
    if (!transport_.canAcceptAudioStreamChunk()) {
        return;
    }
    if (pttSamplesCaptured_ >= kPttBufferSamples) {
        endPttAndSend();
        return;
    }

    const size_t remaining = kPttBufferSamples - pttSamplesCaptured_;
    const size_t chunk = std::min(kPttChunkSamples, remaining);
    if (M5Cardputer.Mic.record(pttBuffer_.get() + pttSamplesCaptured_, chunk, kPttSampleRate)) {
        pttEncodedBuffer_.assign(chunk, 0);
        for (size_t i = 0; i < chunk; ++i) {
            pttEncodedBuffer_[i] = pcm16ToMuLawSample(pttBuffer_[pttSamplesCaptured_ + i]);
        }
        if (transport_.sendAudioStreamChunk(pttEncodedBuffer_.data(), pttEncodedBuffer_.size())) {
            pttSamplesCaptured_ += chunk;
        }
    } else if (!M5Cardputer.Mic.isEnabled()) {
        pttActive_ = false;
        setStatus("录音中断", 900);
        transport_.endAudioStream();
        ensureMicReady();
    }
}

void CardAgentApp::playPttSentTone()
{
    if (pttActive_ || playingIncomingAudio_) {
        return;
    }
    ensureSpeakerReady();
    if (!speakerReady_) {
        return;
    }
    M5Cardputer.Speaker.tone(1800, 45);
    delay(10);
    M5Cardputer.Speaker.tone(1100, 70, 0, false);
}

void CardAgentApp::playPttReceiveTone()
{
    ensureSpeakerReady();
    if (!speakerReady_) {
        return;
    }
    M5Cardputer.Speaker.tone(1100, 40);
    M5Cardputer.Speaker.tone(1800, 40, 0, false);
}

void CardAgentApp::endPttAndSend()
{
    if (!pttActive_) {
        return;
    }
    pttActive_ = false;

    if (pttSamplesCaptured_ == 0 || pttBuffer_ == nullptr) {
        transport_.endAudioStream();
        ensureMicReady();
        return;
    }

    if (!transport_.bleConnected() || !transport_.sessionReady()) {
        setStatus("语音发送不可用", 1000);
        transport_.endAudioStream();
        ensureMicReady();
        return;
    }
    transport_.endAudioStream();
    setStatus("PTT 已发送", 900);
    playPttSentTone();
    ensureMicReady();
}

void CardAgentApp::playIncomingAudio()
{
    ReceivedAudioMessage message;
    if (!transport_.popIncomingAudio(message)) {
        return;
    }

    if (message.data.empty()) {
        return;
    }

    playingIncomingAudio_ = true;
    playPttReceiveTone();
    ensureSpeakerReady();
    if (speakerReady_) {
        if (isMimeTypeMuLaw(message.mimeType)) {
            std::vector<int16_t> decodedSamples(message.data.size());
            for (size_t i = 0; i < message.data.size(); ++i) {
                decodedSamples[i] = muLawToPcm16Sample(message.data[i]);
            }
            M5Cardputer.Speaker.playRaw(
                decodedSamples.data(),
                decodedSamples.size(),
                kPttSampleRate,
                false,
                1,
                0,
                true);
            while (M5Cardputer.Speaker.isPlaying()) {
                M5Cardputer.update();
                delay(1);
            }
        } else if (message.mimeType == kPttMimeTypePcm16 || message.mimeType == "audio/wav") {
            const int16_t* samples = reinterpret_cast<const int16_t*>(message.data.data());
            const size_t sampleCount = message.data.size() / sizeof(int16_t);
            M5Cardputer.Speaker.playRaw(samples, sampleCount, kPttSampleRate, false, 1, 0, true);
            while (M5Cardputer.Speaker.isPlaying()) {
                M5Cardputer.update();
                delay(1);
            }
        } else {
            setStatus("语音格式不支持", 1000);
        }
        M5Cardputer.Speaker.end();
        speakerReady_ = false;
    }
    playingIncomingAudio_ = false;
    setStatus("收到语音: " + message.filename, 1200);
    ensureMicReady();
}

void CardAgentApp::updatePtt()
{
    if (screen_ == AppScreen::Splash || screen_ == AppScreen::BootLog) {
        return;
    }

    if (!pttActive_ && !playingIncomingAudio_) {
        ensureMicReady();
    }

    const bool pttPressed = M5Cardputer.BtnA.isPressed();
    const bool pttPressedEdge = pttPressed && !pttButtonDown_;
    const bool pttReleasedEdge = !pttPressed && pttButtonDown_;
    pttButtonDown_ = pttPressed;

    if (pttPressedEdge) {
        beginPtt();
    }
    if (pttActive_ && pttPressed) {
        continuePttCapture();
    }
    if (pttActive_ && pttReleasedEdge) {
        endPttAndSend();
    }
}

void CardAgentApp::beginBootSequence()
{
    buildBootEntries();
    screen_             = settings_.bootAnimation ? AppScreen::Splash : AppScreen::BootLog;
    screenStartedMs_    = millis();
    nextBootRevealMs_   = screenStartedMs_ + 100;
    nextBootEntryIndex_ = 0;
    visibleBootEntries_.clear();
    bootCompletedMs_ = 0;
}

void CardAgentApp::buildBootEntries()
{
    bootEntries_.clear();
    bootEntries_.push_back(BootEntry("[  OK  ] init display pipeline", ui_.theme().ok));
    bootEntries_.push_back(BootEntry("[  OK  ] load Chinese font atlas", ui_.theme().ok));
    bootEntries_.push_back(BootEntry("[  OK  ] keyboard debounce filter", ui_.theme().ok));
    bootEntries_.push_back(BootEntry("[  OK  ] USB serial duplex bridge", ui_.theme().ok));
    bootEntries_.push_back(BootEntry(
        std::string("[  ") + (settings_.bleEnabled ? "OK" : "--") + "  ] BLE UART service",
        settings_.bleEnabled ? ui_.theme().ok : ui_.theme().muted));
    bootEntries_.push_back(BootEntry(
        std::string("[  ") + (settings_.wifiEnabled ? "OK" : "--") + "  ] Wi-Fi profile module",
        settings_.wifiEnabled ? ui_.theme().ok : ui_.theme().muted));
    bootEntries_.push_back(BootEntry(
        std::string("[  ") + (sdMounted_ ? "OK" : "--") + "  ] SD browser panel",
        sdMounted_ ? ui_.theme().ok : ui_.theme().warn));
    bootEntries_.push_back(BootEntry("[  OK  ] settings storage mounted", ui_.theme().ok));
    bootEntries_.push_back(BootEntry("[  OK  ] runtime ready -> workspace", ui_.theme().ok));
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
    statusText_    = text;
    statusUntilMs_ = millis() + durationMs;
}

void CardAgentApp::showHomeOverlayHint(const std::string& text, uint32_t durationMs)
{
    overlayHint_ = text;
    overlayHintUntilMs_ = millis() + durationMs;
}

void CardAgentApp::pollIncomingMessages()
{
    std::string message;
    while (transport_.popIncoming(message)) {
        appendChat(message, false);
    }

    if (transport_.pairingInProgress() && transport_.hasBlePasskey() && millis() - lastPairingHintMs_ >= 250) {
        showHomeOverlayHint("BLE配对码 " + formatBlePasskey(transport_.blePasskey()), 500);
        lastPairingHintMs_ = millis();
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

void CardAgentApp::popUtf8(std::string& text)
{
    UiText::popBack(text);
}

void CardAgentApp::mountSdCard()
{
    SPI.begin(kSdSpiSckPin, kSdSpiMisoPin, kSdSpiMosiPin, kSdSpiCsPin);
    sdMounted_ = SD.begin(kSdSpiCsPin, SPI, 25000000);
}

void CardAgentApp::refreshFileEntries()
{
    fileEntries_.clear();
    fileEntryDir_.clear();

    if (!sdMounted_) {
        filePanelTitle_ = "SD unavailable";
        fileEntries_.push_back("No SD card");
        fileEntryDir_.push_back(false);
        fileSelectionIndex_ = 0;
        fileScroll_.setImmediate(0.0f);
        filePathMarquee_.reset(filePanelTitle_, 18);
        return;
    }

    filePanelTitle_ = currentPath_;
    File dir = SD.open(currentPath_.c_str());
    if (!dir || !dir.isDirectory()) {
        fileEntries_.push_back("Cannot open path");
        fileEntryDir_.push_back(false);
        fileSelectionIndex_ = 0;
        fileScroll_.setImmediate(0.0f);
        filePathMarquee_.reset(filePanelTitle_, 18);
        return;
    }

    File file = dir.openNextFile();
    while (file) {
        fileEntries_.push_back(file.name());
        fileEntryDir_.push_back(file.isDirectory());
        file = dir.openNextFile();
    }

    if (fileEntries_.empty()) {
        fileEntries_.push_back("<empty>");
        fileEntryDir_.push_back(false);
    }

    if (fileSelectionIndex_ >= static_cast<int>(fileEntries_.size())) {
        fileSelectionIndex_ = static_cast<int>(fileEntries_.size()) - 1;
    }
    if (fileSelectionIndex_ < 0) {
        fileSelectionIndex_ = 0;
    }

    fileCursor_.setImmediate(static_cast<float>(fileSelectionIndex_));
    fileScroll_.setImmediate(static_cast<float>(std::max(0, fileSelectionIndex_ - 3)));
    filePathMarquee_.reset(filePanelTitle_, 18);
}

void CardAgentApp::openSelectedFileEntry()
{
    if (!sdMounted_ || fileEntries_.empty()) {
        return;
    }

    const std::string& selected = fileEntries_[fileSelectionIndex_];
    if (selected == "<empty>" || selected == "No SD card" || selected == "Cannot open path") {
        return;
    }

    const std::string entryPath = joinPath(currentPath_, selected);
    if (fileEntryDir_[fileSelectionIndex_]) {
        currentPath_ = entryPath;
        fileSelectionIndex_ = 0;
        refreshFileEntries();
        setStatus("进入目录: " + selected, 900);
        return;
    }

    const size_t dot = selected.find_last_of('.');
    std::string ext = dot == std::string::npos ? "" : selected.substr(dot + 1);
    for (char& c : ext) {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    if (ext == "txt" || ext == "md") {
        openTextViewer(entryPath);
        return;
    }

    File file = SD.open(entryPath.c_str());
    if (!file) {
        setStatus("文件打开失败", 1000);
        return;
    }

    appendChat(std::string("[FILE] ") + file.name() + " " + std::to_string(file.size()) + "B", false);
    setStatus("文件信息已推送到消息面板", 1300);
}

void CardAgentApp::openTextViewer(const std::string& path)
{
    textViewerLines_.clear();
    textViewerScrollIndex_ = 0;
    textViewerScroll_.setImmediate(0.0f);
    textViewerTitle_ = path;
    textViewerTitleMarquee_.reset(textViewerTitle_, 24);

    File file = SD.open(path.c_str());
    if (!file) {
        setStatus("文本文件打开失败", 1200);
        return;
    }

    std::string currentLine;
    while (file.available()) {
        const char c = static_cast<char>(file.read());
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            textViewerLines_.push_back(currentLine);
            currentLine.clear();
            continue;
        }
        currentLine.push_back(c);
    }
    if (!currentLine.empty()) {
        textViewerLines_.push_back(currentLine);
    }
    if (textViewerLines_.empty()) {
        textViewerLines_.push_back("<empty file>");
    }

    screen_ = AppScreen::TextViewer;
    screenStartedMs_ = millis();
    setStatus("打开文本查看器", 900);
}

void CardAgentApp::navigateToParentDirectory()
{
    if (currentPath_ == "/") {
        return;
    }

    const size_t pos = currentPath_.find_last_of('/');
    if (pos == std::string::npos || pos == 0) {
        currentPath_ = "/";
    } else {
        currentPath_ = currentPath_.substr(0, pos);
    }
    fileSelectionIndex_ = 0;
    refreshFileEntries();
    setStatus("返回上级目录", 800);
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

void CardAgentApp::setActiveHomePanel(HomePanel panel)
{
    activeHomePanel_ = panel;
    pageOffset_.setTarget(static_cast<float>(static_cast<int>(panel)));
}

void CardAgentApp::updateHomePanelAnimations()
{
    pageOffset_.update(0.12f);
    monitorCursor_.setTarget(static_cast<float>(monitorSelectionIndex_));
    monitorCursor_.update(0.18f);
    fileCursor_.setTarget(static_cast<float>(fileSelectionIndex_));
    fileCursor_.update(0.18f);
    fileScroll_.update(0.16f);
}

void CardAgentApp::updateSplash(uint32_t now)
{
    const uint32_t duration = settings_.bootAnimation ? 1600 : 250;
    if (now - screenStartedMs_ >= duration) {
        screen_           = AppScreen::BootLog;
        screenStartedMs_  = now;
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
        setActiveHomePanel(HomePanel::Chat);
        monitorCursor_.setImmediate(0.0f);
        fileCursor_.setImmediate(0.0f);
        fileScroll_.setImmediate(0.0f);
    }
}

void CardAgentApp::updateTerminal(const FrameInput& input)
{
    if (input.menu) {
        screen_          = AppScreen::SettingsMenu;
        screenStartedMs_ = millis();
        return;
    }

    if (input.panelPrev && activeHomePanel_ != HomePanel::Chat) {
        setActiveHomePanel(static_cast<HomePanel>(static_cast<int>(activeHomePanel_) - 1));
    }
    if (input.panelNext && activeHomePanel_ != HomePanel::Files) {
        setActiveHomePanel(static_cast<HomePanel>(static_cast<int>(activeHomePanel_) + 1));
    }

    if (activeHomePanel_ == HomePanel::Chat) {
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
    } else if (activeHomePanel_ == HomePanel::Monitor) {
        if (input.confirm) {
            showHomeOverlayHint("监控面板预留中，后续可接入运行指标");
        }
    } else if (activeHomePanel_ == HomePanel::Files) {
        if (input.up && fileSelectionIndex_ > 0) {
            --fileSelectionIndex_;
        }
        if (input.down && fileSelectionIndex_ < static_cast<int>(fileEntries_.size()) - 1) {
            ++fileSelectionIndex_;
        }
        fileScroll_.setTarget(static_cast<float>(std::max(0, fileSelectionIndex_ - 3)));

        if (input.left || input.backspace) {
            navigateToParentDirectory();
        }
        if (input.confirm || input.right) {
            openSelectedFileEntry();
        }
    }
}

void CardAgentApp::updateTextViewer(const FrameInput& input)
{
    if (input.menu || input.left || input.backspace) {
        screen_ = AppScreen::Terminal;
        screenStartedMs_ = millis();
        return;
    }

    if (input.up && textViewerScrollIndex_ > 0) {
        --textViewerScrollIndex_;
    }
    if (input.down && textViewerScrollIndex_ < static_cast<int>(textViewerLines_.size()) - 1) {
        ++textViewerScrollIndex_;
    }
    textViewerScroll_.setTarget(static_cast<float>(textViewerScrollIndex_));
    textViewerScroll_.update(0.22f);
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
        if (transport_.bleConnected() && transport_.sessionReady()) {
            transport_.sendMessage("cardagent-probe");
            setStatus("已发送 BLE 测试包");
        } else if (transport_.bleConnected()) {
            setStatus("BLE 会话尚未就绪");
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

std::string CardAgentApp::formatBlePasskey(uint32_t passkey) const
{
    char buffer[7] = {0};
    snprintf(buffer, sizeof(buffer), "%06lu", static_cast<unsigned long>(passkey % 1000000UL));
    return std::string(buffer);
}

std::string CardAgentApp::statusFooterText(const char* hint) const
{
    if (statusUntilMs_ >= millis() && !statusText_.empty()) {
        return statusText_;
    }
    return hint == nullptr ? "" : std::string(hint);
}

void CardAgentApp::drawPageFrame(const char* title, const char* hint)
{
    if (statusUntilMs_ < millis()) {
        statusText_.clear();
    }
    ui_.drawPageFrame(title == nullptr ? "" : std::string(title), statusFooterText(hint));
}

void CardAgentApp::drawSelectableRow(
    int y, const std::string& label, const std::string& value, bool selected)
{
    ui_.drawListRow(y, label, value, selected);
}

void CardAgentApp::drawHomeOverlayHint()
{
    if (overlayHint_.empty() || overlayHintUntilMs_ < millis()) {
        overlayHint_.clear();
        return;
    }

    ui_.drawOverlayNotice(overlayHint_);
}

void CardAgentApp::drawScrollableTextBlock(
    int x,
    int y,
    int w,
    uint32_t now,
    const std::string& text,
    const MarqueeText& marquee,
    uint16_t color,
    uint16_t bg)
{
    ui_.drawScrollingText(x, y, w, now, text, marquee, color, bg);
}

void CardAgentApp::drawStatusBar()
{
    const uint32_t now = millis();
    const bool bleRecentTx = now - transport_.lastTxMs() < 420;
    const bool bleRecentRx = now - transport_.lastBleRxMs() < 420;

    float blePulse = 0.0f;
    if (transport_.bleConnected()) {
        blePulse = 0.5f + 0.5f * sinf(now / 180.0f);
    } else if (transport_.advertisingEnabled() && transport_.bleEnabled()) {
        blePulse = 0.5f + 0.5f * sinf(now / 320.0f);
    }

    UiStatusBarState state;
    state.wifiEnabled = settings_.wifiEnabled;
    state.sdMounted = sdMounted_;
    state.bleEnabled = transport_.bleEnabled();
    state.advertisingEnabled = transport_.advertisingEnabled();
    state.bleConnected = transport_.bleConnected();
    state.bleRecentTraffic = bleRecentTx || bleRecentRx;
    state.audioTxActive = transport_.audioTxActive() || pttActive_;
    state.audioRxActive = transport_.audioRxActive() || playingIncomingAudio_;
    state.blePulse = blePulse;
    ui_.drawStatusBar("CardAgent", state);
}

void CardAgentApp::drawHomePanelFrame(
    int panelIndex, int x, int y, int w, int h, const char* title, bool active)
{
    (void)active;
    ui_.drawHomePanelFrame(panelIndex, x, y, w, h, title, pageOffset_.value());
}

void CardAgentApp::drawChatPanel(int x, int y, int w, int h)
{
    drawHomePanelFrame(0, x, y, w, h, kHomePanelTitles[0], activeHomePanel_ == HomePanel::Chat);
    canvas_.setClipRect(x + 2, y + 18, w - 4, h - 20);
    const int contentTop = y + 22;
    int lineY = contentTop;
    const int lineLimit = h - 42;

    int start = static_cast<int>(chat_.size()) - std::max(1, lineLimit / 16);
    if (start < 0) {
        start = 0;
    }

    for (int i = start; i < static_cast<int>(chat_.size()); ++i) {
        const auto& message = chat_[i];
        canvas_.setCursor(x + ui_.metrics().panelPadding, lineY);
        canvas_.setTextColor(message.outgoing ? TFT_CYAN : TFT_WHITE, ui_.theme().surfaceAlt);
        canvas_.print(UiText::trimToCells(message.text, 24).c_str());
        lineY += 16;
    }

    canvas_.fillRect(x + 6, y + h - 18, w - 12, 14, 0x0000);
    canvas_.setTextColor(TFT_WHITE, 0x0000);
    canvas_.setCursor(x + 8, y + h - 16);
    std::string prompt = UiText::trimToCells(inputBuffer_, 22);
    if (activeHomePanel_ == HomePanel::Chat && cursorVisible_) {
        prompt.push_back('_');
    }
    canvas_.print(prompt.c_str());
    if (pttActive_) {
        canvas_.setTextColor(TFT_YELLOW, ui_.theme().surfaceAlt);
        canvas_.setCursor(x + w - 58, y + h - 34);
        canvas_.print("PTT TX");
    }
    canvas_.clearClipRect();
}

void CardAgentApp::drawMonitorPanel(int x, int y, int w, int h)
{
    drawHomePanelFrame(1, x, y, w, h, kHomePanelTitles[1], activeHomePanel_ == HomePanel::Monitor);
    canvas_.setClipRect(x + 2, y + 18, w - 4, h - 20);
    const int cardX = x + 12;
    const int cardY = y + 34;
    const int cardW = w - 24;
    const int cardH = h - 56;
    ui_.drawInsetCard(
        cardX,
        cardY,
        cardW,
        cardH,
        "Monitor panel",
        "Reserved for future",
        "business metrics",
        "Press Enter for hint");
    canvas_.clearClipRect();
}

void CardAgentApp::drawFilesPanel(int x, int y, int w, int h, uint32_t now)
{
    drawHomePanelFrame(2, x, y, w, h, kHomePanelTitles[2], activeHomePanel_ == HomePanel::Files);
    canvas_.setClipRect(x + 2, y + 18, w - 4, h - 20);
    drawScrollableTextBlock(
        x + 8,
        y + 22,
        w - 16,
        now,
        filePanelTitle_,
        filePathMarquee_,
        TFT_CYAN,
        ui_.theme().surfaceAlt);

    const int listTop    = y + 36;
    const int rowHeight  = 18;
    const int visibleMax = 5;
    const int startIndex = static_cast<int>(fileScroll_.value());
    const float cursorY  = listTop + (fileCursor_.value() - fileScroll_.value()) * rowHeight;
    ui_.drawSelectionGlow(x + 8, static_cast<int>(cursorY), w - 16, 16);

    for (int row = 0; row < visibleMax; ++row) {
        const int index = startIndex + row;
        if (index >= static_cast<int>(fileEntries_.size())) {
            break;
        }

        const int rowY = listTop + row * rowHeight;
        const bool selected = index == fileSelectionIndex_;
        const uint16_t bg = selected ? ui_.theme().accent : ui_.theme().surfaceAlt;
        const uint16_t fg = selected ? TFT_BLACK : TFT_WHITE;
        canvas_.fillRoundRect(x + 8, rowY - 1, w - 16, 16, 3, bg);
        canvas_.setTextColor(fileEntryDir_[index] ? TFT_CYAN : fg, bg);
        canvas_.setCursor(x + 10, rowY);
        const std::string prefix = fileEntryDir_[index] ? "[D] " : "[F] ";
        canvas_.print(UiText::trimToCells(prefix + fileEntries_[index], 20).c_str());
    }

    canvas_.setTextColor(ui_.theme().muted, ui_.theme().surfaceAlt);
    canvas_.setCursor(x + 10, y + h - 16);
    canvas_.print(sdMounted_ ? "L back  R/Enter open" : "Insert SD card");
    canvas_.clearClipRect();
}

void CardAgentApp::drawSplash(uint32_t now)
{
    ui_.drawSplash(now, screenStartedMs_, "CARDAGENT", "MCU dialogue runtime");
}

void CardAgentApp::drawBootLog()
{
    canvas_.fillScreen(0x0000);
    canvas_.setTextColor(ui_.theme().terminal, 0x0000);
    canvas_.setCursor(4, 2);
    canvas_.print("CardAgent kernel 0.1.0");

    int y = 18;
    const size_t start = visibleBootEntries_.size() > 12 ? visibleBootEntries_.size() - 12 : 0;
    for (size_t i = start; i < visibleBootEntries_.size(); ++i) {
        canvas_.setCursor(4, y);
        canvas_.setTextColor(visibleBootEntries_[i].color, 0x0000);
        canvas_.print(UiText::trimToCells(visibleBootEntries_[i].text, kTextCellsWide).c_str());
        y += 16;
    }

    canvas_.setTextColor(TFT_DARKGREEN, 0x0000);
    canvas_.setCursor(4, canvas_.height() - 14);
    if (bootCompletedMs_ == 0) {
        canvas_.print("running self-check...");
    } else {
        canvas_.print("handoff to workspace...");
    }
}

void CardAgentApp::drawTerminal()
{
    canvas_.fillScreen(ui_.theme().background);
    drawStatusBar();

    const int viewportY = ui_.metrics().statusBarHeight + 2;
    const int viewportH = canvas_.height() - ui_.metrics().statusBarHeight - 4;
    const int panelW = canvas_.width() - 10;
    const int panelH = viewportH - 4;
    const float panelSpan = static_cast<float>(panelW + ui_.metrics().panelGap);
    const float baseX = 5.0f - pageOffset_.value() * panelSpan;
    const int clipX = 0;
    const int clipY = viewportY;
    const int clipW = canvas_.width();
    const int clipH = viewportH;

    canvas_.fillRect(clipX, clipY, clipW, clipH, ui_.theme().background);
    canvas_.setClipRect(clipX, clipY, clipW, clipH);

    drawChatPanel(static_cast<int>(baseX + panelSpan * 0), viewportY, panelW, panelH);
    drawMonitorPanel(static_cast<int>(baseX + panelSpan * 1), viewportY, panelW, panelH);
    drawFilesPanel(static_cast<int>(baseX + panelSpan * 2), viewportY, panelW, panelH, millis());
    canvas_.clearClipRect();

    ui_.drawPanelIndicators(kHomePanelCount, pageOffset_.value(), canvas_.height() - 10);

    drawHomeOverlayHint();

}

void CardAgentApp::drawTextViewer(uint32_t now)
{
    drawStatusBar();
    drawPageFrame("Text Viewer");

    drawScrollableTextBlock(
        8,
        ui_.metrics().statusBarHeight + 24,
        canvas_.width() - 16,
        now,
        textViewerTitle_,
        textViewerTitleMarquee_,
        TFT_CYAN,
        ui_.theme().surface);

    const int contentTop = ui_.metrics().statusBarHeight + 40;
    const int contentBottom = canvas_.height() - 14;
    const int visibleRows = std::max(1, (contentBottom - contentTop) / 16);
    const int startIndex = static_cast<int>(textViewerScroll_.value());
    int y = contentTop;
    for (int i = 0; i < visibleRows; ++i) {
        const int lineIndex = startIndex + i;
        if (lineIndex >= static_cast<int>(textViewerLines_.size())) {
            break;
        }
        canvas_.setCursor(8, y);
        canvas_.setTextColor(TFT_WHITE, ui_.theme().surface);
        canvas_.print(UiText::trimToCells(textViewerLines_[lineIndex], 27).c_str());
        y += 16;
    }

    canvas_.setTextColor(ui_.theme().muted, ui_.theme().surface);
    canvas_.setCursor(8, canvas_.height() - 26);
    canvas_.print("Lines ");
    canvas_.print(textViewerScrollIndex_ + 1);
    canvas_.print("/");
    canvas_.print(textViewerLines_.size());
}

void CardAgentApp::drawSettingsMenu()
{
    drawStatusBar();
    drawPageFrame("Settings");
    for (int i = 0; i < 4; ++i) {
        drawSelectableRow(
            ui_.metrics().statusBarHeight + 34 + i * ui_.metrics().rowSpacing,
            kMenuItems[i],
            "open",
            i == settingsMenuIndex_);
    }
}

void CardAgentApp::drawBleSettings()
{
    drawStatusBar();
    drawPageFrame("BLE pairing");
    drawSelectableRow(ui_.metrics().statusBarHeight + 34, "BLE service", onOffLabel(settings_.bleEnabled), blePageIndex_ == 0);
    drawSelectableRow(ui_.metrics().statusBarHeight + 52, "Advertising", onOffLabel(transport_.advertisingEnabled()), blePageIndex_ == 1);
    drawSelectableRow(
        ui_.metrics().statusBarHeight + 70,
        "Link status",
        transport_.bleConnected()
            ? (transport_.sessionReady() ? "READY" : (transport_.bleAuthenticated() ? "AUTH" : "PAIRING"))
            : "IDLE",
        blePageIndex_ == 2);
    drawSelectableRow(ui_.metrics().statusBarHeight + 88, "Back", "menu", blePageIndex_ == 3);

    canvas_.setTextColor(TFT_WHITE, ui_.theme().surface);
    canvas_.setCursor(8, ui_.metrics().statusBarHeight + 112);
    canvas_.print("Session: ");
    canvas_.print(transport_.sessionReady() ? "READY" : "WAIT");

    canvas_.setCursor(8, ui_.metrics().statusBarHeight + 128);
    canvas_.print("Peer: ");
    canvas_.print(UiText::trimToCells(transport_.peerId().empty() ? "none" : transport_.peerId(), 18).c_str());

    canvas_.setCursor(8, ui_.metrics().statusBarHeight + 144);
    canvas_.print("Passkey: ");
    if (transport_.pairingInProgress() && transport_.hasBlePasskey()) {
        canvas_.print(formatBlePasskey(transport_.blePasskey()).c_str());
    } else if (transport_.bleAuthenticated()) {
        canvas_.print("verified");
    } else {
        canvas_.print(transport_.pairingInProgress() ? "waiting" : "idle");
    }

    if (transport_.pairingInProgress() && transport_.hasBlePasskey()) {
        canvas_.setTextColor(TFT_YELLOW, ui_.theme().surface);
        canvas_.setCursor(8, ui_.metrics().statusBarHeight + 160);
        canvas_.print("Input code on host now");
    } else if (transport_.bleAuthenticated() && !transport_.sessionReady()) {
        canvas_.setTextColor(TFT_YELLOW, ui_.theme().surface);
        canvas_.setCursor(8, ui_.metrics().statusBarHeight + 160);
        canvas_.print("Auth OK, waiting session");
    } else if (transport_.sessionReady()) {
        canvas_.setTextColor(TFT_GREENYELLOW, ui_.theme().surface);
        canvas_.setCursor(8, ui_.metrics().statusBarHeight + 160);
        canvas_.print("Link ready for business");
    }
}

void CardAgentApp::drawWifiSettings()
{
    drawStatusBar();
    drawPageFrame("Wi-Fi profile");
    drawSelectableRow(ui_.metrics().statusBarHeight + 34, "Wi-Fi radio", onOffLabel(settings_.wifiEnabled), wifiPageIndex_ == 0);
    drawSelectableRow(ui_.metrics().statusBarHeight + 52, "Rescan", std::to_string(wifiNetworks_.size()) + " AP", wifiPageIndex_ == 1);
    drawSelectableRow(
        ui_.metrics().statusBarHeight + 70,
        "Preferred",
        settings_.preferredSsid.empty() ? "unset" : UiText::trimToCells(settings_.preferredSsid, 12),
        wifiPageIndex_ == 2);

    int startIndex = 0;
    if (wifiPageIndex_ > 5) {
        startIndex = wifiPageIndex_ - 5;
    }

    int y = ui_.metrics().statusBarHeight + 90;
    const int listBottom = canvas_.height() - 14;
    for (int i = startIndex; i < static_cast<int>(wifiNetworks_.size()) && y <= listBottom; ++i) {
        std::string label = wifiNetworks_[i].ssid.empty() ? "<hidden>" : wifiNetworks_[i].ssid;
        std::string value =
            std::to_string(wifiNetworks_[i].rssi) + "dB " + wifiAuthLabel(wifiNetworks_[i].authMode);
        drawSelectableRow(y, label, value, wifiPageIndex_ == i + 3);
        y += ui_.metrics().rowSpacing;
    }
}

void CardAgentApp::drawDisplaySettings()
{
    drawStatusBar();
    drawPageFrame("Display options");
    drawSelectableRow(ui_.metrics().statusBarHeight + 34, "Brightness", std::to_string(settings_.brightness), displayPageIndex_ == 0);
    drawSelectableRow(ui_.metrics().statusBarHeight + 52, "Boot animation", onOffLabel(settings_.bootAnimation), displayPageIndex_ == 1);
    drawSelectableRow(ui_.metrics().statusBarHeight + 70, "Save now", "write", displayPageIndex_ == 2);
    drawSelectableRow(ui_.metrics().statusBarHeight + 88, "Restore defaults", "reset", displayPageIndex_ == 3);
    drawSelectableRow(ui_.metrics().statusBarHeight + 106, "Back", "menu", displayPageIndex_ == 4);
}

void CardAgentApp::drawAboutScreen()
{
    drawStatusBar();
    drawPageFrame("About CardAgent");
    ui_.drawMetricLine(ui_.metrics().statusBarHeight + 34, "Device", "M5Cardputer");
    ui_.drawMetricLine(ui_.metrics().statusBarHeight + 50, "Heap", std::to_string(ESP.getFreeHeap()));
    ui_.drawMetricLine(
        ui_.metrics().statusBarHeight + 66,
        "TX/RX",
        std::to_string(transport_.txCount()) + "/" +
            std::to_string(transport_.serialRxCount() + transport_.bleRxCount()));
    ui_.drawMetricLine(ui_.metrics().statusBarHeight + 82, "BLE RX", std::to_string(transport_.bleRxCount()));
    ui_.drawMetricLine(ui_.metrics().statusBarHeight + 98, "SER RX", std::to_string(transport_.serialRxCount()));
    ui_.drawMetricLine(ui_.metrics().statusBarHeight + 114, "SD", sdMounted_ ? "mounted" : "offline");
    ui_.drawMetricLine(
        ui_.metrics().statusBarHeight + 130,
        "SSID",
        settings_.preferredSsid.empty() ? "none" : settings_.preferredSsid);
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
        case AppScreen::TextViewer:
            drawTextViewer(now);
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
    playIncomingAudio();
    updatePtt();

    const uint32_t now = millis();
    if (now - lastCursorToggleMs_ >= kCursorBlinkMs) {
        cursorVisible_      = !cursorVisible_;
        lastCursorToggleMs_ = now;
    }

    const FrameInput input =
        inputManager_.capture(M5Cardputer.Keyboard.keysState(), screen_, activeHomePanel_);

    switch (screen_) {
        case AppScreen::Splash:
            updateSplash(now);
            break;
        case AppScreen::BootLog:
            updateBootLog(now);
            break;
        case AppScreen::Terminal:
            updateTerminal(input);
            updateHomePanelAnimations();
            break;
        case AppScreen::TextViewer:
            updateTextViewer(input);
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

    if (screen_ != AppScreen::Terminal) {
        updateHomePanelAnimations();
    }

    if (now - lastFrameMs_ >= kFrameIntervalMs) {
        renderCurrentScreen(now);
        lastFrameMs_ = now;
    }
}
