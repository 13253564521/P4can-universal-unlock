#include "monitor.h"
#include "esp_app_desc.h"
#include "esp_flash.h"
#include "esp_log.h"
#include "esp_psram.h"
#include "esp_timer.h"
#include "esp_twai.h"
#include "esp_twai_onchip.h"
#include "freertos/FreeRTOS.h"
#include "hal/twai_hal.h"
#include "hal/twai_ll.h"

namespace {
// Same physical bus order and RX defaults as p4CanGpioDefaultsPure().
constexpr gpio_num_t rxPins[] = {GPIO_NUM_21, GPIO_NUM_23, GPIO_NUM_27};
static_assert(sizeof(rxPins) / sizeof(rxPins[0]) == busCount);
twai_node_handle_t nodes[busCount];
BusReport buses[busCount];
CanUsbQueue<512> capture;
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

bool receive(twai_node_handle_t node, const twai_rx_done_event_data_t *, void *context) {
    auto &bus = *static_cast<BusReport *>(context);
    CanUsbFrame frame{};
    twai_frame_t wire{};
    wire.buffer = frame.data;
    wire.buffer_len = sizeof(frame.data);
    const esp_err_t result = twai_node_receive_from_isr(node, &wire);
    portENTER_CRITICAL_ISR(&mux);
    if (result == ESP_OK && wire.header.dlc <= 8) {
        frame.timestampUs = esp_timer_get_time();
        frame.bus = static_cast<uint8_t>(&bus - buses);
        frame.id = wire.header.id;
        frame.flags = wire.header.ide | (wire.header.rtr << 1);
        frame.dlc = wire.header.dlc;
        ++bus.received;
        bus.latest = frame;
        capture.observe(frame);
    } else {
        ++bus.missed;
    }
    portEXIT_CRITICAL_ISR(&mux);
    return false;
}
}

extern "C" bool __real_twai_hal_read_rx_fifo(twai_hal_context_t *, twai_hal_frame_t *);
extern "C" bool __wrap_twai_hal_read_rx_fifo(twai_hal_context_t *hal, twai_hal_frame_t *frame) {
    const bool ok = __real_twai_hal_read_rx_fifo(hal, frame);
    if (!ok) {
        // On P4 the HAL releases the affected FIFO entry and returns false.
        const unsigned bus = hal->dev == TWAI_LL_GET_HW(0) ? 0 : hal->dev == TWAI_LL_GET_HW(1) ? 1 : 2;
        portENTER_CRITICAL_ISR(&mux);
        ++buses[bus].overruns;
        portEXIT_CRITICAL_ISR(&mux);
    }
    return ok;
}

BusReport busReport(unsigned bus) {
    portENTER_CRITICAL(&mux);
    BusReport report = buses[bus];
    portEXIT_CRITICAL(&mux);
    ESP_ERROR_CHECK(twai_node_get_info(nodes[bus], &report.status, &report.record));
    return report;
}

CaptureReport captureReport() {
    portENTER_CRITICAL(&mux);
    CaptureReport result{capture.session, capture.seen, capture.queued, capture.dropped, capture.count, capture.active};
    portEXIT_CRITICAL(&mux);
    return result;
}

bool startCapture() {
    portENTER_CRITICAL(&mux);
    const bool ready = !capture.active && !capture.count;
    if (ready) capture.start();
    portEXIT_CRITICAL(&mux);
    return ready;
}

void stopCapture() {
    portENTER_CRITICAL(&mux);
    capture.active = false;
    portEXIT_CRITICAL(&mux);
}

bool nextFrame(CanUsbFrame &frame) {
    portENTER_CRITICAL(&mux);
    bool result = capture.pop(frame);
    portEXIT_CRITICAL(&mux);
    return result;
}

extern "C" void app_main() {
    uint32_t flashBytes = 0;
    ESP_ERROR_CHECK(esp_flash_get_physical_size(nullptr, &flashBytes));
    for (unsigned i = 0; i < busCount; ++i) {
        buses[i].rxPin = rxPins[i];
        twai_onchip_node_config_t cfg{};
        cfg.io_cfg.rx = rxPins[i];
        cfg.io_cfg.tx = cfg.io_cfg.bus_off_indicator = cfg.io_cfg.quanta_clk_out = GPIO_NUM_NC;
        cfg.flags.enable_listen_only = true;
        cfg.bit_timing.bitrate = 500000;
        cfg.tx_queue_depth = 1;  // IDF 5.5 creates its internal queue even in listen-only mode.
        ESP_ERROR_CHECK(twai_new_node_onchip(&cfg, &nodes[i]));
        twai_event_callbacks_t callbacks{};
        callbacks.on_rx_done = receive;
        ESP_ERROR_CHECK(twai_node_register_event_callbacks(nodes[i], &callbacks, &buses[i]));
        ESP_ERROR_CHECK(twai_node_enable(nodes[i]));
    }
    printf("P4CAN NANO READY version=%s flash=%lu psram=%zu controllers=3 mode=LISTEN_ONLY tx=none\n",
           esp_app_get_description()->version, (unsigned long)flashBytes, esp_psram_get_size());
    fflush(stdout);
    // After the boot banner, UART0 belongs to the line-oriented logger.
    esp_log_level_set("*", ESP_LOG_NONE);
    startDashboard();
    runConsole();
}
