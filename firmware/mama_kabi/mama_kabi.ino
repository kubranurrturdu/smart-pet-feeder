/*
  Akilli Mama Kabi - ESP32 ana kodu

  Kapak SADECE iki kosul birlikte saglaninca acilir:
    1) Hayvan sensore 15 cm'den yakin ve en az 2 sn orada kaliyor
    2) Son beslemeden beri bekleme suresi (varsayilan 15 sn) dolmus
  Her karar (FED / REJECTED) Wi-Fi uzerinden bilgisayardaki panele kaydedilir.
  Panelden bekleme suresi degistirilebilir ve "Simdi besle" komutu gonderilebilir;
  bu komut da bekleme suresine uyar.

  Baglanti: Trig -> D5, Echo -> D19, Servo sinyal -> D18
*/
#include <WiFi.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <ESP32Servo.h>
#include <time.h>

// ================== BURAYI DEGISTIR ==================
const char* WIFI_SSID     = "WIFI_ADI";        // telefon hotspot adi (2,4 GHz)
const char* WIFI_PASSWORD = "WIFI_SIFRESI"; // hotspot sifresi
const char* BACKEND_URL   = "http://BILGISAYAR_IP:8001";  // sunucunun (laptop) hotspot'taki adresi
// =====================================================

const char* DEVICE_ID = "mama-kabi-1";

// ---- Pinler ----
const int TRIG = 5;
const int ECHO = 19;
const int SERVO_PIN = 18;

// ---- Ayarlar ----
const float ESIK_CM = 15.0;              // bu mesafeden yakinsa "hayvan geldi"
const unsigned long DEBOUNCE_MS = 2000;  // en az 2 sn yakinda kalmali
const unsigned long UZAK_MS = 1000;      // yeni karar icin 1 sn uzaklasmali
const unsigned long PORSIYON_MS = 1500;  // kapak 1,5 sn acik kalir
const unsigned long KOMUT_ARALIK_MS = 1000;  // panele her saniye durum bildir
const int KAPALI_ACI = 0;
const int ACIK_ACI = 90;
unsigned long beklemeS = 15;             // iki besleme arasi sure (panelden degisir)

Servo servo;
Preferences hafiza;
bool saatHazir = false;
time_t sonBeslemeEpoch = 0;              // kalici hafizada tutulur
bool beslendiMillis = false;             // saat alinamazsa yedek sayac
unsigned long sonBeslemeMillis = 0;

unsigned long yakinBaslangic = 0;
unsigned long uzakBaslangic = 0;
bool kararVerildi = false;
unsigned long sonKomut = 0;
unsigned long sonWifiDeneme = 0;
unsigned long sonGeriSayim = 0;
long sonYazilanKalan = -1;

// ---------- yardimci fonksiyonlar ----------
float mesafeOlc() {
  digitalWrite(TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG, LOW);
  long sure = pulseIn(ECHO, HIGH, 30000);
  if (sure == 0) return -1;
  return sure * 0.0343 / 2;
}

String zamanDamgasi() {
  if (!saatHazir) return "";
  time_t t = time(nullptr);
  struct tm z;
  localtime_r(&t, &z);
  char buf[25];
  strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &z);
  return String(buf);
}

// Son beslemeden beri gecen saniye. Hic beslenmediyse -1.
long gecenSaniye() {
  if (saatHazir && sonBeslemeEpoch > 0) return (long)(time(nullptr) - sonBeslemeEpoch);
  if (beslendiMillis) return (long)((millis() - sonBeslemeMillis) / 1000);
  return -1;
}

// Bir sonraki beslemeye kalan saniye. 0 = besleme serbest.
long kalanSaniye() {
  long gecen = gecenSaniye();
  if (gecen < 0 || gecen >= (long)beklemeS) return 0;
  return (long)beklemeS - gecen;
}

void beslemeyiKaydet() {
  beslendiMillis = true;
  sonBeslemeMillis = millis();
  if (saatHazir) {
    sonBeslemeEpoch = time(nullptr);
    hafiza.putLong64("son", (int64_t)sonBeslemeEpoch);  // elektrik kesilse de unutulmaz
  }
}

void kayitGonder(const char* durum, const char* kaynak, float cm, long kalan) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("   Wi-Fi yok, kayit gonderilemedi");
    return;
  }
  String govde = String("{\"device_id\":\"") + DEVICE_ID +
                 "\",\"status\":\"" + durum +
                 "\",\"source\":\"" + kaynak +
                 "\",\"distance_cm\":" + String(cm, 1) +
                 ",\"remaining_s\":" + String(kalan) +
                 ",\"timestamp\":\"" + zamanDamgasi() + "\"}";
  int kod = -1;
  for (int deneme = 0; deneme < 2 && kod != 200; deneme++) {   // basarisizsa 1 kez daha dene
    HTTPClient http;
    http.setConnectTimeout(2000);
    http.setTimeout(3000);
    http.begin(String(BACKEND_URL) + "/feed-log");
    http.addHeader("Content-Type", "application/json");
    kod = http.POST(govde);
    http.end();
    if (kod != 200) delay(300);
  }
  Serial.print("   kayit gonderildi, kod: ");
  Serial.println(kod);   // 200 = basarili, -1 = backend'e ulasilamadi
}

// Once kaydet ve panele bildir, SONRA kapagi ac.
// Servo akim cekip kart yeniden baslasa bile FED kaydi kaybolmaz.
// Servoyu tek hamlede degil adim adim dondur: ani akim cekisi azalir,
// boylece kart voltaj dusmesi yuzunden yeniden baslamaz.
void servoYavas(int baslangic, int hedef) {
  int adim = (hedef > baslangic) ? 2 : -2;
  for (int a = baslangic; a != hedef; a += adim) {
    if ((adim > 0 && a > hedef) || (adim < 0 && a < hedef)) break;
    servo.write(a);
    delay(12);
  }
  servo.write(hedef);
}

void besle(const char* kaynak, float cm) {
  beslemeyiKaydet();
  kayitGonder("FED", kaynak, cm, 0);
  servoYavas(KAPALI_ACI, ACIK_ACI);
  delay(PORSIYON_MS);
  servoYavas(ACIK_ACI, KAPALI_ACI);
  delay(200);
}

// Panelden bekleme suresini ve "simdi besle" komutunu al
void komutSor() {
  if (WiFi.status() != WL_CONNECTED) return;
  HTTPClient http;
  http.setConnectTimeout(1500);
  http.setTimeout(1500);
  String url = String(BACKEND_URL) + "/command?device_id=" + DEVICE_ID +
               "&ip=" + WiFi.localIP().toString() + "&rssi=" + String(WiFi.RSSI()) +
               "&remaining=" + String(kalanSaniye());
  http.begin(url);
  int kod = http.GET();
  if (kod == 200) {
    String cevap = http.getString();
    int i = cevap.indexOf("\"wait_s\":");
    if (i >= 0) {
      long yeni = cevap.substring(i + 9).toInt();
      if (yeni >= 5 && (unsigned long)yeni != beklemeS) {
        beklemeS = yeni;
        hafiza.putULong("bekleme", beklemeS);
        Serial.print("Panelden yeni bekleme suresi: ");
        Serial.print(beklemeS);
        Serial.println(" sn");
      }
    }
    if (cevap.indexOf("\"feed_now\":true") >= 0) {
      // Panelden "Simdi besle": sensorle ayni kontrol uygulanir.
      // Bekleme suresi dolmadiysa kapak acilmaz, REJECTED (manual) kaydedilir.
      long kalan = kalanSaniye();
      if (kalan == 0) {
        Serial.println(">> FED (panelden 'Simdi besle') - kapak aciliyor");
        besle("manual", -1);
      } else {
        Serial.print(">> REJECTED (panelden 'Simdi besle') - ");
        Serial.print(kalan);
        Serial.println(" sn kaldi");
        kayitGonder("REJECTED", "manual", -1, kalan);
      }
    }
  }
  http.end();
}

void wifiBaglan() {
  Serial.print("Wi-Fi'a baglaniliyor");
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long bas = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - bas < 20000) {
    delay(500);
    Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print(" baglandi! IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println(" BAGLANAMADI. Ad/sifre ve 2,4 GHz ag olup olmadigini kontrol et.");
  }
}

void saatAl() {
  if (WiFi.status() != WL_CONNECTED) return;
  Serial.print("Saat aliniyor");
  configTime(3 * 3600, 0, "pool.ntp.org", "time.google.com", "time.windows.com");  // Turkiye UTC+3
  unsigned long bas = millis();
  while (time(nullptr) < 1700000000 && millis() - bas < 10000) {
    delay(500);
    Serial.print(".");
  }
  saatHazir = time(nullptr) >= 1700000000;
  if (saatHazir) {
    Serial.print(" tamam! Su an: ");
    Serial.println(zamanDamgasi());
  } else {
    Serial.println(" alinamadi, dahili sayac kullanilacak.");
  }
}

// ---------- ana program ----------
void setup() {
  Serial.begin(115200);
  delay(300);
  pinMode(TRIG, OUTPUT);
  pinMode(ECHO, INPUT);
  servo.setPeriodHertz(50);
  servo.attach(SERVO_PIN, 500, 2400);
  servo.write(KAPALI_ACI);

  hafiza.begin("mamakabi", false);
  beklemeS = hafiza.getULong("bekleme", 15);
  sonBeslemeEpoch = (time_t)hafiza.getLong64("son", 0);

  Serial.println();
  Serial.println("=== Akilli Mama Kabi ===");
  esp_reset_reason_t sebep = esp_reset_reason();
  if (sebep == ESP_RST_BROWNOUT) {
    Serial.println("!! UYARI: Kart voltaj dusmesi yuzunden yeniden basladi (servo fazla akim cekiyor).");
  } else if (sebep == ESP_RST_PANIC || sebep == ESP_RST_WDT || sebep == ESP_RST_TASK_WDT || sebep == ESP_RST_INT_WDT) {
    Serial.print("!! UYARI: Kart hata yuzunden yeniden basladi, kod: ");
    Serial.println((int)sebep);
  }
  wifiBaglan();
  saatAl();

  if (sonBeslemeEpoch > 0 && saatHazir) {
    Serial.print("Kayitli son besleme: ");
    Serial.print(gecenSaniye());
    Serial.println(" sn once");
  } else {
    Serial.println("Kayitli besleme yok (ilk calistirma).");
  }
  Serial.print("Bekleme suresi: ");
  Serial.print(beklemeS);
  Serial.println(" sn");
  Serial.println("Sistem hazir. Hayvan bekleniyor...");
}

void loop() {
  unsigned long simdi = millis();

  // Wi-Fi koptuysa 10 sn'de bir yeniden dene
  if (WiFi.status() != WL_CONNECTED && simdi - sonWifiDeneme > 10000) {
    sonWifiDeneme = simdi;
    Serial.println("Wi-Fi koptu, yeniden baglaniliyor...");
    WiFi.reconnect();
  }
  if (!saatHazir && WiFi.status() == WL_CONNECTED && simdi - sonWifiDeneme > 30000) {
    sonWifiDeneme = simdi;
    saatAl();
  }

  float cm = mesafeOlc();
  bool yakin = (cm > 0 && cm < ESIK_CM);

  if (yakin) {
    uzakBaslangic = 0;
    if (yakinBaslangic == 0) {
      yakinBaslangic = simdi;
      Serial.print("Yaklasma algilandi (");
      Serial.print(cm);
      Serial.println(" cm)");
    }
    if (!kararVerildi && simdi - yakinBaslangic >= DEBOUNCE_MS) {
      kararVerildi = true;
      long gecen = gecenSaniye();
      // KAPAK ICIN IKI KOSUL: hayvan yakinda (yukarida) VE bekleme suresi dolmus
      if (gecen < 0 || gecen >= (long)beklemeS) {
        Serial.println(">> FED - kapak aciliyor");
        besle("sensor", cm);
      } else {
        long kalan = (long)beklemeS - gecen;
        Serial.print(">> REJECTED - ");
        Serial.print(kalan);
        Serial.println(" sn kaldi");
        kayitGonder("REJECTED", "sensor", cm, kalan);
      }
    }
  } else if (yakinBaslangic != 0) {
    if (uzakBaslangic == 0) uzakBaslangic = simdi;
    if (simdi - uzakBaslangic >= UZAK_MS) {
      if (!kararVerildi) Serial.println("Kisa yaklasma, yok sayildi (debounce)");
      else Serial.println("Hayvan uzaklasti. Hayvan bekleniyor...");
      yakinBaslangic = 0;
      uzakBaslangic = 0;
      kararVerildi = false;
    }
  }

  // Geri sayim: her saniye kalan sureyi yaz
  if (simdi - sonGeriSayim >= 1000) {
    sonGeriSayim = simdi;
    long kalan = kalanSaniye();
    if (kalan > 0) {
      Serial.print("Sonraki beslemeye: ");
      Serial.print(kalan);
      Serial.println(" sn");
    } else if (sonYazilanKalan > 0) {
      Serial.println("Besleme hazir (sure doldu). Hayvan bekleniyor...");
    }
    sonYazilanKalan = kalan;
  }

  // Hayvan yokken panele komut sor (olcum zamanlamasini bozmamak icin)
  if (yakinBaslangic == 0 && simdi - sonKomut >= KOMUT_ARALIK_MS) {
    sonKomut = simdi;
    komutSor();
  }

  delay(100);
}
