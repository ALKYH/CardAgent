#include "TransportManager.h"

#include <Arduino.h>
#include <BLE2902.h>
#include <BLEAdvertising.h>
#include <BLEDevice.h>
#include <BLESecurity.h>
#include <BLEUtils.h>
#include <base64.h>
#include <libb64/cdecode.h>

#include <algorithm>

namespace {

constexpr uint32_t kStaticPasskey = 123456;
constexpr uint32_t kAdvertiseRestartDelayMs = 900;
constexpr uint32_t kPostAuthHelloDelayMs = 180;

template <typename T>
std::string toStringValue(T value)
{
    return std::to_string(value);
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

    BLEDevice::init(deviceName);
    BLEDevice::setMTU(247);
    BLEDevice::setPower(ESP_PWR_LVL_P9, ESP_BLE_PWR_TYPE_DEFAULT);
    BLEDevice::setPower(ESP_PWR_LVL_P9, ESP_BLE_PWR_TYPE_ADV);
    BLEDevice::setSecurityCallbacks(new TransportBleSecurityCallbacks());

    auto* security = new BLESecurity();
    security->setStaticPIN(kStaticPasskey);
    // setStaticPIN() rewrites auth mode/capability internally, so restore the
    // exact pairing requirements we want afterwards.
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
        audioInbox_.push_back(std::move(message));
    }
}

void TransportManager::parseIncomingPayload(const std::string& payload, bool fromBle)
{
    if (fromBle && !payload.empty()) {
        const uint8_t* bytes = reinterpret_cast<const uint8_t*>(payload.data());
        const size_t size = payload.size();
        if (size >= kStreamPacketHeaderSize &&
            static_cast<uint8_t>(bytes[0]) == kStreamPacketMagic0 &&
            static_cast<uint8_t>(bytes[1]) == kStreamPacketMagic1) {
            ++bleRxCount_;
            lastBleRxMs_ = millis();
            handleBinaryAudioPacket(bytes, size);
            return;
        }
    }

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
    } else if (type == "AUDIO_BEGIN") {
        handleAudioBegin(parts);
    } else if (type == "AUDIO_CHUNK") {
        handleAudioChunk(parts);
    } else if (type == "AUDIO_END") {
        handleAudioEnd(parts);
    } else if (type == "AUDIO_STREAM_BEGIN") {
        handleAudioStreamBegin(parts);
    } else if (type == "AUDIO_STREAM_END") {
        handleAudioStreamEnd(parts);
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
        // The transport already has frame-level ACK/retry, so use notifications
        // for all payloads to stay compatible with hosts that only enable NOTIFY.
        bleTx_->notify();
        offset += chunk;
        delay(reliable ? 4 : 2);
    }
}

void TransportManager::handleBinaryAudioPacket(const uint8_t* packet, size_t size)
{
    if (packet == nullptr || size < kStreamPacketHeaderSize) {
        return;
    }
    if (packet[0] != kStreamPacketMagic0 || packet[1] != kStreamPacketMagic1) {
        return;
    }
    if (packet[2] != kStreamPacketVersion || packet[3] != kStreamPacketTypeAudioData) {
        return;
    }

    const uint32_t sequence = (static_cast<uint32_t>(packet[4]) << 8) | static_cast<uint32_t>(packet[5]);
    const size_t payloadSize = (static_cast<size_t>(packet[6]) << 8) | static_cast<size_t>(packet[7]);
    if (size < kStreamPacketHeaderSize + payloadSize) {
        return;
    }

    for (auto& entry : pendingIncomingAudio_) {
        PendingIncomingAudio& pending = entry.second;
        if (!pending.streamMode) {
            continue;
        }
        if (sequence < pending.nextSequence) {
            return;
        }
        if (sequence > pending.nextSequence) {
            const size_t gap = static_cast<size_t>(sequence - pending.nextSequence);
            pending.data.insert(pending.data.end(), gap * payloadSize, 0xFF);
            pending.nextSequence = sequence;
        }
        pending.data.insert(
            pending.data.end(),
            packet + kStreamPacketHeaderSize,
            packet + kStreamPacketHeaderSize + payloadSize);
        ++pending.nextSequence;
        lastAudioRxMs_ = millis();
        return;
    }
}

void TransportManager::sendBleBytes(const uint8_t* data, size_t size, bool reliable)
{
    if (!bleConnected_ || bleTx_ == nullptr || data == nullptr || size == 0 || !bleEnabled_) {
        return;
    }

    size_t offset = 0;
    while (offset < size) {
        const size_t chunk = std::min(kBleChunkSize, size - offset);
        bleTx_->setValue(const_cast<uint8_t*>(data + offset), chunk);
        bleTx_->notify();
        offset += chunk;
        delay(reliable ? 4 : 2);
    }
}

bool TransportManager::sendFrameNow(OutboundFrame& frame)
{
    if (frame.isBinary) {
        sendBleBytes(frame.binaryPayload.data(), frame.binaryPayload.size(), frame.requiresAck);
    } else {
        sendBleChunked(frame.line + "\n", frame.requiresAck);
    }
    frame.lastSentMs = millis();
    frame.attempts = static_cast<uint8_t>(frame.attempts + 1);
    lastTxMs_ = frame.lastSentMs;
    ++txCount_;
    return true;
}

void TransportManager::queueFrame(const std::string& line, bool requiresAck, bool priority, bool isAudioChunk)
{
    OutboundFrame frame;
    frame.frameId = splitFrame(line)[1];
    frame.line = line;
    frame.requiresAck = requiresAck;
    frame.isAudioChunk = isAudioChunk;
    if (priority) {
        outboundQueue_.push_front(std::move(frame));
    } else {
        outboundQueue_.push_back(std::move(frame));
    }
}

void TransportManager::queueBinaryFrame(
    const uint8_t* data,
    size_t size,
    bool requiresAck,
    bool priority,
    bool isAudioChunk)
{
    if (data == nullptr || size == 0) {
        return;
    }
    if (isAudioChunk) {
        size_t queuedAudioFrames = 0;
        for (const auto& frame : outboundQueue_) {
            if (frame.isBinary && frame.isAudioChunk) {
                ++queuedAudioFrames;
            }
        }
        if (queuedAudioFrames >= kMaxQueuedAudioBinaryFrames) {
            return;
        }
    }

    OutboundFrame frame;
    frame.frameId = "bin-" + nextRequestId();
    frame.binaryPayload.assign(data, data + size);
    frame.requiresAck = requiresAck;
    frame.isBinary = true;
    frame.isAudioChunk = isAudioChunk;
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
    const std::string line = buildFrame("HELLO", {localPeerId_, "1", toStringValue(kStaticPasskey)});
    queueFrame(line, true, priority);
}

void TransportManager::queueAck(const std::string& ackedFrameId)
{
    const std::string line = buildFrame("ACK", {ackedFrameId});
    queueControlFrame(line, true);
}

void TransportManager::queueNextOutboundAudioFrame()
{
    if (!pendingOutboundAudio_.active()) {
        return;
    }

    if (pendingOutboundAudio_.stage == OutboundAudioStage::Begin) {
        queueFrame(
            buildFrame(
                "AUDIO_BEGIN",
                {
                    pendingOutboundAudio_.streamId,
                    pendingOutboundAudio_.filename,
                    pendingOutboundAudio_.mimeType,
                    toStringValue(pendingOutboundAudio_.size),
                }),
            true);
        pendingOutboundAudio_.stage = OutboundAudioStage::Chunks;
        return;
    }

    if (pendingOutboundAudio_.stage == OutboundAudioStage::Chunks) {
        uint8_t queued = 0;
        while (pendingOutboundAudio_.offset < pendingOutboundAudio_.size && queued < kMaxAudioBurstFrames) {
            const size_t chunkSize =
                std::min(kAudioChunkBytes, pendingOutboundAudio_.size - pendingOutboundAudio_.offset);
            const std::string encoded =
                encodeBase64(pendingOutboundAudio_.data + pendingOutboundAudio_.offset, chunkSize);
            queueFrame(
                buildFrame(
                    "AUDIO_CHUNK",
                    {
                        pendingOutboundAudio_.streamId,
                        toStringValue(pendingOutboundAudio_.sequence),
                        encoded,
                    }),
                false,
                false,
                true);
            pendingOutboundAudio_.offset += chunkSize;
            ++pendingOutboundAudio_.sequence;
            lastAudioTxMs_ = millis();
            ++queued;
        }
        if (pendingOutboundAudio_.offset < pendingOutboundAudio_.size) {
            return;
        }
        pendingOutboundAudio_.stage = OutboundAudioStage::Finalizing;
    }

    if (pendingOutboundAudio_.stage == OutboundAudioStage::Finalizing) {
        queueFrame(
            buildFrame(
                "AUDIO_END",
                {
                    pendingOutboundAudio_.streamId,
                    toStringValue(pendingOutboundAudio_.sequence),
                }),
            true);
        pendingOutboundAudio_.clear();
        lastAudioTxMs_ = millis();
    }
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

    if (outboundQueue_.empty() && pendingOutboundAudio_.active()) {
        queueNextOutboundAudioFrame();
    }

    if (outboundQueue_.empty()) {
        return;
    }

    uint8_t burstCount = 0;
    while (!outboundQueue_.empty()) {
        OutboundFrame frame = outboundQueue_.front();
        outboundQueue_.pop_front();
        sendFrameNow(frame);
        if (frame.requiresAck) {
            inflightFrame_ = frame;
            inflightActive_ = true;
            return;
        }
        if (!frame.isAudioChunk) {
            return;
        }
        ++burstCount;
        if (burstCount >= kMaxAudioBurstFrames) {
            return;
        }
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
        const size_t chunkSize = std::min(kAudioChunkBytes, size - offset);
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
    if (!bleConnected_ || !sessionReady_ || outboundStreamActive_) {
        return false;
    }
    outboundStreamAudio_.streamId = nextRequestId();
    outboundStreamAudio_.filename = filename.empty() ? "audio.raw" : filename;
    outboundStreamAudio_.mimeType = mimeType;
    outboundStreamAudio_.sampleRate = sampleRate;
    outboundStreamAudio_.channels = channels;
    outboundStreamSequence_ = 0;
    outboundStreamBytes_ = 0;
    outboundStreamActive_ = true;
    queueFrame(
        buildFrame(
            "AUDIO_STREAM_BEGIN",
            {
                outboundStreamAudio_.streamId,
                encodeBase64(outboundStreamAudio_.filename),
                encodeBase64(outboundStreamAudio_.mimeType),
                toStringValue(sampleRate),
                toStringValue(channels),
            }),
        true);
    return true;
}

bool TransportManager::sendAudioStreamChunk(const uint8_t* data, size_t size)
{
    if (!outboundStreamActive_ || data == nullptr || size == 0) {
        return false;
    }
    if (!canAcceptAudioStreamChunk()) {
        return false;
    }
    std::vector<uint8_t> packet(kStreamPacketHeaderSize + size, 0);
    packet[0] = kStreamPacketMagic0;
    packet[1] = kStreamPacketMagic1;
    packet[2] = kStreamPacketVersion;
    packet[3] = kStreamPacketTypeAudioData;
    packet[4] = static_cast<uint8_t>((outboundStreamSequence_ >> 8) & 0xFF);
    packet[5] = static_cast<uint8_t>(outboundStreamSequence_ & 0xFF);
    packet[6] = static_cast<uint8_t>((size >> 8) & 0xFF);
    packet[7] = static_cast<uint8_t>(size & 0xFF);
    memcpy(packet.data() + kStreamPacketHeaderSize, data, size);
    queueBinaryFrame(packet.data(), packet.size(), false, false, true);
    ++outboundStreamSequence_;
    outboundStreamBytes_ += size;
    lastAudioTxMs_ = millis();
    return true;
}

bool TransportManager::endAudioStream()
{
    if (!outboundStreamActive_) {
        return false;
    }
    queueFrame(
        buildFrame(
            "AUDIO_STREAM_END",
            {
                outboundStreamAudio_.streamId,
                toStringValue(outboundStreamBytes_),
                toStringValue(outboundStreamSequence_),
            }),
        true);
    outboundStreamActive_ = false;
    outboundStreamSequence_ = 0;
    outboundStreamBytes_ = 0;
    outboundStreamAudio_ = StreamAudioMetadata{};
    return true;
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
    return pendingOutboundAudio_.active();
}

bool TransportManager::canAcceptAudioStreamChunk() const
{
    if (!bleConnected_ || !bleAuthenticated_ || !sessionReady_ || !bleEnabled_) {
        return false;
    }
    size_t queuedAudioFrames = 0;
    for (const auto& frame : outboundQueue_) {
        if (frame.isBinary && frame.isAudioChunk) {
            ++queuedAudioFrames;
        }
    }
    return queuedAudioFrames < kMaxQueuedAudioBinaryFrames;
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
    pendingIncomingAudio_.clear();
    pendingOutboundAudio_.clear();
    bleRxBuffer_.clear();
    peerId_.clear();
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
    pendingIncomingAudio_.clear();
    pendingOutboundAudio_.clear();
    bleRxBuffer_.clear();
    peerId_.clear();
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

void TransportManager::handleAudioBegin(const std::vector<std::string>& parts)
{
    if (parts.size() < 7) {
        return;
    }
    PendingIncomingAudio pending;
    pending.streamId = parts[3];
    pending.filename = decodeBase64ToString(parts[4]);
    pending.mimeType = decodeBase64ToString(parts[5]);
    pending.expectedSize = static_cast<size_t>(strtoul(parts[6].c_str(), nullptr, 10));
    pending.nextSequence = 0;
    pendingIncomingAudio_[pending.streamId] = std::move(pending);
    queueAck(parts[1]);
}

void TransportManager::handleAudioChunk(const std::vector<std::string>& parts)
{
    if (parts.size() < 6) {
        return;
    }
    auto it = pendingIncomingAudio_.find(parts[3]);
    if (it == pendingIncomingAudio_.end()) {
        return;
    }

    const uint32_t sequence = static_cast<uint32_t>(strtoul(parts[4].c_str(), nullptr, 10));
    if (sequence != it->second.nextSequence) {
        return;
    }
    std::vector<uint8_t> bytes = decodeBase64ToBytes(parts[5]);
    it->second.data.insert(it->second.data.end(), bytes.begin(), bytes.end());
    ++it->second.nextSequence;
}

void TransportManager::handleAudioEnd(const std::vector<std::string>& parts)
{
    if (parts.size() < 5) {
        return;
    }
    auto it = pendingIncomingAudio_.find(parts[3]);
    if (it == pendingIncomingAudio_.end()) {
        return;
    }

    ReceivedAudioMessage message;
    message.streamId = it->second.streamId;
    message.filename = it->second.filename;
    message.mimeType = it->second.mimeType;
    message.data = std::move(it->second.data);
    if (it->second.expectedSize != 0 && message.data.size() > it->second.expectedSize) {
        message.data.resize(it->second.expectedSize);
    }
    message.receivedAtMs = millis();
    lastAudioRxMs_ = message.receivedAtMs;
    pendingIncomingAudio_.erase(it);
    enqueueAudio(std::move(message));
    queueAck(parts[1]);
}

void TransportManager::handleAudioStreamBegin(const std::vector<std::string>& parts)
{
    if (parts.size() < 8) {
        return;
    }
    PendingIncomingAudio pending;
    pending.streamId = parts[3];
    pending.filename = decodeBase64ToString(parts[4]);
    pending.mimeType = decodeBase64ToString(parts[5]);
    pending.expectedSize = 0;
    pending.nextSequence = 0;
    pending.streamMode = true;
    pendingIncomingAudio_[pending.streamId] = std::move(pending);
    queueAck(parts[1]);
}

void TransportManager::handleAudioStreamEnd(const std::vector<std::string>& parts)
{
    if (parts.size() < 6) {
        return;
    }
    auto it = pendingIncomingAudio_.find(parts[3]);
    if (it == pendingIncomingAudio_.end()) {
        return;
    }

    const size_t expectedSize = static_cast<size_t>(strtoul(parts[4].c_str(), nullptr, 10));
    ReceivedAudioMessage message;
    message.streamId = it->second.streamId;
    message.filename = it->second.filename;
    message.mimeType = it->second.mimeType;
    message.data = std::move(it->second.data);
    if (expectedSize != 0 && message.data.size() > expectedSize) {
        message.data.resize(expectedSize);
    }
    message.receivedAtMs = millis();
    lastAudioRxMs_ = message.receivedAtMs;
    pendingIncomingAudio_.erase(it);
    enqueueAudio(std::move(message));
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
    bleWasConnected_ = bleConnected_;
}
