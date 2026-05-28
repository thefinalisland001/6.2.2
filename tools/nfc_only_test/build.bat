@echo off
setlocal

set "IDF_PATH=C:\esp\v5.5.3\esp-idf"
set "IDF_PYTHON_ENV_PATH=C:\Espressif\tools\python\v5.5.3\venv"
set "ESP_ROM_ELF_DIR=C:\Espressif\tools\esp-rom-elfs\20241011"

set "PATH=C:\Espressif\tools\cmake\4.0.3\bin;C:\Espressif\tools\ninja\1.12.1;C:\Espressif\tools\xtensa-esp-elf\esp-14.2.0_20251107\xtensa-esp-elf\bin;C:\Espressif\tools\riscv32-esp-elf\esp-14.2.0_20251107\riscv32-esp-elf\bin;C:\Espressif\tools\idf-exe\1.0.3;C:\Espressif\tools\python\v5.5.3\venv\Scripts;C:\Users\27136\.espressif\python_env\idf5.5_py3.12_env\Scripts;C:\Users\27136\AppData\Local\Programs\Python\Python312;C:\Users\27136\AppData\Local\Programs\Python\Python312\Scripts;C:\Windows\System32;C:\Windows;C:\Windows\System32\wbem"

cd /d %~dp0

python "%IDF_PATH%\tools\idf.py" build -D POWER_HOLD_GPIO=10 -D IDF_TARGET=esp32s3

endlocal
