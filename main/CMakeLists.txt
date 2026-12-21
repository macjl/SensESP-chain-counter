idf_component_register(
    SRCS main.c chain_counter.c chain_n2k.cpp windlass_status.cpp
    PRIV_REQUIRES esp_driver_gpio esp_hw_support esp_timer espressif__cjson
                  espos_core espos_config espos_event espos_httpd espos_ota espos_sk espos_n2k nvs_flash)

if(IDF_TARGET STREQUAL "esp32")
    target_sources(${COMPONENT_LIB} PRIVATE windlass_control.c windlass_relay.c)
    target_add_binary_data(${COMPONENT_LIB} "web/windlass.html" TEXT)
    target_add_binary_data(${COMPONENT_LIB} "web/windlass.js" TEXT)
    espos_config_add_descriptor(config/windlass.json)
    set(up_gpio 23)
    set(down_gpio 25)
    set(hall_gpio 27)
    set(reset_gpio 26)
    set(n2k_enabled true)
    set(can_tx_gpio 19)
    set(can_rx_gpio 18)
else()
    set(up_gpio -1)
    set(down_gpio -1)
    set(hall_gpio -1)
    set(reset_gpio -1)
    set(n2k_enabled false)
    set(can_tx_gpio -1)
    set(can_rx_gpio -1)
endif()

configure_file(config/counter.json.in "${CMAKE_CURRENT_BINARY_DIR}/counter.json" @ONLY)
espos_config_add_descriptor("${CMAKE_CURRENT_BINARY_DIR}/counter.json")
