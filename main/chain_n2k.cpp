/* SPDX-License-Identifier: Apache-2.0 */
#include "chain_n2k.h"

#include "esp_log.h"
#include "espos_n2k/node.h"
#include "espos_n2k/twai_receiver.h"
#include "espos_n2k/twai_transmitter.h"
#include "espos_n2k_api.h"

#include "windlass_status.h"

namespace {
constexpr char tag[] = "chain_n2k";
constexpr unsigned long transmit_pgns[] = { windlass_status_pgn, 0 };
constexpr espos_n2k::NodeConfig identity{
    .device_class = 80,       // Instrumentation
    .device_function = 170,   // General Sensor Box
    .model_id = "Chain Counter",
    .load_equivalency = 0xff, // Board-specific load is unavailable to this firmware.
    .transmit_pgns = transmit_pgns,
};

espos_n2k::Node *node;
uint8_t windlass_id;
}

esp_err_t chain_n2k_start(int tx_gpio, int rx_gpio, uint8_t id)
{
    static espos_n2k::TwaiReceiver rx({
        .tx_pin = static_cast<gpio_num_t>(tx_gpio),
        .rx_pin = static_cast<gpio_num_t>(rx_gpio),
    });
    static espos_n2k::TwaiTransmitter tx;

    rx.start();
    if (!rx.bus_running()) {
        return ESP_FAIL;
    }
    tx.start();
    static espos_n2k::Node windlass(&rx, &tx, identity);
    const esp_err_t err = windlass.start();
    if (err != ESP_OK) {
        tx.stop();
        rx.stop();
        return err;
    }
    node = &windlass;
    windlass_id = id;
    ESP_ERROR_CHECK_WITHOUT_ABORT(espos_n2k_api_register(&rx));
    ESP_LOGI(tag, "NMEA 2000 started on GPIO %d TX / %d RX, windlass %u", tx_gpio, rx_gpio, id);
    return ESP_OK;
}

void chain_n2k_update(const chain_counter_t *counter, int64_t now_us)
{
    static int64_t publish_at_us;
    static double last_length_m;
    static chain_motion_t last_motion;

    if (!node || !node->on_bus()) {
        publish_at_us = 0;
        return;
    }
    const chain_motion_t motion = chain_counter_motion(counter, now_us);
    const bool reset_while_stopped = motion == CHAIN_STOPPED && counter->length_m != last_length_m;
    if (now_us < publish_at_us && motion == last_motion && !reset_while_stopped) {
        return;
    }
    node->send(windlass_status(windlass_id, counter->length_m, motion));
    last_length_m = counter->length_m;
    last_motion = motion;
    publish_at_us = now_us + (motion == CHAIN_STOPPED ? 5000000 : 500000);
}
