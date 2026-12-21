cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/espos/cmake/espos_project.cmake")

set(CHAIN_COUNTER_FLASH_MB "" CACHE STRING "Flash size override: 4, 8 or 16 MB")
if(NOT IDF_TARGET MATCHES "^(esp32|esp32c3)$")
    message(FATAL_ERROR "Select esp32 (HALMET) or esp32c3.")
endif()
if(CHAIN_COUNTER_FLASH_MB)
    set(flash_mb "${CHAIN_COUNTER_FLASH_MB}")
elseif(IDF_TARGET STREQUAL "esp32")
    set(flash_mb 8)
else()
    set(flash_mb 4)
endif()

espos_project_prologue(NAME "chain-counter"
                       PARTITIONS "${ESPOS_PARTITIONS_DIR}/${flash_mb}mb.csv"
                       COMPONENTS espos_n2k)
idf_build_set_property(DEPENDENCIES_LOCK "dependencies.lock.${IDF_TARGET}")
if(IDF_TARGET STREQUAL "esp32")
    idf_build_set_property(ESPOS_HTTPD_UI_DIR "${CMAKE_CURRENT_LIST_DIR}/ui/dist-gz")
endif()
project(chain_counter)
espos_project_ui_partition()
