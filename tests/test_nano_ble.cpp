// NANO diagnostic GATT contract. No controller, phone or vehicle required.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdint>
namespace NanoDiag {
constexpr unsigned PAGE_COUNT = 7;
struct Report { int generation; };
static int generation;
void copyReport(Report &r) { r.generation = ++generation; }
bool page(const Report &r, unsigned i, char *b, size_t n) {
  snprintf(b,n,"%d.%u",r.generation,i);
  return true;
}
}
enum { BLE_HS_CONN_HANDLE_NONE=65535, BLE_GAP_EVENT_CONNECT=1, BLE_GAP_EVENT_DISCONNECT,
  BLE_GAP_EVENT_REPEAT_PAIRING, BLE_GAP_REPEAT_PAIRING_IGNORE, BLE_GATT_ACCESS_OP_READ_CHR,
  BLE_ATT_ERR_READ_NOT_PERMITTED, BLE_ATT_ERR_INSUFFICIENT_RES, BLE_ATT_ERR_UNLIKELY,
  BLE_GATT_SVC_TYPE_PRIMARY, BLE_GATT_CHR_F_READ=1, BLE_GATT_CHR_F_READ_ENC=2,
  BLE_ERR_REM_USER_CONN_TERM, BLE_GAP_CONN_MODE_UND, BLE_GAP_DISC_MODE_GEN,
  BLE_HS_ADV_F_DISC_GEN, BLE_HS_ADV_F_BREDR_UNSUP, BLE_HS_FOREVER,
  CONFIG_BT_NIMBLE_MAX_BONDS=3, CONFIG_BT_NIMBLE_MAX_CONNECTIONS=3 };
using ble_addr_t = int;
struct ble_gap_conn_desc { int peer_id_addr; uint16_t conn_handle; };
struct ble_gap_event {
  int type;
  struct { int status; uint16_t conn_handle; } connect;
  struct { ble_gap_conn_desc conn; } disconnect;
};
struct ble_uuid_t { int type; };
struct ble_uuid128_t { ble_uuid_t u; uint8_t value[16]; };
#define BLE_UUID128_INIT(...) {{128},{__VA_ARGS__}}
struct ble_gatt_access_ctxt { int op; char *om; int offset; };
struct ble_gatt_chr_def {
  const ble_uuid_t *uuid;
  int (*access_cb)(uint16_t,uint16_t,ble_gatt_access_ctxt*,void*);
  void *arg; int flags;
};
struct ble_gatt_svc_def { int type; const ble_uuid_t *uuid; ble_gatt_chr_def *characteristics; };
struct ble_hs_adv_fields {
  unsigned flags, num_uuids128, uuids128_is_complete, name_len, name_is_complete;
  const ble_uuid128_t *uuids128;
  const uint8_t *name;
};
struct ble_gap_adv_params { int conn_mode,disc_mode,itvl_min,itvl_max; };
struct BLEServer { void start() {} bool isStarted() {return true;} };
struct BLEDevice { static BLEServer *createServer(){static BLEServer s;return &s;} };
static ble_gatt_chr_def *chars;
static bool advertising;
static int terminated=-1, bonds=0, who=1;
int ble_gatts_count_cfg(ble_gatt_svc_def*) {return 0;}
int ble_gatts_add_svcs(ble_gatt_svc_def *s) {chars=s->characteristics;return 0;}
int ble_hs_id_infer_auto(int,uint8_t*) {return 0;}
int ble_gap_adv_set_fields(ble_hs_adv_fields*) {return 0;}
int ble_gap_adv_active() {return advertising;}
int ble_gap_adv_stop() {advertising=false;return 0;}
int ble_gap_adv_start(int,void*,int,ble_gap_adv_params*,int (*)(ble_gap_event*,void*),void*) {
  assert(!advertising); advertising=true;return 0;
}
int ble_gap_conn_find(uint16_t id,ble_gap_conn_desc *d) {*d={who,id};return 0;}
int ble_store_util_bonded_peers(int *p,int *n,int max) {
  *n=bonds; for(int i=0;i<max;i++) p[i]=i+1; return 0;
}
int ble_addr_cmp(int *a,int *b) {return *a-*b;}
int ble_gap_terminate(int id,int) {terminated=id;return 0;}
int os_mbuf_append(char *p,const void *s,size_t len) {memcpy(p,s,len);p[len]=0;return 0;}
#define pdMS_TO_TICKS(x) (x)
void vTaskDelay(unsigned);
#include "nano_diag_ble.h"
static unsigned waited;
void vTaskDelay(unsigned ms) {
  waited+=ms;
  ble_gap_event e={};
  e.type=BLE_GAP_EVENT_DISCONNECT;
  e.disconnect.conn.conn_handle=uint16_t(terminated);
  NanoDiag::bleEvent(&e,nullptr);
}
int main() {
  using namespace NanoDiag;
  assert(bleBegin());
  blePoll(3);
  assert(!advertising);
  blePoll(0);
  assert(advertising);
  advertising=false;
  ble_gap_event e={};
  e.type=BLE_GAP_EVENT_CONNECT; e.connect.conn_handle=7;
  bleEvent(&e,nullptr);
  char text[513]={};
  ble_gatt_access_ctxt c={BLE_GATT_ACCESS_OP_READ_CHR,text,0};
  for (unsigned i=0;i<PAGE_COUNT;i++) {
    auto &a=chars[i];
    assert(a.flags==(BLE_GATT_CHR_F_READ|BLE_GATT_CHR_F_READ_ENC));
    assert(a.access_cb(7,0,&c,a.arg)==0);
    assert(text[0]=='1' && text[2]==char('0'+i));
    assert(a.access_cb(8,0,&c,a.arg)!=0);
  }
  assert(!chars[PAGE_COUNT].uuid);
  c.offset=22;
  assert(!chars[0].access_cb(7,0,&c,chars[0].arg) && generation==1);
  c.op=100;
  assert(chars[0].access_cb(7,0,&c,chars[0].arg)!=0);
  blePoll(1);
  assert(!advertising && terminated==-1);
  blePause(2);
  assert(terminated==7 && waited>0 && waited<=120 && reader()==BLE_HS_CONN_HANDLE_NONE);
  e.type=BLE_GAP_EVENT_DISCONNECT; e.disconnect.conn.conn_handle=7; bleEvent(&e,nullptr);
  blePoll(1); assert(advertising);
  advertising=false;
  bonds=3; who=99;
  e.type=BLE_GAP_EVENT_CONNECT; e.connect.conn_handle=9; bleEvent(&e,nullptr);
  assert(terminated==9);
  bleEnd();
  blePoll(0); assert(!advertising);
  assert(bleBegin());
  blePoll(0); assert(advertising);
  who=1; advertising=false;
  e.connect.conn_handle=10; bleEvent(&e,nullptr);
  assert(reader()==10);
  bleEnd(); assert(reader()==BLE_HS_CONN_HANDLE_NONE);
}
