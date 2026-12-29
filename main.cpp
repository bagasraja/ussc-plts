#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <string.h>
#include <ctype.h>
#include <WebServer.h>
#include <time.h>
#include <esp_task_wdt.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Preferences.h>
#include <esp_eap_client.h>
#include <SHA2Builder.h>
#include <HMACBuilder.h>

// ================================================================
// SAKELAR SIMULASI (UBAH KE 0 SAAT ALAT SUDAH TERPASANG)
// ================================================================
#define SIMULATE_DATA         0   // 1 = data PLTS/INA226 acak realistis (tanpa sensor)
#define SIMULATE_WEATHER      0   // 1 = data cuaca acak (0 = ambil asli dari Open-Meteo)
#define SIMULATE_FAST_CLOCK   0   // 1 = jam dipercepat mulai 17:00 untuk tes jadwal PJU

#if !SIMULATE_DATA
#include <INA226_WE.h>
#endif

// ================================================================
// KONFIGURASI MODE UTAMA
// ================================================================
// MQTT aktif (butuh library PubSubClient oleh Nick O'Leary)
#define ENABLE_MQTT           1
// 1 = MQTT over TLS port 8883 (menembus firewall kampus)
// 0 = MQTT TCP biasa port 1883
#define MQTT_USE_TLS          1

// 0 = aman saat simulasi agar tidak mengirim data acak ke VPS asli
// 1 = tetap kirim HTTP POST ke VPS monit.raraja.web.id
#define VPS_INGEST_ENABLE     0

// 1 = aktifkan fitur cuaca (real Open-Meteo atau acak sesuai SIMULATE_WEATHER)
#define ENABLE_WEATHER        1

#if ENABLE_MQTT
#include <PubSubClient.h>
#endif

// ================================================================
// KONFIGURASI WI-FI, FRONTEND & NTP
// ================================================================
#define RELAY_ON              HIGH
#define RELAY_OFF             LOW

#define MAC_SSID              "mac_access"      // dicoba lebih dulu 
#define MAC_PASSWORD          "ISI_PASSWORD_WIFI"
#define EAP_SSID              "UnesaWifi"       // cadangan (WPA2 Enterprise)
#define EAP_IDENTITY          "ISI_EMAIL_KAMPUS"
#define EAP_USERNAME          "ISI_EMAIL_KAMPUS"
#define EAP_PASSWORD          "ISI_PASSWORD_KAMPUS"
#define WIFI_TRY_MS           20000UL           // gagal tersambung selama ini -> ganti jaringan
#define NET_FAIL_MS           90000UL           // tersambung tapi MQTT gagal selama ini -> ganti jaringan

#define FRONTEND_URL          "https://ussc.plts.raraja.web.id/"

#define NTP_SERVER_1          "pool.ntp.org"
#define NTP_SERVER_2          "time.google.com"
#define TZ_OFFSET_HOURS       7
#define NTP_RESYNC_MS         (6UL * 60UL * 60UL * 1000UL)
#define WIFI_RECONNECT_MS     30000UL

// ================================================================
// KONFIGURASI MQTT (/state & /status + LAST WILL)
// ================================================================
#if ENABLE_MQTT
#define MQTT_BROKER           "broker.emqx.io"
#if MQTT_USE_TLS
#define MQTT_PORT             8883
#else
#define MQTT_PORT             1883
#endif
#define MQTT_USERNAME         ""
#define MQTT_PASSWORD         ""
// Samakan dengan parameter ?t=<topik> di URL GitHub Pages
#define MQTT_BASE_TOPIC       "plts-pju-ussc-01"
#define MQTT_CLIENT_PREFIX    "esp32-ussc-plts-"
#define MQTT_RECONNECT_MS     5000UL
#define MQTT_STATE_PERIOD_MS  5000UL
#endif

// ================================================================
// KONFIGURASI CUACA (SURABAYA)
// ================================================================
#if ENABLE_WEATHER
#define WEATHER_LAT           -7.2575f
#define WEATHER_LON           112.7521f
#define WEATHER_REFRESH_MS    (10UL * 60UL * 1000UL)
#define WEATHER_RETRY_MS      (1UL * 60UL * 1000UL)
#define WEATHER_SIM_MS        30000UL
#endif

// ---------------- Pinout ----------------
#define PIN_I2C_SDA           21
#define PIN_I2C_SCL           22

#define PIN_RELAY_CH1         -1   // PJU 100% (bypass)
#define PIN_RELAY_CH2         -1   // PJU dimming (via MOSFET D4184)
#define PIN_RELAY_CH3         25   // Cutoff beban Socket USB Charger (Type-A & Type-C)
#define PIN_RELAY_CH4         26   // Cutoff beban Inverter 1000W

#define PIN_PJU_PWM           14

// ---------------- VPS Dashboard Endpoint ----------------
#define VPS_INGEST_URL        "https://monit.raraja.web.id/api/ingest"
#define VPS_API_KEY           "ISI_API_KEY"
#define VPS_PERIOD_MS         5000UL

// ---------------- PWM ----------------
#define PJU_PWM_FREQ_HZ       1000
#define PJU_PWM_RES_BITS      8
#define PJU_PWM_MAX           255

// ---------------- INA226 ----------------
#define SHUNT_RESISTOR_OHMS   0.0015f
#define INA226_MAX_CURRENT_A  50.0f
#define INA226_ADDR           0x40

#define SENSOR_PERIOD_MS      500UL
#define MA_WINDOW_SIZE        8      // moving average 8 x 500ms = 4 detik
#define SERIAL_LOG_MS         5000UL

// ---------------- Baterai LiFePO4 4S ----------------
#define BAT_CELLS             4
#define BAT_FULL_V            14.6f
#define BAT_EMPTY_V           (BAT_CELLS * 2.5f)   // 10.0V

// ---------------- Proteksi LVD (histeresis +0.6V) ----------------
// Prioritas 1 - Beban Inverter 1000W (CH4)
#define INV_CUTOFF_V          12.0f
#define INV_RECONNECT_V       12.6f
#define INV_STARTUP_DELAY_MS  2000UL

// Prioritas 2 - Beban Socket USB Charger Type-A & Type-C (CH3)
#define CHG_CUTOFF_V          11.8f
#define CHG_RECONNECT_V       12.2f

// Prioritas 3 - Beban Kritis Lampu PJU (CH1+CH2)
#define PJU_CRITICAL_V        11.6f
#define PJU_RECOVER_V         11.8f

#define PROTECT_CONFIRM_MS    5000UL

// ---------------- Jadwal PJU ----------------
#define PJU_EVE_START_MIN     (17 * 60)        // 17:00 -> 75%
#define PJU_NIGHT_START_MIN   (20 * 60)        // 20:00 -> 20%
#define PJU_OFF_START_MIN     (6  * 60)        // 06:00 -> mati
#define INV_OFF_START_MIN     (21 * 60)        // 21:00 inverter mati
#define INV_OFF_END_MIN       (5  * 60)        // 05:00 inverter boleh nyala lagi

#define PJU_DIM1_DUTY         51    // 20% dari 255 (20:00 - 06:00)
#define PJU_DIM2_DUTY         191   // 75% dari 255 (17:00 - 20:00)
#define PJU_FULL_DUTY         PJU_PWM_MAX   // 100% lewat MOSFET (17:30 - 22:30), tanpa relay bypass

#define PJU_INTERLOCK_MS      50UL

// ================================================================
// HALAMAN STATUS LOKAL RINGAN (DEBUGGING)
// ================================================================
const char STATUS_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="id">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32 PLTS, PJU &amp; Weather Node</title>
<style>
  body{font-family:system-ui,-apple-system,sans-serif;background:#0f172a;color:#f8fafc;padding:20px;max-width:640px;margin:auto;line-height:1.5}
  .card{background:#1e293b;border:1px solid #334155;border-radius:12px;padding:16px;margin-top:12px}
  code{background:#0b1220;padding:2px 6px;border-radius:4px;color:#38bdf8}
  a{color:#38bdf8}
  pre{background:#0b1220;padding:12px;border-radius:8px;overflow:auto;font-size:.82rem;color:#cbd5e1}
</style>
</head>
<body>
  <h2 style="margin:0">ESP32 PLTS, PJU &amp; Weather Node Aktif</h2>
  <div class="card">
    Endpoint JSON lokal: <a href="/data"><code>/data</code></a> atau <a href="/api/telemetry"><code>/api/telemetry</code></a><br>
    Frontend publik: <a id="feLink" href="#" target="_blank" rel="noopener">Memuat...</a><br>
    Broker MQTT: <code id="mqInfo">-</code>
  </div>
  <div class="card">
    <strong>Snapshot JSON Terbaru</strong>
    <pre id="out">Memuat...</pre>
  </div>
<script>
async function refresh(){
  try{
    const r = await fetch('/data');
    const d = await r.json();
    document.getElementById('out').textContent = JSON.stringify(d, null, 2);
  }catch(e){
    document.getElementById('out').textContent = 'Gagal membaca /data';
  }
}
refresh();
setInterval(refresh, 5000);
</script>
</body>
</html>
)rawliteral";

// ================================================================
// TIPE & VARIABEL GLOBAL
// ================================================================
enum PJUMode : uint8_t { PJU_OFF, PJU_FULL_100, PJU_DIM };
enum InterlockStep : uint8_t {
  IL_IDLE,
  IL_WAIT_OFF_BEFORE_FULL,
  IL_WAIT_OFF_BEFORE_DIM
};

struct Protector {
  bool tripped;
  bool timing;
  uint32_t breachSince;
  bool started;
};

struct WeatherData {
  bool ok;
  float temp;
  int hum;
  float wind;
  int code;
  float rad;
  float uv;
  int cloud;
  int day;
  float uvMax;
  long sunSec;
  long daySec;
};

#if !SIMULATE_DATA
INA226_WE ina226(INA226_ADDR);
#endif

WebServer server(80);

#if ENABLE_MQTT
#if MQTT_USE_TLS
WiFiClientSecure mqttNetClient;
#else
WiFiClient mqttNetClient;
#endif
PubSubClient mqttClient(mqttNetClient);
char topicState[96];
char topicStatus[96];
char topicCmd[96];
char mqttClientId[48];
uint32_t lastMqttRetryMs = 0;
uint32_t lastMqttStateMs = 0;
#endif

// Sensor
float voltageV = 0.0f;
float currentA = 0.0f;
float powerW = 0.0f;
float powerBuf[MA_WINDOW_SIZE] = {0};
float currentBuf[MA_WINDOW_SIZE] = {0};
uint8_t bufIdx = 0;
uint8_t bufFill = 0;
bool sensorOk = false;
uint32_t lastSensorMs = 0;
uint32_t lastSensorInitMs = 0;

#if SIMULATE_DATA
float simBaseVoltage = 13.4f;
float simVoltDir = -1.0f;
#endif

// Weather
WeatherData weather = {false, -1.0f, -1, -1.0f, -1, -1.0f, -1.0f, -1, -1, -1.0f, -1, -1};
#if ENABLE_WEATHER
bool weatherFetchedOnce = false;
uint32_t lastWeatherMs = 0;
#endif

// Aktuator
PJUMode pjuTarget = PJU_OFF;
PJUMode pjuApplied = PJU_OFF;
InterlockStep ilStep = IL_IDLE;
uint32_t ilTimerMs = 0;
uint8_t pjuDuty = 0;
uint8_t pjuPendingDuty = 0;

bool ch1State = false;
bool ch2State = false;
bool ch3State = true;
bool ch4State = false;

// Proteksi
Protector inv = {false, false, 0, false};
Protector chg = {false, false, 0, false};
Protector pju = {false, false, 0, false};
uint32_t bootMs = 0;

// Wi-Fi, NTP, VPS & Log
bool wifiConnectedLog = false;
bool ntpConfigured = false;
bool timeSynced = false;
uint32_t lastNtpSyncMs = 0;
uint32_t lastWifiCheckMs = 0;
uint32_t lastVpsMs = 0;
uint32_t lastSerialLogMs = 0;

// ================================================================
// ENERGI TERPAKAI 24 JAM (Wh), DISIMPAN DI NVS
// ================================================================
// INA226 dipasang di output baterai, jadi seluruh daya yang terukur
// dihitung sebagai energi terpakai (tidak ada energi masuk).
#define ENERGY_SLOTS      24
#define ENERGY_SAVE_MS    (60UL * 1000UL)   // simpan tiap 1 menit agar aman jika ESP32 restart

// Restart terjadwal setiap hari pada jam lokal ini
#define DAILY_RESTART_HOUR  23
#define DAILY_RESTART_MIN   59

struct EnergySlot {
  uint32_t hourId;   // jam lokal sejak epoch (detik/3600)
  float inWh;        // charging (arus minus) pada jam ini
  float outWh;       // usage (arus plus) pada jam ini
  uint32_t ms;       // lama data yang benar-benar tercatat di jam ini
};

EnergySlot energySlots[ENERGY_SLOTS];
Preferences energyPrefs;
uint32_t lastEnergyMs = 0;
uint32_t lastEnergySaveMs = 0;
bool energyDirty = false;

// Jam lokal saat ini. False jika NTP belum sinkron (jangan hitung energi tanpa jam valid).
bool energyHourNow(uint32_t &hourId) {
  time_t t = time(nullptr);
  if (!timeSynced || t < 1700000000) return false;
  hourId = (uint32_t)((t + (time_t)TZ_OFFSET_HOURS * 3600) / 3600);
  return true;
}

void energyBegin() {
  memset(energySlots, 0, sizeof(energySlots));
  energyPrefs.begin("energy", false);
  size_t n = energyPrefs.getBytes("slots", energySlots, sizeof(energySlots));
  if (n != sizeof(energySlots)) memset(energySlots, 0, sizeof(energySlots));
}

// Panggil setiap kali sampleSensor() selesai (integrasi daya terhadap waktu)
void energyAccumulate(uint32_t now) {
  uint32_t hid;
  if (!sensorOk || bufFill == 0 || !energyHourNow(hid)) {
    lastEnergyMs = 0;
    return;
  }
  if (lastEnergyMs != 0) {
    uint32_t dtMs = now - lastEnergyMs;
    if (dtMs <= 5000UL) {   // celah >5 dtk (sensor/NTP putus) tidak dihitung
      EnergySlot &s = energySlots[hid % ENERGY_SLOTS];
      if (s.hourId != hid) s = EnergySlot{hid, 0.0f, 0.0f, 0};
      float wh = fabsf(powerW) * (float)dtMs / 3600000.0f;
      if (powerW < -0.5f) s.inWh += wh;         // minus = charging
      else if (powerW > 0.5f) s.outWh += wh;    // plus  = usage
      s.ms += dtMs;
      energyDirty = true;
    }
  }
  lastEnergyMs = now;

  if (energyDirty && (uint32_t)(now - lastEnergySaveMs) >= ENERGY_SAVE_MS) {
    lastEnergySaveMs = now;
    energyDirty = false;
    energyPrefs.putBytes("slots", energySlots, sizeof(energySlots));
  }
}

// Total 24 jam terakhir + rincian per jam (urut dari terlama ke jam sekarang)
void energyGetSummary(float &inWh, float &outWh, float &covH,
                      char *bufIn, size_t lenIn, char *bufOut, size_t lenOut) {
  inWh = outWh = covH = 0.0f;
  uint32_t cur = 0;
  bool ok = energyHourNow(cur);
  size_t pi = 0, po = 0;
  for (int k = 0; k < ENERGY_SLOTS; k++) {
    float a = 0.0f, b = 0.0f;
    if (ok) {
      uint32_t h = cur - (ENERGY_SLOTS - 1) + k;
      const EnergySlot &s = energySlots[h % ENERGY_SLOTS];
      if (s.hourId == h) {
        a = s.inWh; b = s.outWh;
        inWh += a; outWh += b;
        covH += (float)s.ms / 3600000.0f;
      }
    }
    pi += snprintf(bufIn + pi, lenIn - pi, k ? ",%.1f" : "%.1f", a);
    po += snprintf(bufOut + po, lenOut - po, k ? ",%.1f" : "%.1f", b);
  }
}

// Restart harian (software). Simpan energi ke NVS dulu, lalu restart.
// Penanda hari disimpan di NVS supaya tidak restart berulang di menit 23:59 yang sama.
void dailyRestartCheck() {
  if (!timeSynced) return;
  struct tm ti;
  if (!getLocalTime(&ti, 0)) return;
  if (ti.tm_hour != DAILY_RESTART_HOUR || ti.tm_min != DAILY_RESTART_MIN) return;
  uint32_t dayId = (uint32_t)((time(nullptr) + (time_t)TZ_OFFSET_HOURS * 3600) / 86400);
  if (energyPrefs.getUInt("rbDay", 0) == dayId) return;
  energyPrefs.putUInt("rbDay", dayId);
  energyPrefs.putBytes("slots", energySlots, sizeof(energySlots));
  Serial.println("[SYS] Restart harian terjadwal");
  delay(300);
  ESP.restart();
}

// ================================================================
// KONTROL MANUAL RELAY (lewat MQTT, ditandatangani HMAC-SHA256)
// ================================================================
// Ganti rahasia ini dengan teks panjang acak, dan ketik yang sama di dashboard.
// Jangan di-commit ke repo publik. Selama masih nilai bawaan, semua perintah ditolak.
#define CMD_SECRET            "GANTI_RAHASIA_INI"
#define CMD_WINDOW_S          120UL                    // toleransi selisih jam browser vs perangkat
#define MANUAL_TIMEOUT_MS     (60UL * 60UL * 1000UL)   // manual otomatis kembali ke AUTO setelah 60 menit

enum ManualPJU : uint8_t { MP_AUTO, MP_OFF, MP_FULL, MP_DIM };
ManualPJU manPju = MP_AUTO;
uint8_t manDutyPct = 50;    // level dimmer manual (1-99 persen)
bool manCh3Off = false;      // CH3 USB charger dimatikan manual
bool manCh4Off = false;      // CH4 inverter dimatikan manual
uint32_t manUntilMs = 0;     // 0 = tidak ada override aktif
uint32_t lastCmdTs = 0;      // anti-replay: perintah harus lebih baru dari ini
char cmdRes[12] = "-";       // hasil perintah terakhir, dikirim ke dashboard

int testMin = -1;            // jam uji dalam menit (-1 = pakai jam asli), hanya memengaruhi jadwal
uint32_t testSetMs = 0;

int testMinutesNow() {
  if (testMin < 0) return -1;
  return (int)((testMin + (millis() - testSetMs) / 60000UL) % 1440UL);
}

bool manualActive() { return manPju != MP_AUTO || manCh3Off || manCh4Off || testMin >= 0; }

void manualService(uint32_t now) {
  if (manUntilMs != 0 && (int32_t)(now - manUntilMs) >= 0) {
    manPju = MP_AUTO; manCh3Off = false; manCh4Off = false; manUntilMs = 0; testMin = -1;
    Serial.println("[CMD] Waktu manual habis, kembali ke otomatis");
  }
}

uint32_t manualLeftSec(uint32_t now) {
  if (manUntilMs == 0) return 0;
  int32_t left = (int32_t)(manUntilMs - now);
  return left > 0 ? (uint32_t)left / 1000UL : 0;
}

const char *manPjuName() {
  switch (manPju) {
    case MP_OFF:  return "off";
    case MP_FULL: return "full";
    case MP_DIM:  return "dim";
    default:      return "auto";
  }
}

bool jsonGetStr(const char *js, const char *key, char *out, size_t n) {
  char pat[16];
  snprintf(pat, sizeof(pat), "\"%s\":\"", key);
  const char *p = strstr(js, pat);
  if (!p) return false;
  p += strlen(pat);
  size_t i = 0;
  while (*p && *p != '"' && i < n - 1) out[i++] = *p++;
  out[i] = 0;
  return *p == '"';
}

bool jsonGetUlong(const char *js, const char *key, unsigned long &v) {
  char pat[16];
  snprintf(pat, sizeof(pat), "\"%s\":", key);
  const char *p = strstr(js, pat);
  if (!p) return false;
  p += strlen(pat);
  if (*p < '0' || *p > '9') return false;
  v = strtoul(p, nullptr, 10);
  return true;
}

bool hmacSha256Hex(const char *key, const char *msg, char *out /* 65 byte */) {
  uint8_t h[32];
  SHA256Builder sha256;
  HMACBuilder hmac(&sha256);
  hmac.setKey((const uint8_t *)key, strlen(key));
  hmac.begin();
  hmac.add((const uint8_t *)msg, strlen(msg));
  hmac.calculate();
  hmac.getBytes(h);
  for (int i = 0; i < 32; i++) sprintf(out + 2 * i, "%02x", h[i]);
  return true;
}

// Format perintah: {"t":<epoch detik>,"c":"pju|ch3|ch4|all","m":"auto|off|full|p<persen>","h":"<hmac hex>"}
// h = HMAC-SHA256(CMD_SECRET, "<t>|<c>|<m>")
bool processCommand(const char *js, uint32_t now) {
  char c[8], m[8], h[72];
  unsigned long t;
  if (!jsonGetUlong(js, "t", t) || !jsonGetStr(js, "c", c, sizeof(c)) ||
      !jsonGetStr(js, "m", m, sizeof(m)) || !jsonGetStr(js, "h", h, sizeof(h))) {
    strcpy(cmdRes, "format"); return false;
  }

  if (strlen(CMD_SECRET) < 8 || strncmp(CMD_SECRET, "GANTI_", 6) == 0) { strcpy(cmdRes, "no_secret"); return false; }
  time_t nowT = time(nullptr);
  if (!timeSynced || nowT < 1700000000) { strcpy(cmdRes, "no_time"); return false; }
  long diff = (long)nowT - (long)t;
  if (diff < 0) diff = -diff;
  if ((unsigned long)diff > CMD_WINDOW_S) { strcpy(cmdRes, "bad_time"); return false; }
  if (t <= lastCmdTs) { strcpy(cmdRes, "replay"); return false; }

  char msg[40], expect[65];
  snprintf(msg, sizeof(msg), "%lu|%s|%s", t, c, m);
  if (!hmacSha256Hex(CMD_SECRET, msg, expect)) { strcpy(cmdRes, "error"); return false; }
  if (strlen(h) != 64) { strcpy(cmdRes, "bad_sig"); return false; }
  uint8_t d = 0;
  for (int i = 0; i < 64; i++) d |= (uint8_t)(expect[i] ^ h[i]);
  if (d != 0) { strcpy(cmdRes, "bad_sig"); return false; }

  lastCmdTs = t;
  bool ok = true;
  if (!strcmp(c, "pju")) {
    if      (!strcmp(m, "auto")) manPju = MP_AUTO;
    else if (!strcmp(m, "off"))  manPju = MP_OFF;
    else if (!strcmp(m, "full")) manPju = MP_FULL;
    else if (m[0] == 'p' && m[1]) {              // "p<persen>", contoh p30, p75
      bool digits = true;
      for (const char *q = m + 1; *q; q++) if (*q < '0' || *q > '9') digits = false;
      int pct = digits ? atoi(m + 1) : -1;
      if (pct < 0) ok = false;
      else if (pct == 0) manPju = MP_OFF;
      else if (pct >= 100) manPju = MP_FULL;
      else { manPju = MP_DIM; manDutyPct = (uint8_t)pct; }
    }
    else ok = false;
  } else if (!strcmp(c, "ch3")) {
    if      (!strcmp(m, "auto")) manCh3Off = false;
    else if (!strcmp(m, "off"))  manCh3Off = true;
    else ok = false;
  } else if (!strcmp(c, "ch4")) {
    if      (!strcmp(m, "auto")) manCh4Off = false;
    else if (!strcmp(m, "off"))  manCh4Off = true;
    else ok = false;
  } else if (!strcmp(c, "all") && !strcmp(m, "auto")) {
    manPju = MP_AUTO; manCh3Off = false; manCh4Off = false; testMin = -1;
  } else if (!strcmp(c, "clk")) {                 // "HHMM" atau "auto"
    if (!strcmp(m, "auto")) testMin = -1;
    else if (strlen(m) == 4 && isdigit((unsigned char)m[0]) && isdigit((unsigned char)m[1]) &&
             isdigit((unsigned char)m[2]) && isdigit((unsigned char)m[3])) {
      int hh = (m[0] - '0') * 10 + (m[1] - '0');
      int mm = (m[2] - '0') * 10 + (m[3] - '0');
      if (hh < 24 && mm < 60) {
        testMin = hh * 60 + mm;
        testSetMs = millis();
        manPju = MP_AUTO; manCh3Off = false; manCh4Off = false;   // agar jadwal yang diuji
      } else ok = false;
    } else ok = false;
  } else {
    ok = false;
  }
  if (!ok) { strcpy(cmdRes, "bad_cmd"); return false; }

  manUntilMs = manualActive() ? (now + MANUAL_TIMEOUT_MS) : 0;
  strcpy(cmdRes, "ok");
  return true;
}

// ================================================================
// HELPER RANDOM & WIFI
// ================================================================
#if SIMULATE_DATA || SIMULATE_WEATHER
float simRandFloat(float minV, float maxV) {
  return minV + ((float)random(0, 10001) / 10000.0f) * (maxV - minV);
}
#endif

bool wifiUseEap = false;

void startWiFi() {
  WiFi.disconnect();
  esp_wifi_sta_enterprise_disable();   // bersihkan setelan EAP sebelum ganti jaringan
  delay(100);
  Serial.printf("[WIFI] Mencoba %s\n", wifiUseEap ? EAP_SSID : MAC_SSID);
  if (wifiUseEap) WiFi.begin(EAP_SSID, WPA2_AUTH_PEAP, EAP_IDENTITY, EAP_USERNAME, EAP_PASSWORD);
  else            WiFi.begin(MAC_SSID, MAC_PASSWORD);
}

void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);        // pergantian jaringan diatur di loop()
  Serial.printf("[WIFI] MAC ESP32: %s\n", WiFi.macAddress().c_str());
  startWiFi();
}

// ================================================================
// HELPER: RELAY & PWM
// ================================================================
void writeRelay(int pin, bool on) {
  if (pin < 0) return;              // -1 = kanal tidak dipasang
  digitalWrite(pin, on ? RELAY_ON : RELAY_OFF);
}
void setCh1(bool on) { ch1State = on; writeRelay(PIN_RELAY_CH1, on); }
void setCh2(bool on) { ch2State = on; writeRelay(PIN_RELAY_CH2, on); }
void setCh3(bool on) { ch3State = on; writeRelay(PIN_RELAY_CH3, on); }
void setCh4(bool on) { ch4State = on; writeRelay(PIN_RELAY_CH4, on); }
void setPWM(uint8_t duty) { pjuDuty = duty; ledcWrite(PIN_PJU_PWM, duty); }

// ================================================================
// HELPER: INTERLOCK PJU
// ================================================================
void setPJUState(PJUMode mode, uint8_t duty = 0) {
  pjuTarget = mode;
  pjuPendingDuty = duty;
}

// Lampu PJU hanya lewat MOSFET: PWM 0 = mati. CH2 = relay jalur MOSFET.
// CH1 (bypass 100%) tidak dipakai lagi, jadi interlock antar-relay tidak diperlukan.
void servicePJUInterlock(uint32_t now) {
  (void)now;
  uint8_t want = 0;
  if (pjuTarget == PJU_FULL_100) want = PJU_FULL_DUTY;
  else if (pjuTarget == PJU_DIM) want = pjuPendingDuty;
  if (want == 0) pjuTarget = PJU_OFF;

  if (pjuApplied == pjuTarget && pjuDuty == want && ch2State == (want > 0)) return;
  if (want > 0) { setPWM(want); setCh2(true); }    // PWM dulu, baru relay
  else          { setPWM(0);    setCh2(false); }
  pjuApplied = pjuTarget;
}

// ================================================================
// NTP & PENJADWALAN WAKTU
// ================================================================
void startNtp() {
  configTime(TZ_OFFSET_HOURS * 3600, 0, NTP_SERVER_1, NTP_SERVER_2);
  ntpConfigured = true;
}

void pollNtp(uint32_t now) {
  if (!ntpConfigured || timeSynced) return;
  struct tm ti;
  if (getLocalTime(&ti, 0)) {
    timeSynced = true;
    lastNtpSyncMs = now;
  }
}

void formatDeviceTime(char *buf, size_t len, uint32_t now) {
#if SIMULATE_FAST_CLOCK
  uint32_t simSecs = (17UL * 3600UL + ((now - bootMs) / 500UL) * 60UL) % 86400UL;
  uint32_t hh = (simSecs / 3600UL) % 24UL;
  uint32_t mm = (simSecs / 60UL) % 60UL;
  uint32_t ss = simSecs % 60UL;
  snprintf(buf, len, "%02lu:%02lu:%02lu", (unsigned long)hh, (unsigned long)mm, (unsigned long)ss);
  return;
#endif
  if (timeSynced) {
    struct tm ti;
    if (getLocalTime(&ti, 0)) {
      snprintf(buf, len, "%02d:%02d:%02d", ti.tm_hour, ti.tm_min, ti.tm_sec);
      return;
    }
  }
  uint32_t secs = (now - bootMs) / 1000UL + 18UL * 3600UL;
  uint32_t hh = (secs / 3600UL) % 24UL;
  uint32_t mm = (secs / 60UL) % 60UL;
  uint32_t ss = secs % 60UL;
  snprintf(buf, len, "%02lu:%02lu:%02lu", (unsigned long)hh, (unsigned long)mm, (unsigned long)ss);
}

bool getLocalMinutesOfDay(uint32_t now, uint16_t &minutes) {
  int uji = testMinutesNow();
  if (uji >= 0) { minutes = (uint16_t)uji; return true; }
#if SIMULATE_FAST_CLOCK
  minutes = (uint16_t)((17UL * 60UL + (now - bootMs) / 500UL) % 1440UL);
  return false;
#endif
  if (timeSynced) {
    struct tm ti;
    if (getLocalTime(&ti, 0)) {
      minutes = (uint16_t)(ti.tm_hour * 60 + ti.tm_min);
      return true;
    }
  }
  uint32_t secs = (now - bootMs) / 1000UL + 18UL * 3600UL;
  minutes = (uint16_t)((secs / 60UL) % 1440UL);
  return false;
}

PJUMode modeFromSchedule(uint16_t m) {
  if (m >= PJU_OFF_START_MIN && m < PJU_EVE_START_MIN) return PJU_OFF;
  return PJU_DIM;
}
uint8_t dutyFromSchedule(uint16_t m) {
  if (m >= PJU_EVE_START_MIN && m < PJU_NIGHT_START_MIN) return PJU_DIM2_DUTY;
  if (m >= PJU_NIGHT_START_MIN || m < PJU_OFF_START_MIN) return PJU_DIM1_DUTY;
  return 0;
}

// ================================================================
// SENSOR INA226 (ASLI / SIMULASI) & ESTIMASI SOC
// ================================================================
bool initSensor() {
#if SIMULATE_DATA
  sensorOk = true;
  Serial.println("[SENSOR] Mode SIMULASI aktif (tanpa perangkat INA226)");
  return true;
#else
  ina226.init();
  ina226.setResistorRange(SHUNT_RESISTOR_OHMS, INA226_MAX_CURRENT_A);
  ina226.setAverage(INA226_AVERAGE_128);
  ina226.setConversionTime(INA226_CONV_TIME_1100);
  ina226.setMeasureMode(INA226_CONTINUOUS);
  sensorOk = (ina226.getI2cErrorCode() == 0);
  return sensorOk;
#endif
}

void pushSample(float v, float i) {
  voltageV = v;
  currentBuf[bufIdx] = i;
  powerBuf[bufIdx] = v * i;
  bufIdx = (bufIdx + 1) % MA_WINDOW_SIZE;
  if (bufFill < MA_WINDOW_SIZE) bufFill++;

  float sumI = 0.0f, sumP = 0.0f;
  for (uint8_t k = 0; k < bufFill; k++) {
    sumI += currentBuf[k];
    sumP += powerBuf[k];
  }
  currentA = sumI / bufFill;
  powerW = sumP / bufFill;
}

void sampleSensor() {
#if SIMULATE_DATA
  // Tegangan naik-turun perlahan 10.8V - 14.3V agar LVD & histeresis terlihat bekerja
  simBaseVoltage += simVoltDir * simRandFloat(0.02f, 0.045f);
  if (simBaseVoltage <= 10.85f) {
    simBaseVoltage = 10.85f;
    simVoltDir = 1.0f;
  } else if (simBaseVoltage >= 14.25f) {
    simBaseVoltage = 14.25f;
    simVoltDir = -1.0f;
  }
  float v = simBaseVoltage + simRandFloat(-0.03f, 0.03f);
  if (v < 10.5f) v = 10.5f;
  if (v > 14.6f) v = 14.6f;

  // Arus beban mengikuti relay yang sedang ON + noise kecil
  float i = 0.15f + simRandFloat(0.0f, 0.12f);
  if (ch4State) i += 3.0f + simRandFloat(0.0f, 3.8f);
  if (ch3State) i += 0.8f + simRandFloat(0.0f, 1.9f);
  if (ch1State) i += 3.1f + simRandFloat(0.0f, 0.5f);
  if (ch2State) i += ((float)pjuDuty / 255.0f) * 3.2f + simRandFloat(0.0f, 0.25f);

  pushSample(v, i);
#else
  if (!sensorOk) return;

  float v = ina226.getBusVoltage_V();
  float i = -ina226.getCurrent_A();   // shunt terbaca terbalik; hapus minus jika kabel sudah ditukar

  if (ina226.getI2cErrorCode() != 0) {
    sensorOk = false;
    return;
  }
  if (isnan(v) || isnan(i)) return;
  pushSample(v, i);
#endif
}

float estimateSoC() {
  float pct = (voltageV - BAT_EMPTY_V) / (BAT_FULL_V - BAT_EMPTY_V) * 100.0f;
  if (pct < 0.0f) pct = 0.0f;
  if (pct > 100.0f) pct = 100.0f;
  return pct;
}

// ================================================================
// CUACA (SIMULASI ACAK / OPEN-METEO ASLI)
// ================================================================
#if ENABLE_WEATHER && SIMULATE_WEATHER
bool simulateWeather(uint32_t now) {
  uint16_t minutes = 0;
  getLocalMinutesOfDay(now, minutes);
  float hour = (float)minutes / 60.0f;
  int isDay = (hour >= 6.0f && hour < 18.0f) ? 1 : 0;

  float sunCurve = 0.0f;
  if (isDay) {
    sunCurve = sinf((hour - 6.0f) * 3.14159265f / 12.0f);
    if (sunCurve < 0.0f) sunCurve = 0.0f;
  }

  int cloud = (int)lroundf(simRandFloat(10.0f, 88.0f));
  float cloudAtten = 1.0f - ((float)cloud / 135.0f);

  float temp = 26.2f + sunCurve * 6.8f + simRandFloat(-0.8f, 1.0f);
  int hum = (int)lroundf(84.0f - sunCurve * 24.0f + simRandFloat(-4.0f, 4.0f));
  if (hum < 40) hum = 40;
  if (hum > 95) hum = 95;

  float wind = simRandFloat(4.5f, 18.5f);
  float rad = isDay ? (sunCurve * 920.0f * cloudAtten + simRandFloat(0.0f, 25.0f)) : 0.0f;
  float uv = isDay ? (sunCurve * 10.5f * cloudAtten) : 0.0f;
  float uvMax = simRandFloat(8.8f, 11.4f);

  int wcode = 0;
  if (cloud < 20) wcode = 0;
  else if (cloud < 45) wcode = 1;
  else if (cloud < 70) wcode = 2;
  else if (cloud < 82) wcode = 3;
  else wcode = (random(0, 2) == 0) ? 51 : 61;

  long daySec = 44640L; // ~12j 24m (Surabaya)
  float elapsedFrac = 0.0f;
  if (hour >= 18.0f) elapsedFrac = 1.0f;
  else if (hour > 6.0f) elapsedFrac = (hour - 6.0f) / 12.0f;
  long sunSec = (long)lroundf((float)daySec * elapsedFrac * (1.0f - (float)cloud / 140.0f));
  if (sunSec < 0) sunSec = 0;
  if (sunSec > daySec) sunSec = daySec;

  weather.ok     = true;
  weather.temp   = temp;
  weather.hum    = hum;
  weather.wind   = wind;
  weather.code   = wcode;
  weather.rad    = rad;
  weather.uv     = uv;
  weather.cloud  = cloud;
  weather.day    = isDay;
  weather.uvMax  = uvMax;
  weather.sunSec = sunSec;
  weather.daySec = daySec;

  Serial.printf("[CUACA-SIM] %.1fC, RH %d%%, Rad %.1f W/m2, Cloud %d%%, Code %d\n",
                weather.temp, weather.hum, weather.rad, weather.cloud, weather.code);
  return true;
}
#endif

#if ENABLE_WEATHER && !SIMULATE_WEATHER
float jsonBlockValue(const String &json, const char *block, const char *key) {
  String blockToken = String("\"") + block + "\"";
  int bPos = -1;
  int searchFrom = 0;

  while (true) {
    int found = json.indexOf(blockToken, searchFrom);
    if (found < 0) return -1.0f;
    int p = found + blockToken.length();
    while (p < (int)json.length() && isspace((unsigned char)json[p])) p++;
    if (p < (int)json.length() && json[p] == ':') {
      p++;
      while (p < (int)json.length() && isspace((unsigned char)json[p])) p++;
      if (p < (int)json.length() && json[p] == '{') {
        bPos = p;
        break;
      }
    }
    searchFrom = found + blockToken.length();
  }

  int depth = 0;
  int bEnd = -1;
  for (int i = bPos; i < (int)json.length(); i++) {
    if (json[i] == '{') depth++;
    else if (json[i] == '}') {
      depth--;
      if (depth == 0) {
        bEnd = i;
        break;
      }
    }
  }
  if (bEnd < 0) return -1.0f;

  String keyToken = String("\"") + key + "\"";
  int kPos = json.indexOf(keyToken, bPos);
  while (kPos >= 0 && kPos < bEnd) {
    int p = kPos + keyToken.length();
    while (p < bEnd && isspace((unsigned char)json[p])) p++;
    if (p < bEnd && json[p] == ':') {
      p++;
      while (p < bEnd && isspace((unsigned char)json[p])) p++;
      if (p < bEnd && json[p] == '[') {
        p++;
        while (p < bEnd && isspace((unsigned char)json[p])) p++;
      }
      if (p >= bEnd || json[p] == 'n' || json[p] == '"' || json[p] == ']') {
        return -1.0f;
      }
      int numStart = p;
      while (p < bEnd &&
             (isdigit((unsigned char)json[p]) || json[p] == '.' ||
              json[p] == '-' || json[p] == '+' || json[p] == 'e' || json[p] == 'E')) {
        p++;
      }
      if (p == numStart) return -1.0f;
      return json.substring(numStart, p).toFloat();
    }
    kPos = json.indexOf(keyToken, kPos + keyToken.length());
  }
  return -1.0f;
}

bool fetchWeather() {
  if (WiFi.status() != WL_CONNECTED) return false;

  char url[320];
  snprintf(url, sizeof(url),
           "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
           "&current=temperature_2m,relative_humidity_2m,is_day,weather_code,"
           "cloud_cover,wind_speed_10m,shortwave_radiation,uv_index"
           "&daily=uv_index_max,sunshine_duration,daylight_duration"
           "&timezone=Asia%%2FJakarta&forecast_days=1",
           WEATHER_LAT, WEATHER_LON);

  esp_task_wdt_reset();
  bool success = false;
  {
    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setConnectTimeout(4000);
    http.setTimeout(4000);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);

    if (http.begin(client, url)) {
      int code = http.GET();
      if (code == HTTP_CODE_OK) {
        String payload = http.getString();
        float temp = jsonBlockValue(payload, "current", "temperature_2m");
        if (temp >= 0.0f) {
          float hum   = jsonBlockValue(payload, "current", "relative_humidity_2m");
          float wind  = jsonBlockValue(payload, "current", "wind_speed_10m");
          float wcode = jsonBlockValue(payload, "current", "weather_code");
          float rad   = jsonBlockValue(payload, "current", "shortwave_radiation");
          float uv    = jsonBlockValue(payload, "current", "uv_index");
          float cloud = jsonBlockValue(payload, "current", "cloud_cover");
          float isDay = jsonBlockValue(payload, "current", "is_day");
          float uvMax = jsonBlockValue(payload, "daily",   "uv_index_max");
          float sunS  = jsonBlockValue(payload, "daily",   "sunshine_duration");
          float dayS  = jsonBlockValue(payload, "daily",   "daylight_duration");

          weather.ok     = true;
          weather.temp   = temp;
          weather.hum    = (hum   >= 0.0f) ? (int)lroundf(hum)   : -1;
          weather.wind   = (wind  >= 0.0f) ? wind                : -1.0f;
          weather.code   = (wcode >= 0.0f) ? (int)lroundf(wcode) : -1;
          weather.rad    = (rad   >= 0.0f) ? rad                 : -1.0f;
          weather.uv     = (uv    >= 0.0f) ? uv                  : -1.0f;
          weather.cloud  = (cloud >= 0.0f) ? (int)lroundf(cloud) : -1;
          weather.day    = (isDay >= 0.0f) ? (int)lroundf(isDay) : -1;
          weather.uvMax  = (uvMax >= 0.0f) ? uvMax               : -1.0f;
          weather.sunSec = (sunS  >= 0.0f) ? (long)lroundf(sunS) : -1;
          weather.daySec = (dayS  >= 0.0f) ? (long)lroundf(dayS) : -1;
          success = true;
          Serial.printf("[CUACA] OK: %.1fC, RH %d%%, Rad %.1f W/m2, UV %.1f/%.1f\n",
                        weather.temp, weather.hum, weather.rad, weather.uv, weather.uvMax);
        }
      } else {
        Serial.printf("[CUACA] HTTP gagal: %d\n", code);
      }
      http.end();
    }
  }
  esp_task_wdt_reset();

  if (!success) weather.ok = false;
  return success;
}
#endif

// ================================================================
// PROTEKSI LVD (LOAD SHEDDING BERTINGKAT)
// ================================================================
void updateProtector(Protector &p, float v, float cutoffV, float reconnectV, bool gateOk) {
  if (!p.started) {
    if (!gateOk) return;
    p.started = true;
  }
  if (!p.tripped) {
    if (v < cutoffV) {
      if (!p.timing) {
        p.timing = true;
        p.breachSince = millis();
      }
      if ((uint32_t)(millis() - p.breachSince) >= PROTECT_CONFIRM_MS) {
        p.tripped = true;
        p.timing = false;
      }
    } else {
      p.timing = false;
    }
  } else if (v > reconnectV) {
    p.tripped = false;
    p.timing = false;
  }
}

void runProtection(uint32_t now) {
  bool invReady = (uint32_t)(now - bootMs) >= INV_STARTUP_DELAY_MS;

  // Prioritas 1: Inverter 1000W (< 12.0V)
  updateProtector(inv, voltageV, INV_CUTOFF_V, INV_RECONNECT_V, invReady);
  uint16_t jam = 12 * 60;               // jika jam belum diketahui, inverter tidak dibatasi
  getLocalMinutesOfDay(now, jam);
  bool invMalam = (jam >= INV_OFF_START_MIN || jam < INV_OFF_END_MIN);
  setCh4(invReady && !inv.tripped && !manCh4Off && !invMalam);   // manual hanya bisa mematikan; LVD tetap menang

  // Prioritas 2: Socket USB Charger Type-A & Type-C (< 11.6V)
  updateProtector(chg, voltageV, CHG_CUTOFF_V, CHG_RECONNECT_V, true);
  setCh3(!chg.tripped && !manCh3Off);

  // Prioritas 3: Lampu PJU (< 11.2V)
  updateProtector(pju, voltageV, PJU_CRITICAL_V, PJU_RECOVER_V, true);
}

// ================================================================
// TELEMETRI JSON, WEB SERVER LOKAL, MQTT & VPS
// ================================================================
// Alasan PJU sedang mati / aktif, untuk diagnosis di dashboard dan Serial
const char *pjuReason(uint32_t now) {
  if (!sensorOk) return "sensor";
  if (pju.tripped) return "lvd";
  if (manPju == MP_OFF) return "manual_off";
  if (manPju != MP_AUTO) return "manual";
  uint16_t m = 0;
  getLocalMinutesOfDay(now, m);
  return modeFromSchedule(m) == PJU_OFF ? "jadwal" : "aktif";
}

const char *pjuModeName(PJUMode m) {
  switch (m) {
    case PJU_FULL_100: return "FULL_100";
    case PJU_DIM:      return "DIM";
    default:           return "OFF";
  }
}

// Penyebab restart terakhir, untuk mencari kenapa ESP32 sering restart
const char *resetName() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "daya baru masuk / tombol reset";
    case ESP_RST_SW:       return "restart terjadwal/software";
    case ESP_RST_PANIC:    return "crash program";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "watchdog (program macet)";
    case ESP_RST_BROWNOUT: return "brownout (tegangan drop)";
    default:               return "lainnya";
  }
}

void buildTelemetryJson(char *buf, size_t len, uint32_t now) {
  char timeStr[12];
  formatDeviceTime(timeStr, sizeof(timeStr), now);
  int rssi = (WiFi.status() == WL_CONNECTED) ? (int)WiFi.RSSI() : 0;

  char ehIn[200], ehOut[200];
  float eIn, eOut, eCov;
  energyGetSummary(eIn, eOut, eCov, ehIn, sizeof(ehIn), ehOut, sizeof(ehOut));

  snprintf(buf, len,
           "{\"sensor_ok\":%d,\"voltage_V\":%.2f,\"current_A\":%.2f,\"power_W\":%.2f,"
           "\"soc_pct\":%.1f,\"pju_mode\":\"%s\",\"pwm_pct\":%u,"
           "\"ch1_pju100\":%d,\"ch2_pjudim\":%d,"
           "\"ch3_charger\":%d,\"ch4_inverter\":%d,"
           "\"time\":\"%s\",\"time_synced\":%d,\"rssi\":%d,\"sim\":%d,"
           "\"ok\":%s,\"temp\":%.1f,\"hum\":%d,\"wind\":%.1f,\"code\":%d,"
           "\"rad\":%.1f,\"uv\":%.1f,\"cloud\":%d,\"day\":%d,"
           "\"uvMax\":%.1f,\"sunSec\":%ld,\"daySec\":%ld,"
           "\"e_in\":%.1f,\"e_out\":%.1f,\"e_cov\":%.2f,\"eh_in\":[%s],\"eh_out\":[%s],"
           "\"man_pju\":\"%s\",\"man_ch3_off\":%d,\"man_ch4_off\":%d,\"man_duty\":%d,\"man_left\":%lu,\"cmd\":\"%s\",\"pju_why\":\"%s\",\"test_min\":%d,\"rst\":\"%s\",\"up\":%lu}",
           sensorOk ? 1 : 0, voltageV, currentA, powerW, estimateSoC(),
           pjuModeName(pjuApplied),
           (unsigned)(((unsigned)pjuDuty * 100U + PJU_PWM_MAX / 2U) / PJU_PWM_MAX),
           ch1State ? 1 : 0, ch2State ? 1 : 0,
           ch3State ? 1 : 0, ch4State ? 1 : 0,
           timeStr, (SIMULATE_FAST_CLOCK ? 0 : (timeSynced ? 1 : 0)), rssi,
           SIMULATE_DATA ? 1 : 0,
           weather.ok ? "true" : "false",
           weather.temp, weather.hum, weather.wind, weather.code,
           weather.rad, weather.uv, weather.cloud, weather.day,
           weather.uvMax, weather.sunSec, weather.daySec,
           eIn, eOut, eCov, ehIn, ehOut,
           manPjuName(), manCh3Off ? 1 : 0, manCh4Off ? 1 : 0,
           (int)manDutyPct, (unsigned long)manualLeftSec(now), cmdRes, pjuReason(now), testMinutesNow(),
           resetName(), (unsigned long)(millis() / 1000UL));
}

void handleRoot() {
  String page = FPSTR(STATUS_HTML);
  String feFull = String(FRONTEND_URL) + "?t=" + MQTT_BASE_TOPIC;
  page.replace("href=\"#\"", "href=\"" + feFull + "\"");
  page.replace(">Memuat...</a>", ">" + feFull + "</a>");
  String mqInfo = String(MQTT_BROKER) + ":" + String(MQTT_PORT) + " (" + MQTT_BASE_TOPIC + ")";
  page.replace("id=\"mqInfo\">-</code>", "id=\"mqInfo\">" + mqInfo + "</code>");
  server.send(200, "text/html", page);
}

void handleTelemetry() {
  char json[1500];
  buildTelemetryJson(json, sizeof(json), millis());
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", json);
}

#if ENABLE_MQTT
bool publishMqttState(uint32_t now);

void onMqttMessage(char *topic, byte *payload, unsigned int length) {
  if (strcmp(topic, topicCmd) != 0) return;
  char buf[256];
  if (length >= sizeof(buf)) { strcpy(cmdRes, "format"); return; }
  memcpy(buf, payload, length);       // salin dulu: buffer PubSubClient dipakai ulang saat publish
  buf[length] = 0;
  processCommand(buf, millis());
  Serial.printf("[CMD] hasil: %s\n", cmdRes);
  publishMqttState(millis());         // kirim status baru supaya dashboard langsung terkonfirmasi
}

bool publishMqttState(uint32_t now) {
  if (!mqttClient.connected()) return false;
  char json[1500];
  buildTelemetryJson(json, sizeof(json), now);
  bool ok = mqttClient.publish(topicState, json, true);
  Serial.printf("[MQTT] publish %s -> %s (%u byte)\n",
                topicState, ok ? "OK" : "GAGAL", (unsigned)strlen(json));
  Serial.println(json);
  return ok;
}

void ensureMqttConnected(uint32_t now) {
  if (mqttClient.connected()) return;
  if ((uint32_t)(now - lastMqttRetryMs) < MQTT_RECONNECT_MS) return;
  lastMqttRetryMs = now;

  Serial.printf("[MQTT] Menghubungkan ke %s:%d (TLS=%d)...\n",
                MQTT_BROKER, MQTT_PORT, MQTT_USE_TLS);
  esp_task_wdt_reset();

  bool connected = false;
  if (strlen(MQTT_USERNAME) > 0) {
    connected = mqttClient.connect(
      mqttClientId, MQTT_USERNAME, MQTT_PASSWORD,
      topicStatus, 0, true, "offline"
    );
  } else {
    connected = mqttClient.connect(
      mqttClientId,
      topicStatus, 0, true, "offline"
    );
  }
  esp_task_wdt_reset();

  if (connected) {
    Serial.println("[MQTT] Tersambung!");
    mqttClient.publish(topicStatus, "online", true);
    mqttClient.subscribe(topicCmd);
    publishMqttState(now);
    lastMqttStateMs = now;
  } else {
    Serial.printf("[MQTT] Gagal (rc=%d). Cek port %d / firewall kampus.\n",
                  mqttClient.state(), MQTT_PORT);
  }
}
#endif

#if VPS_INGEST_ENABLE
void postToVps(uint32_t now) {
  if (WiFi.status() != WL_CONNECTED) return;

  char json[1500];
  buildTelemetryJson(json, sizeof(json), now);
  esp_task_wdt_reset();
  {
    HTTPClient http;
    http.setConnectTimeout(4000);
    http.setTimeout(4000);
    http.setUserAgent("Mozilla/5.0");

    if (String(VPS_INGEST_URL).startsWith("https://")) {
      WiFiClientSecure client;
      client.setInsecure();
      if (http.begin(client, VPS_INGEST_URL)) {
        http.addHeader("Content-Type", "application/json");
        http.addHeader("x-api-key", VPS_API_KEY);
        int httpCode = http.POST((uint8_t *)json, strlen(json));
        Serial.printf("[VPS] POST status: %d\n", httpCode);
        http.end();
      }
    } else {
      if (http.begin(VPS_INGEST_URL)) {
        http.addHeader("Content-Type", "application/json");
        http.addHeader("x-api-key", VPS_API_KEY);
        int httpCode = http.POST((uint8_t *)json, strlen(json));
        Serial.printf("[VPS] POST status: %d\n", httpCode);
        http.end();
      }
    }
  }
  esp_task_wdt_reset();
}
#endif

// ================================================================
// SETUP & LOOP
// ================================================================
void setup() {
  Serial.begin(115200);
  Serial.printf("\n[SYS] Penyebab restart terakhir: %s\n", resetName());
  bootMs = millis();
  randomSeed((uint32_t)esp_random());

  writeRelay(PIN_RELAY_CH1, false);
  writeRelay(PIN_RELAY_CH2, false);
  writeRelay(PIN_RELAY_CH3, true);
  writeRelay(PIN_RELAY_CH4, false);

  if (PIN_RELAY_CH1 >= 0) pinMode(PIN_RELAY_CH1, OUTPUT);
  if (PIN_RELAY_CH2 >= 0) pinMode(PIN_RELAY_CH2, OUTPUT);
  pinMode(PIN_RELAY_CH3, OUTPUT);
  pinMode(PIN_RELAY_CH4, OUTPUT);

  ledcAttach(PIN_PJU_PWM, PJU_PWM_FREQ_HZ, PJU_PWM_RES_BITS);
  setPWM(0);
  setCh1(false);
  setCh2(false);
  setCh3(true);
  setCh4(false);

#if !SIMULATE_DATA
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
#endif
  if (initSensor()) {
    sampleSensor();
    lastSensorMs = millis();
  }

#if ENABLE_WEATHER && SIMULATE_WEATHER
  simulateWeather(bootMs);
  lastWeatherMs = bootMs;
#endif

  energyBegin();
  connectWiFi();

  server.on("/", HTTP_GET, handleRoot);
  server.on("/data", HTTP_GET, handleTelemetry);
  server.on("/api/telemetry", HTTP_GET, handleTelemetry);
  server.begin();

#if ENABLE_MQTT
  snprintf(topicState, sizeof(topicState), "%s/state", MQTT_BASE_TOPIC);
  snprintf(topicStatus, sizeof(topicStatus), "%s/status", MQTT_BASE_TOPIC);
  snprintf(topicCmd, sizeof(topicCmd), "%s/cmd", MQTT_BASE_TOPIC);
  uint32_t macTail = (uint32_t)(ESP.getEfuseMac() & 0xFFFFFFULL);
  snprintf(mqttClientId, sizeof(mqttClientId), "%s%06lx", MQTT_CLIENT_PREFIX, (unsigned long)macTail);

#if MQTT_USE_TLS
  mqttNetClient.setInsecure();
#endif
  mqttClient.setServer(MQTT_BROKER, MQTT_PORT);
  mqttClient.setBufferSize(2048);
  mqttClient.setCallback(onMqttMessage);
  mqttClient.setSocketTimeout(4);
  mqttClient.setKeepAlive(30);
#endif

  esp_task_wdt_config_t wdtCfg = {};
  wdtCfg.timeout_ms = 20000;
  wdtCfg.idle_core_mask = 0;
  wdtCfg.trigger_panic = true;
  if (esp_task_wdt_init(&wdtCfg) != ESP_OK) {
    esp_task_wdt_reconfigure(&wdtCfg);
  }
  esp_task_wdt_add(NULL);
}

void loop() {
  esp_task_wdt_reset();
  uint32_t now = millis();

  server.handleClient();
  manualService(now);

  // Sensor asli / simulasi tetap berjalan walaupun Wi-Fi belum tersambung
  if (!sensorOk) {
    if ((uint32_t)(now - lastSensorInitMs) >= 5000UL) {
      lastSensorInitMs = now;
      if (initSensor()) {
        sampleSensor();
        lastSensorMs = now;
      }
    }
  } else if ((uint32_t)(now - lastSensorMs) >= SENSOR_PERIOD_MS) {
    lastSensorMs = now;
    sampleSensor();
    energyAccumulate(now);
    dailyRestartCheck();
  }

#if ENABLE_WEATHER && SIMULATE_WEATHER
  if ((uint32_t)(now - lastWeatherMs) >= WEATHER_SIM_MS) {
    lastWeatherMs = now;
    simulateWeather(now);
  }
#endif

  // Manajemen Wi-Fi, NTP, Weather asli & MQTT
  static uint32_t netOkMs = 0;
  if (WiFi.status() != WL_CONNECTED) {
    netOkMs = now;
    if (wifiConnectedLog) {
      lastWifiCheckMs = now;           // beri waktu dulu di jaringan yang sama
      startWiFi();
      wifiConnectedLog = false;
      Serial.println("[WIFI] Koneksi terputus!");
    }
    if ((uint32_t)(now - lastWifiCheckMs) >= WIFI_TRY_MS) {
      lastWifiCheckMs = now;
      wifiUseEap = !wifiUseEap;
      startWiFi();
    }
  } else {
#if ENABLE_MQTT
    // Terhubung ke Wi-Fi tapi tidak bisa tembus ke broker (mis. MAC belum terdaftar)
    if (mqttClient.connected()) netOkMs = now;
    else if ((uint32_t)(now - netOkMs) >= NET_FAIL_MS) {
      netOkMs = now;
      lastWifiCheckMs = now;
      wifiConnectedLog = false;
      wifiUseEap = !wifiUseEap;
      startWiFi();
    }
#endif
    if (!wifiConnectedLog) {
      wifiConnectedLog = true;
      Serial.println("==============================");
      Serial.println(" WIFI BERHASIL TERHUBUNG!");
      Serial.println("==============================");
      Serial.print("SSID      : "); Serial.println(WiFi.SSID());
      Serial.print("IP Address: "); Serial.println(WiFi.localIP());
      Serial.print("RSSI      : "); Serial.print(WiFi.RSSI()); Serial.println(" dBm");
      Serial.print("Debug Web : http://"); Serial.println(WiFi.localIP());
      Serial.printf("Frontend  : %s?t=%s\n", FRONTEND_URL, MQTT_BASE_TOPIC);
#if ENABLE_WEATHER && !SIMULATE_WEATHER
      lastWeatherMs = now - WEATHER_REFRESH_MS;
#endif
    }

    if (!ntpConfigured) startNtp();
    pollNtp(now);
    if (timeSynced && (uint32_t)(now - lastNtpSyncMs) >= NTP_RESYNC_MS) {
      startNtp();
      lastNtpSyncMs = now;
    }

#if ENABLE_WEATHER && !SIMULATE_WEATHER
    uint32_t interval = (weatherFetchedOnce && !weather.ok) ? WEATHER_RETRY_MS : WEATHER_REFRESH_MS;
    if ((uint32_t)(now - lastWeatherMs) >= interval) {
      lastWeatherMs = now;
      weatherFetchedOnce = true;
      bool updated = fetchWeather();
#if ENABLE_MQTT
      if (updated && mqttClient.connected()) {
        publishMqttState(millis());
        lastMqttStateMs = millis();
      }
#endif
    }
#endif

#if ENABLE_MQTT
    ensureMqttConnected(now);
    if (mqttClient.connected()) {
      mqttClient.loop();
      if ((uint32_t)(now - lastMqttStateMs) >= MQTT_STATE_PERIOD_MS) {
        lastMqttStateMs = now;
        publishMqttState(now);
      }
    }
#endif

#if VPS_INGEST_ENABLE
    if ((uint32_t)(now - lastVpsMs) >= VPS_PERIOD_MS) {
      lastVpsMs = now;
      postToVps(now);
    }
#endif
  }

  // Kontrol proteksi & penjadwalan beban
  if (!sensorOk) {
    setPJUState(PJU_OFF);
    setCh4(false);
  } else if (bufFill > 0) {
    runProtection(now);

    if (pju.tripped) {
      setPJUState(PJU_OFF);
    } else {
      uint16_t minutes = 0;
      getLocalMinutesOfDay(now, minutes);
      PJUMode sch = modeFromSchedule(minutes);
      uint8_t duty = dutyFromSchedule(minutes);
      if (manPju == MP_OFF) sch = PJU_OFF;
      else if (manPju == MP_FULL) sch = PJU_FULL_100;
      else if (manPju == MP_DIM) { sch = PJU_DIM; duty = (uint8_t)(((unsigned)manDutyPct * PJU_PWM_MAX + 50U) / 100U); }
      setPJUState(sch, duty);
    }
  }

  servicePJUInterlock(now);

  // Tetap cetak contoh JSON di Serial Monitor meski belum tersambung MQTT
  if ((uint32_t)(now - lastSerialLogMs) >= SERIAL_LOG_MS) {
    lastSerialLogMs = now;
    Serial.printf("[PJU] alasan=%s mode=%s pwm=%u ch2=%d V=%.2f manual=%s\n",
                  pjuReason(now), pjuModeName(pjuApplied), (unsigned)pjuDuty, ch2State ? 1 : 0, voltageV, manPjuName());
#if ENABLE_MQTT
    if (!mqttClient.connected()) {
      char json[1500];
      buildTelemetryJson(json, sizeof(json), now);
      Serial.println(json);
    }
#else
    char json[1500];
    buildTelemetryJson(json, sizeof(json), now);
    Serial.println(json);
#endif
  }

  delay(1);
}
