#include "monitor.h"
#include <inttypes.h>
#include "driver/uart.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {
constexpr uart_port_t uart = UART_NUM_0;

void send(const char *line) {
    uart_write_bytes(uart, line, strlen(line));
}

void hello() {
    char line[96];
    snprintf(line, sizeof(line), "@HELLO,2,%s\n", esp_app_get_description()->version);
    send(line);
}

void controllers(uint32_t session, const BusReport (&b)[busCount]) {
    char line[144];
    snprintf(line, sizeof(line), "@CTRL,%" PRIu32 ",1,1,%" PRIu32 ",%" PRIu32
             ",2,%" PRIu32 ",%" PRIu32 ",3,%" PRIu32 ",%" PRIu32 "\n",
             session, b[0].missed, b[0].overruns, b[1].missed, b[1].overruns, b[2].missed, b[2].overruns);
    send(line);
}

void report(const char *tag) {
    const auto stats = captureReport();
    const BusReport buses[] = {busReport(0), busReport(1), busReport(2)};
    controllers(stats.session, buses);
    char line[160];
    snprintf(line, sizeof(line), "@%s,%" PRIu32 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%zu\n",
             tag, stats.session, stats.seen, stats.queued, stats.dropped, stats.pending);
    send(line);
}

void diagnostics() {
    char line[160];
    for (unsigned i = 0; i < busCount; ++i) {
        auto b = busReport(i);
        snprintf(line, sizeof(line), "@DIAG,%u,%d,LISTEN_ONLY,%" PRIu64 ",%u,%u,%u,%" PRIu32 ",%" PRIu32 ",%" PRIu32 "\n",
                 i + 1, b.rxPin, b.received, (unsigned)b.status.state, b.status.tx_error_count,
                 b.status.rx_error_count, b.record.bus_err_num, b.missed, b.overruns);
        send(line);
    }
}

class Console {
    char command[64]{};
    size_t used = 0;
    bool invalid = false, stopping = false;
    int64_t nextStatus = 0;

    void handle() {
        if (invalid) {
            send("@ERROR,command_too_long\n");
        } else if (!strcmp(command, "LOGGER HELLO")) {
            hello();
        } else if (!strcmp(command, "LOGGER START ACTIVE")) {
            send("@ERROR,listen_only\n");
        } else if (!strcmp(command, "LOGGER START PASSIVE")) {
            // Snapshot driver loss before opening capture so early losses can be measured.
            const BusReport baseline[] = {busReport(0), busReport(1), busReport(2)};
            if (stopping || !startCapture()) {
                send("@ERROR,session_busy\n");
            } else {
                char line[64];
                const uint32_t session = captureReport().session;
                snprintf(line, sizeof(line), "@START,%" PRIu32 ",PASSIVE\n", session);
                send(line);
                controllers(session, baseline);
                nextStatus = esp_timer_get_time() + 1000000;
            }
        } else if (!strcmp(command, "LOGGER STOP")) {
            stopCapture();
            stopping = true;
        } else if (!strcmp(command, "LOGGER STATUS")) {
            report("STAT");
        } else if (!strcmp(command, "LOGGER DIAG")) {
            diagnostics();
        } else if (!strcmp(command, "LOGGER WEB")) {
            send(dashboardState());
        } else {
            send("@ERROR,unknown_command\n");
        }
    }

public:
    void poll() {
        uint8_t input[64];
        int count = uart_read_bytes(uart, input, sizeof(input), 0);
        for (int i = 0; i < count; ++i) {
            const char c = input[i];
            if (c == '\r') continue;
            if (c == '\n') {
                command[used] = 0;
                handle();
                invalid = false;
                used = 0;
            } else if (c && used < sizeof(command) - 1) {
                command[used++] = c;
            } else {
                invalid = true;
            }
        }
        CanUsbFrame frame;
        char line[144];
        for (int i = 0; i < 16 && nextFrame(frame); ++i) {
            const size_t n = canUsbFormatFrame(line, sizeof(line), frame);
            uart_write_bytes(uart, line, n);
        }
        auto stats = captureReport();
        if (stopping && !stats.pending) {
            report("STOP");
            stopping = false;
        } else if (stats.active && esp_timer_get_time() >= nextStatus) {
            report("STAT");
            nextStatus = esp_timer_get_time() + 1000000;
        }
    }
};
}

void runConsole() {
    ESP_ERROR_CHECK(uart_driver_install(uart, 1024, 2048, 0, nullptr, 0));
    hello();
    Console console;
    for (;;) {
        console.poll();
        vTaskDelay(1);
    }
}
