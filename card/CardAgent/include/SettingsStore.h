#pragma once

#include "CardAgentTypes.h"

#include <Preferences.h>

class SettingsStore {
public:
    void begin();
    AppSettings load() const;
    void save(const AppSettings& settings);

private:
    static constexpr const char* kNamespace = "cardagent";
};
