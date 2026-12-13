#pragma once
#include <stddef.h>
#include "can_error_journal_pure.h"

namespace NanoDiag {
constexpr unsigned FAULTS = 4;
struct Sample {
  uint32_t ageUs, state, tec, rec, txFailed, missed, overrun, busErrors, arbLost;
};
struct Fault {
  uint64_t atUs;
  uint32_t bootId, seq, triggerBus, reasonMask, alerts, validMask;
  Sample buses[CanDiag::BUS_COUNT];
};
// Preserve one observation across warm resets without writing flash with
// TWAI running. Validate ordinary RAM copies, excluding trailing padding.
struct Retained { Fault fault; uint32_t check, tag; };
#ifdef RTC_NOINIT_ATTR
RTC_NOINIT_ATTR
#endif
static Retained retained;
constexpr uint32_t RETAINED_TAG = 0x34444631u;
static uint32_t checksum(const Fault &f) {
  const auto *p = reinterpret_cast<const unsigned char *>(&f);
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < offsetof(Fault, buses) + sizeof(f.buses); ++i)
    hash = (hash ^ p[i]) * 16777619u;
  return hash;
}
struct Ring {
  Fault slots[FAULTS];
  uint32_t lastSeq[CanDiag::BUS_COUNT], total, bootId;
  unsigned next, count;
};
static Ring ring;

// Called under the existing journal lock, only for status/alert observations.
// Copy cached counters, never driver calls, frame contents, allocation or flash.
static inline void capture(const CanDiag::Journal &journal, uint8_t bus) {
  const auto &origin = journal.bus(bus);
  const auto &e = origin.latestError;
  if (!origin.hasLatestError || ring.lastSeq[bus] == e.seq) return;
  ring.lastSeq[bus] = e.seq;
  Fault &f = ring.slots[ring.next];
  f.atUs = e.observedUs;
  f.bootId = ring.bootId;
  f.seq = e.seq;
  f.triggerBus = bus + 1;
  f.reasonMask = e.reasonMask;
  f.alerts = e.alerts;
  f.validMask = 0;
  for (unsigned i = 0; i < CanDiag::BUS_COUNT; ++i) {
    const auto &b = journal.bus(i);
    if (!b.hasStatus) continue;
    f.validMask |= 1u << i;
    const auto &s = b.latestStatus;
    f.buses[i] = {CanDiag::saturatedAge(f.atUs, b.latestStatusUs), s.state, s.tec,
                   s.rec, s.txFailed, s.missed, s.overrun, s.busErrors, s.arbLost};
  }
  if (!ring.count) {
    retained.fault = f;
    retained.check = checksum(f);
    __atomic_store_n(&retained.tag, RETAINED_TAG, __ATOMIC_RELEASE);
  }
  ring.total = CanDiag::increment(ring.total);
  ring.next = (ring.next + 1) % FAULTS;
  if (ring.count < FAULTS) ++ring.count;
}
} // namespace NanoDiag
