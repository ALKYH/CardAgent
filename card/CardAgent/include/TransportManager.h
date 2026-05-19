#pragma once

#include <BLECharacteristic.h>
#include <BLEServer.h>

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

struct ReceivedAudioMessage {
    std::string streamId;
    std::string filename;
    std::string mimeType;
    std::vector<uint8_t> data;
    uint32_t receivedAtMs = 0;
};

struct StreamAudioMetadata {
    std::string streamId;
    std::string filename;
    std::string mimeType;
    uint32_t sampleRate = 8000;
    uint8_t channels = 1;
};

class TransportManager {
public:
    void begin(const char* deviceName, bool bleEnabled);
    void update();
    void sendMessage(const std::string& text);
    bool beginAudioStream(
        const std::string& filename,
        const std::string& mimeType = "audio/g711-ulaw;rate=8000;channels=1",
        uint32_t sampleRate = 8000,
        uint8_t channels = 1);
    bool sendAudioStreamChunk(const uint8_t* data, size_t size);
    bool endAudioStream();
    void sendAudio(
        const std::string& filename,
        const uint8_t* data,
        size_t size,
        const std::string& mimeType = "audio/wav");
    bool popIncoming(std::string& message);
    bool popIncomingAudio(ReceivedAudioMessage& message);

    void setBleEnabled(bool enabled);
    void setAdvertising(bool enabled);

    bool bleEnabled() const;
    bool bleConnected() const;
    bool bleAuthenticated() const;
    bool advertisingEnabled() const;
    bool sessionReady() const;
    bool pairingInProgress() const;
    uint32_t blePasskey() const;
    bool hasBlePasskey() const;
    const std::string& peerId() const;

    uint32_t txCount() const;
    uint32_t bleRxCount() const;
    uint32_t serialRxCount() const;
    uint32_t lastTxMs() const;
    uint32_t lastBleRxMs() const;
    uint32_t lastSerialRxMs() const;
    uint32_t lastAudioTxMs() const;
    uint32_t lastAudioRxMs() const;
    bool audioTxActive() const;
    bool audioRxActive() const;
    bool audioSendInProgress() const;
    bool canAcceptAudioStreamChunk() const;
    static TransportManager* instance();

private:
    static constexpr const char* kServiceUuid = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E";
    static constexpr const char* kRxUuid      = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E";
    static constexpr const char* kTxUuid      = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E";
    static constexpr const char* kProtocolPrefix = "CA1";
    static constexpr uint8_t kStreamPacketMagic0 = 0xCA;
    static constexpr uint8_t kStreamPacketMagic1 = 0xB1;
    static constexpr uint8_t kStreamPacketVersion = 1;
    static constexpr uint8_t kStreamPacketTypeAudioData = 1;
    static constexpr size_t kStreamPacketHeaderSize = 8;
    static constexpr size_t kBleChunkSize     = 200;
    static constexpr size_t kAudioChunkBytes  = 96;
    static constexpr uint32_t kAckTimeoutMs   = 1200;
    static constexpr uint8_t kMaxSendAttempts = 4;
    static constexpr uint8_t kMaxAudioBurstFrames = 3;
    static constexpr size_t kMaxQueuedAudioBinaryFrames = 12;

    struct OutboundFrame {
        std::string frameId;
        std::string line;
        std::vector<uint8_t> binaryPayload;
        bool requiresAck = true;
        bool isBinary = false;
        bool isAudioChunk = false;
        uint8_t attempts = 0;
        uint32_t lastSentMs = 0;
    };

    struct PendingIncomingAudio {
        std::string streamId;
        std::string filename;
        std::string mimeType;
        std::vector<uint8_t> data;
        uint32_t nextSequence = 0;
        size_t expectedSize = 0;
        bool streamMode = false;
    };

    enum class OutboundAudioStage : uint8_t {
        Idle,
        Begin,
        Chunks,
        Finalizing,
    };

    struct PendingOutboundAudio {
        std::string streamId;
        std::string filename;
        std::string mimeType;
        const uint8_t* data = nullptr;
        size_t size = 0;
        size_t offset = 0;
        uint32_t sequence = 0;
        bool streamMode = true;
        OutboundAudioStage stage = OutboundAudioStage::Idle;

        bool active() const
        {
            return stage != OutboundAudioStage::Idle;
        }

        void clear()
        {
            streamId.clear();
            filename.clear();
            mimeType.clear();
            data = nullptr;
            size = 0;
            offset = 0;
            sequence = 0;
            stage = OutboundAudioStage::Idle;
        }
    };

    BLEServer* bleServer_             = nullptr;
    BLECharacteristic* bleTx_         = nullptr;
    BLECharacteristic* bleRx_         = nullptr;
    bool bleEnabled_                  = true;
    bool bleConnected_                = false;
    bool bleAuthenticated_            = false;
    bool pairingInProgress_           = false;
    bool hasBlePasskey_               = false;
    uint32_t blePasskey_              = 0;
    bool bleWasConnected_             = false;
    bool advertisingEnabled_          = true;
    bool advertisingRestartPending_   = false;
    bool sessionReady_                = false;
    bool helloQueued_                 = false;
    uint32_t lastAdvertiseAttemptMs_  = 0;
    std::deque<std::string> inbox_;
    std::deque<ReceivedAudioMessage> audioInbox_;
    std::deque<OutboundFrame> controlQueue_;
    std::deque<OutboundFrame> outboundQueue_;
    std::map<std::string, PendingIncomingAudio> pendingIncomingAudio_;
    PendingOutboundAudio pendingOutboundAudio_;
    std::string bleRxBuffer_;
    std::string serialBuffer_;
    uint32_t frameCounter_            = 0;
    bool inflightActive_              = false;
    OutboundFrame inflightFrame_;
    uint32_t txCount_                 = 0;
    uint32_t bleRxCount_              = 0;
    uint32_t serialRxCount_           = 0;
    uint32_t lastTxMs_                = 0;
    uint32_t lastBleRxMs_             = 0;
    uint32_t lastSerialRxMs_          = 0;
    uint32_t lastAudioTxMs_           = 0;
    uint32_t lastAudioRxMs_           = 0;
    std::string peerId_;
    std::string localPeerId_;
    StreamAudioMetadata outboundStreamAudio_;
    bool outboundStreamActive_        = false;
    uint32_t outboundStreamSequence_  = 0;
    size_t outboundStreamBytes_       = 0;

    static TransportManager* instance_;

    void enqueueLine(const std::string& text);
    void enqueueAudio(ReceivedAudioMessage&& message);
    void parseIncomingPayload(const std::string& payload, bool fromBle);
    void handleProtocolLine(const std::string& line, bool fromBle);
    void handleBinaryAudioPacket(const uint8_t* payload, size_t size);
    void sendBleChunked(const std::string& text, bool reliable);
    void sendBleBytes(const uint8_t* data, size_t size, bool reliable);
    void queueBinaryFrame(
        const uint8_t* data,
        size_t size,
        bool requiresAck = false,
        bool priority = false,
        bool isAudioChunk = false);
    void queueControlFrame(const std::string& line, bool priority = true);
    void queueFrame(
        const std::string& line,
        bool requiresAck = true,
        bool priority = false,
        bool isAudioChunk = false);
    void queueHello(bool priority = false);
    void queueAck(const std::string& ackedFrameId);
    void serviceOutboundQueue();
    void markInflightDelivered(const std::string& frameId);
    bool sendFrameNow(OutboundFrame& frame);
    void queueNextOutboundAudioFrame();
    void startAdvertising();
    void stopAdvertising();
    void onBleConnected();
    void onBleDisconnected();
    void onBleAuthenticated(bool success);
    void onBlePasskey(uint32_t passkey);
    void onBleSecurityRequest();

    std::string nextFrameId();
    std::string nextRequestId();
    std::string buildFrame(
        const std::string& type,
        const std::vector<std::string>& fields) const;
    std::vector<std::string> splitFrame(const std::string& line) const;
    std::string encodeBase64(const std::string& text) const;
    std::string encodeBase64(const uint8_t* data, size_t size) const;
    std::string decodeBase64ToString(const std::string& value) const;
    std::vector<uint8_t> decodeBase64ToBytes(const std::string& value) const;
    bool isProtocolLine(const std::string& line) const;
    void handleHello(const std::vector<std::string>& parts);
    void handleHelloAck(const std::vector<std::string>& parts);
    void handleAck(const std::vector<std::string>& parts);
    void handleTextRequest(const std::vector<std::string>& parts);
    void handleTextResponse(const std::vector<std::string>& parts);
    void handleAudioBegin(const std::vector<std::string>& parts);
    void handleAudioChunk(const std::vector<std::string>& parts);
    void handleAudioEnd(const std::vector<std::string>& parts);
    void handleAudioStreamBegin(const std::vector<std::string>& parts);
    void handleAudioStreamEnd(const std::vector<std::string>& parts);
    void queueTextRequest(const std::string& text);
    void queueTextResponse(const std::string& requestId, const std::string& text);

    friend class TransportBleServerCallbacks;
    friend class TransportBleRxCallbacks;
    friend class TransportBleSecurityCallbacks;
};
