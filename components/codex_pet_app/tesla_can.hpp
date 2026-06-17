#pragma once

#include <stdint.h>

#include "esp_err.h"

namespace esp_brookesia::apps::tesla {

enum class CanStatus {
    NO_CAN = 0,
    STALE,
    LIVE,
};

struct TelemetrySnapshot {
    float speed_kph;
    float range_km;
    int soc_actual;
    int soc_usable;
    char gear;
    CanStatus status;
    bool has_speed;
    bool has_range;
    bool has_soc;
    bool has_gear;
    uint32_t last_signal_ms;
};

esp_err_t startCanReceiver(void);
TelemetrySnapshot getTelemetrySnapshot(void);
const char *canStatusText(CanStatus status);

} // namespace esp_brookesia::apps::tesla
