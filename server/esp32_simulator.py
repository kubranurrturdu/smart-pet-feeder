"""
ESP32 olmadan web sitesini denemek icin sahte cihaz.

mama_kabi.ino ile ayni seyi yapar: her saniye /command sorar, rastgele
"hayvan yaklasmalari" uretir ve FED / REJECTED kayitlarini /feed-log'a gonderir.
Panelden gelen bekleme suresi ve "Simdi besle" komutlarini da uygular.

Calistirma (site acikken, ikinci bir terminalde):
    python3 esp32_simulator.py
    python3 esp32_simulator.py --url http://localhost:8001 --gelme 8
"""
import argparse
import json
import random
import time
import urllib.parse
import urllib.request
from datetime import datetime

p = argparse.ArgumentParser()
p.add_argument("--url", default="http://localhost:8001")
p.add_argument("--gelme", type=float, default=10, help="ortalama kac saniyede bir hayvan gelsin")
a = p.parse_args()

wait_s = 15
last_fed = None


def post(status, source, cm, remaining):
    body = json.dumps({"device_id": "mama-kabi-sim", "status": status, "source": source,
                       "distance_cm": cm, "remaining_s": remaining,
                       "timestamp": datetime.now().isoformat(timespec="seconds")}).encode()
    req = urllib.request.Request(a.url + "/feed-log", body, {"Content-Type": "application/json"})
    urllib.request.urlopen(req, timeout=3).read()


def remaining():
    if last_fed is None:
        return 0
    return max(0, int(wait_s - (time.time() - last_fed)))


def feed(source, cm):
    global last_fed
    last_fed = time.time()
    post("FED", source, cm, 0)
    print(f"{datetime.now():%H:%M:%S}  FED      ({source})")


print(f"Sahte ESP32 calisiyor -> {a.url}   (durdurmak icin Ctrl + C)")
next_visit = time.time() + random.expovariate(1 / a.gelme)
while True:
    try:
        q = urllib.parse.urlencode({"device_id": "mama-kabi-sim", "ip": "192.168.1.50",
                                    "rssi": random.randint(-70, -50), "remaining": remaining()})
        cmd = json.loads(urllib.request.urlopen(f"{a.url}/command?{q}", timeout=3).read())
        if cmd.get("wait_s") and cmd["wait_s"] != wait_s:
            wait_s = cmd["wait_s"]
            print(f"Panelden yeni bekleme suresi: {wait_s} sn")
        if cmd.get("feed_now"):
            time.sleep(0.3)
            feed("manual", -1)
        if time.time() >= next_visit:
            cm = round(random.uniform(2, 14), 1)
            if remaining() == 0:
                feed("sensor", cm)
            else:
                post("REJECTED", "sensor", cm, remaining())
                print(f"{datetime.now():%H:%M:%S}  REJECTED ({remaining()} sn kaldi)")
            next_visit = time.time() + 2 + random.expovariate(1 / a.gelme)
    except Exception as e:
        print("Siteye ulasilamadi:", e)
    time.sleep(1)
