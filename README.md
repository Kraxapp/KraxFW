# KraxFW — M5Stack Cardputer-Adv

[![Release](https://img.shields.io/badge/release-v0.2.2-233df0?style=flat-square)](https://github.com/Kraxapp/KraxFW/releases/latest)
[![Platform](https://img.shields.io/badge/MCU-ESP32--S3FN8%20(8MB%20Flash)-222?style=flat-square)](https://docs.m5stack.com/en/core/Cardputer-Adv)
[![KraxVM](https://img.shields.io/badge/lang-krax--lang-233df0?style=flat-square)](https://github.com/Kraxapp/krax-lang)
[![Web Flasher](https://img.shields.io/badge/krax.app-Web%20Flasher%20%26%20Docs-22cc88?style=flat-square)](https://krax.app/flash)
[![License](https://img.shields.io/badge/license-PolyForm%20NC%201.0-555?style=flat-square)](LICENSE)

Быстрая модульная **USB-first** прошивка для **M5Stack Cardputer-Adv** (`Stamp-S3A` / `ESP32-S3FN8`, 240 МГц, 8 МБ Flash, 0 PSRAM) с встроенным байткод-рантаймом **`KraxVM` (`KBC1`)**, реальным драйвером **`BMI270` IMU**, обновлением по кабелю **`USB-OTA` без кнопки `G0`**, Wi-Fi/BLE/LAN-инструментами, ИК-пультом, USB/BLE HID-пультом и веб-студией [krax.app](https://krax.app).

![KraxFW on M5Stack Cardputer-Adv](docs/launcher/social-preview.png)

> **Ссылки:** [Установить из браузера (krax.app/flash)](https://krax.app/flash) · [Документация KraxVM и песочница .kbc](https://krax.app/docs) · [krax-lang](https://github.com/Kraxapp/krax-lang) · [USB-C синхронизация и OTA](https://krax.app/app/devices) · [Релизы](https://github.com/Kraxapp/KraxFW/releases) · [CHANGELOG](CHANGELOG.md) · [AGENTS.md](AGENTS.md) · [Лицензия](#лицензия)

---

## В разработке · 0.2.3

- **Обновление по USB-C** показывает прогресс на устройстве. После перезагрузки ядро подтверждает новый образ только после инициализации, отрисовки первого кадра и первого цикла. На вкладке **System info → Boot** видны активный слот, выбор загрузчика, состояние образа и причина сброса.
- **KraxVM** загружает KBC1 до 32 КиБ. Прошивка проверяет границы функций, переходы, глубину стека, аргументы, кодировку UTF-8 и права до установки. На один обработчик отведено 48 000 инструкций, на кадр — 128 команд рисования и два разных QR-кода. VM проверяет лимит в 250 мс каждые 128 инструкций и после системного вызова. Время на паузе отладчика не учитывается. Запущенный драйвер должен вернуть управление, прежде чем проверка сработает. Компилятор KraxLua и KraxASM находится в [lang](https://github.com/Kraxapp/krax-lang).
- **Хранилище** проверяет записанный файл перед заменой. При ошибке монтирования прошивка сохраняет существующие данные. Инициализировать автоматически можно только полностью стёртый раздел `littlefs`.
- **Настройки** читают форматы 2–4. В палитре стрелки показывают тему, Enter сохраняет выбор, Esc отменяет. При ошибке NVS устройство сообщает о ней и повторяет запись.

### Клавиши на главном экране

| Клавиши | Действие |
| --- | --- |
| `H`, `?` | Показать или закрыть подсказки |
| `1`–`6`, Enter | Открыть раздел по номеру или текущему выделению |
| `A`, `S`, `I`, `B` | Аддоны, настройки, системная информация, батарея |
| `W`, `R` | Настройка Wi-Fi, пульт при активном подключении |
| `V` | Переключить оформление главного экрана |
| `G` | Сетка или список в режимах Krax и Eclipse |
| Tab, Shift+Tab | Следующий или предыдущий пункт меню |
| `I`, затем `4` | Состояние загрузки и причина последнего сброса |

### Память и размер образа

| Измерение PlatformIO | 0.2.2 | 0.2.3 |
| --- | ---: | ---: |
| Flash в слоте 3 МиБ | 1 456 093 Б | 1 482 933 Б |
| Статическая RAM | 87 236 Б | 87 268 Б |

Значения зависят от версий библиотек. Размер файла `firmware.bin` вместе с заголовками может отличаться от расчёта Flash в PlatformIO. Для обновления используйте фактическую длину файла.

---

## Быстрая установка

### Способ 1 — Из браузера (рекомендуется)
1. Открой **[https://krax.app/flash](https://krax.app/flash)** в Chrome / Edge.
2. Зажми **`G0`** на Cardputer-Adv и подключи USB-C.
3. Выбери порт `USB JTAG/serial debug unit` и нажми **«Начать установку»**.
4. После первой установки `v0.2` дальнейшие обновления прошивки и загрузка `.kbc`-аддонов работают **без кнопки `G0`** через **[https://krax.app/app/devices](https://krax.app/app/devices)**.

### Способ 2 — `esptool` из готового релиза
Скачай 4 бинарника из [Releases v0.2.2](https://github.com/Kraxapp/KraxFW/releases/tag/v0.2.2):

```bash
esptool.py --chip esp32s3 --baud 460800 write_flash \
  0x0     bootloader.bin \
  0x8000  partitions.bin \
  0xe000  boot_app0.bin \
  0x10000 firmware.bin
```

| Файл | Смещение | Размер |
| --- | --- | ---: |
| `bootloader.bin` | `0x0` | 15 104 Б |
| `partitions.bin` | `0x8000` | 3 072 Б |
| `boot_app0.bin` | `0xe000` | 8 192 Б |
| `firmware.bin` | `0x10000` | 1 456 512 Б |

---

## Сборка из исходников

Требуется [PlatformIO](https://platformio.org/) (CLI или расширение VS Code), цель `cardputer-adv` (`ESP32-S3FN8`, 8 МБ Flash, 0 PSRAM):

```bash
# Сборка прошивки
pio run -e cardputer-adv

# Прошивка по USB-C и монитор
pio run -e cardputer-adv -t upload -t monitor
```

Для проверки совместимости компилятора с прошивкой установите Node.js 22 и C++17. Нативный тест подаёт все примеры компилятора на проверку валидатору устройства, а затем проверяет обрезанные и повреждённые варианты.

```bash
git submodule update --init --recursive
node --experimental-strip-types lang/scripts/gen-kbc-format.mjs --out src/vm/KbcFormat.hpp --check
npm --prefix lang test
g++ -std=gnu++17 -Isrc src/core/DeviceClassifier.cpp test/test_core/test_main.cpp -o /tmp/test_core
/tmp/test_core
g++ -std=gnu++17 -Isrc -Iinclude test/test_runtime/test_main.cpp -o /tmp/test_runtime
node --experimental-strip-types test/test_runtime/fixtures.mjs /tmp/test_runtime
g++ -std=gnu++17 -Isrc src/ui/SmoothFonts.cpp src/ui/FontLookup.cpp test/host/fonts.cpp -o /tmp/test_fonts
/tmp/test_fonts
g++ -std=gnu++17 -Isrc -Iinclude -Itest/host/ota/sdk src/core/OtaSession.cpp test/host/ota/main.cpp -o /tmp/test_ota
/tmp/test_ota
g++ -std=gnu++17 -Isrc -Iinclude -Itest/host/ota/sdk src/core/BootHealth.cpp test/host/ota/boot.cpp -o /tmp/test_boot
/tmp/test_boot
pio run -e cardputer-adv
python test/host/check_image.py
```

Команда `python tools/pack_firmware.py` собирает локальный ZIP в `output/firmware/`. В него входят четыре бинарника, адреса записи, размеры, SHA-256, контрольная сумма ELF и инструкции. Опция `--check` запускает проверку без создания архива. Для другого расположения SDK укажите `--boot-data путь/к/boot_app0.bin`. В OTA отправляйте только `firmware.bin`. При полной установке отсутствие `boot_app0.bin` может оставить выбранным старый слот `app1`.

После сборки доступна проверка самого интерпретатора. Понадобятся GCC и установленная PlatformIO библиотека LovyanGFX. Тест в Linux передаёт одинаковые события в симулятор и в C++ VM, проверяет содержимое экрана, подсказки, ошибки и расход инструкций. Периферия и файловое хранилище заменены тестовыми адаптерами.

```bash
lgfx=.pio/libdeps/cardputer-adv/LovyanGFX/src
gcc -std=gnu17 -c "$lgfx/lgfx/utility/lgfx_qrcode.c" -o /tmp/krax_qr.o
g++ -std=gnu++17 -Itest/host/vm/stub -Isrc -Iinclude -I"$lgfx" -DKRAX_LOG_LEVEL=0 \
  src/vm/KraxVm.cpp src/vm/KraxVmBuiltins.cpp src/vm/KraxVmDrawing.cpp \
  src/vm/KraxVmFiles.cpp src/vm/KraxVmMath.cpp test/host/vm/main.cpp /tmp/krax_qr.o -o /tmp/krax_vm
node --experimental-strip-types test/host/vm/fixtures.mjs /tmp/krax_vm
```

Готовые таблицы шрифтов входят в исходники. Все шесть начертаний поддерживают русские буквы, включая Ё и ё. Для повторной генерации установите Pillow и подготовьте шрифты из [перечня с лицензией SIL OFL](tools/fonts/OFL.txt). Команда `python tools/gen_fonts.py --font-dir путь_к_шрифтам --check` проверяет совпадение таблиц. Уберите `--check`, чтобы их обновить.

Для проверки на устройстве закройте монитор порта и откройте главный экран Cardputer-Adv. В Python из окружения PlatformIO уже есть `pyserial`. Без дополнительных флагов скрипт только читает версию и состояние загрузки. С флагом `--exercise` он устанавливает аддон со случайным именем, сравнивает значения на плате с эмулятором, проверяет отладчик и обработку сбоев, удаляет свои тестовые файлы и сверяет исходный каталог по CRC. Во время проверки оставьте плату подключённой.

```bash
python test/usb/check_device.py --port COM4 --exercise
python test/usb/check_device.py --port COM4 --benchmark 7
python test/usb/check_device.py --port COM4 --soak 180
```

`--benchmark` измеряет четыре программы, `--soak` запускает только смешанную нагрузку. Аргумент задаёт число секунд на программу. Для сравнения двух сборок сверяйте CRC байткода. Медиана и 90-й перцентиль относятся к выборке времени выполнения `on_tick` и `on_draw` в VM, без передачи изображения по SPI. Оба режима создают временный аддон и удаляют его после проверки.

### Таблица разделов ([partitions_8MB.csv](partitions_8MB.csv))

| Имя | Тип / Подтип | Смещение | Размер | Назначение |
| --- | --- | --- | --- | --- |
| `nvs` | `data / nvs` | `0x9000` | 20 КБ | Настройки, темы, Wi-Fi |
| `otadata` | `data / ota` | `0xE000` | 8 КБ | Выбор активного OTA-слота |
| `app0` | `app / ota_0` | `0x10000` | 3 МБ | Основной слот прошивки |
| `app1` | `app / ota_1` | `0x310000` | 3 МБ | Слот для `USB-OTA` |
| `littlefs` | `data / spiffs` | `0x610000` | 1.875 МБ | `/addons/*.kbc`, `/addons/*.kv`, `/ducky/` |
| `coredump` | `data / coredump` | `0x7F0000` | 64 КБ | Дампы сбоев |

---

## Модули и функции

- **Аддоны `KraxVM` (`/addons/`):** запуск байткода `.kbc`, проверка и просмотр метаданных, постоянное хранилище `store.get/set` в LittleFS и автозапуск по USB-C. Писать аддоны можно на **KraxLua** или нативно на **KraxASM** (`@mode kasm` + `.hex`) в документации [krax.app/docs](https://krax.app/docs).
- **Wi-Fi Suite:** сканер сетей (с прокруткой, сортировкой по RSSI и сохранением), карта каналов 1–13, график RSSI, LAN-сканер, точка доступа / веб-портал настройки (`gzip` HTML) и быстрая настройка Wi-Fi по клавише **`W`**.
- **BLE Suite (`NimBLE-Arduino`):** сканер, радар сигнала, статистика окружения, наушники/медиа.
- **Пульт ПК (USB / BLE HID `Krax-Remote`):** профили Windows / macOS / Linux, панели Media, Mouse, Slides, Web, Edit, Desk, Classic, Favorites, PC Lab, DuckyScript-макросы из LittleFS и опциональный компаньон [KraxDesk](tools/KraxDesk/KraxDesk.cs).
- **Signals (ИК `GPIO44`):** `TV Off`, пульты Samsung / LG / Sony / Toshiba, LED-ленты NEC и кастомный HEX-код.
- **System & Hardware:** `Settings` (12 тем включая светлую, 4 стиля главного экрана, яркость, автосон), `Power Info`, `System Info`, `RGB LED` (`WS2812` на `GPIO21`), `Mic Spectrum` (`ES8311`), `QR Tool`, `I2C Scanner` (`G8/G9` + Grove `G2/G1`), `Key Tester`.

---

## Протокол USB-C v2 (NDJSON over CDC)

Протокол USB-C v2 сохраняет поле `v: 1` для совместимости. Каждая команда и ответ занимают отдельную строку JSON до 2047 байт без завершающего LF. Откройте CDC на 115200 с DTR, дождитесь ответа на каждую команду и проверьте `ok`.

- `hello` возвращает версию, идентификатор платы, показатели памяти, состояние файловой системы и загрузчика. Поле `elf_sha256` идентифицирует сборку. Поддержку передачи со смещениями обозначает `supports_offsets`. При `supports_target` в команду можно включить `target` с ожидаемым идентификатором платы, чтобы избежать записи на другое устройство.
- `wifi_list`, `wifi_set`, `wifi_del`, `mode_set` управляют сохранёнными сетями и режимом связи.
- `addon_list` выдаёт до восьми файлов, продолжение запрашивают с `offset`. Для установки используйте `addon_begin`, `addon_chunk`, `addon_commit` с CRC32 IEEE в виде восьми hex-цифр. Доступны `addon_abort`, `addon_del`, `addon_run` и `debug`. На плату отправляют скомпилированный KBC1 с кодом инициализации или обработчиком событий. Набор функций без точки входа отклоняется с ошибкой `missing_entrypoint`.
- `ota_begin` принимает `size` и обязательный SHA-256 файла. Передавайте только образ приложения. После `ota_chunk` и `ota_commit` снова подключитесь к той же плате и сравните `fw_version`, `ota_slot`, `boot_slot`, `boot_ok` и `ota_state`. Ответ на `ota_commit` подтверждает проверку записанного образа. Успешный запуск проверяют отдельно.
- При `image_format: 1` передайте в `ota_begin` ещё два поля `fw_version` и `elf_sha256` нового образа. Дождитесь `bound: true`. Плата проверит чип, модель, версию и идентификатор ELF до первой записи во флеш. Для совместимости с прежними клиентами команда без этой пары полей сохраняет поддержку старых образов. SHA-256 всего файла остаётся обязательным.
- `ota_abort` отменяет запись. `reboot_bootloader` переводит плату в ROM-загрузчик.

В `firmware.bin` поле `app_elf_sha256` занимает байты 176–207. Описание KraxFW версии 1 занимает 64 байта со смещения 288, сразу после `esp_app_desc_t`. Сначала идут байты `4B 52 41 58 46 57 01 00`, затем 16 байт для `cardputer-adv`, 32 байта для строки версии и 8 зарезервированных байт. Строки в ASCII дополнены нулями. Тест `check_image.py` проверяет размещение описания и соответствие файла ELF.

В `data` передавайте Base64 до `max_chunk` **исходных** байт. Указывайте смещение в байтах до блока, сверяйте ответ `bytes` с общим количеством переданных байт. На старых сборках без `supports_offsets` используйте блоки до 640 байт. При простое 30 секунд прошивка отменяет передачу. Если соединение оборвалось при завершении OTA, сначала проверьте запущенную версию через `hello`.

Подробная спецификация: [krax.app/docs](https://krax.app/docs).

---

## Структура репозитория

- `src/app/` — `AppKernel`, `HomeView`, `CategoryView`.
- `src/core/` — `LittleFsMount`, `UsbProvisioner`, `JsonMini`, `Config`, `RingBuffer`, `MemoryStats`, `Logger`.
- `src/hal/` — `BoardPins`, `I2cBus`, `Imu` (`BMI270`), `Display` (`ST7789V2`), `Keyboard` (`TCA8418`), `Audio` (`ES8311`), `IrTx`, `HidRemote`, `Power`, `SettingsStore`, `WifiCredsStore`.
- `src/vm/` — `KbcFormat`, `KraxVm`, `KraxVmBridge` (`0x0001..0x006D`).
- `src/ui/` — темы, `UiProfile`, `Screen`, `Components`, `DirtyCanvas`, иконки и шрифты.
- `src/services/` — `NetService`, `SettingsService`, `PowerService`, `BleSpoofService`, `WifiSpoofService`, `ServiceHub`.
- `src/modules/` — `addons`, `wifi`, `ble`, `finder`, `remote`, `signals`, `system`.
- `tools/KraxDesk/` — опциональный компаньон для Windows.
- `docs/launcher/` — превью экранов и интерактивные демо ([sigil.html](docs/launcher/sigil.html), [hack.html](docs/launcher/hack.html)).

---

## Безопасность и заметки

- Сохранённые пароли Wi-Fi в `WifiCredsStore` хранятся в NVS в бинарном виде без шифрования флеш-памяти по умолчанию.
- Прошивка предназначена исключительно для личного, образовательного и авторизованного использования на собственном оборудовании и сетях.

## Лицензия

Исходный код доступен для **некоммерческого** использования и форков по лицензии [PolyForm Noncommercial License 1.0.0](https://polyformproject.org/licenses/noncommercial/1.0.0/) — см. [LICENSE](LICENSE). Коммерческое использование, перепродажа и распространение в коммерческих продуктах требуют письменного разрешения автора.
