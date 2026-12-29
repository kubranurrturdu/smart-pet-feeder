#!/bin/bash
# Mac: bu dosyaya cift tikla. Ilk seferde gerekli paketleri kurar, sonra siteyi acar.
cd "$(dirname "$0")"
if [ ! -d .venv ]; then
  echo "Ilk calistirma: paketler kuruluyor (1-2 dakika)..."
  python3 -m venv .venv || { echo "Python 3 bulunamadi. python.org adresinden kur."; read; exit 1; }
  .venv/bin/pip install -q -r requirements.txt
fi
(sleep 2; open "http://localhost:8001") &
.venv/bin/python main.py --port 8001
