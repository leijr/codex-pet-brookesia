#include "tesla_can.hpp"

#include <math.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/twai.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

namespace esp_brookesia::apps::tesla {
namespace {

constexpr const char *TAG = "tesla_can";
constexpr uint32_t TESLA_ID_DI_SPEED = 0x257;
constexpr uint32_t TESLA_ID_DI_STATUS = 0x118;
constexpr uint32_t TESLA_ID_UI_RANGE_SOC = 0x33A;
constexpr uint16_t TESLA_SPEED_SNA_RAW = 4095;

struct SignalSpec {
    uint32_t id;
    uint8_t start_bit;
    uint8_t length;
    float scale;
    float offset;
};

constexpr SignalSpec SPEED_SPEC = {
    .id = TESLA_ID_DI_SPEED,
    .start_bit = 12,
    .length = 12,
    .scale = 0.08f,
    .offset = -40.0f,
};

constexpr SignalSpec GEAR_SPEC = {
    .id = TESLA_ID_DI_STATUS,
    .start_bit = 21,
    .length = 3,
    .scale = 1.0f,
    .offset = 0.0f,
};

constexpr SignalSpec RANGE_EXPECTED_SPEC = {
    .id = TESLA_ID_UI_RANGE_SOC,
    .start_bit = 0,
    .length = 10,
    .scale = 1.6f,
    .offset = 0.0f,
};

constexpr SignalSpec SOC_ACTUAL_SPEC = {
    .id = TESLA_ID_UI_RANGE_SOC,
    .start_bit = 48,
    .length = 7,
    .scale = 1.0f,
    .offset = 0.0f,
};

constexpr SignalSpec SOC_USABLE_SPEC = {
    .id = TESLA_ID_UI_RANGE_SOC,
    .start_bit = 56,
    .length = 7,
    .scale = 1.0f,
    .offset = 0.0f,
};

TelemetrySnapshot s_state = {
    .speed_kph = 0.0f,
    .range_km = 0.0f,
    .soc_actual = -1,
    .soc_usable = -1,
    .gear = '-',
    .status = CanStatus::NO_CAN,
    .has_speed = false,
    .has_range = false,
    .has_soc = false,
    .has_gear = false,
    .last_signal_ms = 0,
};
portMUX_TYPE s_state_lock = portMUX_INITIALIZER_UNLOCKED;
bool s_receiver_started = false;

uint32_t nowMs(void)
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
}

uint64_t dataToLittleEndianU64(const uint8_t *data, uint8_t length)
{
    uint64_t raw = 0;
    uint8_t bytes = length > 8 ? 8 : length;
    for (uint8_t i = 0; i < bytes; ++i) {
        raw |= static_cast<uint64_t>(data[i]) << (i * 8);
    }
    return raw;
}

uint32_t extractUnsignedIntel(const twai_message_t &message, const SignalSpec &spec)
{
    uint64_t raw = dataToLittleEndianU64(message.data, message.data_length_code);
    uint64_t mask = spec.length >= 32 ? 0xffffffffULL : ((1ULL << spec.length) - 1ULL);
    return static_cast<uint32_t>((raw >> spec.start_bit) & mask);
}

char decodeGear(uint32_t raw)
{
    switch (raw) {
    case 1:
        return 'P';
    case 2:
        return 'R';
    case 3:
        return 'N';
    case 4:
        return 'D';
    default:
        return '-';
    }
}

int clampPercent(uint32_t value)
{
    if (value > 100) {
        return 100;
    }
    return static_cast<int>(value);
}

bool decodeFrame(const twai_message_t &message)
{
    if (message.extd || message.rtr || message.data_length_code > 8) {
        return false;
    }

    bool decoded = false;
    TelemetrySnapshot next = {};

    taskENTER_CRITICAL(&s_state_lock);
    next = s_state;
    taskEXIT_CRITICAL(&s_state_lock);

    switch (message.identifier) {
    case TESLA_ID_DI_SPEED: {
        uint32_t raw = extractUnsignedIntel(message, SPEED_SPEC);
        if (raw != TESLA_SPEED_SNA_RAW) {
            next.speed_kph = raw * SPEED_SPEC.scale + SPEED_SPEC.offset;
            if (next.speed_kph < 0.0f && next.speed_kph > -0.5f) {
                next.speed_kph = 0.0f;
            }
            next.has_speed = true;
            decoded = true;
        }
        break;
    }
    case TESLA_ID_DI_STATUS: {
        next.gear = decodeGear(extractUnsignedIntel(message, GEAR_SPEC));
        next.has_gear = next.gear != '-';
        decoded = true;
        break;
    }
    case TESLA_ID_UI_RANGE_SOC: {
        next.range_km = extractUnsignedIntel(message, RANGE_EXPECTED_SPEC) * RANGE_EXPECTED_SPEC.scale +
                        RANGE_EXPECTED_SPEC.offset;
        next.has_range = next.range_km > 0.0f;
        next.soc_actual = clampPercent(extractUnsignedIntel(message, SOC_ACTUAL_SPEC));
        next.soc_usable = clampPercent(extractUnsignedIntel(message, SOC_USABLE_SPEC));
        next.has_soc = true;
        decoded = true;
        break;
    }
    default:
        break;
    }

    if (!decoded) {
        return false;
    }

    next.last_signal_ms = nowMs();
    next.status = CanStatus::LIVE;

    taskENTER_CRITICAL(&s_state_lock);
    s_state = next;
    taskEXIT_CRITICAL(&s_state_lock);

    return true;
}

twai_timing_config_t makeTimingConfig(void)
{
#if CONFIG_TESLA_CAN_BITRATE == 1000000
    return TWAI_TIMING_CONFIG_1MBITS();
#elif CONFIG_TESLA_CAN_BITRATE == 800000
    return TWAI_TIMING_CONFIG_800KBITS();
#elif CONFIG_TESLA_CAN_BITRATE == 250000
    return TWAI_TIMING_CONFIG_250KBITS();
#elif CONFIG_TESLA_CAN_BITRATE == 125000
    return TWAI_TIMING_CONFIG_125KBITS();
#elif CONFIG_TESLA_CAN_BITRATE == 100000
    return TWAI_TIMING_CONFIG_100KBITS();
#else
    return TWAI_TIMING_CONFIG_500KBITS();
#endif
}

void canReceiveTask(void *arg)
{
    twai_general_config_t general_config = TWAI_GENERAL_CONFIG_DEFAULT(
        static_cast<gpio_num_t>(CONFIG_TESLA_CAN_TX_GPIO),
        static_cast<gpio_num_t>(CONFIG_TESLA_CAN_RX_GPIO),
        TWAI_MODE_LISTEN_ONLY
    );
    general_config.rx_queue_len = 20;

    twai_timing_config_t timing_config = makeTimingConfig();
    twai_filter_config_t filter_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    esp_err_t err = twai_driver_install(&general_config, &timing_config, &filter_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TWAI install failed: %s", esp_err_to_name(err));
        vTaskDelete(nullptr);
        return;
    }

    err = twai_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TWAI start failed: %s", esp_err_to_name(err));
        vTaskDelete(nullptr);
        return;
    }

    ESP_LOGI(
        TAG,
        "TWAI listen-only started: tx=%d rx=%d bitrate=%d",
        CONFIG_TESLA_CAN_TX_GPIO,
        CONFIG_TESLA_CAN_RX_GPIO,
        CONFIG_TESLA_CAN_BITRATE
    );

    while (true) {
        twai_message_t message = {};
        err = twai_receive(&message, pdMS_TO_TICKS(250));
        if (err == ESP_OK) {
            decodeFrame(message);
        } else if (err != ESP_ERR_TIMEOUT) {
            ESP_LOGW(TAG, "TWAI receive failed: %s", esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

#if CONFIG_TESLA_DEMO_MODE
void demoTask(void *arg)
{
    ESP_LOGW(TAG, "Tesla demo mode is enabled; CAN receiver is not started");
    uint32_t tick = 0;
    while (true) {
        float phase = tick * 0.055f;
        TelemetrySnapshot next = {
            .speed_kph = 58.0f + sinf(phase) * 42.0f,
            .range_km = 235.0f + sinf(phase * 0.3f) * 8.0f,
            .soc_actual = 76 - static_cast<int>((tick / 20) % 18),
            .soc_usable = 74 - static_cast<int>((tick / 20) % 18),
            .gear = tick % 180 < 30 ? 'P' : 'D',
            .status = CanStatus::LIVE,
            .has_speed = true,
            .has_range = true,
            .has_soc = true,
            .has_gear = true,
            .last_signal_ms = nowMs(),
        };

        taskENTER_CRITICAL(&s_state_lock);
        s_state = next;
        taskEXIT_CRITICAL(&s_state_lock);

        ++tick;
        vTaskDelay(pdMS_TO_TICKS(120));
    }
}
#endif

} // namespace

esp_err_t startCanReceiver(void)
{
    if (s_receiver_started) {
        return ESP_OK;
    }

#if CONFIG_TESLA_CAN_BITRATE != 500000 && CONFIG_TESLA_CAN_BITRATE != 1000000 && \
    CONFIG_TESLA_CAN_BITRATE != 800000 && CONFIG_TESLA_CAN_BITRATE != 250000 && \
    CONFIG_TESLA_CAN_BITRATE != 125000 && CONFIG_TESLA_CAN_BITRATE != 100000
    ESP_LOGW(TAG, "Unsupported bitrate %d; using 500000 timing", CONFIG_TESLA_CAN_BITRATE);
#endif

#if CONFIG_TESLA_DEMO_MODE
    BaseType_t ok = xTaskCreate(demoTask, "tesla_demo", 4096, nullptr, 4, nullptr);
#else
    BaseType_t ok = xTaskCreate(canReceiveTask, "tesla_can_rx", 4096, nullptr, 5, nullptr);
#endif
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    s_receiver_started = true;
    return ESP_OK;
}

TelemetrySnapshot getTelemetrySnapshot(void)
{
    TelemetrySnapshot snapshot = {};

    taskENTER_CRITICAL(&s_state_lock);
    snapshot = s_state;
    taskEXIT_CRITICAL(&s_state_lock);

    if (snapshot.last_signal_ms == 0) {
        snapshot.status = CanStatus::NO_CAN;
    } else if (nowMs() - snapshot.last_signal_ms > CONFIG_TESLA_CAN_STALE_MS) {
        snapshot.status = CanStatus::STALE;
    } else {
        snapshot.status = CanStatus::LIVE;
    }

    return snapshot;
}

const char *canStatusText(CanStatus status)
{
    switch (status) {
    case CanStatus::LIVE:
        return "LIVE";
    case CanStatus::STALE:
        return "STALE";
    default:
        return "NO CAN";
    }
}

} // namespace esp_brookesia::apps::tesla
