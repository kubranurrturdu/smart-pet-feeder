@echo off
chcp 65001 >nul
rem Windows: bu dosyaya cift tikla. Ilk seferde paketleri kurar, sonra siteyi acar.
cd /d "%~dp0"
set PY=
py -3 --version >nul 2>&1 && set PY=py -3
if not defined PY python --version >nul 2>&1 && set PY=python
if not defined PY (
  echo Python bulunamadi.
  echo python.org adresinden Python 3 kur, kurulumda "Add python.exe to PATH" kutusunu isaretle.
  pause
  exit /b
)
if not exist .venv\Scripts\python.exe (
  echo Ilk calistirma: paketler kuruluyor, 1-2 dakika surebilir...
  %PY% -m venv .venv
  .venv\Scripts\python -m pip install -q -r requirements.txt
)
start "" http://localhost:8001
.venv\Scripts\python main.py --port 8001
pause
