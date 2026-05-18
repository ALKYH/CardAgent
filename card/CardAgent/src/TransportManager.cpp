#include "TransportManager.h"

#include <Arduino.h>
#include <BLE2902.h>
#include <BLEDevice.h>
#include <BLEUtils.h>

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
    instance_         = this;
    bleEnabled_       = bleEnabled;
    advertisingEnabled_ = bleEnabled;

    BLEDevice::init(deviceName);
    bleServer_ = BLEDevice::createServer();
    bleServer_->setCallbacks(new TransportBleServerCallbacks());

    BLEService* service = bleServer_->createService(kServiceUuid);
    bleTx_ = service->createCharacteristic(kTxUuid, BLECharacteristic::PROPERTY_NOTIFY);
    bleTx_->addDescriptor(new BLE2902());

    bleRx_ = service->createCharacteristic(
        kRxUuid, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
    bleRx_->setCallbacks(new TransportBleRxCallbacks());

    service->start();
    bleServer_->getAdvertising()->addServiceUUID(kServiceUuid);

    if (bleEnabled_) {
        startAdvertising();
    } else {
        stopAdvertising();
    }
}

void TransportManager::enqueueLine(const std::string& text)
{
    if (text.empty()) {
        return;
    }
    inbox_.push_back(text);
}

void TransportManager::parseIncomingPayload(const std::string& payload, bool fromBle)
{
    std::string current;
    for (char c : payload) {
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            enqueueLine(current);
            if (fromBle) {
                ++bleRxCount_;
            } else {
                ++serialRxCount_;
            }
            current.clear();
            continue;
        }
        current.push_back(c);
    }

    if (!current.empty()) {
        enqueueLine(current);
        if (fromBle) {
            ++bleRxCount_;
        } else {
            ++serialRxCount_;
        }
    }
}

void TransportManager::sendBleChunked(const std::string& text)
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
        delay(10);
    }
}

void TransportManager::sendMessage(const std::string& text)
{
    if (text.empty()) {
        return;
    }

    ++txCount_;
    Serial.println(text.c_str());
    sendBleChunked(text + "\n");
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

void TransportManager::startAdvertising()
{
    if (bleServer_ == nullptr) {
        return;
    }
    bleServer_->startAdvertising();
}

void TransportManager::stopAdvertising()
{
    if (bleServer_ == nullptr) {
        return;
    }
    bleServer_->getAdvertising()->stop();
}

void TransportManager::setBleEnabled(bool enabled)
{
    bleEnabled_ = enabled;
    if (!bleEnabled_) {
        stopAdvertising();
        return;
    }

    if (advertisingEnabled_) {
        startAdvertising();
    }
}

void TransportManager::setAdvertising(bool enabled)
{
    advertisingEnabled_ = enabled;
    if (!bleEnabled_) {
        stopAdvertising();
        return;
    }

    if (advertisingEnabled_) {
        startAdvertising();
    } else {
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

bool TransportManager::advertisingEnabled() const
{
    return advertisingEnabled_;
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

void TransportManager::onBleConnected()
{
    bleConnected_ = true;
}

void TransportManager::onBleDisconnected()
{
    bleConnected_ = false;
}

void TransportManager::update()
{
    while (Serial.available() > 0) {
        const char c = static_cast<char>(Serial.read());
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            enqueueLine(serialBuffer_);
            if (!serialBuffer_.empty()) {
                ++serialRxCount_;
            }
            serialBuffer_.clear();
            continue;
        }
        serialBuffer_.push_back(c);
    }

    if (!bleConnected_ && bleWasConnected_ && bleEnabled_ && advertisingEnabled_) {
        if (millis() - lastAdvertiseAttemptMs_ > 500) {
            startAdvertising();
            lastAdvertiseAttemptMs_ = millis();
        }
    }
    bleWasConnected_ = bleConnected_;
}
