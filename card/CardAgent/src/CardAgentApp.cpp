#include "CardAgentApp.h"

#include <WiFi.h>
#include <SPI.h>
#include <esp_heap_caps.h>
#include <esp_wifi.h>

#include <new>
#include <cstdio>

namespace {

constexpr int kTextCellsWide         = 28;
constexpr const char* kPttMimeTypeMuLaw = "audio/g711-ulaw;rate=8000;channels=1";
constexpr const char* kPttMimeTypePcm16 = "audio/pcm-s16le";
constexpr int kPageListVisibleRows   = 4;
constexpr int kTextViewerVisibleRows = 4;
constexpr int kAboutVisibleRows      = 4;
constexpr uint32_t kPttBufferRetryIntervalMs = 2000;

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

int clampScrollStart(int requested, int itemCount, int visibleRows)
{
    if (visibleRows <= 0 || itemCount <= visibleRows) {
        return 0;
    }
    const int maxStart = itemCount - visibleRows;
    if (requested < 0) {
        return 0;
    }
    if (requested > maxStart) {
        return maxStart;
    }
    return requested;
}

bool directWifiScan(std::vector<WifiNetworkInfo>& networks, esp_err_t& errorCode)
{
    wifi_scan_config_t config = {};
    config.show_hidden = false;
    config.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    config.scan_time.active.min = 100;
    config.scan_time.active.max = 180;

    errorCode = esp_wifi_scan_start(&config, true);
    if (errorCode != ESP_OK) {
        return false;
    }

    uint16_t apCount = 0;
    errorCode = esp_wifi_scan_get_ap_num(&apCount);
    if (errorCode != ESP_OK) {
        return false;
    }

    if (apCount == 0) {
        return true;
    }

    std::vector<wifi_ap_record_t> records(apCount);
    uint16_t recordCount = apCount;
    errorCode = esp_wifi_scan_get_ap_records(&recordCount, records.data());
    if (errorCode != ESP_OK) {
        return false;
    }

    networks.reserve(recordCount);
    for (uint16_t i = 0; i < recordCount; ++i) {
        WifiNetworkInfo info;
        info.ssid = reinterpret_cast<const char*>(records[i].ssid);
        info.rssi = records[i].rssi;
        info.channel = records[i].primary;
        info.authMode = static_cast<uint8_t>(records[i].authmode);
        networks.push_back(info);
    }
    return true;
}

void logWifiHeapState(const char* stage)
{
    Serial.printf(
        "[WiFi] %s heap=%u internal=%u largest=%u\n",
        stage,
        static_cast<unsigned>(ESP.getFreeHeap()),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
}

}  // namespace

void CardAgentApp::setup()
{
    auto cfg = M5.config();
    M5Cardputer.begin(cfg, true);
    Serial.begin(115200);

    settingsStore_.begin();
    mountSdCard();
    settings_ = settingsStore_.load(settingsStorage());
    wifiPasswordDraft_ = settings_.wifiPassword;

    createCanvas();
    setupAudioStack();
    transport_.begin("CardAgent", settings_.bleEnabled);
    applySettings();
    refreshFileEntries();
    beginBootSequence();
}

void CardAgentApp::createCanvas()
{
    canvas_.setColorDepth(8);
    canvas_.createSprite(M5Cardputer.Display.width(), M5Cardputer.Display.height());
    canvas_.setFont(&fonts::efontCN_16);
    canvas_.setTextSize(1);
    canvas_.setTextWrap(false);
    canvas_.setTextScroll(false);
}

void CardAgentApp::setupAudioStack()
{
    ensureMicReady();
}

void CardAgentApp::releasePttBuffers()
{
    pttBuffer_.reset();
}

bool CardAgentApp::ensurePttBuffersAllocated(bool reportFailure)
{
    if (pttBuffer_ == nullptr) {
        pttBuffer_.reset(new (std::nothrow) int16_t[kPttBufferSamples]);
    }
    if (pttBuffer_ == nullptr) {
        if (reportFailure) {
            setStatus("PTT 缓冲申请失败", 1200);
        }
        return false;
    }

    return true;
}

void CardAgentApp::updatePttBuffers()
{
    if (pttActive_ || playingIncomingAudio_) {
        return;
    }

    if (transport_.networkAudioReady()) {
        if (pttBuffer_ != nullptr) {
            return;
        }
        const uint32_t now = millis();
        if (lastPttBufferAttemptMs_ != 0 && now - lastPttBufferAttemptMs_ < kPttBufferRetryIntervalMs) {
            return;
        }
        lastPttBufferAttemptMs_ = now;
        if (ensurePttBuffersAllocated(false)) {
            Serial.printf(
                "[PTT] buffers ready heap=%u largest=%u\n",
                static_cast<unsigned>(ESP.getFreeHeap()),
                static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
        }
        return;
    }

    if (pttBuffer_ != nullptr) {
        releasePttBuffers();
    }
    lastPttBufferAttemptMs_ = 0;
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
    if (pttActive_) {
        return;
    }
    if (!transport_.networkAudioReady()) {
        setStatus("网络语音链路未就绪", 1100);
        return;
    }
    if (!ensurePttBuffersAllocated(true)) {
        return;
    }
    ensureMicReady();
    if (!micReady_ || !M5Cardputer.Mic.isEnabled()) {
        setStatus("麦克风不可用", 900);
        return;
    }
    pttSamplesCaptured_ = 0;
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
        for (size_t i = 0; i < chunk; ++i) {
            pttEncodedBuffer_[i] = pcm16ToMuLawSample(pttBuffer_[pttSamplesCaptured_ + i]);
        }
        if (transport_.sendAudioStreamChunk(pttEncodedBuffer_.data(), chunk)) {
            pttSamplesCaptured_ += chunk;
        }
    } else if (!M5Cardputer.Mic.isEnabled()) {
        pttActive_ = false;
        setStatus("录音中断", 900);
        transport_.endAudioStream();
        ensureMicReady();
    }
}

void CardAgentApp::playSystemToneStep(uint16_t frequency, uint16_t durationMs, uint16_t pauseMs, bool stopAfter)
{
    if (!speakerReady_) {
        return;
    }

    M5Cardputer.Speaker.tone(frequency, durationMs);
    const uint32_t startedAt = millis();
    while (millis() - startedAt < durationMs) {
        M5Cardputer.update();
        delay(1);
    }

    if (stopAfter) {
        M5Cardputer.Speaker.stop();
    }

    if (pauseMs == 0) {
        return;
    }

    const uint32_t pauseStartedAt = millis();
    while (millis() - pauseStartedAt < pauseMs) {
        M5Cardputer.update();
        delay(1);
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
    // 对讲机松开发送的“嘀-嘟”收尾音。
    playSystemToneStep(1950, 28, 12);
    playSystemToneStep(1320, 86, 0, false);
    M5Cardputer.Speaker.stop();
    M5Cardputer.Speaker.end();
    speakerReady_ = false;
}

void CardAgentApp::playPttReceiveTone()
{
    if (pttActive_ || playingIncomingAudio_) {
        return;
    }
    ensureSpeakerReady();
    if (!speakerReady_) {
        return;
    }
    // 收到消息时的短促双提示音，偏对讲机风格。
    playSystemToneStep(1040, 26, 14);
    playSystemToneStep(1560, 36, 0, false);
    M5Cardputer.Speaker.stop();
    M5Cardputer.Speaker.end();
    speakerReady_ = false;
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

    if (!transport_.networkAudioReady()) {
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
        transport_.configureWifi(settings_.preferredSsid, settings_.wifiPassword);
    } else {
        transport_.setWifiAutoConnectEnabled(true);
        transport_.clearWifiConfiguration();
        wifiRuntimeReady_ = false;
        WiFi.disconnect(false, false);
        wifiNetworks_.clear();
    }
}

void CardAgentApp::saveSettings()
{
    settingsStore_.save(settings_, settingsStorage());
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
    bool receivedTextMessage = false;
    while (transport_.popIncoming(message)) {
        appendChat(message, false);
        receivedTextMessage = true;
    }

    if (receivedTextMessage) {
        playPttReceiveTone();
        setStatus("收到新消息", 1200);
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

fs::FS* CardAgentApp::settingsStorage()
{
    return sdMounted_ ? static_cast<fs::FS*>(&SD) : nullptr;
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
    fileEntries_.shrink_to_fit();
    fileEntryDir_.shrink_to_fit();

    if (!sdMounted_) {
        filePanelTitle_ = "SD unavailable";
        fileEntries_.push_back("No SD card");
        fileEntryDir_.push_back(false);
        fileSelectionIndex_ = 0;
        fileScroll_.setImmediate(0.0f);
        fileCursor_.setImmediate(0.0f);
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
        fileCursor_.setImmediate(0.0f);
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
    syncSelectionScroll(fileSelectionIndex_, static_cast<int>(fileEntries_.size()), 5, fileScroll_, true);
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
    textViewerLines_.shrink_to_fit();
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
            const std::vector<std::string> wrapped = UiText::wrapToCells(currentLine, 27);
            textViewerLines_.insert(textViewerLines_.end(), wrapped.begin(), wrapped.end());
            currentLine.clear();
            continue;
        }
        currentLine.push_back(c);
    }
    if (!currentLine.empty()) {
        const std::vector<std::string> wrapped = UiText::wrapToCells(currentLine, 27);
        textViewerLines_.insert(textViewerLines_.end(), wrapped.begin(), wrapped.end());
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
        setStatus("Wi-Fi 当前已关闭", 1500);
        return;
    }
    if (pttActive_ || playingIncomingAudio_) {
        setStatus("语音处理中，暂时无法扫描", 1500);
        return;
    }

    setStatus("Wi-Fi 扫描中...", 60000);
    releasePttBuffers();
    logWifiHeapState("before scan");
    const uint32_t freeInternalHeap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const uint32_t largestInternalBlock = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    if (freeInternalHeap < 96 * 1024 || largestInternalBlock < 32 * 1024) {
        setStatus("内存不足，无法启动 Wi-Fi 扫描", 2200);
        Serial.printf(
            "[WiFi] skip scan for low memory internal=%u largest=%u\n",
            static_cast<unsigned>(freeInternalHeap),
            static_cast<unsigned>(largestInternalBlock));
        return;
    }

    wifiNetworks_.clear();
    wifiNetworkPopupVisible_ = false;
    wifiNetworkPopupIndex_ = 0;
    const bool restoreAutoConnect = transport_.wifiAutoConnectEnabled();
    transport_.setWifiAutoConnectEnabled(false);
    const auto restoreWifiState = [this, restoreAutoConnect]() {
        transport_.setWifiAutoConnectEnabled(restoreAutoConnect);
        if (restoreAutoConnect) {
            transport_.ensureWifiConnected();
        }
    };
    Serial.printf(
        "[WiFi] pre-scan mode=%d status=%d auto=%d runtime=%d\n",
        static_cast<int>(WiFi.getMode()),
        static_cast<int>(WiFi.status()),
        restoreAutoConnect ? 1 : 0,
        wifiRuntimeReady_ ? 1 : 0);
    if (!wifiRuntimeReady_) {
        WiFi.persistent(false);
        if (!WiFi.mode(WIFI_STA)) {
            restoreWifiState();
            setStatus("Wi-Fi 初始化失败", 1800);
            logWifiHeapState("mode failed");
            return;
        }
        WiFi.setSleep(false);
        wifiRuntimeReady_ = true;
    } else {
        if (!WiFi.mode(WIFI_STA)) {
            restoreWifiState();
            setStatus("Wi-Fi 初始化失败", 1800);
            logWifiHeapState("mode failed");
            return;
        }
        WiFi.setSleep(false);
    }
    WiFi.disconnect(false, false);
    delay(100);
    WiFi.scanDelete();
    const int networkCount = WiFi.scanNetworks(/*async=*/false, /*hidden=*/false);

    if (networkCount == WIFI_SCAN_RUNNING) {
        WiFi.scanDelete();
        restoreWifiState();
        setStatus("扫描仍在进行，请稍后重试", 1800);
        return;
    }
    if (networkCount == WIFI_SCAN_FAILED) {
        Serial.printf(
            "[WiFi] scan failed mode=%d status=%d auto=%d\n",
            static_cast<int>(WiFi.getMode()),
            static_cast<int>(WiFi.status()),
            restoreAutoConnect ? 1 : 0);
        WiFi.scanDelete();
        restoreWifiState();
        logWifiHeapState("scan failed");
        setStatus("Wi-Fi 扫描失败", 1800);
        return;
    }
    for (int i = 0; i < networkCount; ++i) {
        WifiNetworkInfo info;
        info.ssid     = WiFi.SSID(i).c_str();
        info.rssi     = WiFi.RSSI(i);
        info.channel  = WiFi.channel(i);
        info.authMode = static_cast<uint8_t>(WiFi.encryptionType(i));
        wifiNetworks_.push_back(info);
    }
    WiFi.scanDelete();
    restoreWifiState();
    if (wifiNetworks_.empty()) {
        setStatus("扫描完成，未发现网络", 2200);
        return;
    }

    wifiNetworkPopupVisible_ = true;
    wifiNetworkPopupIndex_ = 0;
    setStatus("扫描完成: " + std::to_string(wifiNetworks_.size()) + " 个网络", 2200);
}

void CardAgentApp::openWifiNetworkPopup()
{
    if (wifiNetworks_.empty()) {
        setStatus("暂无扫描结果，请先扫描", 1800);
        return;
    }

    wifiNetworkPopupVisible_ = true;
    if (wifiNetworkPopupIndex_ >= static_cast<int>(wifiNetworks_.size())) {
        wifiNetworkPopupIndex_ = 0;
    }
    setStatus("选择网络并按 Enter 连接", 1800);
}

void CardAgentApp::closeWifiNetworkPopup()
{
    wifiNetworkPopupVisible_ = false;
}

void CardAgentApp::selectWifiNetwork(int networkIndex)
{
    if (networkIndex < 0 || networkIndex >= static_cast<int>(wifiNetworks_.size())) {
        return;
    }

    settings_.preferredSsid = wifiNetworks_[networkIndex].ssid;
    settings_.wifiPassword = wifiPasswordDraft_;
    saveSettings();
    closeWifiNetworkPopup();

    if (settings_.preferredSsid.empty()) {
        setStatus("已选择隐藏网络", 1800);
        return;
    }

    if (!wifiRuntimeReady_) {
        WiFi.persistent(false);
        WiFi.mode(WIFI_STA);
        WiFi.setSleep(false);
        wifiRuntimeReady_ = true;
    }

    if (!settings_.wifiEnabled) {
        settings_.wifiEnabled = true;
        saveSettings();
    } else if (!settings_.wifiPassword.empty()) {
        applySettings();
    }

    if (settings_.wifiPassword.empty()) {
        setStatus("已选择网络，请先输入密码", 2200);
    } else {
        setStatus("正在连接 " + UiText::trimToCells(settings_.preferredSsid, 10), 2200);
    }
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
        bootEntries_.clear();
        bootEntries_.shrink_to_fit();
        visibleBootEntries_.clear();
        visibleBootEntries_.shrink_to_fit();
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
        syncSelectionScroll(fileSelectionIndex_, static_cast<int>(fileEntries_.size()), 5, fileScroll_);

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
        textViewerLines_.clear();
        textViewerLines_.shrink_to_fit();
        textViewerTitle_.clear();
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
    syncSelectionScroll(
        textViewerScrollIndex_,
        static_cast<int>(textViewerLines_.size()),
        kTextViewerVisibleRows,
        textViewerScroll_);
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
    syncSelectionScroll(
        settingsMenuIndex_,
        static_cast<int>(sizeof(kMenuItems) / sizeof(kMenuItems[0])),
        kPageListVisibleRows,
        settingsMenuScroll_);
    settingsMenuScroll_.update(0.22f);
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
    const int maxIndex = 8;
    if (input.up) {
        blePageIndex_ = (blePageIndex_ - 1 + maxIndex + 1) % (maxIndex + 1);
    }
    if (input.down) {
        blePageIndex_ = (blePageIndex_ + 1) % (maxIndex + 1);
    }
    syncSelectionScroll(blePageIndex_, maxIndex + 1, kPageListVisibleRows, blePageScroll_);
    blePageScroll_.update(0.22f);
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
    if (wifiNetworkPopupVisible_) {
        const int networkCount = static_cast<int>(wifiNetworks_.size());
        if (networkCount <= 0) {
            closeWifiNetworkPopup();
            return;
        }

        if (input.up) {
            wifiNetworkPopupIndex_ = (wifiNetworkPopupIndex_ - 1 + networkCount) % networkCount;
        }
        if (input.down) {
            wifiNetworkPopupIndex_ = (wifiNetworkPopupIndex_ + 1) % networkCount;
        }
        if (input.menu || input.left || input.backspace) {
            closeWifiNetworkPopup();
            setStatus("已取消选择网络", 1200);
            return;
        }
        if (input.confirm || input.right) {
            selectWifiNetwork(wifiNetworkPopupIndex_);
        }
        return;
    }

    const int maxIndex = 7;
    if (input.up) {
        wifiPageIndex_ = (wifiPageIndex_ - 1 + maxIndex + 1) % (maxIndex + 1);
    }
    if (input.down) {
        wifiPageIndex_ = (wifiPageIndex_ + 1) % (maxIndex + 1);
    }
    syncSelectionScroll(wifiPageIndex_, maxIndex + 1, kPageListVisibleRows, wifiPageScroll_);
    wifiPageScroll_.update(0.22f);
    if (input.menu || input.left) {
        screen_ = AppScreen::SettingsMenu;
        return;
    }

    if (!(input.confirm || input.right)) {
        if (wifiPageIndex_ == 3) {
            if (input.backspace && !wifiPasswordDraft_.empty()) {
                popUtf8(wifiPasswordDraft_);
            }
            if (!input.text.empty() && wifiPasswordDraft_.size() < 63) {
                for (char c : input.text) {
                    if (wifiPasswordDraft_.size() < 63) {
                        wifiPasswordDraft_.push_back(c);
                    }
                }
            }
        }
        return;
    }

    if (wifiPageIndex_ == 0) {
        settings_.wifiEnabled = !settings_.wifiEnabled;
        saveSettings();
        if (settings_.wifiEnabled) {
            scanWifiNetworks();
        } else {
            wifiRuntimeReady_ = false;
            wifiNetworks_.clear();
            wifiNetworks_.shrink_to_fit();
        }
        setStatus(settings_.wifiEnabled ? "Wi-Fi 已开启" : "Wi-Fi 已关闭");
    } else if (wifiPageIndex_ == 1) {
        scanWifiNetworks();
    } else if (wifiPageIndex_ == 2) {
        openWifiNetworkPopup();
    } else if (wifiPageIndex_ == 3) {
        settings_.wifiPassword = wifiPasswordDraft_;
        saveSettings();
        setStatus(settings_.wifiPassword.empty() ? "Wi-Fi 密码已清空" : "Wi-Fi 密码已保存");
    } else if (wifiPageIndex_ == 4) {
        settings_.preferredSsid.clear();
        settings_.wifiPassword.clear();
        wifiPasswordDraft_.clear();
        wifiNetworks_.clear();
        wifiNetworks_.shrink_to_fit();
        saveSettings();
        setStatus("已清空网络配置");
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
    syncSelectionScroll(displayPageIndex_, maxIndex + 1, kPageListVisibleRows, displayPageScroll_);
    displayPageScroll_.update(0.22f);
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
        return;
    }
    if (input.up && aboutScrollIndex_ > 0) {
        --aboutScrollIndex_;
    }
    if (input.down && aboutScrollIndex_ < 6) {
        ++aboutScrollIndex_;
    }
    syncSelectionScroll(aboutScrollIndex_, 7, kAboutVisibleRows, aboutScroll_);
    aboutScroll_.update(0.22f);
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
    int y, const std::string& label, const std::string& value, bool selected, uint32_t now)
{
    ui_.drawListRow(y, label, value, selected, now);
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

void CardAgentApp::syncSelectionScroll(
    int selectionIndex,
    int itemCount,
    int visibleRows,
    SmoothValue& scroll,
    bool immediate)
{
    if (itemCount <= 0 || visibleRows <= 0) {
        if (immediate) {
            scroll.setImmediate(0.0f);
        } else {
            scroll.setTarget(0.0f);
        }
        return;
    }

    const int centerBias = visibleRows / 2;
    const int targetStart = clampScrollStart(selectionIndex - centerBias, itemCount, visibleRows);
    if (immediate) {
        scroll.setImmediate(static_cast<float>(targetStart));
    } else {
        scroll.setTarget(static_cast<float>(targetStart));
    }
}

int CardAgentApp::scrollWindowStart(int scrollIndex, int itemCount, int visibleRows) const
{
    return clampScrollStart(scrollIndex, itemCount, visibleRows);
}

void CardAgentApp::updateScrollOnlyPage(
    const FrameInput& input,
    int itemCount,
    int visibleRows,
    int& scrollIndex,
    SmoothValue& scroll)
{
    const int maxStart = scrollWindowStart(itemCount - visibleRows, itemCount, visibleRows);
    if (input.up && scrollIndex > 0) {
        --scrollIndex;
    }
    if (input.down && scrollIndex < maxStart) {
        ++scrollIndex;
    }
    scroll.setTarget(static_cast<float>(scrollWindowStart(scrollIndex, itemCount, visibleRows)));
    scroll.update(0.22f);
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
    const int startIndex = scrollWindowStart(static_cast<int>(fileScroll_.value()), static_cast<int>(fileEntries_.size()), visibleMax);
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
        const std::string fullText = prefix + fileEntries_[index];
        const int offset = selected ? UiText::marqueeOffsetForText(fullText, 20, now) : 0;
        canvas_.print(UiText::trimWithOffset(fullText, offset, 20).c_str());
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
    const int visibleRows = std::min(kTextViewerVisibleRows, std::max(1, (contentBottom - contentTop) / 16));
    const int startIndex = scrollWindowStart(static_cast<int>(textViewerScroll_.value()), static_cast<int>(textViewerLines_.size()), visibleRows);
    int y = contentTop;
    for (int i = 0; i < visibleRows; ++i) {
        const int lineIndex = startIndex + i;
        if (lineIndex >= static_cast<int>(textViewerLines_.size())) {
            break;
        }
        canvas_.setCursor(8, y);
        const bool focused = lineIndex == textViewerScrollIndex_;
        canvas_.setTextColor(focused ? TFT_CYAN : TFT_WHITE, ui_.theme().surface);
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
    const int itemCount = static_cast<int>(sizeof(kMenuItems) / sizeof(kMenuItems[0]));
    const int startIndex = scrollWindowStart(static_cast<int>(settingsMenuScroll_.value()), itemCount, kPageListVisibleRows);
    for (int row = 0; row < kPageListVisibleRows; ++row) {
        const int i = startIndex + row;
        if (i >= itemCount) {
            break;
        }
        drawSelectableRow(
            ui_.metrics().statusBarHeight + 34 + row * ui_.metrics().rowSpacing,
            kMenuItems[i],
            "open",
            i == settingsMenuIndex_,
            millis());
    }
}

void CardAgentApp::drawBleSettings()
{
    drawStatusBar();
    drawPageFrame("BLE pairing");
    const NetworkAudioSessionInfo audioInfo = transport_.networkAudioInfo();
    const std::string linkStatus = transport_.bleConnected()
        ? (transport_.sessionReady() ? "READY" : (transport_.bleAuthenticated() ? "AUTH" : "PAIRING"))
        : "IDLE";
    const std::string passkeyStatus = transport_.pairingInProgress() && transport_.hasBlePasskey()
        ? formatBlePasskey(transport_.blePasskey())
        : (transport_.bleAuthenticated() ? "verified" : (transport_.pairingInProgress() ? "waiting" : "idle"));
    const std::string pairingHint = transport_.pairingInProgress() && transport_.hasBlePasskey()
        ? "Input code on host now"
        : (transport_.bleAuthenticated() && !transport_.sessionReady()
               ? "Auth OK, waiting session"
               : (transport_.sessionReady() ? "Link ready for business" : "No active pairing"));
    const std::string audioStatus = audioInfo.audioReady ? "READY" : (audioInfo.wifiReady ? "WAIT HOST" : "WAIT WIFI");

    struct Row {
        std::string label;
        std::string value;
        bool selectable;
    };
    const Row rows[] = {
        {"BLE service", onOffLabel(settings_.bleEnabled), true},
        {"Advertising", onOffLabel(transport_.advertisingEnabled()), true},
        {"Link status", linkStatus, true},
        {"Back", "menu", true},
        {"Session", transport_.sessionReady() ? "READY" : "WAIT", false},
        {"Peer", transport_.peerId().empty() ? "none" : transport_.peerId(), false},
        {"Passkey", passkeyStatus, false},
        {"Hint", pairingHint, false},
        {"Audio", audioStatus, false},
    };

    const int startIndex = scrollWindowStart(static_cast<int>(blePageScroll_.value()), 9, kPageListVisibleRows);
    for (int row = 0; row < kPageListVisibleRows; ++row) {
        const int index = startIndex + row;
        if (index >= 9) {
            break;
        }
        const int y = ui_.metrics().statusBarHeight + 34 + row * ui_.metrics().rowSpacing;
        if (rows[index].selectable) {
            drawSelectableRow(y, rows[index].label, rows[index].value, index == blePageIndex_, millis());
        } else {
            ui_.drawMetricLine(y, rows[index].label, rows[index].value, index == blePageIndex_, millis());
        }
    }
}

void CardAgentApp::drawWifiSettings()
{
    drawStatusBar();
    drawPageFrame("Wi-Fi profile", "Menu返回  Enter操作");
    const std::string wifiState = transport_.wifiConnected()
        ? "Wi-Fi connected"
        : (settings_.wifiEnabled && !settings_.preferredSsid.empty() ? "Waiting Wi-Fi connect" : "Scan then choose an AP");
    const std::string popupState = wifiNetworkPopupVisible_
        ? "Popup open: choose AP"
        : (wifiNetworks_.empty() ? "No scan result cached" : "Preferred opens scan list");

    struct Row {
        std::string label;
        std::string value;
        bool selectable;
    };
    const Row rows[] = {
        {"Wi-Fi radio", onOffLabel(settings_.wifiEnabled), true},
        {"Rescan", std::to_string(wifiNetworks_.size()) + " AP", true},
        {"Preferred", settings_.preferredSsid.empty() ? "unset" : settings_.preferredSsid, true},
        {"Password", wifiPasswordDraft_.empty() ? "unset" : std::string(wifiPasswordDraft_.size(), '*'), true},
        {"Clear profile", "reset", true},
        {"State", wifiState, false},
        {"AP", settings_.preferredSsid.empty() ? "none" : settings_.preferredSsid, false},
        {"Hint", popupState, false},
    };

    const int startIndex = scrollWindowStart(static_cast<int>(wifiPageScroll_.value()), 8, kPageListVisibleRows);
    for (int row = 0; row < kPageListVisibleRows; ++row) {
        const int index = startIndex + row;
        if (index >= 8) {
            break;
        }
        const int y = ui_.metrics().statusBarHeight + 34 + row * ui_.metrics().rowSpacing;
        if (rows[index].selectable) {
            drawSelectableRow(y, rows[index].label, rows[index].value, index == wifiPageIndex_, millis());
        } else {
            ui_.drawMetricLine(y, rows[index].label, rows[index].value, index == wifiPageIndex_, millis());
        }
    }

    if (wifiNetworkPopupVisible_) {
        drawWifiNetworkPopup();
    }
}

void CardAgentApp::drawWifiNetworkPopup()
{
    if (wifiNetworks_.empty()) {
        return;
    }

    const int boxX = 14;
    const int boxY = ui_.metrics().statusBarHeight + 22;
    const int boxW = canvas_.width() - 28;
    const int boxH = 136;
    const int rowTop = boxY + 22;
    const int visibleRows = 5;
    const int startIndex = clampScrollStart(
        wifiNetworkPopupIndex_ - visibleRows / 2,
        static_cast<int>(wifiNetworks_.size()),
        visibleRows);

    canvas_.fillRoundRect(boxX + 2, boxY + 2, boxW, boxH, 8, 0x0000);
    canvas_.fillRoundRect(boxX, boxY, boxW, boxH, 8, ui_.theme().surfaceSoft);
    canvas_.drawRoundRect(boxX, boxY, boxW, boxH, 8, ui_.theme().accent);
    canvas_.fillRoundRect(boxX + 1, boxY + 1, boxW - 2, 18, 7, ui_.theme().accent);
    canvas_.setTextColor(TFT_BLACK, ui_.theme().accent);
    canvas_.setCursor(boxX + 8, boxY + 3);
    canvas_.print("Wi-Fi Scan Result");

    int y = rowTop;
    for (int row = 0; row < visibleRows; ++row) {
        const int index = startIndex + row;
        if (index >= static_cast<int>(wifiNetworks_.size())) {
            break;
        }

        const bool selected = index == wifiNetworkPopupIndex_;
        const uint16_t bg = selected ? ui_.theme().accentSoft : ui_.theme().surface;
        const uint16_t fg = selected ? TFT_WHITE : TFT_CYAN;
        const std::string label = wifiNetworks_[index].ssid.empty() ? "<hidden>" : wifiNetworks_[index].ssid;
        const std::string value =
            std::to_string(wifiNetworks_[index].rssi) + "dB " + wifiAuthLabel(wifiNetworks_[index].authMode);

        canvas_.fillRoundRect(boxX + 8, y - 2, boxW - 16, 17, 4, bg);
        canvas_.setTextColor(fg, bg);
        canvas_.setCursor(boxX + 12, y);
        canvas_.print(UiText::trimToCells(label, 14).c_str());
        canvas_.setTextColor(selected ? TFT_WHITE : ui_.theme().muted, bg);
        canvas_.setCursor(boxX + 108, y);
        canvas_.print(UiText::trimToCells(value, 11).c_str());
        y += ui_.metrics().rowSpacing;
    }

    canvas_.setTextColor(TFT_WHITE, ui_.theme().surfaceSoft);
    canvas_.setCursor(boxX + 8, boxY + boxH - 15);
    canvas_.print("Enter连接  Menu取消");
}

void CardAgentApp::drawDisplaySettings()
{
    drawStatusBar();
    drawPageFrame("Display options");
    const struct {
        const char* label;
        std::string value;
    } rows[] = {
        {"Brightness", std::to_string(settings_.brightness)},
        {"Boot animation", onOffLabel(settings_.bootAnimation)},
        {"Save now", "write"},
        {"Restore defaults", "reset"},
        {"Back", "menu"},
    };
    const int startIndex = scrollWindowStart(static_cast<int>(displayPageScroll_.value()), 5, kPageListVisibleRows);
    for (int row = 0; row < kPageListVisibleRows; ++row) {
        const int index = startIndex + row;
        if (index >= 5) {
            break;
        }
        drawSelectableRow(
            ui_.metrics().statusBarHeight + 34 + row * ui_.metrics().rowSpacing,
            rows[index].label,
            rows[index].value,
            index == displayPageIndex_,
            millis());
    }
}

void CardAgentApp::drawAboutScreen()
{
    drawStatusBar();
    drawPageFrame("About CardAgent");
    const struct {
        const char* label;
        std::string value;
    } rows[] = {
        {"Device", "M5Cardputer"},
        {"Heap", std::to_string(ESP.getFreeHeap())},
        {"TX/RX", std::to_string(transport_.txCount()) + "/" + std::to_string(transport_.serialRxCount() + transport_.bleRxCount())},
        {"BLE RX", std::to_string(transport_.bleRxCount())},
        {"SER RX", std::to_string(transport_.serialRxCount())},
        {"SD", sdMounted_ ? "mounted" : "offline"},
        {"SSID", settings_.preferredSsid.empty() ? "none" : settings_.preferredSsid},
    };
    const int startIndex = scrollWindowStart(static_cast<int>(aboutScroll_.value()), 7, kAboutVisibleRows);
    for (int row = 0; row < kAboutVisibleRows; ++row) {
        const int index = startIndex + row;
        if (index >= 7) {
            break;
        }
        ui_.drawMetricLine(
            ui_.metrics().statusBarHeight + 34 + row * ui_.metrics().rowSpacing,
            rows[index].label,
            rows[index].value,
            index == aboutScrollIndex_,
            millis());
    }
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
    updatePttBuffers();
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
