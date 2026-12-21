/* SPDX-License-Identifier: Apache-2.0 */
#include "windlass_relay.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_check.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "espos_cfg_keys.h"
#include "espos_config.h"
#include "espos_event.h"
#include "espos_httpd.h"
#include "espos_ota.h"
#include "espos_sk.h"
#include "freertos/FreeRTOS.h"

#include "windlass_control.h"

#define STATUS_PERIOD_US 200000
#define LEASE_CHECK_US 10000

static const char *TAG = "windlass_relay";
static const char path[] = "navigation.anchor.windlassControl";
static const char *const output_names[] = {
    [WINDLASS_OFF] = "stop",
    [WINDLASS_UP] = "up",
    [WINDLASS_DOWN] = "down",
};

static portMUX_TYPE relay_lock = portMUX_INITIALIZER_UNLOCKED;
static windlass_control_t command;
static gpio_num_t up_gpio;
static gpio_num_t down_gpio;
static bool updating;
static bool started;
static bool web_motion;
static double length_m = NAN;

/* Runs under relay_lock. Open both contacts before energising either. */
static void apply_outputs(windlass_output_t previous)
{
    if (previous != command.output) {
        gpio_set_level(up_gpio, 0);
        gpio_set_level(down_gpio, 0);
        if (command.output != WINDLASS_OFF) {
            gpio_set_level(command.output == WINDLASS_UP ? up_gpio : down_gpio, 1);
        }
    }
}

static void expire_lease(void *arg)
{
    portENTER_CRITICAL(&relay_lock);
    windlass_output_t previous = command.output;
    windlass_control_expire(&command, esp_timer_get_time() / 1000);
    apply_outputs(previous);
    portEXIT_CRITICAL(&relay_lock);
}

static void on_espos_event(void *arg, esp_event_base_t base, int32_t event_id, void *data)
{
    if (event_id != ESPOS_EVENT_SK_STREAM_DISCONNECTED &&
        event_id != ESPOS_EVENT_UPDATE_STARTED && event_id != ESPOS_EVENT_UPDATE_FINISHED) {
        return;
    }
    portENTER_CRITICAL(&relay_lock);
    if (event_id != ESPOS_EVENT_SK_STREAM_DISCONNECTED) {
        updating = event_id == ESPOS_EVENT_UPDATE_STARTED;
    }
    if (event_id != ESPOS_EVENT_SK_STREAM_DISCONNECTED ||
        (command.output != WINDLASS_OFF && !web_motion)) {
        windlass_output_t previous = command.output;
        windlass_control_stop(&command, esp_timer_get_time() / 1000);
        apply_outputs(previous);
    }
    portEXIT_CRITICAL(&relay_lock);
}

static bool read_uint(const cJSON *item, double max, uint64_t *value)
{
    if (!cJSON_IsNumber(item) || !(item->valuedouble >= 0 && item->valuedouble <= max)) {
        return false;
    }
    *value = (uint64_t)item->valuedouble;
    return (double)*value == item->valuedouble;
}

static bool has_api_key(void)
{
    char key[65];
    return espos_config_get_str(ESPOS_CFG_NS_HTTPD, ESPOS_CFG_HTTPD_API_KEY,
                                key, sizeof(key), NULL) == ESP_OK && key[0];
}

static bool control_authorized(bool from_web)
{
    if (!has_api_key()) {
        return false;
    }
    if (from_web) {
        return espos_httpd_auth_recovery_s_left() == 0;
    }
    char token_prefix[2];
    return espos_sk_get_token(token_prefix, sizeof(token_prefix)) == ESP_OK && token_prefix[0];
}

static esp_err_t apply_command(const char *value_json, bool from_web)
{
    cJSON *value = cJSON_ParseWithOpts(value_json, NULL, true);
    windlass_output_t direction = WINDLASS_OFF;
    uint64_t epoch = 0;
    uint64_t until_ms = 0;
    bool valid = false;
    if (cJSON_IsString(value) && strcmp(value->valuestring, "stop") == 0) {
        direction = WINDLASS_OFF;
        valid = true;
    } else {
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(value, "direction");
        if (cJSON_IsObject(value) && cJSON_IsString(name) &&
            (strcmp(name->valuestring, "up") == 0 || strcmp(name->valuestring, "down") == 0)) {
            direction = strcmp(name->valuestring, "up") == 0 ? WINDLASS_UP : WINDLASS_DOWN;
            valid = read_uint(cJSON_GetObjectItemCaseSensitive(value, "epoch"), UINT32_MAX, &epoch) &&
                read_uint(cJSON_GetObjectItemCaseSensitive(value, "untilMs"), 9007199254740991.0, &until_ms);
        }
    }
    cJSON_Delete(value);
    if (!valid) {
        return ESP_ERR_INVALID_ARG;
    }
    if (direction != WINDLASS_OFF && !control_authorized(from_web)) {
        return ESP_ERR_NOT_ALLOWED;
    }
    if (direction != WINDLASS_OFF && espos_ota_busy()) {
        return ESP_ERR_INVALID_STATE;
    }

    portENTER_CRITICAL(&relay_lock);
    const int64_t now_ms = esp_timer_get_time() / 1000;
    windlass_output_t previous = command.output;
    windlass_control_expire(&command, now_ms);
    bool accepted = started &&
        (direction == WINDLASS_OFF ||
            (!updating && (command.output == WINDLASS_OFF || web_motion == from_web))) &&
        windlass_control_request(&command, direction, (uint32_t)epoch, (int64_t)until_ms, now_ms);
    if (accepted && direction != WINDLASS_OFF) {
        web_motion = from_web;
    }
    apply_outputs(previous);
    portEXIT_CRITICAL(&relay_lock);
    return accepted ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static esp_err_t on_command(const char *requested_path, const char *value_json, void *arg)
{
    esp_err_t err = apply_command(value_json, false);
    return err == ESP_ERR_NOT_ALLOWED ? ESP_ERR_INVALID_STATE : err;
}

extern const char page_html[] asm("_binary_windlass_html_start");
extern const char page_js[] asm("_binary_windlass_js_start");

static esp_err_t serve_page(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Content-Security-Policy", "default-src 'self'; style-src 'unsafe-inline'; "
                       "frame-ancestors 'none'; base-uri 'none'; form-action 'none'");
    return httpd_resp_sendstr(req, page_html);
}

static esp_err_t serve_script(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/javascript; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, page_js);
}

void windlass_relay_set_length(double value_m)
{
    portENTER_CRITICAL(&relay_lock);
    length_m = value_m;
    portEXIT_CRITICAL(&relay_lock);
}

static esp_err_t get_web_state(httpd_req_t *req)
{
    portENTER_CRITICAL(&relay_lock);
    const windlass_control_t snapshot = command;
    const int64_t clock_ms = esp_timer_get_time() / 1000;
    const bool enabled = started;
    const bool paused = updating;
    const double measured_length = length_m;
    portEXIT_CRITICAL(&relay_lock);

    const bool key_configured = has_api_key();
    const bool ready = enabled && key_configured && !paused &&
        espos_httpd_auth_recovery_s_left() == 0 && !espos_ota_busy();
    char length_json[32] = "null";
    if (isfinite(measured_length)) {
        snprintf(length_json, sizeof(length_json), "%.9g", measured_length);
    }
    char json[224];
    snprintf(json, sizeof(json),
             "{\"enabled\":%s,\"keyConfigured\":%s,\"ready\":%s,\"direction\":\"%s\","
             "\"epoch\":%" PRIu32 ",\"clockMs\":%" PRId64 ",\"lengthM\":%s}",
             enabled ? "true" : "false", key_configured ? "true" : "false", ready ? "true" : "false",
             output_names[snapshot.output], snapshot.epoch, clock_ms, length_json);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return espos_httpd_send_json(req, NULL, json);
}

static esp_err_t post_web_command(httpd_req_t *req)
{
    if (!espos_httpd_require_json(req)) {
        return req->content_len ? ESP_FAIL : ESP_OK;
    }
    if (req->content_len > 128) {
        httpd_resp_set_hdr(req, "Connection", "close");
        espos_httpd_send_error(req, "413 Content Too Large", "too_large", "command exceeds 128 bytes");
        return ESP_FAIL;
    }
    char *body = NULL;
    size_t len = 0;
    if (espos_httpd_read_body(req, &body, &len) != ESP_OK) {
        return ESP_FAIL;
    }
    esp_err_t err = memchr(body, '\0', len) ? ESP_ERR_INVALID_ARG : apply_command(body, true);
    free(body);
    switch (err) {
    case ESP_OK:
        httpd_resp_set_status(req, "204 No Content");
        return httpd_resp_send(req, NULL, 0);
    case ESP_ERR_INVALID_ARG:
        return espos_httpd_send_error(req, "400 Bad Request", "invalid_command", "invalid windlass command");
    case ESP_ERR_NOT_ALLOWED:
        return espos_httpd_send_error(req, "403 Forbidden", "movement_locked", "windlass movement is locked");
    default:
        return espos_httpd_send_error(req, "409 Conflict", "command_refused", "windlass command refused");
    }
}

esp_err_t windlass_relay_register_web(void)
{
    static const httpd_uri_t assets[] = {
        { .uri = "/windlass", .method = HTTP_GET, .handler = serve_page },
        { .uri = "/windlass.js", .method = HTTP_GET, .handler = serve_script },
    };
    static const httpd_uri_t api[] = {
        { .uri = "/api/v1/windlass", .method = HTTP_GET, .handler = get_web_state },
        { .uri = "/api/v1/windlass", .method = HTTP_POST, .handler = post_web_command },
    };
    for (size_t i = 0; i < sizeof(api) / sizeof(api[0]); ++i) {
        ESP_RETURN_ON_ERROR(espos_httpd_register(&api[i]), TAG, "register windlass API");
    }
    for (size_t i = 0; i < sizeof(assets) / sizeof(assets[0]); ++i) {
        ESP_RETURN_ON_ERROR(espos_httpd_register_ex(&assets[i], ESPOS_HTTPD_PUBLIC), TAG, "register windlass page");
    }
    return ESP_OK;
}

esp_err_t windlass_relay_start(gpio_num_t up, gpio_num_t down)
{
    ESP_RETURN_ON_FALSE(GPIO_IS_VALID_OUTPUT_GPIO(up) && GPIO_IS_VALID_OUTPUT_GPIO(down) && up != down,
                        ESP_ERR_INVALID_ARG, TAG, "relay GPIOs must be distinct outputs");
    const gpio_config_t output_config = {
        .pin_bit_mask = (1ULL << up) | (1ULL << down),
        .mode = GPIO_MODE_OUTPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_set_level(up, 0), TAG, "set UP off");
    ESP_RETURN_ON_ERROR(gpio_set_level(down, 0), TAG, "set DOWN off");
    ESP_RETURN_ON_ERROR(gpio_config(&output_config), TAG, "configure relay GPIOs");

    up_gpio = up;
    down_gpio = down;
    portENTER_CRITICAL(&relay_lock);
    command.epoch = esp_random();
    portEXIT_CRITICAL(&relay_lock);
    const esp_timer_create_args_t timer_config = {
        .callback = expire_lease,
        .name = "windlass_lease",
        .skip_unhandled_events = true,
    };
    esp_timer_handle_t timer;
    ESP_RETURN_ON_ERROR(esp_timer_create(&timer_config, &timer), TAG, "create lease timer");

    esp_err_t err = esp_timer_start_periodic(timer, LEASE_CHECK_US);
    if (err != ESP_OK) {
        esp_timer_delete(timer);
        return err;
    }
    err = espos_event_subscribe(ESP_EVENT_ANY_ID, on_espos_event, NULL);
    if (err == ESP_OK) {
        err = espos_sk_put_handler_register(path, on_command, NULL);
        if (err != ESP_OK) {
            espos_event_unsubscribe(ESP_EVENT_ANY_ID, on_espos_event);
        }
    }
    if (err != ESP_OK) {
        esp_timer_stop(timer);
        esp_timer_delete(timer);
        return err;
    }

    portENTER_CRITICAL(&relay_lock);
    started = true;
    portEXIT_CRITICAL(&relay_lock);
    ESP_LOGI(TAG, "Windlass relay control configured on UP GPIO %d and DOWN GPIO %d", up, down);
    return ESP_OK;
}

void windlass_relay_publish(int64_t now_us)
{
    static int64_t publish_at_us;
    if (!started || now_us < publish_at_us) {
        return;
    }
    publish_at_us = now_us + STATUS_PERIOD_US;

    portENTER_CRITICAL(&relay_lock);
    const windlass_control_t snapshot = command;
    const int64_t clock_ms = esp_timer_get_time() / 1000;
    portEXIT_CRITICAL(&relay_lock);

    char json[128];
    snprintf(json, sizeof(json),
             "{\"direction\":\"%s\",\"epoch\":%" PRIu32 ",\"clockMs\":%" PRId64 "}",
             output_names[snapshot.output], snapshot.epoch, clock_ms);
    const espos_sk_pub_opts_t opts = { .flags = ESPOS_SK_PUB_LIVE };
    espos_sk_publish_json_opts(NULL, path, json, &opts);
}
