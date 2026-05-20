#include "SettingsStore.h"

#include <SD.h>

void SettingsStore::begin()
{
}

AppSettings SettingsStore::load(fs::FS* storage) const
{
    Preferences preferences;
    AppSettings settings;
    if (!preferences.begin(kNamespace, true)) {
        return settings;
    }

    settings.brightness   = preferences.getUChar("bright", settings.brightness);
    settings.bootAnimation = preferences.getBool("bootanim", settings.bootAnimation);
    settings.bleEnabled   = preferences.getBool("ble", settings.bleEnabled);
    settings.wifiEnabled  = preferences.getBool("wifi", settings.wifiEnabled);
    settings.preferredSsid = preferences.getString("prefssid", "").c_str();
    settings.wifiPassword = loadWifiPassword(storage, preferences.getString("wifipass", "").c_str());
    preferences.end();
    return settings;
}

void SettingsStore::save(const AppSettings& settings, fs::FS* storage)
{
    Preferences preferences;
    if (!preferences.begin(kNamespace, false)) {
        return;
    }

    preferences.putUChar("bright", settings.brightness);
    preferences.putBool("bootanim", settings.bootAnimation);
    preferences.putBool("ble", settings.bleEnabled);
    preferences.putBool("wifi", settings.wifiEnabled);
    preferences.putString("prefssid", settings.preferredSsid.c_str());
    preferences.putString("wifipass", storage == nullptr ? settings.wifiPassword.c_str() : "");
    preferences.end();

    if (storage != nullptr) {
        saveWifiPassword(storage, settings.wifiPassword);
    }
}

std::string SettingsStore::loadWifiPassword(fs::FS* storage, const std::string& fallback) const
{
    if (storage == nullptr || !storage->exists(kWifiPasswordPath)) {
        return fallback;
    }

    File file = storage->open(kWifiPasswordPath, FILE_READ);
    if (!file) {
        return fallback;
    }

    std::string password;
    while (file.available()) {
        const char c = static_cast<char>(file.read());
        if (c != '\r' && c != '\n') {
            password.push_back(c);
        }
    }
    return password;
}

void SettingsStore::saveWifiPassword(fs::FS* storage, const std::string& password) const
{
    if (storage == nullptr) {
        return;
    }

    if (!storage->exists(kWifiDirectory)) {
        storage->mkdir(kWifiDirectory);
    }

    if (storage->exists(kWifiPasswordPath)) {
        storage->remove(kWifiPasswordPath);
    }

    File file = storage->open(kWifiPasswordPath, FILE_WRITE);
    if (!file) {
        return;
    }

    file.print(password.c_str());
}
