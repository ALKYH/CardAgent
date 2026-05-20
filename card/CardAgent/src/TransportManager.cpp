#include "TransportManager.h"

#include <Arduino.h>
#include <BLE2902.h>
#include <BLEAdvertising.h>
#include <BLEDevice.h>
#include <BLESecurity.h>
#include <BLEUtils.h>
#include <IPAddress.h>
#include <esp_bt.h>
#include <base64.h>
#include <libb64/cdecode.h>

#include <algorithm>
#include <cstring>

namespace {

constexpr uint32_t kStaticPasskey = 123456;
constexpr uint32_t kAdvertiseRestartDelayMs = 900;
constexpr uint32_t kPostAuthHelloDelayMs = 180;
constexpr uint32_t kWifiReconnectIntervalMs = 5000;
constexpr uint16_t kDefaultAudioPort = 24680;
constexpr const char* kNetworkAudioReadyType = "NET_AUDIO_READY";

template <typename T>
std::string toStringValue(T value)
{
    return std::to_string(value);
}

bool parsePortValue(const std::string& value, uint16_t& port)
{
    const unsigned long raw = strtoul(value.c_str(), nullptr, 10);
    if (raw == 0 || raw > 65535UL) {
        return false;
    }
    port = static_cast<uint16_t>(raw);
    return true;
}

}  // namespace

class TransportBleServerCallbacks : public BLEServerCallbacks {
public:
    void onConnect(BLEServer* /*server*/) override
    {
        if (TransportManager::instance() != nullptr) {
            TransportManager::instance()->onBleConnected();
        }
    }

    void onDisconnect(BLEServer* /*server*/) override
    {
        if (TransportManager::instance() != nullptr) {
            TransportManager::instance()->onBleDisconnected();
        }
    }
};

class TransportBleSecurityCallbacks : public BLESecurityCallbacks {
public:
    uint32_t onPassKeyRequest() override
    {
        return kStaticPasskey;
    }

    void onPassKeyNotify(uint32_t pass_key) override
    {
        if (TransportManager::instance() != nullptr) {
            TransportManager::instance()->onBlePasskey(pass_key);
        }
    }

    bool onSecurityRequest() override
    {
        if (TransportManager::instance() != nullptr) {
            TransportManager::instance()->onBleSecurityRequest();
        }
        return true;
    }

    void onAuthenticationComplete(esp_ble_auth_cmpl_t result) override
    {
        Serial.printf(
            "[BLE] auth complete success=%d mode=%u reason=0x%02X\n",
            result.success ? 1 : 0,
            static_cast<unsigned>(result.auth_mode),
            static_cast<unsigned>(result.fail_reason));
        if (TransportManager::instance() != nullptr) {
            TransportManager::instance()->onBleAuthenticated(result.success);
        }
    }

    bool onConfirmPIN(uint32_t pin) override
    {
        if (TransportManager::instance() != nullptr) {
            TransportManager::instance()->onBlePasskey(pin);
        }
        return true;
    }
};

class TransportBleRxCallbacks : public BLECharacteristicCallbacks {
public:
    void onWrite(BLECharacteristic* characteristic) override
    {
        if (TransportManager::instance() == nullptr || !TransportManager::instance()->bleEnabled_) {
            return;
        }

        const std::string payload = characteristic->getValue();
        if (!payload.empty()) {
            TransportManager::instance()->parseIncomingPayload(payload, true);
        }
    }
};

TransportManager* TransportManager::instance_ = nullptr;

TransportManager* TransportManager::instance()
{
    return instance_;
}

void TransportManager::begin(const char* deviceName, bool bleEnabled)
{
    instance_ = this;
    bleEnabled_ = bleEnabled;
    advertisingEnabled_ = bleEnabled;
    advertisingRestartPending_ = false;
    lastAdvertiseAttemptMs_ = 0;
    localPeerId_ = std::string(deviceName) + "-card";

#if defined(CONFIG_BT_ENABLED)
    static bool classicBtMemoryReleased = false;
    if (!classicBtMemoryReleased) {
        const esp_err_t releaseResult = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
        if (releaseResult != ESP_OK && releaseResult != ESP_ERR_INVALID_STATE) {
            Serial.printf("[BLE] release classic BT memory failed: 0x%04X\n", static_cast<unsigned>(releaseResult));
        }
        classicBtMemoryReleased = true;
    }
#endif

    BLEDevice::init(deviceName);
    BLEDevice::setMTU(247);
    BLEDevice::setPower(ESP_PWR_LVL_P9, ESP_BLE_PWR_TYPE_DEFAULT);
    BLEDevice::setPower(ESP_PWR_LVL_P9, ESP_BLE_PWR_TYPE_ADV);
    BLEDevice::setSecurityCallbacks(new TransportBleSecurityCallbacks());

    auto* security = new BLESecurity();
    security->setStaticPIN(kStaticPasskey);
    security->setAuthenticationMode(ESP_LE_AUTH_REQ_SC_MITM_BOND);
    security->setCapability(ESP_IO_CAP_OUT);
    security->setInitEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
    security->setRespEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
    security->setKeySize(16);

    bleServer_ = BLEDevice::createServer();
    bleServer_->setCallbacks(new TransportBleServerCallbacks());

    BLEService* service = bleServer_->createService(kServiceUuid);
    bleTx_ = service->createCharacteristic(
        kTxUuid,
        BLECharacteristic::PROPERTY_NOTIFY | BLECharacteristic::PROPERTY_INDICATE);
    bleTx_->addDescriptor(new BLE2902());

    bleRx_ = service->createCharacteristic(
        kRxUuid, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    bleRx_->setCallbacks(new TransportBleRxCallbacks());

    service->start();

    BLEAdvertising* advertising = bleServer_->getAdvertising();
    advertising->addServiceUUID(kServiceUuid);
    advertising->setScanResponse(true);
    advertising->setMinPreferred(0x06);
    advertising->setMaxPreferred(0x12);

    if (bleEnabled_) {
        startAdvertising();
    } else {
        stopAdvertising();
    }
}

void TransportManager::enqueueLine(const std::string& text)
{
    if (!text.empty()) {
        inbox_.push_back(text);
    }
}

void TransportManager::enqueueAudio(ReceivedAudioMessage&& message)
{
    if (!message.data.empty()) {
        if (audioInbox_.size() >= 1) {
            audioInbox_.pop_front();
        }
        audioInbox_.push_back(std::move(message));
    }
}

void TransportManager::parseIncomingPayload(const std::string& payload, bool fromBle)
{
    std::string* currentBuffer = fromBle ? &bleRxBuffer_ : &serialBuffer_;
    for (char c : payload) {
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            if (!currentBuffer->empty()) {
                if (fromBle) {
                    ++bleRxCount_;
                    lastBleRxMs_ = millis();
                } else {
                    ++serialRxCount_;
                    lastSerialRxMs_ = millis();
                }
                handleProtocolLine(*currentBuffer, fromBle);
            }
            currentBuffer->clear();
            continue;
        }
        currentBuffer->push_back(c);
    }
}

void TransportManager::handleProtocolLine(const std::string& line, bool fromBle)
{
    if (!isProtocolLine(line)) {
        if (fromBle) {
            enqueueLine(line);
            queueTextResponse(nextRequestId(), line);
        } else {
            queueTextRequest(line);
        }
        return;
    }

    const std::vector<std::string> parts = splitFrame(line);
    if (parts.size() < 3) {
        return;
    }

    const std::string& type = parts[2];
    if (type == "HELLO") {
        handleHello(parts);
    } else if (type == "HELLO_ACK") {
        handleHelloAck(parts);
    } else if (type == "ACK") {
        handleAck(parts);
    } else if (type == "TEXT_REQ") {
        handleTextRequest(parts);
    } else if (type == "TEXT_RESP") {
        handleTextResponse(parts);
    } else if (type == kNetworkAudioReadyType) {
        handleNetAudioReady(parts);
    }
}

void TransportManager::sendBleChunked(const std::string& text, bool reliable)
{
    if (!bleConnected_ || bleTx_ == nullptr || text.empty() || !bleEnabled_) {
        return;
    }

    size_t offset = 0;
    while (offset < text.size()) {
        const size_t chunk = std::min(kBleChunkSize, text.size() - offset);
        bleTx_->setValue(reinterpret_cast<uint8_t*>(const_cast<char*>(text.data() + offset)), chunk);
        bleTx_->notify();
        offset += chunk;
        delay(reliable ? 4 : 2);
    }
}

bool TransportManager::sendFrameNow(OutboundFrame& frame)
{
    sendBleChunked(frame.line + "\n", frame.requiresAck);
    frame.lastSentMs = millis();
    frame.attempts = static_cast<uint8_t>(frame.attempts + 1);
    lastTxMs_ = frame.lastSentMs;
    ++txCount_;
    return true;
}

void TransportManager::queueFrame(const std::string& line, bool requiresAck, bool priority)
{
    OutboundFrame frame;
    frame.frameId = splitFrame(line)[1];
    frame.line = line;
    frame.requiresAck = requiresAck;
    if (priority) {
        outboundQueue_.push_front(std::move(frame));
    } else {
        outboundQueue_.push_back(std::move(frame));
    }
}

void TransportManager::queueControlFrame(const std::string& line, bool priority)
{
    OutboundFrame frame;
    frame.frameId = splitFrame(line)[1];
    frame.line = line;
    frame.requiresAck = false;
    if (priority) {
        controlQueue_.push_front(std::move(frame));
    } else {
        controlQueue_.push_back(std::move(frame));
    }
}

void TransportManager::queueHello(bool priority)
{
    helloQueued_ = true;
    const std::string line = buildFrame("HELLO", {localPeerId_, "2", toStringValue(kStaticPasskey)});
    queueFrame(line, true, priority);
}

void TransportManager::queueAck(const std::string& ackedFrameId)
{
    const std::string line = buildFrame("ACK", {ackedFrameId});
    queueControlFrame(line, true);
}

void TransportManager::queueNetworkReadyAnnouncement()
{
    if (!sessionReady_ || !audioServerReady_ || WiFi.status() != WL_CONNECTED) {
        return;
    }

    IPAddress address = WiFi.localIP();
    if (address == IPAddress()) {
        return;
    }

    queueFrame(
        buildFrame(
            kNetworkAudioReadyType,
                {
                encodeBase64(address.toString().c_str()),
                toStringValue(localAudioServerPort_),
                encodeBase64(wifiSsid_),
            }),
        true,
        true);
}

void TransportManager::serviceOutboundQueue()
{
    if (!bleConnected_ || !bleEnabled_) {
        return;
    }

    if (!bleAuthenticated_) {
        return;
    }

    if (!controlQueue_.empty()) {
        OutboundFrame frame = controlQueue_.front();
        controlQueue_.pop_front();
        sendFrameNow(frame);
        return;
    }

    if (inflightActive_) {
        if (millis() - inflightFrame_.lastSentMs < kAckTimeoutMs) {
            return;
        }
        if (inflightFrame_.attempts >= kMaxSendAttempts) {
            inflightActive_ = false;
            sessionReady_ = false;
            helloQueued_ = false;
            peerId_.clear();
            if (bleAuthenticated_) {
                bleRxBuffer_.clear();
                queueHello(true);
            }
            return;
        }
        sendFrameNow(inflightFrame_);
        return;
    }

    if (outboundQueue_.empty()) {
        return;
    }

    OutboundFrame frame = outboundQueue_.front();
    outboundQueue_.pop_front();
    sendFrameNow(frame);
    if (frame.requiresAck) {
        inflightFrame_ = frame;
        inflightActive_ = true;
    }
}

void TransportManager::markInflightDelivered(const std::string& frameId)
{
    if (!inflightActive_) {
        return;
    }
    if (inflightFrame_.frameId != frameId) {
        return;
    }
    inflightActive_ = false;
}

void TransportManager::sendMessage(const std::string& text)
{
    if (text.empty()) {
        return;
    }

    queueTextRequest(text);
}

void TransportManager::sendAudio(
    const std::string& filename,
    const uint8_t* data,
    size_t size,
    const std::string& mimeType)
{
    if (data == nullptr || size == 0) {
        return;
    }

    if (!beginAudioStream(filename, mimeType, 8000, 1)) {
        return;
    }

    size_t offset = 0;
    while (offset < size) {
        const size_t chunkSize = std::min<size_t>(512, size - offset);
        if (!sendAudioStreamChunk(data + offset, chunkSize)) {
            break;
        }
        offset += chunkSize;
    }
    endAudioStream();
}

bool TransportManager::beginAudioStream(
    const std::string& filename,
    const std::string& mimeType,
    uint32_t sampleRate,
    uint8_t channels)
{
    if (!networkAudioReady() || pendingNetworkAudio_.active) {
        return false;
    }

    pendingNetworkAudio_.metadata.streamId = nextRequestId();
    pendingNetworkAudio_.metadata.filename = filename.empty() ? "audio.raw" : filename;
    pendingNetworkAudio_.metadata.mimeType = mimeType;
    pendingNetworkAudio_.metadata.sampleRate = sampleRate;
    pendingNetworkAudio_.metadata.channels = channels;
    pendingNetworkAudio_.sequence = 0;
    pendingNetworkAudio_.totalBytes = 0;
    pendingNetworkAudio_.active = true;

    if (!openNetworkAudioClient()) {
        pendingNetworkAudio_.clear();
        return false;
    }

    if (!writeNetworkAudioFrame(NetworkAudioFrameType::Begin, nullptr, 0)) {
        pendingNetworkAudio_.clear();
        return false;
    }

    return true;
}

bool TransportManager::sendAudioStreamChunk(const uint8_t* data, size_t size)
{
    if (!pendingNetworkAudio_.active || data == nullptr || size == 0) {
        return false;
    }
    if (!canAcceptAudioStreamChunk()) {
        return false;
    }
    if (!writeNetworkAudioFrame(NetworkAudioFrameType::Chunk, data, size)) {
        pendingNetworkAudio_.clear();
        return false;
    }
    pendingNetworkAudio_.totalBytes += size;
    ++pendingNetworkAudio_.sequence;
    lastAudioTxMs_ = millis();
    return true;
}

bool TransportManager::endAudioStream()
{
    if (!pendingNetworkAudio_.active) {
        return false;
    }
    const bool ok = writeNetworkAudioFrame(NetworkAudioFrameType::End, nullptr, 0);
    lastAudioTxMs_ = millis();
    pendingNetworkAudio_.clear();
    return ok;
}

bool TransportManager::popIncoming(std::string& message)
{
    if (inbox_.empty()) {
        return false;
    }

    message = inbox_.front();
    inbox_.pop_front();
    return true;
}

bool TransportManager::popIncomingAudio(ReceivedAudioMessage& message)
{
    if (audioInbox_.empty()) {
        return false;
    }

    message = std::move(audioInbox_.front());
    audioInbox_.pop_front();
    return true;
}

void TransportManager::startAdvertising()
{
    if (bleServer_ != nullptr && !bleConnected_) {
        Serial.println("[BLE] start advertising");
        BLEDevice::startAdvertising();
        advertisingRestartPending_ = false;
        lastAdvertiseAttemptMs_ = millis();
    }
}

void TransportManager::stopAdvertising()
{
    if (bleServer_ != nullptr) {
        Serial.println("[BLE] stop advertising");
        bleServer_->getAdvertising()->stop();
    }
}

void TransportManager::setBleEnabled(bool enabled)
{
    bleEnabled_ = enabled;
    if (!bleEnabled_) {
        stopAdvertising();
        advertisingRestartPending_ = false;
        sessionReady_ = false;
        bleAuthenticated_ = false;
        pairingInProgress_ = false;
        hasBlePasskey_ = false;
        return;
    }

    advertisingEnabled_ = true;
    advertisingRestartPending_ = true;
    lastAdvertiseAttemptMs_ = millis();
    if (!bleConnected_) {
        startAdvertising();
    }
}

void TransportManager::setAdvertising(bool enabled)
{
    advertisingEnabled_ = enabled;
    if (!bleEnabled_) {
        stopAdvertising();
        advertisingRestartPending_ = false;
        return;
    }

    if (advertisingEnabled_) {
        advertisingRestartPending_ = !bleConnected_;
        lastAdvertiseAttemptMs_ = millis();
        if (!bleConnected_) {
            startAdvertising();
        }
    } else {
        advertisingRestartPending_ = false;
        stopAdvertising();
    }
}

bool TransportManager::configureWifi(const std::string& ssid, const std::string& password)
{
    wifiSsid_ = ssid;
    wifiPassword_ = password;
    wifiConfigured_ = !wifiSsid_.empty();
    if (!wifiConfigured_) {
        audioServerReady_ = false;
        stopAudioServer();
        return false;
    }
    return WiFi.status() == WL_CONNECTED;
}

bool TransportManager::ensureWifiConnected()
{
    if (!wifiConfigured_ || !wifiAutoConnectEnabled_) {
        return false;
    }

    if (WiFi.status() == WL_CONNECTED) {
        if (!audioServerReady_) {
            startAudioServer();
        }
        return true;
    }

    const uint32_t now = millis();
    if (lastWifiConnectAttemptMs_ != 0 && now - lastWifiConnectAttemptMs_ < kWifiReconnectIntervalMs) {
        return false;
    }

    lastWifiConnectAttemptMs_ = now;
    WiFi.disconnect(false, false);
    WiFi.begin(wifiSsid_.c_str(), wifiPassword_.c_str());
    return false;
}

void TransportManager::clearWifiConfiguration()
{
    wifiConfigured_ = false;
    wifiAutoConnectEnabled_ = true;
    wifiWasConnected_ = false;
    lastWifiConnectAttemptMs_ = 0;
    wifiSsid_.clear();
    wifiPassword_.clear();
    remoteAudioServerHost_.clear();
    remoteAudioServerPort_ = 0;
    audioServerReady_ = false;
    pendingNetworkAudio_.clear();
    closeInboundAudioClient();
    stopAudioServer();
    WiFi.disconnect(false, false);
}

void TransportManager::setWifiAutoConnectEnabled(bool enabled)
{
    wifiAutoConnectEnabled_ = enabled;
}

bool TransportManager::wifiAutoConnectEnabled() const
{
    return wifiAutoConnectEnabled_;
}

bool TransportManager::bleEnabled() const
{
    return bleEnabled_;
}

bool TransportManager::bleConnected() const
{
    return bleConnected_;
}

bool TransportManager::bleAuthenticated() const
{
    return bleAuthenticated_;
}

bool TransportManager::advertisingEnabled() const
{
    return advertisingEnabled_;
}

bool TransportManager::sessionReady() const
{
    return sessionReady_;
}

bool TransportManager::pairingInProgress() const
{
    return pairingInProgress_;
}

uint32_t TransportManager::blePasskey() const
{
    return blePasskey_;
}

bool TransportManager::hasBlePasskey() const
{
    return hasBlePasskey_;
}

const std::string& TransportManager::peerId() const
{
    return peerId_;
}

uint32_t TransportManager::txCount() const
{
    return txCount_;
}

uint32_t TransportManager::bleRxCount() const
{
    return bleRxCount_;
}

uint32_t TransportManager::serialRxCount() const
{
    return serialRxCount_;
}

uint32_t TransportManager::lastTxMs() const
{
    return lastTxMs_;
}

uint32_t TransportManager::lastBleRxMs() const
{
    return lastBleRxMs_;
}

uint32_t TransportManager::lastSerialRxMs() const
{
    return lastSerialRxMs_;
}

uint32_t TransportManager::lastAudioTxMs() const
{
    return lastAudioTxMs_;
}

uint32_t TransportManager::lastAudioRxMs() const
{
    return lastAudioRxMs_;
}

bool TransportManager::audioTxActive() const
{
    return millis() - lastAudioTxMs_ < 1200;
}

bool TransportManager::audioRxActive() const
{
    return millis() - lastAudioRxMs_ < 1200;
}

bool TransportManager::audioSendInProgress() const
{
    return pendingNetworkAudio_.active;
}

bool TransportManager::canAcceptAudioStreamChunk() const
{
    return pendingNetworkAudio_.active;
}

bool TransportManager::wifiConfigured() const
{
    return wifiConfigured_;
}

bool TransportManager::wifiConnected() const
{
    return WiFi.status() == WL_CONNECTED;
}

const std::string& TransportManager::wifiSsid() const
{
    return wifiSsid_;
}

bool TransportManager::networkAudioReady() const
{
    return sessionReady_ && wifiConnected() && !remoteAudioServerHost_.empty() && remoteAudioServerPort_ != 0;
}

const std::string& TransportManager::networkAudioHost() const
{
    return remoteAudioServerHost_;
}

uint16_t TransportManager::networkAudioPort() const
{
    return remoteAudioServerPort_;
}

NetworkAudioSessionInfo TransportManager::networkAudioInfo() const
{
    NetworkAudioSessionInfo info;
    info.wifiReady = wifiConnected();
    info.audioReady = networkAudioReady();
    info.ssid = wifiSsid_;
    info.host = remoteAudioServerHost_;
    info.port = remoteAudioServerPort_;
    return info;
}

void TransportManager::onBleConnected()
{
    Serial.println("[BLE] connected");
    bleConnected_ = true;
    bleAuthenticated_ = false;
    sessionReady_ = false;
    helloQueued_ = false;
    pairingInProgress_ = true;
    hasBlePasskey_ = false;
    advertisingRestartPending_ = false;
    inflightActive_ = false;
    controlQueue_.clear();
    outboundQueue_.clear();
    bleRxBuffer_.clear();
    peerId_.clear();
    remoteAudioServerHost_.clear();
    remoteAudioServerPort_ = 0;
    pendingNetworkAudio_.clear();
    closeInboundAudioClient();
}

void TransportManager::onBleDisconnected()
{
    Serial.println("[BLE] disconnected");
    bleConnected_ = false;
    bleAuthenticated_ = false;
    sessionReady_ = false;
    helloQueued_ = false;
    pairingInProgress_ = false;
    hasBlePasskey_ = false;
    blePasskey_ = 0;
    inflightActive_ = false;
    controlQueue_.clear();
    outboundQueue_.clear();
    bleRxBuffer_.clear();
    peerId_.clear();
    remoteAudioServerHost_.clear();
    remoteAudioServerPort_ = 0;
    pendingNetworkAudio_.clear();
    closeInboundAudioClient();
    if (bleEnabled_ && advertisingEnabled_) {
        advertisingRestartPending_ = true;
        lastAdvertiseAttemptMs_ = millis();
    } else {
        advertisingRestartPending_ = false;
    }
}

void TransportManager::onBleAuthenticated(bool success)
{
    Serial.printf("[BLE] auth %s\n", success ? "ok" : "failed");
    pairingInProgress_ = false;
    bleAuthenticated_ = success;
    if (success) {
        hasBlePasskey_ = false;
        blePasskey_ = 0;
        helloQueued_ = false;
        lastAdvertiseAttemptMs_ = millis();
    } else {
        sessionReady_ = false;
        helloQueued_ = false;
    }
}

void TransportManager::onBlePasskey(uint32_t passkey)
{
    Serial.printf("[BLE] passkey %06lu\n", static_cast<unsigned long>(passkey));
    blePasskey_ = passkey;
    hasBlePasskey_ = true;
    pairingInProgress_ = true;
}

void TransportManager::onBleSecurityRequest()
{
    Serial.println("[BLE] security request");
    pairingInProgress_ = true;
}

std::string TransportManager::nextFrameId()
{
    ++frameCounter_;
    return localPeerId_ + "-" + toStringValue(frameCounter_);
}

std::string TransportManager::nextRequestId()
{
    return nextFrameId();
}

std::string TransportManager::buildFrame(
    const std::string& type,
    const std::vector<std::string>& fields) const
{
    std::string line =
        std::string(kProtocolPrefix) + "|" + const_cast<TransportManager*>(this)->nextFrameId() + "|" + type;
    for (const std::string& field : fields) {
        line += "|";
        line += field;
    }
    return line;
}

std::vector<std::string> TransportManager::splitFrame(const std::string& line) const
{
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= line.size()) {
        const size_t pos = line.find('|', start);
        if (pos == std::string::npos) {
            parts.push_back(line.substr(start));
            break;
        }
        parts.push_back(line.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

std::string TransportManager::encodeBase64(const std::string& text) const
{
    String encoded = base64::encode(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    return std::string(encoded.c_str());
}

std::string TransportManager::encodeBase64(const uint8_t* data, size_t size) const
{
    String encoded = base64::encode(data, size);
    return std::string(encoded.c_str());
}

std::string TransportManager::decodeBase64ToString(const std::string& value) const
{
    std::vector<uint8_t> bytes = decodeBase64ToBytes(value);
    return std::string(bytes.begin(), bytes.end());
}

std::vector<uint8_t> TransportManager::decodeBase64ToBytes(const std::string& value) const
{
    if (value.empty()) {
        return {};
    }

    std::vector<char> output(base64_decode_expected_len(value.size()) + 1, '\0');
    const int decoded = base64_decode_chars(value.c_str(), static_cast<int>(value.size()), output.data());
    if (decoded <= 0) {
        return {};
    }

    return std::vector<uint8_t>(output.begin(), output.begin() + decoded);
}

bool TransportManager::isProtocolLine(const std::string& line) const
{
    return line.rfind(std::string(kProtocolPrefix) + "|", 0) == 0;
}

void TransportManager::handleHello(const std::vector<std::string>& parts)
{
    if (parts.size() < 6) {
        return;
    }
    peerId_ = parts[3];
    sessionReady_ = true;
    helloQueued_ = false;
    queueAck(parts[1]);
    queueFrame(buildFrame("HELLO_ACK", {peerId_, localPeerId_}), true, true);
    if (wifiConnected()) {
        queueNetworkReadyAnnouncement();
    }
}

void TransportManager::handleHelloAck(const std::vector<std::string>& parts)
{
    if (parts.size() < 5) {
        return;
    }
    sessionReady_ = true;
    helloQueued_ = false;
    peerId_ = parts[3];
    queueAck(parts[1]);
    if (wifiConnected()) {
        queueNetworkReadyAnnouncement();
    }
}

void TransportManager::handleAck(const std::vector<std::string>& parts)
{
    if (parts.size() < 4) {
        return;
    }
    markInflightDelivered(parts[3]);
}

void TransportManager::handleTextRequest(const std::vector<std::string>& parts)
{
    if (parts.size() < 5) {
        return;
    }
    const std::string requestId = parts[3];
    const std::string text = decodeBase64ToString(parts[4]);
    enqueueLine(text);
    queueAck(parts[1]);
    (void)requestId;
}

void TransportManager::handleTextResponse(const std::vector<std::string>& parts)
{
    if (parts.size() < 5) {
        return;
    }
    const std::string text = decodeBase64ToString(parts[4]);
    enqueueLine(text);
    queueAck(parts[1]);
}

void TransportManager::handleNetAudioReady(const std::vector<std::string>& parts)
{
    if (parts.size() < 6) {
        return;
    }
    if (WiFi.status() != WL_CONNECTED) {
        queueAck(parts[1]);
        return;
    }

    const std::string host = decodeBase64ToString(parts[3]);
    uint16_t port = 0;
    if (!parsePortValue(parts[4], port)) {
        return;
    }

    remoteAudioServerHost_ = host;
    remoteAudioServerPort_ = port;
    queueAck(parts[1]);
}

void TransportManager::queueTextRequest(const std::string& text)
{
    const std::string requestId = nextRequestId();
    queueFrame(buildFrame("TEXT_REQ", {requestId, encodeBase64(text)}), true);
}

void TransportManager::queueTextResponse(const std::string& requestId, const std::string& text)
{
    queueFrame(buildFrame("TEXT_RESP", {requestId, encodeBase64(text)}), true);
}

void TransportManager::startAudioServer()
{
    if (audioServerReady_) {
        return;
    }
    if (WiFi.status() != WL_CONNECTED) {
        return;
    }
    if (localAudioServerPort_ == 0) {
        localAudioServerPort_ = kDefaultAudioPort;
    }
    audioServer_ = WiFiServer(localAudioServerPort_);
    audioServer_.begin();
    audioServer_.setNoDelay(true);
    audioServerReady_ = true;
}

void TransportManager::stopAudioServer()
{
    if (audioServerReady_) {
        audioServer_.stop();
    }
    audioServerReady_ = false;
}

bool TransportManager::openNetworkAudioClient()
{
    if (remoteAudioServerHost_.empty() || remoteAudioServerPort_ == 0) {
        return false;
    }
    if (pendingNetworkAudio_.client.connected()) {
        return true;
    }
    pendingNetworkAudio_.client.setNoDelay(true);
    if (!pendingNetworkAudio_.client.connect(remoteAudioServerHost_.c_str(), remoteAudioServerPort_)) {
        return false;
    }
    return true;
}

bool TransportManager::writeNetworkAudioFrame(NetworkAudioFrameType type, const uint8_t* payload, size_t size)
{
    if (!pendingNetworkAudio_.client.connected()) {
        return false;
    }

    uint8_t header[kNetworkFrameHeaderSize] = {0};
    header[0] = 0xCA;
    header[1] = 0xA2;
    header[2] = 0x01;
    header[3] = static_cast<uint8_t>(type);
    header[4] = static_cast<uint8_t>((pendingNetworkAudio_.sequence >> 24) & 0xFF);
    header[5] = static_cast<uint8_t>((pendingNetworkAudio_.sequence >> 16) & 0xFF);
    header[6] = static_cast<uint8_t>((pendingNetworkAudio_.sequence >> 8) & 0xFF);
    header[7] = static_cast<uint8_t>(pendingNetworkAudio_.sequence & 0xFF);
    header[8] = static_cast<uint8_t>((size >> 24) & 0xFF);
    header[9] = static_cast<uint8_t>((size >> 16) & 0xFF);
    header[10] = static_cast<uint8_t>((size >> 8) & 0xFF);
    header[11] = static_cast<uint8_t>(size & 0xFF);
    header[12] = static_cast<uint8_t>((pendingNetworkAudio_.metadata.sampleRate >> 24) & 0xFF);
    header[13] = static_cast<uint8_t>((pendingNetworkAudio_.metadata.sampleRate >> 16) & 0xFF);
    header[14] = static_cast<uint8_t>((pendingNetworkAudio_.metadata.sampleRate >> 8) & 0xFF);
    header[15] = static_cast<uint8_t>(pendingNetworkAudio_.metadata.sampleRate & 0xFF);
    header[16] = pendingNetworkAudio_.metadata.channels;

    if (pendingNetworkAudio_.client.write(header, sizeof(header)) != sizeof(header)) {
        return false;
    }

    if (size > 0 && payload != nullptr) {
        if (pendingNetworkAudio_.client.write(payload, size) != size) {
            return false;
        }
    }
    pendingNetworkAudio_.client.flush();
    return true;
}

void TransportManager::acceptInboundAudioClient()
{
    if (!audioServerReady_) {
        return;
    }
    if (inboundAudioClient_.connected()) {
        return;
    }
    WiFiClient client = audioServer_.available();
    if (!client) {
        return;
    }
    client.setNoDelay(true);
    inboundAudioClient_ = client;
    inboundAudioBuffer_.clear();
}

void TransportManager::processInboundAudioBytes()
{
    if (!inboundAudioClient_.connected()) {
        return;
    }

    while (inboundAudioClient_.available() > 0) {
        inboundAudioBuffer_.push_back(static_cast<uint8_t>(inboundAudioClient_.read()));
    }

    while (inboundAudioBuffer_.size() >= kNetworkFrameHeaderSize) {
        if (inboundAudioBuffer_[0] != 0xCA || inboundAudioBuffer_[1] != 0xA2) {
            inboundAudioBuffer_.erase(inboundAudioBuffer_.begin());
            continue;
        }

        const NetworkAudioFrameType type = static_cast<NetworkAudioFrameType>(inboundAudioBuffer_[3]);
        const size_t payloadSize = (static_cast<size_t>(inboundAudioBuffer_[8]) << 24) |
                                   (static_cast<size_t>(inboundAudioBuffer_[9]) << 16) |
                                   (static_cast<size_t>(inboundAudioBuffer_[10]) << 8) |
                                   static_cast<size_t>(inboundAudioBuffer_[11]);
        if (inboundAudioBuffer_.size() < kNetworkFrameHeaderSize + payloadSize) {
            break;
        }

        std::vector<uint8_t> payload(payloadSize);
        if (payloadSize > 0) {
            memcpy(
                payload.data(),
                inboundAudioBuffer_.data() + kNetworkFrameHeaderSize,
                payloadSize);
        }
        inboundAudioBuffer_.erase(
            inboundAudioBuffer_.begin(),
            inboundAudioBuffer_.begin() + static_cast<long>(kNetworkFrameHeaderSize + payloadSize));
        handleInboundAudioFrame(type, payload.data(), payload.size());
    }

    if (!inboundAudioClient_.connected()) {
        closeInboundAudioClient();
    }
}

void TransportManager::handleInboundAudioFrame(NetworkAudioFrameType type, const uint8_t* payload, size_t size)
{
    static ReceivedAudioMessage pendingMessage;
    static bool pendingActive = false;

    if (type == NetworkAudioFrameType::Begin) {
        pendingMessage = ReceivedAudioMessage{};
        pendingMessage.streamId = nextRequestId();
        pendingMessage.filename = "net-audio.ulaw";
        pendingMessage.mimeType = "audio/g711-ulaw;rate=8000;channels=1";
        pendingActive = true;
        return;
    }

    if (!pendingActive) {
        return;
    }

    if (type == NetworkAudioFrameType::Chunk && payload != nullptr && size > 0) {
        pendingMessage.data.insert(pendingMessage.data.end(), payload, payload + size);
        lastAudioRxMs_ = millis();
        return;
    }

    if (type == NetworkAudioFrameType::End) {
        pendingMessage.receivedAtMs = millis();
        lastAudioRxMs_ = pendingMessage.receivedAtMs;
        enqueueAudio(std::move(pendingMessage));
        pendingMessage = ReceivedAudioMessage{};
        pendingMessage.data.shrink_to_fit();
        pendingActive = false;
    }
}

void TransportManager::closeInboundAudioClient()
{
    if (inboundAudioClient_.connected()) {
        inboundAudioClient_.stop();
    }
    inboundAudioBuffer_.clear();
    inboundAudioBuffer_.shrink_to_fit();
}

void TransportManager::serviceNetworkAudio()
{
    if (wifiConfigured_ && wifiAutoConnectEnabled_) {
        ensureWifiConnected();
    }
    const wl_status_t wifiStatus = WiFi.status();
    if (wifiStatus == WL_CONNECTED && !wifiWasConnected_) {
        startAudioServer();
        if (sessionReady_) {
            queueNetworkReadyAnnouncement();
        }
    } else if (wifiStatus != WL_CONNECTED && wifiWasConnected_) {
        stopAudioServer();
        remoteAudioServerHost_.clear();
        remoteAudioServerPort_ = 0;
        pendingNetworkAudio_.clear();
        closeInboundAudioClient();
    }
    wifiWasConnected_ = (wifiStatus == WL_CONNECTED);
    acceptInboundAudioClient();
    processInboundAudioBytes();
}

void TransportManager::update()
{
    while (Serial.available() > 0) {
        const char c = static_cast<char>(Serial.read());
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            if (!serialBuffer_.empty()) {
                ++serialRxCount_;
                lastSerialRxMs_ = millis();
                handleProtocolLine(serialBuffer_, false);
            }
            serialBuffer_.clear();
            continue;
        }
        serialBuffer_.push_back(c);
    }

    if (!bleConnected_ && advertisingRestartPending_ && bleEnabled_ && advertisingEnabled_) {
        if (millis() - lastAdvertiseAttemptMs_ >= kAdvertiseRestartDelayMs) {
            startAdvertising();
        }
    }

    if (bleConnected_ && bleAuthenticated_ && !sessionReady_ && !helloQueued_) {
        if (millis() - lastAdvertiseAttemptMs_ >= kPostAuthHelloDelayMs) {
            queueHello(true);
        }
    }

    serviceOutboundQueue();
    serviceNetworkAudio();
    bleWasConnected_ = bleConnected_;
}
