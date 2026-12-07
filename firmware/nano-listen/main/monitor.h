#pragma once

#include "can_usb_logger_pure.h"
#include "esp_twai_types.h"

constexpr unsigned busCount = 3;
struct BusReport {
    int rxPin;
    uint64_t received;
    uint32_t missed, overruns;
    twai_node_status_t status;
    twai_node_record_t record;
    CanUsbFrame latest;
};

struct CaptureReport {
    uint32_t session;
    uint64_t seen, queued, dropped;
    size_t pending;
    bool active;
};

BusReport busReport(unsigned bus);
CaptureReport captureReport();
bool startCapture();
void stopCapture();
bool nextFrame(CanUsbFrame &frame);
void runConsole();
void startDashboard();
const char *dashboardState();
