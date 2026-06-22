/*
 * PlantsMonitor — мониторинг влажности почвы на ESP32
 * ---------------------------------------------------
 * 4 ёмкостных датчика HW-380 -> ADC ESP32
 *   Датчик 1 -> GPIO35  (ADC1)  OK
 *   Датчик 2 -> GPIO32  (ADC1)  OK
 *   Датчик 3 -> GPIO33  (ADC1)  OK
 *   Датчик 4 -> GPIO34  (ADC1)  OK
 *   Все пины на блоке ADC1 -> корректно работают одновременно с Wi-Fi.
 *
 * Возможности:
 *   - Веб-страница в стиле Apple (Tailwind CDN + Chart.js)
 *   - Мгновенные значения по каждому датчику
 *   - История за 7 дней: среднее за каждые 6 часов (28 точек)
 *   - История хранится в NVS (Preferences) -> переживает перезагрузку
 *   - Время через NTP, корзины истории выровнены по 6-часовым границам
 *   - mDNS: доступ по адресу http://plants.local
 *
 * Библиотеки: только встроенные в ESP32 Arduino Core (WiFi, WebServer,
 *   ESPmDNS, Preferences, time). Chart.js и Tailwind грузятся из CDN в браузере.
 *
 * HTML-страницы вынесены в webpages.h (INDEX_HTML, CALIB_HTML).
 */

#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include <Preferences.h>
#include <time.h>

// Учётные данные Wi-Fi хранятся в secrets.h (он в .gitignore).
// Скопируйте secrets.example.h -> secrets.h и впишите свои SSID/пароль.
#include "secrets.h"
#include "webpages.h"

// Пароль для OTA-прошивки по Wi-Fi (задаётся в secrets.h).
// Пустая строка = OTA без пароля (не рекомендуется).
#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""
#endif

// ====================== НАСТРОЙКИ ПОЛЬЗОВАТЕЛЯ ======================

// --- Датчики ---
const int   NUM_SENSORS = 4;
const int   SENSOR_PINS[NUM_SENSORS] = { 35, 32, 33, 34 };  // все ADC1 — работают вместе с Wi-Fi
const char* SENSOR_NAMES[NUM_SENSORS] = {
  "Растение 1", "Растение 2", "Растение 3", "Растение 4"
};

// --- Калибровка датчиков (12-битный ADC: 0..4095) ---
// Для ёмкостных датчиков: "сухо" = большое значение, "мокро" = маленькое.
// Снимите значения вашим датчиком (в воздухе и в стакане воды) и впишите сюда.
// Можно задать индивидуально для каждого датчика — здесь общие значения по умолчанию.
int AIR_VALUE[NUM_SENSORS]   = { 3000, 3000, 3000, 3000 };  // сухо  -> 0 %
int WATER_VALUE[NUM_SENSORS] = { 1300, 1300, 1300, 1300 };  // мокро -> 100 %

// ===================================================================

// --- Параметры истории ---
static const int BUCKET_HOURS   = 6;
static const long BUCKET_SECONDS = (long)BUCKET_HOURS * 3600L;          // 21600
static const int HISTORY_DAYS   = 7;
static const int NUM_BUCKETS    = HISTORY_DAYS * 24 / BUCKET_HOURS;     // 28

// --- Интервалы (мс) ---
static const unsigned long LIVE_INTERVAL_MS    = 2UL * 1000UL;         // обновлять «живые» значения каждые 2 с
static const unsigned long SAMPLE_INTERVAL_MS  = 30UL * 1000UL;        // накапливать в историю каждые 30 с
static const unsigned long PERSIST_INTERVAL_MS = 10UL * 60UL * 1000UL; // сохранять в NVS каждые 10 мин

// --- Структура хранения в NVS ---
struct PersistData {
  uint32_t magic;                          // признак валидности
  uint32_t currentBucketId;                // id текущей (накапливаемой) корзины
  double   sum[NUM_SENSORS];               // суммы % текущей корзины
  uint32_t count;                          // число замеров в текущей корзине
  uint32_t numHistory;                     // сколько завершённых корзин (0..NUM_BUCKETS)
  uint32_t histBucketId[NUM_BUCKETS];      // id завершённых корзин (от старой к новой)
  float    histAvg[NUM_BUCKETS][NUM_SENSORS];
};

static const uint32_t MAGIC = 0x504C4E54; // 'PLNT'

// --- Калибровка (хранится отдельным ключом в NVS) ---
struct CalibData {
  uint32_t magic;
  int air[NUM_SENSORS];
  int water[NUM_SENSORS];
};
static const uint32_t CALIB_MAGIC = 0x43414C42; // 'CALB'

// --- Названия растений (хранятся отдельным ключом в NVS) ---
// 48 байт на имя — около 23 кириллических символов в UTF-8.
static const int MAX_NAME_LEN = 48;
struct NamesData {
  uint32_t magic;
  char name[NUM_SENSORS][MAX_NAME_LEN];
};
static const uint32_t NAMES_MAGIC = 0x4E414D45; // 'NAME'

// Текущие названия растений (рантайм): дефолты из SENSOR_NAMES, переопределяются NVS.
char sensorNames[NUM_SENSORS][MAX_NAME_LEN];

PersistData pdata;
Preferences prefs;
WebServer server(80);

// Текущие («живые») значения для отображения
float livePct[NUM_SENSORS] = {0};
int   liveRaw[NUM_SENSORS] = {0};

bool timeSynced = false;

unsigned long lastLiveMs    = 0;
unsigned long lastSampleMs  = 0;
unsigned long lastPersistMs = 0;

// ---------- Время ----------
bool checkTimeSynced() {
  time_t now = time(nullptr);
  return now > 1600000000; // > 2020-09
}

uint32_t nowEpoch() {
  return (uint32_t)time(nullptr);
}

// ---------- NVS ----------
void loadPersist() {
  prefs.begin("plants", false);
  size_t len = prefs.getBytesLength("data");
  if (len == sizeof(PersistData)) {
    prefs.getBytes("data", &pdata, sizeof(PersistData));
    if (pdata.magic == MAGIC) {
      Serial.printf("История загружена из NVS: %u завершённых корзин\n", pdata.numHistory);
      return;
    }
  }
  // Инициализация «с нуля»
  memset(&pdata, 0, sizeof(PersistData));
  pdata.magic = MAGIC;
  Serial.println("История в NVS не найдена — начинаем с чистого листа");
}

void savePersist() {
  pdata.magic = MAGIC;
  prefs.putBytes("data", &pdata, sizeof(PersistData));
  lastPersistMs = millis();
}

void loadCalib() {
  size_t len = prefs.getBytesLength("calib");
  if (len == sizeof(CalibData)) {
    CalibData c;
    prefs.getBytes("calib", &c, sizeof(CalibData));
    if (c.magic == CALIB_MAGIC) {
      for (int i = 0; i < NUM_SENSORS; i++) {
        AIR_VALUE[i]   = c.air[i];
        WATER_VALUE[i] = c.water[i];
      }
      Serial.println("Калибровка загружена из NVS");
      return;
    }
  }
  Serial.println("Калибровка в NVS не найдена — используются значения по умолчанию");
}

void saveCalib() {
  CalibData c;
  c.magic = CALIB_MAGIC;
  for (int i = 0; i < NUM_SENSORS; i++) {
    c.air[i]   = AIR_VALUE[i];
    c.water[i] = WATER_VALUE[i];
  }
  prefs.putBytes("calib", &c, sizeof(CalibData));
}

void loadNames() {
  // дефолты из кода
  for (int i = 0; i < NUM_SENSORS; i++) {
    strncpy(sensorNames[i], SENSOR_NAMES[i], MAX_NAME_LEN - 1);
    sensorNames[i][MAX_NAME_LEN - 1] = '\0';
  }
  size_t len = prefs.getBytesLength("names");
  if (len == sizeof(NamesData)) {
    NamesData n;
    prefs.getBytes("names", &n, sizeof(NamesData));
    if (n.magic == NAMES_MAGIC) {
      for (int i = 0; i < NUM_SENSORS; i++) {
        n.name[i][MAX_NAME_LEN - 1] = '\0'; // страховка
        if (n.name[i][0] != '\0') {         // пустое имя -> остаётся дефолт
          strncpy(sensorNames[i], n.name[i], MAX_NAME_LEN - 1);
          sensorNames[i][MAX_NAME_LEN - 1] = '\0';
        }
      }
      Serial.println("Названия растений загружены из NVS");
      return;
    }
  }
  Serial.println("Названия в NVS не найдены — используются значения по умолчанию");
}

void saveNames() {
  NamesData n;
  memset(&n, 0, sizeof(NamesData));
  n.magic = NAMES_MAGIC;
  for (int i = 0; i < NUM_SENSORS; i++) {
    strncpy(n.name[i], sensorNames[i], MAX_NAME_LEN - 1);
    n.name[i][MAX_NAME_LEN - 1] = '\0';
  }
  prefs.putBytes("names", &n, sizeof(NamesData));
}

// Экранирование строки для вставки в JSON.
String jsonEscape(const char* s) {
  String o;
  for (const char* p = s; *p; p++) {
    char c = *p;
    switch (c) {
      case '"':  o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n";  break;
      case '\r': o += "\\r";  break;
      case '\t': o += "\\t";  break;
      default:   o += c;       break;
    }
  }
  return o;
}

// ---------- Чтение датчиков ----------
float rawToPercent(int raw, int idx) {
  long span = AIR_VALUE[idx] - WATER_VALUE[idx];
  if (span == 0) return 0;
  float pct = (float)(AIR_VALUE[idx] - raw) * 100.0f / (float)span;
  if (pct < 0)   pct = 0;
  if (pct > 100) pct = 100;
  return pct;
}

void readSensors() {
  for (int i = 0; i < NUM_SENSORS; i++) {
    long acc = 0;
    const int N = 16;
    for (int s = 0; s < N; s++) {
      acc += analogRead(SENSOR_PINS[i]);
    }
    int raw = acc / N;
    liveRaw[i] = raw;
    livePct[i] = rawToPercent(raw, i);
  }
}

// ---------- Логика истории ----------
void pushHistoryBucket(uint32_t bucketId) {
  // вычисляем средние текущей корзины
  float avg[NUM_SENSORS];
  for (int i = 0; i < NUM_SENSORS; i++) {
    avg[i] = (pdata.count > 0) ? (float)(pdata.sum[i] / pdata.count) : 0.0f;
  }
  if (pdata.numHistory < (uint32_t)NUM_BUCKETS) {
    int idx = pdata.numHistory;
    pdata.histBucketId[idx] = bucketId;
    for (int i = 0; i < NUM_SENSORS; i++) pdata.histAvg[idx][i] = avg[i];
    pdata.numHistory++;
  } else {
    // сдвигаем (выкидываем самую старую)
    for (int k = 1; k < NUM_BUCKETS; k++) {
      pdata.histBucketId[k - 1] = pdata.histBucketId[k];
      for (int i = 0; i < NUM_SENSORS; i++) pdata.histAvg[k - 1][i] = pdata.histAvg[k][i];
    }
    int idx = NUM_BUCKETS - 1;
    pdata.histBucketId[idx] = bucketId;
    for (int i = 0; i < NUM_SENSORS; i++) pdata.histAvg[idx][i] = avg[i];
  }
}

void resetAccum() {
  for (int i = 0; i < NUM_SENSORS; i++) pdata.sum[i] = 0;
  pdata.count = 0;
}

void sampleTick() {
  // используем последние «живые» значения (обновляются в loop каждые LIVE_INTERVAL_MS)
  if (!timeSynced) {
    timeSynced = checkTimeSynced();
    if (!timeSynced) return; // пока нет времени — копим только «живые» значения
  }

  uint32_t bid = nowEpoch() / BUCKET_SECONDS;

  if (pdata.currentBucketId == 0) {
    pdata.currentBucketId = bid;
    resetAccum();
  }

  if (bid != pdata.currentBucketId) {
    // завершаем предыдущую корзину
    pushHistoryBucket(pdata.currentBucketId);
    pdata.currentBucketId = bid;
    resetAccum();
    savePersist();
  }

  // накапливаем
  for (int i = 0; i < NUM_SENSORS; i++) pdata.sum[i] += livePct[i];
  pdata.count++;
}

// ---------- JSON API ----------
String buildJson() {
  String j = "{";
  j += "\"time\":" + String(nowEpoch());
  j += ",\"synced\":" + String(timeSynced ? "true" : "false");
  j += ",\"bucketHours\":" + String(BUCKET_HOURS);
  j += ",\"days\":" + String(HISTORY_DAYS);

  // живые значения
  j += ",\"sensors\":[";
  for (int i = 0; i < NUM_SENSORS; i++) {
    if (i) j += ",";
    j += "{\"name\":\"" + jsonEscape(sensorNames[i]) + "\"";
    j += ",\"pin\":" + String(SENSOR_PINS[i]);
    j += ",\"raw\":" + String(liveRaw[i]);
    j += ",\"pct\":" + String(livePct[i], 1);
    j += "}";
  }
  j += "]";

  // история (завершённые корзины + текущая частичная)
  j += ",\"history\":[";
  bool first = true;
  for (uint32_t k = 0; k < pdata.numHistory; k++) {
    if (!first) j += ",";
    first = false;
    uint32_t startEpoch = pdata.histBucketId[k] * BUCKET_SECONDS;
    j += "{\"t\":" + String(startEpoch) + ",\"v\":[";
    for (int i = 0; i < NUM_SENSORS; i++) {
      if (i) j += ",";
      j += String(pdata.histAvg[k][i], 1);
    }
    j += "]}";
  }
  // текущая частичная корзина как последняя точка «сейчас»
  if (timeSynced && pdata.count > 0) {
    if (!first) j += ",";
    first = false;
    uint32_t startEpoch = pdata.currentBucketId * BUCKET_SECONDS;
    j += "{\"t\":" + String(startEpoch) + ",\"partial\":true,\"v\":[";
    for (int i = 0; i < NUM_SENSORS; i++) {
      if (i) j += ",";
      j += String((float)(pdata.sum[i] / pdata.count), 1);
    }
    j += "]}";
  }
  j += "]";

  j += "}";
  return j;
}

// ---------- HTTP-обработчики ----------
void handleRoot() {
  server.send_P(200, "text/html; charset=utf-8", INDEX_HTML);
}
void handleData() {
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", buildJson());
}
void handleCalibPage() {
  server.send_P(200, "text/html; charset=utf-8", CALIB_HTML);
}
void handleCalibGet() {
  String j = "{\"sensors\":[";
  for (int i = 0; i < NUM_SENSORS; i++) {
    if (i) j += ",";
    j += "{\"name\":\"" + jsonEscape(sensorNames[i]) + "\"";
    j += ",\"pin\":" + String(SENSOR_PINS[i]);
    j += ",\"raw\":" + String(liveRaw[i]);
    j += ",\"pct\":" + String(livePct[i], 1);
    j += ",\"air\":" + String(AIR_VALUE[i]);
    j += ",\"water\":" + String(WATER_VALUE[i]);
    j += "}";
  }
  j += "]}";
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", j);
}
void handleCalibPost() {
  for (int i = 0; i < NUM_SENSORS; i++) {
    String ka = "air" + String(i);
    String kw = "water" + String(i);
    if (server.hasArg(ka)) {
      int v = server.arg(ka).toInt();
      AIR_VALUE[i] = constrain(v, 0, 4095);
    }
    if (server.hasArg(kw)) {
      int v = server.arg(kw).toInt();
      WATER_VALUE[i] = constrain(v, 0, 4095);
    }
  }
  saveCalib();
  // пересчитать живые проценты под новую калибровку
  for (int i = 0; i < NUM_SENSORS; i++) livePct[i] = rawToPercent(liveRaw[i], i);
  server.send(200, "application/json", "{\"ok\":true}");
}

// Переименование растений. Принимает аргументы name0..name{N-1}
// (передавать можно как все, так и только изменённые).
void handleNamesPost() {
  for (int i = 0; i < NUM_SENSORS; i++) {
    String key = "name" + String(i);
    if (!server.hasArg(key)) continue;
    String v = server.arg(key);
    v.trim();
    if (v.length() == 0) continue;            // пустое имя игнорируем
    strncpy(sensorNames[i], v.c_str(), MAX_NAME_LEN - 1);
    sensorNames[i][MAX_NAME_LEN - 1] = '\0';
  }
  saveNames();
  // вернём актуальные названия
  String j = "{\"ok\":true,\"names\":[";
  for (int i = 0; i < NUM_SENSORS; i++) {
    if (i) j += ",";
    j += "\"" + jsonEscape(sensorNames[i]) + "\"";
  }
  j += "]}";
  server.send(200, "application/json", j);
}

// ---------- Setup / Loop ----------
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== PlantsMonitor ===");

  analogReadResolution(12);                 // 0..4095
  for (int i = 0; i < NUM_SENSORS; i++) {
    analogSetPinAttenuation(SENSOR_PINS[i], ADC_11db); // полный диапазон ~0..3.3В
  }

  loadPersist();
  loadCalib();
  loadNames();

  // Wi-Fi
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Подключение к Wi-Fi");
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("IP-адрес: ");
    Serial.println(WiFi.localIP());
    if (MDNS.begin("plants")) {
      MDNS.addService("http", "tcp", 80);
      Serial.println("Доступно по адресу: http://plants.local");
    }
  } else {
    Serial.println("Не удалось подключиться к Wi-Fi (проверьте SSID/пароль)");
  }

  // NTP (UTC); локализация времени — на стороне браузера
  configTime(0, 0, "pool.ntp.org", "time.nist.gov", "time.google.com");

  // OTA — прошивка по Wi-Fi
  ArduinoOTA.setHostname("plants");
  if (strlen(OTA_PASSWORD) > 0) ArduinoOTA.setPassword(OTA_PASSWORD);
  ArduinoOTA.onStart([]() {
    Serial.println("OTA: начало обновления, приостанавливаю работу");
  });
  ArduinoOTA.onEnd([]() {
    Serial.println("\nOTA: загрузка завершена, перезагрузка");
  });
  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    Serial.printf("OTA: %u%%\r", (progress * 100) / total);
  });
  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("OTA: ошибка %u\n", error);
  });
  ArduinoOTA.begin();
  Serial.println("OTA готов (сетевой порт 'plants', http-порт прошивки 3232)");

  // первый замер сразу
  readSensors();

  server.on("/", handleRoot);
  server.on("/api/data", handleData);
  server.on("/calibrate", handleCalibPage);
  server.on("/api/calib", HTTP_GET, handleCalibGet);
  server.on("/api/calib", HTTP_POST, handleCalibPost);
  server.on("/api/names", HTTP_POST, handleNamesPost);
  server.onNotFound([]() { server.send(404, "text/plain", "Not found"); });
  server.begin();
  Serial.println("HTTP-сервер запущен");

  lastLiveMs    = millis();
  lastSampleMs  = millis();
  lastPersistMs = millis();
}

void loop() {
  ArduinoOTA.handle();
  server.handleClient();

  unsigned long now = millis();

  if (now - lastLiveMs >= LIVE_INTERVAL_MS) {
    lastLiveMs = now;
    readSensors();
  }

  if (now - lastSampleMs >= SAMPLE_INTERVAL_MS) {
    lastSampleMs = now;
    sampleTick();
  }

  if (now - lastPersistMs >= PERSIST_INTERVAL_MS) {
    savePersist();
  }

  // Переподключение Wi-Fi при обрыве
  static unsigned long lastWifiCheck = 0;
  if (now - lastWifiCheck > 30000) {
    lastWifiCheck = now;
    if (WiFi.status() != WL_CONNECTED) {
      WiFi.reconnect();
    }
  }
}
