#include "SettingsStore.h"

void SettingsStore::begin()
{
}

AppSettings SettingsStore::load() const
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
    preferences.end();
    return settings;
}

void SettingsStore::save(const AppSettings& settings)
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
    preferences.end();
}
