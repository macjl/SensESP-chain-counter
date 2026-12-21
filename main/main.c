/* SPDX-License-Identifier: Apache-2.0 */
#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_intr_alloc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "sdkconfig.h"
#if !CONFIG_GPIO_CTRL_FUNC_IN_IRAM || !CONFIG_ESP_TIMER_IN_IRAM || CONFIG_FREERTOS_PLACE_ISR_FUNCTIONS_INTO_FLASH
#error "Chain counter GPIO, timer and FreeRTOS ISR functions must be available with the flash cache disabled"
#endif

#include "chain_counter.h"
#include "chain_n2k.h"
#include "espos.h"
#include "espos_cfg_keys.h"
#include "espos_config.h"
#include "espos_sk.h"
#include "espos_sk_delta.h"
#if CONFIG_IDF_TARGET_ESP32
#include "windlass_relay.h"
#endif

#define EDGE_QUEUE_SIZE 128
#define PUBLISH_MS 1000

static const char *TAG = "chain_counter";
static const char *const direction_names[] = {
    [CHAIN_FREE_FALL] = "free fall",
    [CHAIN_RAISING] = "up",
    [CHAIN_LOWERING] = "down",
};

static const struct {
    const char *gpio;
    const char *debounce;
    const char *invert;
} input_keys[CHAIN_INPUT_COUNT] = {
    [CHAIN_UP] = { ESPOS_CFG_COUNTER_UP_GPIO, ESPOS_CFG_COUNTER_UP_DEB_MS, ESPOS_CFG_COUNTER_UP_INVERT },
    [CHAIN_DOWN] = { ESPOS_CFG_COUNTER_DOWN_GPIO, ESPOS_CFG_COUNTER_DOWN_DEB_MS, ESPOS_CFG_COUNTER_DOWN_INVERT },
    [CHAIN_HALL] = { ESPOS_CFG_COUNTER_HALL_GPIO, ESPOS_CFG_COUNTER_HALL_DEB_MS, ESPOS_CFG_COUNTER_HALL_INVERT },
    [CHAIN_RESET] = { ESPOS_CFG_COUNTER_RESET_GPIO, ESPOS_CFG_COUNTER_RESET_DEB_MS, ESPOS_CFG_COUNTER_RESET_INVERT },
};

typedef struct {
    chain_input_t input;
    bool active;
    int64_t at_us;
} gpio_edge_t;

static chain_counter_t counter;
static struct {
    int32_t gpio;
    bool invert;
} pins[CHAIN_INPUT_COUNT];
static char length_path[ESPOS_SK_PATH_MAX];
static char direction_path[ESPOS_SK_PATH_MAX];
static nvs_handle_t storage;
static QueueHandle_t edges;
static StaticQueue_t edge_queue;
static uint8_t edge_queue_data[EDGE_QUEUE_SIZE * sizeof(gpio_edge_t)];
static volatile uint32_t dropped_edges;

static bool IRAM_ATTR input_active(chain_input_t input)
{
    return (gpio_get_level(pins[input].gpio) != 0) != pins[input].invert;
}

static void IRAM_ATTR gpio_edge_isr(void *arg)
{
    chain_input_t input = (chain_input_t)(uintptr_t)arg;
    gpio_edge_t edge = {
        .input = input,
        .active = input_active(input),
        .at_us = esp_timer_get_time(),
    };
    BaseType_t woken = pdFALSE;
    if (xQueueSendFromISR(edges, &edge, &woken) != pdTRUE) {
        ++dropped_edges;
    }
    if (woken) {
        portYIELD_FROM_ISR();
    }
}

static void sample_initial_levels(void)
{
    bool levels[CHAIN_INPUT_COUNT];
    for (chain_input_t i = 0; i < CHAIN_INPUT_COUNT; i++) {
        levels[i] = input_active(i);
    }
    chain_counter_set_initial_levels(&counter, levels);
}

static bool usable_gpio(int32_t gpio)
{
    if (gpio < 0 || !GPIO_IS_VALID_GPIO(gpio)) {
        return false;
    }
#if CONFIG_IDF_TARGET_ESP32
    return gpio < 6 || gpio > 11;  /* SPI flash */
#else
    return gpio < 12 || gpio > 17; /* SPI flash */
#endif
}

static esp_err_t read_config(void)
{
    const char *ns = ESPOS_CFG_NS_COUNTER;
    float circumference;
    int32_t up_ms, down_ms;
    ESP_RETURN_ON_ERROR(espos_config_get_float(ns, ESPOS_CFG_COUNTER_GYPSY_M, &circumference), TAG, "circumference");
    ESP_RETURN_ON_ERROR(espos_config_get_i32(ns, ESPOS_CFG_COUNTER_UP_DELAY_MS, &up_ms), TAG, "UP delay");
    ESP_RETURN_ON_ERROR(espos_config_get_i32(ns, ESPOS_CFG_COUNTER_DOWN_DELAY_MS, &down_ms), TAG, "DOWN delay");
    counter.circumference_m = circumference;
    counter.hold_us[CHAIN_UP] = 1000LL * up_ms;
    counter.hold_us[CHAIN_DOWN] = 1000LL * down_ms;

    uint64_t used = 0;
    for (chain_input_t i = 0; i < CHAIN_INPUT_COUNT; i++) {
        int32_t debounce_ms;
        ESP_RETURN_ON_ERROR(espos_config_get_i32(ns, input_keys[i].gpio, &pins[i].gpio), TAG, "input GPIO");
        ESP_RETURN_ON_ERROR(espos_config_get_i32(ns, input_keys[i].debounce, &debounce_ms), TAG, "debounce");
        ESP_RETURN_ON_ERROR(espos_config_get_bool(ns, input_keys[i].invert, &pins[i].invert), TAG, "input polarity");
        counter.inputs[i].debounce_us = 1000LL * debounce_ms;
        int32_t gpio = pins[i].gpio;
        ESP_RETURN_ON_FALSE(usable_gpio(gpio) && !(used & (1ULL << gpio)),
                            ESP_ERR_INVALID_ARG, TAG, "%s has unassigned, invalid or shared GPIO %" PRId32,
                            input_keys[i].gpio, gpio);
        used |= 1ULL << gpio;
    }
    return ESP_OK;
}

static esp_err_t read_signalk_paths(void)
{
    const char *ns = ESPOS_CFG_NS_COUNTER;
    ESP_RETURN_ON_ERROR(espos_config_get_str(ns, ESPOS_CFG_COUNTER_LENGTH_PATH,
                                            length_path, sizeof(length_path), NULL), TAG, "length path");
    ESP_RETURN_ON_ERROR(espos_config_get_str(ns, ESPOS_CFG_COUNTER_DIRECTION_PATH,
                                            direction_path, sizeof(direction_path), NULL), TAG, "direction path");
    ESP_RETURN_ON_FALSE(*length_path && *direction_path && strcmp(length_path, direction_path) != 0,
                        ESP_ERR_INVALID_ARG, TAG, "Signal K paths must be nonempty and distinct");
    return ESP_OK;
}

static esp_err_t start_nmea2000(void)
{
    const char *ns = ESPOS_CFG_NS_COUNTER;
    bool enabled;
    ESP_RETURN_ON_ERROR(espos_config_get_bool(ns, ESPOS_CFG_COUNTER_N2K_ENABLED, &enabled), TAG, "NMEA 2000 enable");
    if (!enabled) {
        return ESP_OK;
    }

    int32_t tx, rx, windlass_id;
    ESP_RETURN_ON_ERROR(espos_config_get_i32(ns, ESPOS_CFG_COUNTER_CAN_TX_GPIO, &tx), TAG, "CAN TX GPIO");
    ESP_RETURN_ON_ERROR(espos_config_get_i32(ns, ESPOS_CFG_COUNTER_CAN_RX_GPIO, &rx), TAG, "CAN RX GPIO");
    ESP_RETURN_ON_ERROR(espos_config_get_i32(ns, ESPOS_CFG_COUNTER_WINDLASS_ID, &windlass_id), TAG, "windlass identifier");
    ESP_RETURN_ON_FALSE(usable_gpio(tx) && GPIO_IS_VALID_OUTPUT_GPIO(tx) && usable_gpio(rx) && tx != rx,
                        ESP_ERR_INVALID_ARG, TAG, "NMEA 2000 needs distinct, valid CAN TX and RX GPIOs");
    for (chain_input_t i = 0; i < CHAIN_INPUT_COUNT; i++) {
        ESP_RETURN_ON_FALSE(pins[i].gpio != tx && pins[i].gpio != rx, ESP_ERR_INVALID_ARG,
                            TAG, "CAN GPIO conflicts with %s", input_keys[i].gpio);
    }
    return chain_n2k_start(tx, rx, (uint8_t)windlass_id);
}

#if CONFIG_IDF_TARGET_ESP32
static esp_err_t start_windlass_relay(void)
{
    const char *relay_ns = ESPOS_CFG_NS_WINDLASS;
    bool enabled;
    ESP_RETURN_ON_ERROR(espos_config_get_bool(relay_ns, ESPOS_CFG_WINDLASS_ENABLED, &enabled),
                        TAG, "windlass relay enable");
    if (!enabled) {
        return ESP_OK;
    }

    /* Each pin is an enum of two-digit HALMET GPIO numbers in the descriptor. */
    char up_value[3], down_value[3];
    ESP_RETURN_ON_ERROR(espos_config_get_str(relay_ns, ESPOS_CFG_WINDLASS_UP_GPIO,
                                             up_value, sizeof(up_value), NULL), TAG, "UP relay GPIO");
    ESP_RETURN_ON_ERROR(espos_config_get_str(relay_ns, ESPOS_CFG_WINDLASS_DOWN_GPIO,
                                             down_value, sizeof(down_value), NULL), TAG, "DOWN relay GPIO");
    const gpio_num_t up = (gpio_num_t)strtol(up_value, NULL, 10);
    const gpio_num_t down = (gpio_num_t)strtol(down_value, NULL, 10);
    ESP_RETURN_ON_FALSE(up != down, ESP_ERR_INVALID_ARG, TAG, "UP and DOWN relay GPIOs must be distinct");

    for (chain_input_t i = 0; i < CHAIN_INPUT_COUNT; i++) {
        ESP_RETURN_ON_FALSE(pins[i].gpio != up && pins[i].gpio != down, ESP_ERR_INVALID_ARG,
                            TAG, "relay GPIO conflicts with %s", input_keys[i].gpio);
    }
    const char *ns = ESPOS_CFG_NS_COUNTER;
    bool n2k_enabled;
    ESP_RETURN_ON_ERROR(espos_config_get_bool(ns, ESPOS_CFG_COUNTER_N2K_ENABLED, &n2k_enabled), TAG, "NMEA 2000 enable");
    if (n2k_enabled) {
        int32_t tx, rx;
        ESP_RETURN_ON_ERROR(espos_config_get_i32(ns, ESPOS_CFG_COUNTER_CAN_TX_GPIO, &tx), TAG, "CAN TX GPIO");
        ESP_RETURN_ON_ERROR(espos_config_get_i32(ns, ESPOS_CFG_COUNTER_CAN_RX_GPIO, &rx), TAG, "CAN RX GPIO");
        ESP_RETURN_ON_FALSE(tx != up && tx != down && rx != up && rx != down, ESP_ERR_INVALID_ARG,
                            TAG, "relay GPIO conflicts with CAN");
    }
    return windlass_relay_start(up, down);
}
#endif

static esp_err_t load_length(void)
{
    ESP_RETURN_ON_ERROR(nvs_open_from_partition(CONFIG_ESPOS_CONFIG_NVS_PARTITION, "chain", NVS_READWRITE, &storage),
                        TAG, "open length storage");
    double saved = 0;
    size_t size = sizeof(saved);
    esp_err_t err = nvs_get_blob(storage, "length_m", &saved, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        /* Arduino Preferences stored its float as a four-byte blob. */
        float legacy = 0;
        size = sizeof(legacy);
        err = nvs_get_blob(storage, "length", &legacy, &size);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            return ESP_OK;
        }
        ESP_RETURN_ON_ERROR(err, TAG, "read SensESP length");
        ESP_RETURN_ON_FALSE(size == sizeof(legacy), ESP_ERR_INVALID_SIZE, TAG, "invalid SensESP length size");
        saved = legacy;
    } else {
        ESP_RETURN_ON_ERROR(err, TAG, "read stored length");
        ESP_RETURN_ON_FALSE(size == sizeof(saved), ESP_ERR_INVALID_SIZE, TAG, "invalid stored length size");
    }
    ESP_RETURN_ON_FALSE(isfinite(saved), ESP_ERR_INVALID_STATE, TAG, "invalid stored length");
    counter.length_m = saved;
    return ESP_OK;
}

static esp_err_t save_length(double length)
{
    ESP_RETURN_ON_ERROR(nvs_set_blob(storage, "length_m", &length, sizeof(length)), TAG, "write length");
    return nvs_commit(storage);
}

static esp_err_t configure_gpio(void)
{
    uint64_t mask = 0;
    for (chain_input_t i = 0; i < CHAIN_INPUT_COUNT; i++) {
        mask |= 1ULL << pins[i].gpio;
    }
    const gpio_config_t config = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&config), TAG, "configure inputs");
    ESP_RETURN_ON_ERROR(gpio_install_isr_service(ESP_INTR_FLAG_IRAM), TAG, "install GPIO interrupt service");
    sample_initial_levels();
    for (chain_input_t i = 0; i < CHAIN_INPUT_COUNT; i++) {
        ESP_RETURN_ON_ERROR(gpio_isr_handler_add(pins[i].gpio, gpio_edge_isr, (void *)(uintptr_t)i),
                            TAG, "register edge handler");
    }
    return ESP_OK;
}

static void run_counter(bool publish_signalk)
{
    const int64_t period_us = 1000LL * PUBLISH_MS;
    int64_t publish_at = 0;
    int64_t save_retry_at = 0;
    double saved_length = counter.length_m;
    uint32_t observed_drops = 0;

    /* Take the clock sample before testing the queue for emptiness. An edge
       arriving after that test cannot predate the clock sample. */
    while (true) {
        gpio_edge_t edge;
        bool received = xQueueReceive(edges, &edge, 1) == pdTRUE;
        int64_t now = esp_timer_get_time();
        if (dropped_edges != observed_drops) {
            observed_drops = dropped_edges;
            xQueueReset(edges);
            sample_initial_levels();
            ESP_LOGE(TAG, "GPIO queue overflow (%" PRIu32 " edges lost); check chain length", observed_drops);
            continue;
        }

        double previous_length = counter.length_m;
        chain_direction_t previous_direction = counter.direction;
        if (received || xQueueReceive(edges, &edge, 0) == pdTRUE) {
            chain_counter_edge(&counter, edge.input, edge.active, edge.at_us);
        } else {
            chain_counter_advance(&counter, now);
        }
#if CONFIG_IDF_TARGET_ESP32
        if (previous_length != counter.length_m) {
            windlass_relay_set_length(counter.length_m);
        }
#endif

        if (saved_length != counter.length_m && now >= save_retry_at) {
            esp_err_t err = save_length(counter.length_m);
            if (err == ESP_OK) {
                saved_length = counter.length_m;
            } else {
                ESP_LOGE(TAG, "Length save failed: %s", esp_err_to_name(err));
                save_retry_at = now + period_us;
            }
        }
        chain_n2k_update(&counter, now);
#if CONFIG_IDF_TARGET_ESP32
        windlass_relay_publish(now);
#endif
        if (publish_signalk &&
            (now >= publish_at || previous_length != counter.length_m || previous_direction != counter.direction)) {
            espos_sk_publish_number(length_path, counter.length_m);
            espos_sk_publish_string(direction_path, direction_names[counter.direction]);
            publish_at = now + period_us;
        }
    }
}

static esp_err_t start_counter(void)
{
    ESP_RETURN_ON_ERROR(read_config(), TAG, "read counter settings");
    ESP_RETURN_ON_ERROR(load_length(), TAG, "restore length");
    edges = xQueueCreateStatic(EDGE_QUEUE_SIZE, sizeof(gpio_edge_t), edge_queue_data, &edge_queue);
    return configure_gpio();
}

static esp_err_t prepare_counter(void *arg)
{
    esp_err_t *counter_status = arg;
    *counter_status = start_counter();
    return ESP_OK;  /* Keep the web UI available for fixing input settings. */
}

void app_main(void)
{
    esp_err_t counter_status = ESP_ERR_INVALID_STATE;
    const espos_start_opts_t options = {
        .before_network = prepare_counter,
        .arg = &counter_status,
        /* Network stalls must not restart the locally operating counter. */
        .health_watchdog = false,
    };
    ESP_ERROR_CHECK_WITHOUT_ABORT(espos_start(&options));
#if CONFIG_IDF_TARGET_ESP32
    if (counter_status == ESP_OK) {
        windlass_relay_set_length(counter.length_m);
    }
    ESP_ERROR_CHECK_WITHOUT_ABORT(windlass_relay_register_web());
#endif
    if (counter_status != ESP_OK) {
        ESP_LOGE(TAG, "Counter disabled: %s. Check configuration and restart.", esp_err_to_name(counter_status));
        return;
    }

    ESP_ERROR_CHECK_WITHOUT_ABORT(start_nmea2000());
#if CONFIG_IDF_TARGET_ESP32
    ESP_ERROR_CHECK_WITHOUT_ABORT(start_windlass_relay());
#endif
    bool publish_signalk = read_signalk_paths() == ESP_OK;
    if (publish_signalk) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(espos_sk_declare_meta(length_path,
            "{\"units\":\"m\",\"description\":\"Anchor Rode Deployed\","
            "\"displayName\":\"Rode Deployed\",\"shortName\":\"Rode Out\"}", PUBLISH_MS));
    }
    ESP_LOGI(TAG, "Restored chain length: %.3f m", counter.length_m);
    run_counter(publish_signalk);
}
