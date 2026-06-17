#include <math.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_brookesia.hpp"
#include "esp_err.h"
#include "esp_log.h"
#include "lvgl.h"

#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "TeslaDisplay"
#include "esp_lib_utils.h"

#include "codex_pet_app.hpp"
#include "tesla_can.hpp"

#define APP_NAME "Tesla Display"
#define TAG "tesla_display"
#define LOGICAL_WIDTH 240
#define LOGICAL_HEIGHT 240
#define DEFAULT_CANVAS_SIZE 466
#define SCREEN_BG_COLOR 0x030406

constexpr float DEG_TO_RAD = 0.01745329252f;
constexpr int SCALE_START_ANGLE = 205;
constexpr int SCALE_END_ANGLE = 335;
constexpr int SCALE_SWEEP_ANGLE = SCALE_END_ANGLE - SCALE_START_ANGLE;
constexpr int SPEED_MAX_KPH = 120;
constexpr int SPEED_MINOR_COUNT = 13;
constexpr int SPEED_LABEL_COUNT = 7;
constexpr int SOC_MAX_PERCENT = 100;
constexpr int SOC_MINOR_COUNT = 11;
constexpr int SOC_LABEL_COUNT = 6;

namespace {

int s_canvas_width = DEFAULT_CANVAS_SIZE;
int s_canvas_height = DEFAULT_CANVAS_SIZE;

int scaleAxis(int value, int logical_size, int canvas_size)
{
    int half = logical_size / 2;
    return (value * canvas_size + (value >= 0 ? half : -half)) / logical_size;
}

int scaleX(int value)
{
    return scaleAxis(value, LOGICAL_WIDTH, s_canvas_width);
}

int scaleY(int value)
{
    return scaleAxis(value, LOGICAL_HEIGHT, s_canvas_height);
}

int scaleLen(int value)
{
    if (value <= 0) {
        return value;
    }
    int canvas_size = s_canvas_width < s_canvas_height ? s_canvas_width : s_canvas_height;
    int scaled = (value * canvas_size + LOGICAL_WIDTH / 2) / LOGICAL_WIDTH;
    return scaled > 0 ? scaled : 1;
}

void drawRoundRect(
    lv_layer_t *layer,
    int x1,
    int y1,
    int x2,
    int y2,
    uint32_t fill,
    int radius,
    lv_opa_t fill_opa,
    uint32_t border = 0,
    int border_width = 0,
    lv_opa_t border_opa = LV_OPA_TRANSP
)
{
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.bg_color = lv_color_hex(fill);
    rect.bg_opa = fill_opa;
    rect.radius = scaleLen(radius);
    rect.border_color = lv_color_hex(border);
    rect.border_width = scaleLen(border_width);
    rect.border_opa = border_opa;
    lv_area_t area = {
        .x1 = scaleX(x1),
        .y1 = scaleY(y1),
        .x2 = scaleX(x2),
        .y2 = scaleY(y2),
    };
    lv_draw_rect(layer, &rect, &area);
}

void drawLabel(
    lv_layer_t *layer,
    const char *text,
    const lv_font_t *font,
    uint32_t color,
    int x1,
    int y1,
    int x2,
    int y2,
    lv_text_align_t align = LV_TEXT_ALIGN_CENTER,
    lv_opa_t opa = LV_OPA_COVER
)
{
    lv_draw_label_dsc_t label;
    lv_draw_label_dsc_init(&label);
    label.color = lv_color_hex(color);
    label.opa = opa;
    label.font = font;
    label.align = align;
    label.text = text;
    lv_area_t area = {
        .x1 = scaleX(x1),
        .y1 = scaleY(y1),
        .x2 = scaleX(x2),
        .y2 = scaleY(y2),
    };
    lv_draw_label(layer, &label, &area);
}

void drawArcSegment(
    lv_layer_t *layer,
    int cx,
    int cy,
    int radius,
    int width,
    int start_angle,
    int end_angle,
    uint32_t color,
    lv_opa_t opa,
    bool rounded = true
)
{
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.center = (lv_point_t){scaleX(cx), scaleY(cy)};
    arc.radius = scaleLen(radius);
    arc.width = scaleLen(width);
    arc.start_angle = start_angle;
    arc.end_angle = end_angle;
    arc.color = lv_color_hex(color);
    arc.opa = opa;
    arc.rounded = rounded ? 1 : 0;
    lv_draw_arc(layer, &arc);
}

void drawArcRange(
    lv_layer_t *layer,
    int cx,
    int cy,
    int radius,
    int width,
    int start_angle,
    int end_angle,
    uint32_t color,
    lv_opa_t opa,
    bool rounded = true
)
{
    while (start_angle < 0) {
        start_angle += 360;
        end_angle += 360;
    }
    while (start_angle >= 360) {
        start_angle -= 360;
        end_angle -= 360;
    }

    if (end_angle <= 360) {
        drawArcSegment(layer, cx, cy, radius, width, start_angle, end_angle, color, opa, rounded);
        return;
    }

    drawArcSegment(layer, cx, cy, radius, width, start_angle, 360, color, opa, rounded);
    drawArcSegment(layer, cx, cy, radius, width, 0, end_angle - 360, color, opa, rounded);
}

lv_point_precise_t pointOnCircle(int cx, int cy, int radius, float angle)
{
    float rad = angle * DEG_TO_RAD;
    return (lv_point_precise_t){
        scaleX(cx + static_cast<int>(cosf(rad) * radius)),
        scaleY(cy + static_cast<int>(sinf(rad) * radius)),
    };
}

uint32_t statusColor(esp_brookesia::apps::tesla::CanStatus status)
{
    switch (status) {
    case esp_brookesia::apps::tesla::CanStatus::LIVE:
        return 0x44d07b;
    case esp_brookesia::apps::tesla::CanStatus::STALE:
        return 0xf1b84b;
    default:
        return 0xf05b5b;
    }
}

const char *gearText(char gear)
{
    switch (gear) {
    case 'P':
        return "P";
    case 'R':
        return "R";
    case 'N':
        return "N";
    case 'D':
        return "D";
    default:
        return "--";
    }
}

int displaySoc(const esp_brookesia::apps::tesla::TelemetrySnapshot &telemetry)
{
    if (telemetry.has_soc && telemetry.soc_usable >= 0) {
        return telemetry.soc_usable;
    }
    if (telemetry.has_soc && telemetry.soc_actual >= 0) {
        return telemetry.soc_actual;
    }
    return -1;
}

int roundedSpeedKph(const esp_brookesia::apps::tesla::TelemetrySnapshot &telemetry)
{
    if (!telemetry.has_speed) {
        return 0;
    }
    if (telemetry.speed_kph < 0.0f) {
        return 0;
    }
    return static_cast<int>(telemetry.speed_kph + 0.5f);
}

int roundedRangeKm(const esp_brookesia::apps::tesla::TelemetrySnapshot &telemetry)
{
    if (!telemetry.has_range || telemetry.range_km <= 0.0f) {
        return -1;
    }
    return static_cast<int>(telemetry.range_km + 0.5f);
}

int clampInt(int value, int low, int high)
{
    if (value < low) {
        return low;
    }
    if (value > high) {
        return high;
    }
    return value;
}

int valueToAngle(int value, int max_value)
{
    int capped = clampInt(value, 0, max_value);
    return SCALE_START_ANGLE + (capped * SCALE_SWEEP_ANGLE) / max_value;
}

void drawScaleMark(lv_layer_t *layer, int angle, bool major, bool hot, int cx, int cy, bool dimmed)
{
    lv_point_precise_t outer = pointOnCircle(cx, cy, major ? 91 : 90, angle);
    lv_point_precise_t inner = pointOnCircle(cx, cy, major ? 79 : 84, angle);

    lv_draw_line_dsc_t tick;
    lv_draw_line_dsc_init(&tick);
    tick.color = lv_color_hex(hot ? 0xff784f : 0xd8dde6);
    tick.width = scaleLen(major ? 2 : 1);
    tick.opa = dimmed ? LV_OPA_20 : (major ? LV_OPA_70 : LV_OPA_40);
    tick.round_start = 1;
    tick.round_end = 1;
    tick.p1 = outer;
    tick.p2 = inner;
    lv_draw_line(layer, &tick);
}

void drawScaleLabel(lv_layer_t *layer, const char *text, int angle, bool hot, int cx, int cy, bool dimmed)
{
    float rad = angle * DEG_TO_RAD;
    int label_x = cx + static_cast<int>(cosf(rad) * 66.0f);
    int label_y = cy + static_cast<int>(sinf(rad) * 66.0f);
    drawLabel(
        layer,
        text,
        &lv_font_montserrat_14,
        hot ? 0xffc0a3 : 0xd5dbe4,
        label_x - 18,
        label_y - 9,
        label_x + 18,
        label_y + 10,
        LV_TEXT_ALIGN_CENTER,
        dimmed ? LV_OPA_30 : LV_OPA_70
    );
}

void drawGaugeShell(lv_layer_t *layer, bool dimmed)
{
    drawRoundRect(layer, 3, 2, 237, 236, 0x010203, 118, LV_OPA_COVER);
    drawRoundRect(layer, 7, 6, 233, 232, 0x0a0c10, 113, LV_OPA_COVER, 0x20242b, 2, LV_OPA_90);
    drawRoundRect(layer, 15, 14, 225, 222, 0x05070b, 105, LV_OPA_COVER, 0x10141a, 1, LV_OPA_COVER);
}

void drawStatusPill(lv_layer_t *layer, esp_brookesia::apps::tesla::CanStatus status, bool dimmed)
{
    static char status_text[24] = {};
    uint32_t accent = statusColor(status);
    snprintf(status_text, sizeof(status_text), "CAN %s", esp_brookesia::apps::tesla::canStatusText(status));
    drawRoundRect(layer, 80, 218, 160, 234, 0x0c1117, 8, LV_OPA_COVER, accent, 1, dimmed ? LV_OPA_40 : LV_OPA_90);
    drawLabel(layer, status_text, &lv_font_montserrat_12, accent, 80, 219, 160, 234, LV_TEXT_ALIGN_CENTER, dimmed ? LV_OPA_60 : LV_OPA_COVER);
}

void drawSpeedGauge(
    lv_layer_t *layer,
    const esp_brookesia::apps::tesla::TelemetrySnapshot &telemetry,
    int speed,
    bool dimmed
)
{
    constexpr int cx = 120;
    constexpr int cy = 120;
    static const char *const speed_labels[SPEED_LABEL_COUNT] = {"0", "20", "40", "60", "80", "100", "120"};

    uint32_t central_color = dimmed ? 0x646d7a : (speed >= 90 ? 0xf6b946 : 0xf2f5f8);
    uint32_t minor_text = dimmed ? 0x59616e : 0xc8ced8;
    uint32_t speed_arc = dimmed ? 0x3b4350 : (speed >= 90 ? 0xf6b946 : 0x48a3ff);

    drawGaugeShell(layer, dimmed);

    drawArcRange(layer, cx, cy, 93, 18, SCALE_START_ANGLE, SCALE_END_ANGLE, 0x232832, dimmed ? LV_OPA_40 : LV_OPA_80, false);
    drawArcRange(layer, cx, cy, 93, 18, valueToAngle(100, SPEED_MAX_KPH), SCALE_END_ANGLE, 0x8b2f22, dimmed ? LV_OPA_30 : LV_OPA_60, false);
    drawArcRange(layer, cx, cy, 94, 5, SCALE_START_ANGLE, valueToAngle(speed, SPEED_MAX_KPH), speed_arc, dimmed ? LV_OPA_40 : LV_OPA_COVER);

    for (int i = 0; i < SPEED_MINOR_COUNT; ++i) {
        int value = (SPEED_MAX_KPH * i) / (SPEED_MINOR_COUNT - 1);
        bool major = (i % 2) == 0;
        int angle = valueToAngle(value, SPEED_MAX_KPH);
        drawScaleMark(layer, angle, major, value >= 100, cx, cy, dimmed);
        if (major) {
            drawScaleLabel(layer, speed_labels[i / 2], angle, value >= 100, cx, cy, dimmed);
        }
    }

    static char speed_text[16] = {};
    if (telemetry.has_speed) {
        snprintf(speed_text, sizeof(speed_text), "%d", speed);
    } else {
        snprintf(speed_text, sizeof(speed_text), "--");
    }
    drawLabel(layer, speed_text, &lv_font_montserrat_48, central_color, 40, 82, 200, 138, LV_TEXT_ALIGN_CENTER);
    drawLabel(layer, "km/h", &lv_font_montserrat_22, minor_text, 92, 135, 148, 162, LV_TEXT_ALIGN_CENTER, dimmed ? LV_OPA_50 : LV_OPA_90);

    drawLabel(layer, gearText(telemetry.gear), &lv_font_montserrat_32, dimmed ? 0x7c8491 : 0xf2f5f8, 98, 164, 142, 201, LV_TEXT_ALIGN_CENTER);
    drawStatusPill(layer, telemetry.status, dimmed);
}

void drawEnergyGauge(
    lv_layer_t *layer,
    const esp_brookesia::apps::tesla::TelemetrySnapshot &telemetry,
    int soc,
    int range_km,
    bool dimmed
)
{
    constexpr int cx = 120;
    constexpr int cy = 120;
    static const char *const soc_labels[SOC_LABEL_COUNT] = {"0", "20", "40", "60", "80", "100"};

    int shown_soc = soc >= 0 ? soc : 0;
    uint32_t soc_color = dimmed ? 0x3b4350 : (shown_soc <= 20 ? 0xf05b5b : 0x35be62);
    uint32_t central_color = dimmed ? 0x646d7a : 0xf2f5f8;
    uint32_t minor_text = dimmed ? 0x59616e : 0xc8ced8;

    drawGaugeShell(layer, dimmed);
    drawArcRange(layer, cx, cy, 93, 18, SCALE_START_ANGLE, SCALE_END_ANGLE, 0x232832, dimmed ? LV_OPA_40 : LV_OPA_80, false);
    drawArcRange(layer, cx, cy, 94, 6, SCALE_START_ANGLE, valueToAngle(shown_soc, SOC_MAX_PERCENT), soc_color, dimmed ? LV_OPA_40 : LV_OPA_COVER);

    for (int i = 0; i < SOC_MINOR_COUNT; ++i) {
        int value = (SOC_MAX_PERCENT * i) / (SOC_MINOR_COUNT - 1);
        bool major = (i % 2) == 0;
        int angle = valueToAngle(value, SOC_MAX_PERCENT);
        drawScaleMark(layer, angle, major, value <= 20, cx, cy, dimmed);
        if (major) {
            drawScaleLabel(layer, soc_labels[i / 2], angle, value <= 20, cx, cy, dimmed);
        }
    }
    static char range_text[16] = {};
    if (range_km >= 0) {
        snprintf(range_text, sizeof(range_text), "%d", range_km);
    } else {
        snprintf(range_text, sizeof(range_text), "--");
    }
    drawLabel(layer, range_text, &lv_font_montserrat_48, central_color, 40, 82, 200, 138, LV_TEXT_ALIGN_CENTER);
    drawLabel(layer, "km", &lv_font_montserrat_22, minor_text, 92, 135, 148, 162, LV_TEXT_ALIGN_CENTER, dimmed ? LV_OPA_50 : LV_OPA_90);

    static char soc_text[16] = {};
    if (soc >= 0) {
        snprintf(soc_text, sizeof(soc_text), "%d%%", soc);
    } else {
        snprintf(soc_text, sizeof(soc_text), "--%%");
    }
    drawLabel(layer, soc_text, &lv_font_montserrat_28, soc_color, 84, 164, 156, 197, LV_TEXT_ALIGN_CENTER, dimmed ? LV_OPA_50 : LV_OPA_COVER);
    drawStatusPill(layer, telemetry.status, dimmed);
}

} // namespace

namespace esp_brookesia::apps {

CodexPetApp *CodexPetApp::_instance = nullptr;

CodexPetApp *CodexPetApp::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (_instance == nullptr) {
        _instance = new CodexPetApp(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

CodexPetApp::CodexPetApp(bool use_status_bar, bool use_navigation_bar):
    App(APP_NAME, nullptr, true, use_status_bar, use_navigation_bar),
    _draw_buf(nullptr),
    _canvas(nullptr),
    _timer(nullptr),
    _page_index(0)
{
}

CodexPetApp::~CodexPetApp()
{
    if (_timer != nullptr) {
        lv_timer_del(_timer);
        _timer = nullptr;
    }
    if (_draw_buf != nullptr) {
        lv_draw_buf_destroy(_draw_buf);
        _draw_buf = nullptr;
    }
}

bool CodexPetApp::init(void)
{
    esp_err_t err = tesla::startCanReceiver();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Tesla CAN receiver start failed: %s", esp_err_to_name(err));
    }
    return true;
}

bool CodexPetApp::run(void)
{
    lv_obj_t *screen = lv_screen_active();
    ESP_UTILS_CHECK_NULL_RETURN(screen, false, "Invalid active screen");

    int screen_width = lv_obj_get_width(screen);
    int screen_height = lv_obj_get_height(screen);
    int canvas_size = screen_width < screen_height ? screen_width : screen_height;
    if (canvas_size <= 0) {
        canvas_size = DEFAULT_CANVAS_SIZE;
    }
    s_canvas_width = canvas_size;
    s_canvas_height = canvas_size;
    ESP_LOGI(TAG, "Tesla gauge canvas: %dx%d, screen: %dx%d", s_canvas_width, s_canvas_height, screen_width, screen_height);

    if (_draw_buf == nullptr) {
        _draw_buf = lv_draw_buf_create(s_canvas_width, s_canvas_height, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
        ESP_UTILS_CHECK_NULL_RETURN(_draw_buf, false, "Create canvas draw buffer failed");
    }

    lv_obj_set_style_bg_color(screen, lv_color_hex(SCREEN_BG_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

    _canvas = lv_canvas_create(screen);
    ESP_UTILS_CHECK_NULL_RETURN(_canvas, false, "Create canvas failed");
    lv_obj_set_size(_canvas, s_canvas_width, s_canvas_height);
    lv_obj_center(_canvas);
    lv_canvas_set_draw_buf(_canvas, _draw_buf);
    lv_obj_add_flag(_canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(_canvas, touchCallback, LV_EVENT_PRESSED, this);
    ESP_LOGI(TAG, "Tesla page switch uses half-screen touch zones");

    if (_timer == nullptr) {
        _timer = lv_timer_create(timerCallback, 120, this);
    }
    drawFrame();

    return true;
}

bool CodexPetApp::back(void)
{
    ESP_UTILS_CHECK_FALSE_RETURN(notifyCoreClosed(), false, "Notify core closed failed");
    return true;
}

bool CodexPetApp::cleanResource(void)
{
    if (_timer != nullptr) {
        lv_timer_del(_timer);
        _timer = nullptr;
    }
    _canvas = nullptr;
    return true;
}

void CodexPetApp::timerCallback(lv_timer_t *timer)
{
    CodexPetApp *app = static_cast<CodexPetApp *>(lv_timer_get_user_data(timer));
    if (app != nullptr) {
        app->drawFrame();
    }
}

bool CodexPetApp::setPage(int page, const char *source)
{
    if (page < 0 || page > 1) {
        return false;
    }
    if (page == _page_index) {
        return false;
    }

    _page_index = page;
    ESP_LOGI(TAG, "Tesla display page: %d (%s)", _page_index, source);
    drawFrame();
    return true;
}

bool CodexPetApp::handleTouchZone(int x, const char *source)
{
    if (_canvas == nullptr) {
        return false;
    }

    lv_area_t canvas_area = {};
    lv_obj_get_coords(_canvas, &canvas_area);
    int mid_x = canvas_area.x1 + lv_area_get_width(&canvas_area) / 2;
    return setPage(x < mid_x ? 0 : 1, source);
}

void CodexPetApp::touchCallback(lv_event_t *event)
{
    CodexPetApp *app = static_cast<CodexPetApp *>(lv_event_get_user_data(event));
    if (app == nullptr) {
        return;
    }

    lv_indev_t *indev = lv_indev_active();
    if (indev == nullptr) {
        return;
    }

    lv_point_t point = {};
    lv_indev_get_point(indev, &point);
    app->handleTouchZone(point.x, "touch-zone");
}

void CodexPetApp::drawFrame(void)
{
    if (_canvas == nullptr) {
        return;
    }

    tesla::TelemetrySnapshot telemetry = tesla::getTelemetrySnapshot();
    bool live = telemetry.status == tesla::CanStatus::LIVE;
    bool dimmed = !live;
    int speed = roundedSpeedKph(telemetry);
    int soc = displaySoc(telemetry);
    int range_km = roundedRangeKm(telemetry);

    lv_layer_t layer;
    lv_canvas_init_layer(_canvas, &layer);
    lv_obj_t *screen = lv_screen_active();
    if (screen != nullptr) {
        lv_obj_set_style_bg_color(screen, lv_color_hex(SCREEN_BG_COLOR), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    }
    lv_canvas_fill_bg(_canvas, lv_color_hex(SCREEN_BG_COLOR), LV_OPA_COVER);
    if (_page_index == 1) {
        drawEnergyGauge(&layer, telemetry, soc, range_km, dimmed);
    } else {
        drawSpeedGauge(&layer, telemetry, speed, dimmed);
    }

    lv_canvas_finish_layer(_canvas, &layer);
}

ESP_UTILS_REGISTER_PLUGIN_WITH_CONSTRUCTOR(systems::base::App, CodexPetApp, APP_NAME, []()
{
    return std::shared_ptr<CodexPetApp>(CodexPetApp::requestInstance(), [](CodexPetApp *p) {});
})

} // namespace esp_brookesia::apps
