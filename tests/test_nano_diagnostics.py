"""Exercise the NANO-only diagnostic path with the real journal and a fake NVS."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_can_error_journal_runtime_host import ARDUINO, TWAI

ROOT = Path(__file__).resolve().parents[1]
SOURCE = r'''
#include <cassert>
#include <cstring>
#include <cstdio>
#include <map>
#include <string>
#include "can_error_journal.h"
thread_local unsigned lockDepth = 0;
void beforeDiagLock() {}
static int64_t clockUs = 0;
int64_t esp_timer_get_time() { return ++clockUs; }
static std::map<std::string, std::string> nvs;
static int writes;
static bool fail;
struct String: std::string {
  using std::string::string;
  using std::string::operator=;
  bool reserve(size_t n) { std::string::reserve(n); return true; }
};
struct Server {
  void sendHeader(const char *,const char *) {}
  void send(int status, const char *mime, const String &s) {
    assert(status==200 && std::string(mime)=="application/json");
    puts(s.c_str());
  }
} server;
struct Preferences {
  bool begin(const char *name, bool) {
    assert(!lockDepth && (std::string(name)=="p4CanDiag" || std::string(name)=="wifiap")); return true;
  }
  String getString(const char *k, const char *v) { return nvs.count(k) ? nvs.at(k).c_str() : v; }
  size_t putString(const char *k,const String &s) {
    nvs[k]=s; return s.size();
  }
  bool isKey(const char *key) { return nvs.count(key); }
  size_t getBytesLength(const char *key) { return nvs[key].size(); }
  size_t getBytes(const char *key, void *buf, size_t n) {
    assert(!lockDepth && nvs.at(key).size() == n);
    memcpy(buf,nvs.at(key).data(),n); return n;
  }
  size_t putBytes(const char *key, const void *buf, size_t n) {
    assert(!lockDepth); ++writes;
    if (fail) return 0;
    nvs[key] = std::string((const char*)buf,n); return n;
  }
  void end() {}
};
#define P4_CAN_DIAG_NVS_WRITE(source, expression) (expression)
constexpr unsigned ESP_RST_POWERON = 1;
#include "nano_diagnostics.h"
using namespace NanoDiag;
#define P4CAN_SERIAL_PRINTLN(...)
#define P4CAN_SERIAL_PRINTF(...)
#define vTaskDelay(...)
static constexpr int P4_NET_AP_FAILED=2, p4NetworkPhase=P4_NET_AP_FAILED;
bool p4NetworkBeginWifi() { return true; }
bool p4NetworkStartAp(const char *s,const char *) { return std::string(s)!="fail"; }
#include "web_fixture.h"
static void dump(const Report &r) {
  char buf[513];
  for (uint8_t i=0; i<PAGE_COUNT; ++i) {
    assert(page(r,i,buf,sizeof(buf)));
    assert(strlen(buf)<=512);
    puts(buf);
  }
  assert(!page(r,PAGE_COUNT,buf,sizeof(buf)));
  assert(!page(r,0,buf,3));
}
int main() {
  nvs["ssid"]="old"; nvs["pass"]="12345678";
  String ssid, pass;
  wifiApLoadConfig(ssid,pass);
  assert(ssid=="P4-3CAN-TESLA" && pass=="fixture-ap-only");
  assert(wifiApPersistConfig("edited","ap-edited"));
  wifiApLoadConfig(ssid,pass);
  assert(ssid=="edited" && pass=="ap-edited" && nvs.at("ssid")=="old");
  assert(wifiApActivate("fail","abcdefghi",true));
  assert(wifiApActiveSsid=="P4-3CAN-TESLA" && wifiApActivePassword=="fixture-ap-only");
  wifiApLoadConfig(ssid,pass);
  assert(ssid=="edited" && pass=="ap-edited");
  canDiagInit(10);
  for (unsigned i=1; i<=10; ++i) begin(i, i==10 ? 9 : 1, true);
  assert(writes==10);
  CanDiag::Status s={};
  s.state = CanDiag::STATE_RUNNING;
  canDiagObserveStatus(0,s,0);
  canDiagObserveAlerts(0,TWAI_ALERT_TX_SUCCESS | TWAI_ALERT_ARB_LOST);
  Report before{};
  copyReport(before);
  assert(writes==10 && before.count==0);
  canDiagObserveStatus(1,s,0);
  s.tec=5;
  canDiagObserveStatus(1,s,TWAI_ALERT_BUS_ERROR);
  s.tec=0;
  canDiagObserveStatus(2,s,0);
  Report frozen{};
  copyReport(frozen);
  for (unsigned i=0; i<2000; ++i) canDiagObserveAlerts(i%3,TWAI_ALERT_BUS_OFF);
  assert(writes==10);
  assert(writes==10);
  dump(frozen);
  Report current{};
  copyReport(current);
  dump(current);
  httpNanoDiagnostics();
  canDiagInit(11);
  begin(11,4,true);
  assert(writes==11);
  copyReport(current);
  dump(current);
  fail=true;
  begin(12,7,true);
  copyReport(current);
  dump(current);
  const int oldWrites=writes;
  begin(13,3,false);
  canDiagObserveAlerts(2,TWAI_ALERT_BUS_ERROR);
  assert(writes==oldWrites);
  copyReport(current);
  dump(current);
  fail=false;
  nvs["boots_v1"]="bad";
  canDiagInit(14);
  begin(14,255,true);
  copyReport(current);
  dump(current);
  memset(&s,0xff,sizeof(s));
  for (int i=0; i<3; ++i) canDiagObserveStatus(i,s,UINT32_MAX);
  canDiagObserveAlerts(1,UINT32_MAX);
  copyReport(current);
  dump(current);
  retained.fault.seq ^= 1;
  begin(15,3,true);
  copyReport(current);
  assert(!current.previous.triggerBus && current.historyInvalid);
  canDiagInit(16);
  begin(16,3,true);
  canDiagObserveAlerts(0,TWAI_ALERT_BUS_ERROR);
  begin(17,1,true);
  copyReport(current);
  assert(!current.previous.triggerBus);
}
'''


class NanoDiagnostics(unittest.TestCase):
    def test_fault_history_and_pages(self):
        with tempfile.TemporaryDirectory() as d:
            work = Path(d)
            (work / 'driver').mkdir()
            (work / 'Arduino.h').write_text(ARDUINO)
            (work / 'driver/twai.h').write_text(TWAI)
            (work / 'esp_timer.h').write_text('int64_t esp_timer_get_time();\n')
            web = (ROOT / 'web_api.h').read_text(encoding='utf-8')
            start = web.index('#ifdef P4CAN_NANO_16MB\nstatic void httpNanoDiagnostics()')
            end = web.index('// Called from setup before the web/BLE/USB', start)
            (work / 'web_fixture.h').write_text(web[start:end], encoding='utf-8')
            (work / 'main.cpp').write_text(SOURCE)
            exe = work / 'check.exe'
            subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++17', '-Wall', '-Wextra',
                            '-Werror', '-DP4CAN_NANO_16MB=1', '-DP4CAN_NANO_AP_PASSWORD="fixture-ap-only"',
                            '-I', str(work), '-I', str(ROOT),
                            str(work / 'main.cpp'), '-o', str(exe)], check=True)
            pages = list(map(json.loads, subprocess.check_output([str(exe)]).splitlines()))
        web = pages.pop(14)
        self.assertEqual(len(pages), 7*7)
        before, storm, reboot, failed, disabled, bad, full = [pages[i:i+7] for i in range(0,49,7)]
        self.assertEqual([b['id'] for b in before[1]], list(range(10,2,-1)))
        self.assertEqual(before[1][0]['name'], 'BROWNOUT')
        self.assertEqual(before[2]['triggerBus'], 2)
        self.assertIsNone(before[2]['buses'][2])
        self.assertEqual(before[2]['buses'][1][before[0]['busFields'].index('tec')], 5)
        self.assertTrue(all(p is None for p in before[3:]))
        self.assertEqual(web, dict(info=storm[0], boots=storm[1], faults=storm[2:6],
                                   previousFirstFault=storm[6]))
        self.assertNotIn('fixture-ap-only', json.dumps(web))
        self.assertEqual(storm[0]['faultCount'], 4)
        self.assertEqual(storm[0]['totalFaults'], 2001)
        self.assertEqual([p['triggerBus'] for p in storm[2:6]], [2,1,3,2])
        self.assertEqual(reboot[0]['faultCount'], 0)
        self.assertEqual(reboot[1][0]['name'], 'PANIC')
        self.assertTrue(storm[0]['firstFaultRetained'])
        self.assertFalse(reboot[0]['firstFaultRetained'])
        self.assertEqual(reboot[6], before[2])
        self.assertEqual(failed[6], before[2])
        self.assertFalse(failed[0]['bootSaved'])
        self.assertFalse(disabled[0]['bootSaved'])
        self.assertTrue(bad[0]['historyInvalid'])
        self.assertIsNone(bad[6])
        self.assertEqual(bad[1][0]['name'], 'UNKNOWN')
        self.assertEqual(full[2]['alerts'], 4294967295)

    def test_ble_read_only(self):
        with tempfile.TemporaryDirectory() as d:
            exe = Path(d) / 'ble.exe'
            subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++17', '-Wall', '-Wextra',
                            '-Werror', '-I', str(ROOT), str(ROOT / 'tests/test_nano_ble.cpp'),
                            '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_nano_wifi_and_export(self):
        web = (ROOT / 'web_api.h').read_text()
        self.assertIn('P4-3CAN-TESLA', web)
        self.assertIn('wifiApDefaultPassword[] = P4CAN_NANO_AP_PASSWORD', web)
        self.assertIn('server.on("/api/system/reboot-diagnostics.json", HTTP_GET,', web)
        self.assertIn('wifiApDefaultPassword', web[web.index('static bool wifiApActivate('):
                                                   web.index('static void wifiApBootStart(')])
        self.assertIn('password == wifiApDefaultPassword', web)


if __name__ == '__main__':
    unittest.main()
