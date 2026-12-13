#pragma once
#include <stdarg.h>
#include <stdio.h>
#include "can_error_journal.h"

namespace NanoDiag {
constexpr unsigned BOOTS = 8;
constexpr unsigned PAGE_COUNT = 3 + FAULTS;
struct Boot { uint32_t id, reason; };
struct History { uint32_t count; Boot entries[BOOTS]; };
struct Saved { History history; Fault previous; };
struct Report : Saved {
  Fault faults[FAULTS];
  unsigned count, total;
  bool bootSaved, historyInvalid, firstRetained;
};
static Saved saved;
static bool bootSaved, historyInvalid;

// The only diagnostic NVS write is in setup, before any TWAI driver starts.
// Do not recover a retained sample from another boot, a cold start or a wipe.
static void begin(uint32_t bootId, uint32_t reason, bool storageOk) {
  ring = {};
  ring.bootId = bootId;
  bootSaved = historyInvalid = false;
  saved = {};
  Preferences p;
  const bool opened = storageOk && p.begin("p4CanDiag", false);
  auto &h = saved.history;
  if (opened && p.isKey("boots_v1")) {
    if (p.getBytesLength("boots_v1") != sizeof(saved) ||
        p.getBytes("boots_v1", &saved, sizeof(saved)) != sizeof(saved) ||
        h.count > BOOTS || saved.previous.triggerBus > CanDiag::BUS_COUNT ||
        saved.previous.validMask > 7) {
      saved = {};
      historyInvalid = true;
    }
  }
  if (reason != ESP_RST_POWERON && h.count && __atomic_load_n(&retained.tag, __ATOMIC_ACQUIRE) == RETAINED_TAG) {
    const Fault f = retained.fault;
    if (f.bootId == h.entries[0].id && f.triggerBus && f.triggerBus <= CanDiag::BUS_COUNT &&
        f.validMask <= 7 && retained.check == checksum(f)) saved.previous = f;
    else historyInvalid = true;
  }
  __atomic_store_n(&retained.tag, 0u, __ATOMIC_RELEASE);
  if (h.count < BOOTS) ++h.count;
  memmove(h.entries + 1, h.entries, (h.count - 1) * sizeof(Boot));
  h.entries[0] = {bootId, reason};
  if (opened) {
    bootSaved = P4_CAN_DIAG_NVS_WRITE(9, p.putBytes("boots_v1", &saved, sizeof(saved))) == sizeof(saved);
    p.end();
  }
}

static void copyReport(Report &out) {
  out.history = saved.history;
  out.previous = saved.previous;
  out.bootSaved = bootSaved;
  out.historyInvalid = historyInvalid;
  portENTER_CRITICAL(&CanDiagRuntime::mux);
  out.firstRetained = ring.count != 0;
  out.count = ring.count;
  out.total = ring.total;
  for (unsigned i = 0; i < ring.count; ++i)
    out.faults[i] = ring.slots[(ring.next + FAULTS - 1 - i) % FAULTS];
  portEXIT_CRITICAL(&CanDiagRuntime::mux);
}

// Numeric esp_reset_reason_t from the pinned ESP-IDF 5.5.5. Retain unknown codes.
static const char *resetName(uint32_t code) {
  static const char *const names[] = {
    "UNKNOWN","POWERON","EXT","SW","PANIC","INT_WDT","TASK_WDT","WDT",
    "DEEPSLEEP","BROWNOUT","SDIO","USB","JTAG","EFUSE","PWR_GLITCH","CPU_LOCKUP"
  };
  return code < sizeof(names)/sizeof(names[0]) ? names[code] : names[0];
}
static const char *booleanText(bool v) { return v ? "true" : "false"; }

// The same bounded JSON pages are used by both HTTP and encrypted GATT reads.
static bool page(const Report &r, unsigned index, char *buf, size_t capacity) {
  if (!capacity || index >= PAGE_COUNT) return false;
  size_t used = 0;
  auto add = [&](const char *fmt, ...) {
    if (used >= capacity) return;
    va_list args;
    va_start(args, fmt);
    const int n = vsnprintf(buf + used, capacity - used, fmt, args);
    va_end(args);
    used = n < 0 ? capacity : used + size_t(n);
  };
  if (index == 0) {
    add("{\"version\":1,\"order\":\"newestFirst\",\"bootSaved\":%s,\"historyInvalid\":%s,"
        "\"firstFaultRetained\":%s,\"totalFaults\":%u,\"faultCount\":%u,"
        "\"bootPage\":1,\"faultPages\":[2,3,4,5],\"previousFirstFaultPage\":6,"
        "\"busOrder\":[1,2,3],\"busFields\":[\"ageUs\",\"state\",\"tec\",\"rec\","
        "\"txFailed\",\"missed\",\"overrun\",\"busErrors\",\"arbLost\"]}",
        booleanText(r.bootSaved), booleanText(r.historyInvalid), booleanText(r.firstRetained),
        r.total, r.count);
  } else if (index == 1) {
    add("[");
    for (unsigned i = 0; i < r.history.count; ++i) {
      const auto &b = r.history.entries[i];
      add("%s{\"id\":%u,\"reason\":%u,\"name\":\"%s\"}", i ? "," : "",
          unsigned(b.id), unsigned(b.reason), resetName(b.reason));
    }
    add("]");
  } else if (index == PAGE_COUNT - 1 ? !r.previous.triggerBus : index - 2 >= r.count) {
    add("null");
  } else {
    const auto &f = index == PAGE_COUNT - 1 ? r.previous : r.faults[index - 2];
    add("{\"bootId\":%u,\"event\":%u,\"atUs\":%llu,\"triggerBus\":%u,"
        "\"reasonMask\":%u,\"alerts\":%u,\"buses\":[",
        unsigned(f.bootId), unsigned(f.seq), (unsigned long long)f.atUs, unsigned(f.triggerBus),
        unsigned(f.reasonMask), unsigned(f.alerts));
    for (unsigned i = 0; i < CanDiag::BUS_COUNT; ++i) {
      if (i) add(",");
      if (!(f.validMask & (1u << i))) { add("null"); continue; }
      const auto &s = f.buses[i];
      add("[%u,%u,%u,%u,%u,%u,%u,%u,%u]", unsigned(s.ageUs), unsigned(s.state),
          unsigned(s.tec), unsigned(s.rec), unsigned(s.txFailed), unsigned(s.missed),
          unsigned(s.overrun), unsigned(s.busErrors), unsigned(s.arbLost));
    }
    add("]}");
  }
  return used < capacity && used <= 512;
}
} // namespace NanoDiag
