idf_component_register(SRCS "monitor.cpp" "console.cpp" "dashboard.cpp"
    INCLUDE_DIRS "." "../../.."
    EMBED_TXTFILES "dashboard.html"
    PRIV_REQUIRES esp_app_format esp_driver_twai esp_driver_uart esp_psram esp_timer spi_flash hal
                  esp_wifi esp_http_server esp_netif esp_event nvs_flash)
# IDF 5.5 does not publish FIFO overruns through twai_node_get_info.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=twai_hal_read_rx_fifo")
