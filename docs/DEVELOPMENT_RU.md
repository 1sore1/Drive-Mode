# Архитектура и воспроизведение

## Исходники

- `src/core.*`: строгая проверка ответов, идентификаторы, LMV-квалификатор, свежесть, профили и симулированные блоки. `Reader` предоставляет только чтение; `control_supported()` возвращает false.
- `src/report/main.cpp`: точка входа единого приложения, отдельный оконный процесс и фоновая служба. Служба проверяет версии ПО блоков, P, нулевую скорость и работу двигателя перед командами.
- `src/report/compatibility.hpp`: общий профиль F150/F101 для проверки совместимости и допуска команд.
- `src/report/live_preference.hpp`: сохранение настройки Live в каталоге данных приложения. При запуске требуется новый переход в DSC OFF после Comfort или Sport+.
- `src/presentation.*`: общая реализация экранов и действий для Basic/Live. Этот же код запускается в ARM-эмуляторе.
- `src/main.cpp` и `src/diagnostics.*`: ранние отдельные сборки Basic и Live, сохранённые для сверки и тестов.
- `tests/simulator_bridge.cpp`: управляемый вход в код экранов для эмулятора; не входит в автомобильные приложения.
- `tools/arm_simulator.py`, `tools/preview_server.py`: ARM-эмулятор и локальный интерактивный стенд. Слушается только `127.0.0.1`.

## Чистая сборка на Windows

Нужны Python 3.14 или новее и доступ к GitHub. Все зависимости устанавливаются в каталог проекта:

```powershell
python tools/bootstrap.py
python -m pip install --target .tools/emulator -r requirements-test.txt
python tools/test_arm.py
python tools/test_arm.py --sanitize
python tools/arm_simulator.py
python tools/build_native.py --edition diagnostics
python tools/package_local.py --edition diagnostics --version 0.1.2 --sequence 1002
python tools/check_release.py diagnostics --version 0.1.2
python -m unittest discover -s tests -p test_simulator.py -v
python -m unittest discover -s tests -p test_package_security.py -v
python tools/preview_server.py
```

`bootstrap.py` получает закреплённые исходники и официальный NBT toolchain 1.3.0. Его установщик проверяет SHA-256 по списку из закреплённого SDK. Существующие неизвестные каталоги не перезаписываются. Сборщик сохраняет объекты, проверяет изменения исходников, заголовков и команд компиляции. При нестабильном запуске процессов Windows используется ограниченное повторение той же команды.

`package_local.py` выполняет официальный упаковщик NBT Manager. Для 0.1.0 используется NBTMGR2 с zstd и подписанными ресурсами имени и иконки. Подпись RSA создаёт Python cryptography. В чистой сборочной среде скрипт создаёт свой ключ, а обновления уже установленных экземпляров подписываются прежним ключом. Скрипт сохраняет существующие пакеты.

Публичный ключ: `release/developer-public.pem`. Закрытый: `.tools/keys/drivemode-private.pem`, исключён из Git и архива. Потеря этого ключа лишит возможности подписывать обновления уже установленных приложений тем же подписантом.

## Linux и штатный Makefile

SDK и manager расположить рядом с репозиторием, на закреплённых ревизиях. Инициализировать подмодули SDK. Для host UI нужны gcc/g++, make, Python, X11/EGL/GLES и Xvfb; для тестов Python — `requirements-test.txt`.

```sh
make -C ../sdk toolchain
make EDITION=basic host test test-asan check-static-init
make EDITION=live host test test-asan check-static-init
make EDITION=basic native native-check
make EDITION=live native native-check
make EDITION=diagnostics native native-check
make EDITION=diagnostics APP_VERSION=0.1.2 APP_SEQ=1002 APP_KEY=/secure/key.pem package
```

Эти Linux/CI-проверки добавлены, но в этой работе не запускались: доступная среда Windows не имеет Linux/X11/Xvfb и образа QNX. Не считать наличие workflow подтверждением его успешного запуска.

Для упаковки нативного релиза через Makefile нужны OpenSSL и zstd. Тег GitHub для 0.1.2 — `v0.1.2`.
