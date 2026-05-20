#pragma once

#include "CardAgentTypes.h"

#include <FS.h>
#include <Preferences.h>

class SettingsStore {
public:
    void begin();
    AppSettings load(fs::FS* storage = nullptr) const;
    void save(const AppSettings& settings, fs::FS* storage = nullptr);

private:
    static constexpr const char* kNamespace = "cardagent";
    static constexpr const char* kWifiDirectory = "/cardagent";
    static constexpr const char* kWifiPasswordPath = "/cardagent/wifi_password.txt";

    std::string loadWifiPassword(fs::FS* storage, const std::string& fallback) const;
    void saveWifiPassword(fs::FS* storage, const std::string& password) const;
};
