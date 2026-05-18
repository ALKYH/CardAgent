#pragma once

#include <BLECharacteristic.h>
#include <BLEServer.h>

#include <cstdint>
#include <deque>
#include <string>

class TransportManager {
public:
    void begin(const char* deviceName, bool bleEnabled);
    void update();
    void sendMessage(const std::string& text);
    bool popIncoming(std::string& message);

    void setBleEnabled(bool enabled);
    void setAdvertising(bool enabled);

    bool bleEnabled() const;
    bool bleConnected() const;
    bool advertisingEnabled() const;

    uint32_t txCount() const;
    uint32_t bleRxCount() const;
    uint32_t serialRxCount() const;
    static TransportManager* instance();

private:
    static constexpr const char* kServiceUuid = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E";
    static constexpr const char* kRxUuid      = "6E400002-B5A3-F393-E0A9-E50E24DCCA9E";
    static constexpr const char* kTxUuid      = "6E400003-B5A3-F393-E0A9-E50E24DCCA9E";
    static constexpr size_t kBleChunkSize     = 120;

    BLEServer* bleServer_             = nullptr;
    BLECharacteristic* bleTx_         = nullptr;
    BLECharacteristic* bleRx_         = nullptr;
    bool bleEnabled_                  = true;
    bool bleConnected_                = false;
    bool bleWasConnected_             = false;
    bool advertisingEnabled_          = true;
    uint32_t lastAdvertiseAttemptMs_  = 0;
    std::deque<std::string> inbox_;
    std::string serialBuffer_;
    uint32_t txCount_                 = 0;
    uint32_t bleRxCount_              = 0;
    uint32_t serialRxCount_           = 0;

    static TransportManager* instance_;

    void enqueueLine(const std::string& text);
    void parseIncomingPayload(const std::string& payload, bool fromBle);
    void sendBleChunked(const std::string& text);
    void startAdvertising();
    void stopAdvertising();
    void onBleConnected();
    void onBleDisconnected();

    friend class TransportBleServerCallbacks;
    friend class TransportBleRxCallbacks;
};
