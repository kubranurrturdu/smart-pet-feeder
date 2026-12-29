# Mesafe ve Süre Tabanlı Akıllı Besleme Sistemi

ESP32 tabanlı, hayvanın yakınlığına **ve** son beslemeden geçen süreye birlikte bakarak karar veren, web panelinden izlenebilen bir IoT besleme sistemi.

> **EN:** An ESP32-based smart pet feeder that opens only when the animal is close *and* the waiting time has passed. Every decision is logged to a FastAPI server and shown on a live web dashboard.

![Devre kartı üzerindeki prototip](docs/prototip.jpg)

## Hangi sorunu çözüyor?

Piyasadaki basit mama kaplarının çoğu tek kurala göre çalışır. Saate göre çalışanlar hayvan orada olmasa da mama verir. Sensöre göre çalışanlar ise hayvan her yaklaştığında açılır ve fazla mama verebilir.

Bu sistemde kapak yalnızca iki koşul birlikte sağlanınca açılır:

1. Hayvan sensöre **15 cm'den yakın** ve en az **2 saniye** orada kalıyor.
2. Son beslemeden beri **bekleme süresi** dolmuş.

Erken gelme denemeleri de kaybolmaz; `REJECTED` olarak, kalan süreyle birlikte kaydedilir.

## Nasıl çalışıyor?

```mermaid
flowchart LR
    A[HC-SR04<br/>mesafe sensörü] --> B[ESP32<br/>karar mantığı]
    B --> C[Servo motor<br/>kapak]
    B -- "Wi-Fi: FED / REJECTED" --> D[FastAPI sunucusu]
    D --> E[(CSV kayıtları)]
    D --> F[Web paneli]
    F -- "bekleme süresi, Şimdi besle" --> D
    D -- "komut" --> B
```

- Kısa süreli yaklaşmalar yok sayılır, her ziyarette tek karar verilir.
- Son besleme zamanı ESP32'nin kalıcı hafızasında tutulur, elektrik kesilse de unutulmaz.
- Panelden gönderilen "Şimdi besle" komutu da bekleme süresine uyar.

## Web paneli

Geri sayım, besleme ve erken gelme sayıları, zamana göre grafik, filtrelenebilir kayıtlar ve CSV indirme.

![Web paneli](docs/panel.png)

## Kullanılan teknolojiler

| Katman | Teknolojiler |
|---|---|
| Donanım | ESP32, HC-SR04 mesafe sensörü, SG90 servo motor |
| Gömülü yazılım | Arduino C++, WiFi, HTTPClient, Preferences, ESP32Servo |
| Sunucu | Python, FastAPI, Uvicorn |
| Arayüz | HTML, CSS, JavaScript |
| Simülasyon | Wokwi |

## Bağlantılar

| Bileşen | ESP32 pini |
|---|---|
| HC-SR04 Trig | D5 |
| HC-SR04 Echo | D19, gerilim bölücü dirençler üzerinden |
| Servo sinyal | D18 |

HC-SR04'ün Echo ucu 5 V verir, ESP32 pinleri 3,3 V ile çalışır. Bu yüzden Echo doğrudan bağlanmamalı, gerilim bölücü kullanılmalıdır.

## Çalıştırma

### 1. Sunucu

Windows'ta `server/baslat_windows.bat`, Mac'te `server/baslat_mac.command` dosyasına çift tıklamak yeterlidir. Komut satırından:

```bash
cd server
python -m venv .venv
# Windows: .venv\Scripts\activate    Mac/Linux: source .venv/bin/activate
pip install -r requirements.txt
python main.py --port 8001
```

Panel `http://localhost:8001` adresinde açılır.

### 2. Donanım olmadan denemek

Sunucu açıkken ikinci bir terminalde sahte cihazı çalıştırın:

```bash
cd server
python esp32_simulator.py
```

### 3. ESP32

1. `firmware/mama_kabi/mama_kabi.ino` dosyasını Arduino IDE ile açın.
2. `ESP32Servo` kütüphanesini kurun.
3. `WIFI_SSID`, `WIFI_PASSWORD` ve `BACKEND_URL` alanlarını kendi ağınıza göre doldurun. Sunucu açılırken doğru `BACKEND_URL` adresini ekrana yazar.
4. Kodu karta yükleyin. Panelde "Cihaz çevrimiçi" yazısı görünür.

> Sunucuda kullanıcı girişi yoktur. Yalnızca kendi yerel ağınızda kullanın, internete açmayın.

## Test sonuçları

- **Simülasyon:** Wokwi üzerinde 54 denemenin tamamında beklenen karar verildi. Veriler: `data/experiment_trials.csv`
- **Fiziksel prototip:** Doğrulanabilen 51 kararın tamamı iki koşul kuralına uydu. Panelden gönderilen komutlar 0,6 ile 3,5 saniye arasında uygulandı. Örnek kayıtlar: `data/feed_logs.csv`

## Sınırlar ve sonraki adımlar

- Sistem gerçek bir hayvan ve gerçek mamayla henüz denenmedi.
- Porsiyon ağırlığı ölçülmüyor; yük hücresi (load cell) eklenebilir.
- Wi-Fi bilgileri kodun içinde; WiFiManager ile telefondan ayarlanabilir hale getirilebilir.

## Klasör yapısı

```
firmware/     ESP32 kodu
server/       FastAPI sunucusu, web paneli ve sahte cihaz
simulation/   Wokwi simülasyon dosyaları
data/         Deney kayıtları
docs/         Görseller
```

## Hazırlayan

**Kübra Nur Türdü**, Bilgisayar Mühendisliği, Haliç Üniversitesi
Internet of Things dersi projesi, 2026
