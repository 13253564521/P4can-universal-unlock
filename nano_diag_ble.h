#pragma once

// NANO, Arduino-ESP32 3.3.12 / NimBLE. Static definitions survive BLE OFF/ON.
// Service a7d0d100-1a6b-47a1-9587-728ba9604f1e, pages a7d0d200 .. a7d0d206.
namespace NanoDiag {
static ble_uuid128_t serviceId = BLE_UUID128_INIT(
    0x1e,0x4f,0x60,0xa9,0x8b,0x72,0x87,0x95,0xa1,0x47,0x6b,0x1a,0x00,0xd1,0xd0,0xa7);
static bool bleReady;
static unsigned peer = BLE_HS_CONN_HANDLE_NONE;
static bool accepting;
static bool frozen; // Only used by the NimBLE host task.
static unsigned reader() { return __atomic_load_n(&peer, __ATOMIC_ACQUIRE); }

static int bleRead(uint16_t conn, uint16_t, ble_gatt_access_ctxt *ctx, void *arg) {
  if (ctx->op != BLE_GATT_ACCESS_OP_READ_CHR || conn == BLE_HS_CONN_HANDLE_NONE ||
      conn != reader()) return BLE_ATT_ERR_READ_NOT_PERMITTED;
  static Report report;
  static char value[513];
  const unsigned index = unsigned(uintptr_t(arg));
  // Reading page zero starts a consistent series. ATT Read Blob continuations
  // use the original snapshot. NimBLE applies the offset to the full value.
  if (!frozen || (!index && !ctx->offset)) {
    copyReport(report);
    frozen = true;
  }
  if (!page(report, index, value, sizeof(value))) return BLE_ATT_ERR_UNLIKELY;
  return os_mbuf_append(ctx->om, value, strlen(value)) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
}

static bool bondRoom(uint16_t conn) {
  // Never evict a paired button to pair a new diagnostic reader.
  ble_addr_t peers[CONFIG_BT_NIMBLE_MAX_BONDS];
  int n = 0;
  if (ble_store_util_bonded_peers(peers, &n, CONFIG_BT_NIMBLE_MAX_BONDS)) return false;
  if (n < CONFIG_BT_NIMBLE_MAX_BONDS) return true;
  ble_gap_conn_desc d;
  if (ble_gap_conn_find(conn, &d)) return false;
  for (int i = 0; i < n; ++i)
    if (!ble_addr_cmp(&peers[i], &d.peer_id_addr)) return true;
  return false;
}
static int bleEvent(ble_gap_event *e, void *) {
  if (e->type == BLE_GAP_EVENT_CONNECT && !e->connect.status) {
    const uint16_t conn = e->connect.conn_handle;
    if (!__atomic_load_n(&accepting, __ATOMIC_ACQUIRE) ||
        reader() != BLE_HS_CONN_HANDLE_NONE || !bondRoom(conn)) {
      ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
      return 0;
    }
    frozen = false;
    __atomic_store_n(&peer, conn, __ATOMIC_RELEASE);
    if (!__atomic_load_n(&accepting, __ATOMIC_ACQUIRE))
      ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
  } else if (e->type == BLE_GAP_EVENT_DISCONNECT && reader() == e->disconnect.conn.conn_handle) {
    __atomic_store_n(&peer, BLE_HS_CONN_HANDLE_NONE, __ATOMIC_RELEASE);
  } else if (e->type == BLE_GAP_EVENT_REPEAT_PAIRING) {
    return BLE_GAP_REPEAT_PAIRING_IGNORE;
  }
  return 0;
}

// All lifecycle calls are serialized by the existing mapper task.
static bool bleBegin() {
  static ble_uuid128_t ids[PAGE_COUNT];
  static ble_gatt_chr_def chars[PAGE_COUNT + 1] = {};
  static ble_gatt_svc_def services[2] = {};
  BLEServer *server = BLEDevice::createServer();
  if (!server) return false;
  for (unsigned i = 0; i < PAGE_COUNT; ++i) {
    ids[i] = serviceId;
    ids[i].value[13] = 0xd2;
    ids[i].value[12] = uint8_t(i);
    chars[i].uuid = &ids[i].u;
    chars[i].access_cb = bleRead;
    chars[i].arg = reinterpret_cast<void *>(uintptr_t(i));
    chars[i].flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC;
  }
  services[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
  services[0].uuid = &serviceId.u;
  services[0].characteristics = chars;
  if (ble_gatts_count_cfg(services) || ble_gatts_add_svcs(services)) return false;
  server->start();
  bleReady = server->isStarted();
  return bleReady;
}
static void blePause(unsigned activeClients) {
  if (!bleReady) return;
  __atomic_store_n(&accepting, false, __ATOMIC_RELEASE);
  if (ble_gap_adv_active()) ble_gap_adv_stop();
  const unsigned conn = reader();
  if (activeClients + 1 >= CONFIG_BT_NIMBLE_MAX_CONNECTIONS && conn != BLE_HS_CONN_HANDLE_NONE) {
    // Termination completes asynchronously. Yield only the BLE task, and only
    // when this reader owns the slot needed by an existing client or shutdown.
    ble_gap_terminate(uint16_t(conn), BLE_ERR_REM_USER_CONN_TERM);
    for (unsigned i = 0; i < 12 && reader() == conn; ++i) vTaskDelay(pdMS_TO_TICKS(10));
  }
}
static void blePoll(unsigned activeClients) {
  if (!bleReady || activeClients >= CONFIG_BT_NIMBLE_MAX_CONNECTIONS ||
      reader() != BLE_HS_CONN_HANDLE_NONE || ble_gap_adv_active()) return;
  static const uint8_t name[] = "P4-DIAG";
  ble_hs_adv_fields ad = {};
  ad.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
  ad.uuids128 = &serviceId;
  ad.num_uuids128 = 1;
  ad.uuids128_is_complete = 1;
  ad.name = name;
  ad.name_len = sizeof(name) - 1;
  ad.name_is_complete = 1;
  uint8_t type = 0;
  if (ble_hs_id_infer_auto(0, &type) || ble_gap_adv_set_fields(&ad)) return;
  ble_gap_adv_params p = {};
  p.conn_mode = BLE_GAP_CONN_MODE_UND;
  p.disc_mode = BLE_GAP_DISC_MODE_GEN;
  p.itvl_min = 800;
  p.itvl_max = 960;
  __atomic_store_n(&accepting, true, __ATOMIC_RELEASE);
  ble_gap_adv_start(type, nullptr, BLE_HS_FOREVER, &p, bleEvent, nullptr);
}
static void bleEnd() {
  blePause(CONFIG_BT_NIMBLE_MAX_CONNECTIONS);
  bleReady = false;
  __atomic_store_n(&peer, BLE_HS_CONN_HANDLE_NONE, __ATOMIC_RELEASE);
}
} // namespace NanoDiag
