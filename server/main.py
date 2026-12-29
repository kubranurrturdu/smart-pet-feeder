"""
Akilli Mama Kabi - web sitesi (FastAPI backend + canli panel)

Calistirma (bu klasorde):
    python3 main.py                 -> port 8001 (ESP32 kodundaki BACKEND_URL ile ayni)
    python3 main.py --port 8000     -> baska port

Panel:       http://localhost:8001
API belgesi: http://localhost:8001/docs

ESP32'nin kullandigi uc noktalar eskisiyle aynidir (/feed-log ve /command),
bu yuzden mama_kabi.ino dosyasinda degisiklik gerekmez.
"""
import argparse
import csv
import json
import re
import shutil
import socket
import sys
import threading
import time
from datetime import datetime, timedelta
from pathlib import Path
from contextlib import asynccontextmanager
from typing import Literal, Optional

from fastapi import FastAPI, HTTPException, Request
from fastapi.responses import FileResponse, HTMLResponse
from pydantic import BaseModel, Field

BASE = Path(__file__).parent
LOG_FILE = BASE / "feed_logs.csv"
EVENT_FILE = BASE / "events.csv"
CONFIG_FILE = BASE / "config.json"
ARCHIVE_DIR = BASE / "arsiv"
INDEX_FILE = BASE / "static" / "index.html"

FIELDS = ["server_time", "device_time", "device_id", "status", "source",
          "distance_cm", "remaining_s", "wait_s", "cmd_latency_ms"]
EVENT_FIELDS = ["time", "type", "detail"]
ONLINE_WINDOW_S = 15          # cihaz son 15 sn icinde sorduysa "cevrimici"

# uvicorn komut satirindan calistirilirsa portu oradan oku
PORT = next((sys.argv[i + 1] for i, a in enumerate(sys.argv[:-1]) if a == "--port"), "8000")

lock = threading.Lock()


@asynccontextmanager
async def lifespan(_app):
    startup()
    yield


app = FastAPI(title="Akilli Mama Kabi", lifespan=lifespan)


# ======================= yardimcilar =======================
def now() -> datetime:
    return datetime.now()


def iso(dt: Optional[datetime]) -> Optional[str]:
    return dt.isoformat(timespec="seconds") if dt else None


def load_config() -> dict:
    cfg = {"wait_s": 15}
    try:
        cfg.update(json.loads(CONFIG_FILE.read_text()))
    except Exception:
        pass
    return cfg


def save_config() -> None:
    CONFIG_FILE.write_text(json.dumps(config, indent=2))


def read_csv(path: Path) -> list[dict]:
    if not path.exists():
        return []
    with path.open(newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def append_csv(path: Path, fields: list[str], row: dict) -> None:
    with lock:
        new = not path.exists()
        with path.open("a", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=fields)
            if new:
                w.writeheader()
            w.writerow(row)


def migrate_log_file() -> None:
    """Eski surumle olusmus CSV'de yeni sutun yoksa dosyayi yeni basliklarla yeniden yazar."""
    if not LOG_FILE.exists():
        return
    with LOG_FILE.open(newline="", encoding="utf-8") as f:
        header = next(csv.reader(f), [])
    if header == FIELDS:
        return
    rows = read_csv(LOG_FILE)
    with LOG_FILE.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=FIELDS, extrasaction="ignore")
        w.writeheader()
        for r in rows:
            w.writerow({k: r.get(k, "") for k in FIELDS})


def log_event(kind: str, detail: str = "") -> None:
    append_csv(EVENT_FILE, EVENT_FIELDS, {"time": iso(now()), "type": kind, "detail": detail})


def local_ip() -> str:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("8.8.8.8", 80))
        return s.getsockname()[0]
    except Exception:
        return "127.0.0.1"
    finally:
        s.close()


def parse_time(s: str) -> Optional[datetime]:
    try:
        return datetime.fromisoformat(s)
    except Exception:
        return None


# ======================= durum =======================
config = load_config()
pending_feed = {"value": False, "requested_at": None, "handed_at": None}
PENDING_TIMEOUT_S = 10      # cihaz bu surede cevap vermezse komut beklemesi biter
last_manual = {"status": None, "time": None, "remaining_s": 0, "latency_ms": None}
device = {"last_seen": None, "ip": None, "id": None, "rssi": None,
          "remaining": -1, "remaining_at": None, "online": False}


def device_online() -> bool:
    return bool(device["last_seen"]) and (now() - device["last_seen"]).total_seconds() < ONLINE_WINDOW_S


def watch_device() -> None:
    """Cihazin cevrimici / cevrimdisi gecislerini olay gunlugune yazar."""
    while True:
        on = device_online()
        if on != device["online"]:
            device["online"] = on
            if on:
                log_event("device_online", f"IP {device['ip'] or '-'}")
            elif device["last_seen"]:
                log_event("device_offline", f"son gorulme {iso(device['last_seen'])}")
        time.sleep(2)


# ======================= modeller =======================
class FeedLog(BaseModel):
    device_id: str = "mama-kabi-1"
    status: Literal["FED", "REJECTED"]
    source: Literal["sensor", "manual"] = "sensor"
    distance_cm: float = -1
    remaining_s: int = 0
    timestamp: str = ""


class Control(BaseModel):
    wait_s: Optional[int] = Field(default=None, ge=5, le=86400)
    feed_now: Optional[bool] = None


class Experiment(BaseModel):
    name: str = ""


# ======================= ESP32 uc noktalari =======================
@app.post("/feed-log")
def feed_log(log: FeedLog, request: Request):
    t = now()
    latency = ""
    if log.source == "manual":
        if pending_feed["requested_at"]:
            latency = int((t - pending_feed["requested_at"]).total_seconds() * 1000)
        pending_feed.update(value=False, requested_at=None)
        last_manual.update(status=log.status, time=iso(t), remaining_s=log.remaining_s,
                           latency_ms=latency or None)
        if log.status == "FED":
            log_event("feed_delivered", f"panel komutu {latency} ms sonra uygulandi" if latency != "" else "panel komutu uygulandi")
        else:
            log_event("feed_rejected", f"cihaz reddetti: bekleme suresinin dolmasina {log.remaining_s} sn vardi")
    row = {
        "server_time": iso(t),
        "device_time": log.timestamp,
        "device_id": log.device_id,
        "status": log.status,
        "source": log.source,
        "distance_cm": round(log.distance_cm, 1),
        "remaining_s": log.remaining_s,
        "wait_s": config["wait_s"],
        "cmd_latency_ms": latency,
    }
    append_csv(LOG_FILE, FIELDS, row)
    device["remaining"] = config["wait_s"] if log.status == "FED" else log.remaining_s
    device["remaining_at"] = t
    device["last_seen"] = t
    if not device["ip"] and request.client:
        device["ip"] = request.client.host
    print(f"[{row['server_time']}] {log.status:8} ({log.source}) {log.distance_cm:.1f} cm")
    return {"ok": True}


@app.get("/command")
def command(device_id: str = "mama-kabi-1", ip: str = "", rssi: int = 0, remaining: int = -1):
    """ESP32 her saniye sorar: guncel bekleme suresi ve bekleyen 'simdi besle' komutu."""
    t = now()
    device.update(last_seen=t, ip=ip, id=device_id, rssi=rssi)
    if remaining >= 0:
        device["remaining"] = remaining
        device["remaining_at"] = t
    feed = pending_feed["value"]
    if feed:
        pending_feed["value"] = False
        pending_feed["handed_at"] = t
    return {"wait_s": config["wait_s"], "feed_now": feed}


# ======================= panel API =======================
@app.post("/api/control")
def control(c: Control):
    if c.wait_s is not None and c.wait_s != config["wait_s"]:
        log_event("wait_changed", f"{config['wait_s']} sn -> {c.wait_s} sn")
        config["wait_s"] = c.wait_s
    save_config()
    if c.feed_now:
        pending_feed.update(value=True, requested_at=now(), handed_at=None)
        last_manual.update(status=None, time=None, remaining_s=0, latency_ms=None)
        log_event("feed_requested", "panelden 'Simdi besle'")
    return {"ok": True, "wait_s": config["wait_s"],
            "feed_pending": feed_pending()}


def feed_pending() -> bool:
    """Panelden istenen besleme hala cihazdan cevap bekliyor mu?"""
    req = pending_feed["requested_at"]
    if not req:
        return False
    if (now() - req).total_seconds() > PENDING_TIMEOUT_S and not pending_feed["value"]:
        # cihaz komutu aldi ama cevap kaydi gelmedi: kilitli kalmasin
        pending_feed["requested_at"] = None
        log_event("feed_no_reply", f"cihaz {PENDING_TIMEOUT_S} sn icinde cevap vermedi")
        return False
    return True


def next_feed_in(logs: list[dict]) -> int:
    fed = [r for r in logs if r["status"] == "FED"]
    remaining = 0
    if fed:
        t = parse_time(fed[-1]["server_time"])
        if t:
            remaining = max(0, int(config["wait_s"] - (now() - t).total_seconds()))
    if device["remaining_at"] and device["remaining"] >= 0:
        passed = (now() - device["remaining_at"]).total_seconds()
        remaining = max(remaining, int(device["remaining"] - passed))
    return max(0, remaining)


@app.get("/api/status")
def status():
    logs = read_csv(LOG_FILE)
    fed = [r for r in logs if r["status"] == "FED"]
    today = now().date().isoformat()
    last_seen = device["last_seen"]
    ip = local_ip()
    return {
        "server_time": iso(now()),
        "device_online": device_online(),
        "device_id": device["id"],
        "device_ip": device["ip"],
        "device_rssi": device["rssi"],
        "device_last_seen": iso(last_seen),
        "seconds_since_seen": int((now() - last_seen).total_seconds()) if last_seen else None,
        "wait_s": config["wait_s"],
        "next_feed_in_s": next_feed_in(logs),
        "last_fed": fed[-1]["server_time"] if fed else None,
        "last_fed_source": fed[-1]["source"] if fed else None,
        "today_fed": sum(1 for r in fed if r["server_time"].startswith(today)),
        "total_records": len(logs),
        "feed_pending": feed_pending(),
        "last_manual": last_manual,
        "server_ip": ip,
        "server_port": PORT,
        "esp32_url": f"http://{ip}:{PORT}",
    }


def range_start(rng: str) -> Optional[datetime]:
    t = now()
    if rng == "1h":
        return t - timedelta(hours=1)
    if rng == "today":
        return t.replace(hour=0, minute=0, second=0, microsecond=0)
    if rng == "7d":
        return (t - timedelta(days=6)).replace(hour=0, minute=0, second=0, microsecond=0)
    return None


def filter_range(logs: list[dict], rng: str) -> list[dict]:
    start = range_start(rng)
    out = []
    for r in logs:
        t = parse_time(r["server_time"])
        if t and (start is None or t >= start):
            r["_t"] = t
            out.append(r)
    return out


def make_buckets(rows: list[dict], rng: str) -> list[dict]:
    t = now()
    if rng == "1h":
        end = t.replace(second=0, microsecond=0)
        end = end - timedelta(minutes=end.minute % 5) + timedelta(minutes=5)
        edges = [end - timedelta(minutes=5 * i) for i in range(12, -1, -1)]
        fmt = "%H:%M"
    elif rng == "today":
        start = range_start("today")
        edges = [start + timedelta(hours=h) for h in range(25)]
        fmt = "%H:00"
    elif rng == "7d":
        start = range_start("7d")
        edges = [start + timedelta(days=d) for d in range(8)]
        fmt = "%d.%m"
    else:
        if not rows:
            return []
        first = rows[0]["_t"]
        if (t - first) <= timedelta(hours=48):
            start = first.replace(minute=0, second=0, microsecond=0)
            n = int((t - start).total_seconds() // 3600) + 1
            edges = [start + timedelta(hours=h) for h in range(n + 1)]
            fmt = "%d.%m %H:00" if n > 24 else "%H:00"
        else:
            start = first.replace(hour=0, minute=0, second=0, microsecond=0)
            n = min((t.date() - start.date()).days + 1, 60)
            start = (t - timedelta(days=n - 1)).replace(hour=0, minute=0, second=0, microsecond=0)
            edges = [start + timedelta(days=d) for d in range(n + 1)]
            fmt = "%d.%m"
    buckets = []
    for a, b in zip(edges[:-1], edges[1:]):
        inside = [r for r in rows if a <= r["_t"] < b]
        buckets.append({
            "label": a.strftime(fmt),
            "start": iso(a),
            "fed": sum(1 for r in inside if r["status"] == "FED"),
            "rejected": sum(1 for r in inside if r["status"] == "REJECTED"),
        })
    return buckets


def num(v, default=None):
    try:
        return float(v)
    except Exception:
        return default


@app.get("/api/summary")
def summary(range: str = "today"):
    rows = filter_range(read_csv(LOG_FILE), range)
    fed = [r for r in rows if r["status"] == "FED"]
    fed_sensor = sum(1 for r in fed if r["source"] == "sensor")
    fed_manual = len(fed) - fed_sensor
    rejected = [r for r in rows if r["status"] == "REJECTED"]
    attempts = fed_sensor + sum(1 for r in rejected if r["source"] == "sensor")
    gaps = [(b["_t"] - a["_t"]).total_seconds() for a, b in zip(fed[:-1], fed[1:])]
    rem = [num(r["remaining_s"]) for r in rejected if num(r["remaining_s"]) is not None]
    lat = [num(r.get("cmd_latency_ms")) for r in fed if num(r.get("cmd_latency_ms"))]
    dist = [num(r["distance_cm"]) for r in rows if num(r["distance_cm"], -1) >= 0]
    return {
        "range": range,
        "fed": len(fed),
        "fed_sensor": fed_sensor,
        "fed_manual": fed_manual,
        "rejected": len(rejected),
        "attempts": attempts,
        "accept_rate": round(fed_sensor / attempts * 100, 1) if attempts else None,
        "avg_interval_s": round(sum(gaps) / len(gaps)) if gaps else None,
        "min_interval_s": round(min(gaps)) if gaps else None,
        "avg_rejected_remaining_s": round(sum(rem) / len(rem), 1) if rem else None,
        "avg_cmd_latency_ms": round(sum(lat) / len(lat)) if lat else None,
        "avg_distance_cm": round(sum(dist) / len(dist), 1) if dist else None,
        "first": iso(rows[0]["_t"]) if rows else None,
        "last": iso(rows[-1]["_t"]) if rows else None,
        "buckets": make_buckets(rows, range),
    }


@app.get("/api/logs")
def logs(limit: int = 100, range: str = "all", status: str = "", source: str = ""):
    rows = filter_range(read_csv(LOG_FILE), range)
    if status:
        rows = [r for r in rows if r["status"] == status]
    if source:
        rows = [r for r in rows if r["source"] == source]
    for r in rows:
        r.pop("_t", None)
    return list(reversed(rows[-limit:]))


@app.get("/api/events")
def events(limit: int = 30):
    return list(reversed(read_csv(EVENT_FILE)[-limit:]))


@app.post("/api/new-experiment")
def new_experiment(e: Experiment):
    """Mevcut kayitlari arsive tasir ve bos bir kayit dosyasiyla yeni deneye baslar."""
    ARCHIVE_DIR.mkdir(exist_ok=True)
    moved = None
    with lock:
        if LOG_FILE.exists() and len(read_csv(LOG_FILE)) > 0:
            slug = re.sub(r"[^a-zA-Z0-9_-]+", "-", e.name.strip())[:40].strip("-")
            name = f"feed_logs_{now().strftime('%Y%m%d_%H%M%S')}{'_' + slug if slug else ''}.csv"
            shutil.move(str(LOG_FILE), ARCHIVE_DIR / name)
            moved = name
    log_event("experiment_started", f"onceki kayitlar: {moved}" if moved else "kayit yoktu")
    return {"ok": True, "archived_as": moved}


@app.get("/api/archives")
def archives():
    if not ARCHIVE_DIR.exists():
        return []
    files = sorted(ARCHIVE_DIR.glob("feed_logs_*.csv"), reverse=True)
    return [{"name": f.name, "records": len(read_csv(f)), "size": f.stat().st_size} for f in files]


@app.get("/download/feed_logs.csv")
@app.get("/feed_logs.csv")
def download_csv():
    if not LOG_FILE.exists():
        raise HTTPException(404, "Henuz kayit yok")
    return FileResponse(LOG_FILE, filename="feed_logs.csv", media_type="text/csv")


@app.get("/download/events.csv")
def download_events():
    if not EVENT_FILE.exists():
        raise HTTPException(404, "Henuz olay yok")
    return FileResponse(EVENT_FILE, filename="events.csv", media_type="text/csv")


@app.get("/download/arsiv/{name}")
def download_archive(name: str):
    path = ARCHIVE_DIR / name
    if not re.fullmatch(r"feed_logs_[A-Za-z0-9_-]+\.csv", name) or not path.exists():
        raise HTTPException(404, "Dosya bulunamadi")
    return FileResponse(path, filename=name, media_type="text/csv")


@app.get("/", response_class=HTMLResponse)
def index():
    return INDEX_FILE.read_text(encoding="utf-8")


def startup():
    migrate_log_file()
    threading.Thread(target=watch_device, daemon=True).start()
    ip = local_ip()
    print("\n" + "=" * 62)
    print(f"  Web sitesi (bu bilgisayar): http://localhost:{PORT}")
    print(f"  Ayni agdaki telefondan:     http://{ip}:{PORT}")
    print(f"  ESP32 icin BACKEND_URL:     http://{ip}:{PORT}")
    print("  Durdurmak icin: Ctrl + C")
    print("=" * 62 + "\n")


if __name__ == "__main__":
    import uvicorn
    p = argparse.ArgumentParser(description="Akilli Mama Kabi web sitesi")
    p.add_argument("--port", type=int, default=8001)
    a = p.parse_args()
    PORT = str(a.port)
    uvicorn.run(app, host="0.0.0.0", port=a.port, log_level="warning")
