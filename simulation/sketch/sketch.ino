/*
 * Time-Restricted and Proximity-Aware Wireless Pet Feeder
 * CEN4100 – Internet of Things | Kübra Nur Türdü
 *
 * Yem yalnızca iki koşul aynı anda sağlandığında verilir:
 *   1) Hayvan kaba yakın (mesafe < 15 cm, en az 2 sn boyunca)
 *   2) Son beslemeden bu yana bekleme süresi doldu
 * Her karar (FED / REJECTED) HTTP POST ile backend'e gönderilir.
 */
#include <WiFi.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <ESP32Servo.h>
#include <time.h>

// ---------- Ağ ayarları ----------
const char* WIFI_SSID     = "Wokwi-GUEST";
const char* WIFI_PASSWORD = "";
// Simülasyonda herkese açık bir test sunucusu kullanılıyor.
// Gerçek kurulumda: "http://<bilgisayarın-IP-adresi>:8000/feed-log"
const char* BACKEND_URL   = "http://httpbin.org/post";
const char* DEVICE_ID     = "feeder-01";

// ---------- Pinler ----------
const int TRIG_PIN  = 5;
const int ECHO_PIN  = 19;
const int SERVO_PIN = 18;

// ---------- Algoritma parametreleri ----------
const float         DISTANCE_THRESHOLD_CM = 15.0;  // Yakınlık eşiği
const unsigned long DEBOUNCE_MS           = 2000;  // Hayvan en az 2 sn yakında kalmalı
const unsigned long LEAVE_MS              = 1000;  // "Uzaklaştı" demek için 1 sn uzakta kalmalı
const long          WAIT_TIME_S           = 30;    // Demo: 30 sn (gerçekte örn. 2 saat = 7200)
const unsigned long PORTION_OPEN_MS       = 1500;  // Porsiyon: kapağın açık kalma süresi
const int           SERVO_CLOSED_ANGLE    = 0;
const int           SERVO_OPEN_ANGLE      = 90;

// ---------- Durum makinesi (state machine) ----------
enum State { IDLE, DETECTING, HANDLED };
State state = IDLE;
unsigned long detectStartMs = 0;
unsigned long leaveStartMs  = 0;

Servo servo;
Preferences prefs;
time_t lastFeedTime = 0;   // Son besleme zamanı (epoch). Kalıcı hafızada saklanır.

// ---------- Yardımcı fonksiyonlar ----------
float readDistanceCm() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  unsigned long duration = pulseIn(ECHO_PIN, HIGH, 30000);  // 30 ms zaman aşımı
  if (duration == 0) return 999.0;                         // Yankı yok = uzakta
  return duration * 0.0343 / 2.0;
}

String timestampNow(time_t t) {
  struct tm info;
  localtime_r(&t, &info);
  char buf[25];
  strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &info);
  return String(buf);
}

void sendLog(const char* status, float distance, long secondsSinceLast, long remaining) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("   [HTTP] Wi-Fi yok, kayit gonderilemedi");
    return;
  }
  String json = "{";
  json += "\"device_id\":\"" + String(DEVICE_ID) + "\",";
  json += "\"status\":\"" + String(status) + "\",";
  json += "\"distance_cm\":" + String(distance, 1) + ",";
  json += "\"seconds_since_last_feed\":" + String(secondsSinceLast) + ",";
  json += "\"remaining_wait_s\":" + String(remaining) + ",";
  json += "\"timestamp\":\"" + timestampNow(time(nullptr)) + "\"";
  json += "}";

  HTTPClient http;
  http.begin(BACKEND_URL);
  http.addHeader("Content-Type", "application/json");
  unsigned long t0 = millis();
  int code = http.POST(json);
  unsigned long latency = millis() - t0;
  http.end();

  Serial.printf("   [HTTP] %s -> kod: %d, gecikme: %lu ms\n", json.c_str(), code, latency);
}

void dispenseFood() {
  servo.write(SERVO_OPEN_ANGLE);
  delay(PORTION_OPEN_MS);
  servo.write(SERVO_CLOSED_ANGLE);
}

void handlePetArrival(float distance) {
  time_t now = time(nullptr);
  long sinceLast = (lastFeedTime == 0) ? -1 : (long)(now - lastFeedTime);
  bool waitOver = (lastFeedTime == 0) || (sinceLast >= WAIT_TIME_S);

  if (waitOver) {
    Serial.println(">> FED: Hayvan yakin ve bekleme suresi doldu, yem veriliyor.");
    dispenseFood();
    lastFeedTime = now;
    prefs.putLong("lastFeed", (long)lastFeedTime);   // Elektrik kesilse de unutulmaz
    sendLog("FED", distance, sinceLast, 0);
  } else {
    long remaining = WAIT_TIME_S - sinceLast;
    Serial.printf(">> REJECTED: Hayvan yakin ama bekleme suresi dolmadi (%ld sn kaldi).\n", remaining);
    sendLog("REJECTED", distance, sinceLast, remaining);
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  servo.attach(SERVO_PIN);
  servo.write(SERVO_CLOSED_ANGLE);

  Serial.print("Wi-Fi'a baglaniliyor");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD, 6);   // ", 6" sadece Wokwi icin; gercek cihazda: WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) { delay(250); Serial.print("."); }
  Serial.println(" baglandi!");

  configTime(3 * 3600, 0, "time.google.com", "pool.ntp.org", "time.nist.gov");
  Serial.print("Saat aliniyor");
  struct tm info;
  while (!getLocalTime(&info, 1000)) { Serial.print("."); }
  Serial.println(" tamam! Su an: " + timestampNow(time(nullptr)));

  prefs.begin("feeder", false);
  lastFeedTime = (time_t)prefs.getLong("lastFeed", 0);
  if (lastFeedTime == 0) Serial.println("Kayitli besleme yok (ilk calistirma).");
  else Serial.println("Son besleme (hafizadan): " + timestampNow(lastFeedTime));

  Serial.printf("Ayarlar: esik=%.0f cm, debounce=%lu ms, bekleme=%ld sn\n",
                DISTANCE_THRESHOLD_CM, DEBOUNCE_MS, WAIT_TIME_S);
  Serial.println("Sistem hazir. Hayvan bekleniyor...");
}

void loop() {
  float distance = readDistanceCm();
  bool near = distance < DISTANCE_THRESHOLD_CM;

  switch (state) {
    case IDLE:
      if (near) {
        state = DETECTING;
        detectStartMs = millis();
        Serial.printf("Yaklasma algilandi (%.1f cm), dogrulaniyor...\n", distance);
      }
      break;

    case DETECTING:
      if (!near) {
        state = IDLE;
        Serial.println("Kisa sureli algilama, yok sayildi (debounce).");
      } else if (millis() - detectStartMs >= DEBOUNCE_MS) {
        handlePetArrival(distance);
        state = HANDLED;      // Hayvan uzaklaşana kadar yeni karar verilmez
        leaveStartMs = 0;
      }
      break;

    case HANDLED:
      if (near) {
        leaveStartMs = 0;
      } else if (leaveStartMs == 0) {
        leaveStartMs = millis();
      } else if (millis() - leaveStartMs >= LEAVE_MS) {
        state = IDLE;
        Serial.println("Hayvan uzaklasti.");
      }
      break;
  }
  delay(100);
}
