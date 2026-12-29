# Console Protocol v2.10 — Справка для эмулятора

Единый набор команд, два транспорта. Эмулятор должен реализовать оба.

Версия документа — версия протокола: её же часы отдают в `sys sync`, это `PROTOCOL_VERSION` в
`src/console/console.cpp` и в `tools/ble_assistant.py`. Её поднимает изменение протокола, а не
правка текста.

## Changelog

- **v2.10**: `sys mem` — обе кучи часов, как их считает симулятор: чтобы сверить его оценку с часами.
- **v2.9**: `sys crash` — как кончались загрузки часов (журнал падений), `sys crash clear`. В `sys info` — `fw` и `ota`. Новая прошивка после OTA остаётся, только если проработала 20 с: см. «Падения и откат прошивки».
- **v2.8**: `sys info` отдаёт `stack_free` — сколько стека главного цикла оставалось свободным в
  самой глубокой точке с загрузки, в байтах: столько из 16 КБ оставила самая глубокая страница.
- **v2.7**: С этой версией протокол пришёл в репозиторий (2026-02-19); история до неё — вне
  репозитория. Правки текста при v2.7: категорий логов семь, как в `src/utils/log_config.h`, —
  `crypto` и `sd` консоль понимала и раньше, а в списке их не было.

---

## Транспорты

### BLE (Web Bluetooth)

**GATT Service:** `12345678-1234-5678-1234-56789abcdef0`

| Characteristic | UUID | Direction | Тип |
|---|---|---|---|
| TX | `...def1` | device → client | Notify (JSON text) |
| RX | `...def2` | client → device | Write (JSON text) |
| BIN | `...def3` | device ↔ client | Notify + Write (binary chunks) |

**Запрос (client → RX):**
```json
[id, "subsystem", "cmd", ["arg1", "arg2"]]
```

**Ответ OK (TX → client):**
```json
[id, "ok", {"key": "value", ...}]
```

**Ответ Error (TX → client):**
```json
[id, "error", {"code": "not_found", "message": "App not found"}]
```

**Ответ с payload (TX + BIN):**
```json
[id, "ok", {"bytes": 14320, "type": "binary"}]
```
Затем данные идут через BIN characteristic чанками.

**Fetch от устройства (TX → client, HTTP proxy):**
```json
{"id": 5, "method": "GET", "url": "https://api.example.com/data"}
```
Клиент выполняет HTTP, отвечает:
```json
{"id": 5, "status": 200, "body": "..."}
```

**WebView через BLE.** Для публичных запросов WebView вместо `url` посылает
`webUrl`. Клиент должен понимать ограничения `publicOnly`, `origin` и `redirects`.
Подмена ключа на `url` в старом клиенте обходит эти проверки. Сверяйте реализацию с
[`BLEAssistant._web_request`](../tools/ble_assistant.py). Пример запроса документа

```json
{"id":7,"method":"GET","frames":1,"redirects":true,"document":true,"webUrl":"https://example.org/","publicOnly":true,"origin":""}
```

Запрос, который помещается в одну характеристику, передаётся как JSON без заголовка.
Длинный запрос приходит через TX частями. Ограничение пакета — минимум из 512 байт
и текущего MTU минус 3. После переподключения MTU может измениться.

| Направление | Промежуточный / последний пакет | Поля после двух байтов префикса |
|---|---|---|
| TX → клиент | `F+` / `F!` | Смещение u16, часть JSON в UTF-8 |
| Клиент → RX | `R+` / `R!` | Номер запроса u32, смещение u32, часть ответа |

Все числа в пакетах идут младшим байтом вперёд. Смещение считают в байтах полезных
данных от нуля. При разрыве последовательности сборку сбрасывают. Для `frames:1`
клиент всегда отвечает пакетами `R`, даже на короткий запрос. Собранный ответ содержит
статус HTTP (u16), длину конечного URL в байтах (u16), URL в UTF-8 и тело ответа без
перекодировки. Для проверки запустите `python tools/ble_assistant.py --daemon`,
откройте Web и перейдите на сайт. В журнале моста должны появиться запрос и ответ
с одним номером. Одна лишь успешная команда `sys sync` проверяет другой путь.

### Serial (USB / WebSerial)

**Baud:** 115200

**Запрос:**
```
subsystem cmd arg1 arg2 "quoted arg with spaces"
```

Подсистема `sys` — по умолчанию. Одиночные команды без префикса идут в `sys`:
```
ping          → sys ping
info          → sys info
reboot        → sys reboot
crash         → sys crash
```

`log` — отдельная подсистема, работает напрямую:
```
log verbose   → log verbose    (subsystem=log, cmd=verbose)
log ui debug  → log ui debug   (subsystem=log, cmd=ui, arg=debug)
```

**Ответ OK:**
```
[id] OK
  key1 = value1
  key2 = "string value"
```

**Ответ Error:**
```
[id] ERROR [code]: message
```

**Ответ с binary payload:**
```
[id] OK
  bytes = 14320
  [binary: 14320 bytes]
  base64: iVBORw0KGgo...
```

В USB-консоли `app list` передаёт тот же бинарный массив имён с разделителем `\0`,
что и BLE. Длина в заголовке относится к данным после декодирования base64.
Логи устройства могут идти между ответами.

### Проверка на плате

Поставить зависимости из `tools/requirements.txt`. Закрыть монитор порта и из корня
репозитория выполнить одну из команд с портом платы.

```sh
python tools/usb_check.py --port COM3
python tools/usb_check.py --port COM3 --check --apps counter excel word web --out build/board
python -m unittest tools.test_usb_check
```

Первая команда читает сведения о плате, список приложений и текущий экран. По умолчанию
PNG, журнал и `report.json` попадают в `build/usb-check`. Для независимых прогонов
задавайте разные каталоги. В журнале и снимках может быть содержимое экрана.

`--check` выходит из текущего приложения. На время проверки оставьте плату без ручных
касаний. Тест вводит 2 + 3 экранными кнопками калькулятора, сверяет значение через
`ui get`, пять раз забирает файл приложения и кадр, сравнивает свободную PSRAM.
Если установлены Flappy, Paint и Snake, тест проверяет возврат памяти после трёх кругов
запуска этих приложений. На 480 × 480 он дополнительно открывает шторку и три страницы
настроек, проверяет смену кадров и сохраняет их для визуальной проверки.
`--apps` запускает перечисленные приложения по имени из `app list`, сверяет имя
в `sys info` и снимает каждый экран в половинном разрешении. После успешного прогона
плата возвращается в лаунчер. Без платы последняя команда проверяет декодер и разбор
ответов.

`ui tap`, `ui hold` и `ui swipe` подают события через виртуальный указатель LVGL.
Ответ OK означает приём команды. Проверять результат следует после обработки события
через `ui get` или `sys screen`. Кадр включает верхние слои LVGL, в том числе шторку и
меню буфера обмена. Сенсор, физическую яркость и вывод на матрицу проверяют отдельно.

---

## BIN Channel (Binary Transfer)

Используется для больших данных: скриншоты, файлы приложений, списки.

### Device → Client (BinTransfer)

**Chunk format:** `[2B chunk_id LE][до 250B data]`

- `chunk_id` — uint16 little-endian, начинается с 0, инкрементируется
- Максимум 250 байт данных в чанке (MTU 252 - 2B header)
- Размер данных известен из JSON ответа (поле `bytes`)
- Трансфер завершён когда сумма полученных байт == `bytes`

**Пример:** скриншот 14320 bytes → 58 чанков по 250B + последний 70B

### Client → Device (BinReceive)

Тот же формат чанков. Используется для `app push`.

- Клиент сначала отправляет команду push через RX
- Устройство готовит буфер, отвечает OK
- Клиент шлёт чанки через BIN_CHAR
- Устройство валидирует и сохраняет

---

## Команды

### ui — управление приложением

| Команда | Аргументы | Ответ data | Описание |
|---|---|---|---|
| `set` | var, value | `{}` | Установить state переменную |
| `get` | var | `{"name": "...", "value": "..."}` | Получить значение |
| `nav` | page | `{}` | Навигация на страницу |
| `text` | widgetId, value | `{}` | Установить текст виджета |
| `call` | funcName, [args...] | `{}` | Вызвать Lua функцию |
| `notify` | title, message | `{}` | Показать уведомление |
| `tap` | x, y | `{}` | Тап по координатам |
| `tap` | widgetId | `{}` | Тап по виджету (onclick → fallback координаты) |
| `hold` | x, y, [ms] | `{}` | Удержание (default 500ms) |
| `hold` | widgetId, [ms] | `{}` | Удержание по виджету |
| `swipe` | direction, [speed] | `{}` | Свайп: left/right/up/down (l/r/u/d), speed: fast/slow |
| `swipe` | x1, y1, x2, y2, [ms] | `{}` | Свайп по координатам (default 300ms) |
| `type` | [widgetId], text | `{}` | Ввести текст в input (widgetId опционален) |

Алиас: `click` = `tap`

### sys — системные

| Команда | Аргументы | Ответ data | Описание |
|---|---|---|---|
| `ping` | — | `{}` | Проверка связи |
| `info` | — | heap, psram, chip, freq, buf_lines, stack_free, fw, ota, ble, app | Системная информация |
| `reboot` | — | — | Перезагрузка |
| `crash` | [`clear`] | `{crashes, reset, [ota_invalid]}` + string payload | Журнал падений; `clear` — очистить |
| `mem` | — | `{dram_free, psram_free}` + string payload | Кучи часов, JSON |
| `screen` | [color], [scale], [mode] | `{w, h, color, format, raw_size}` + BIN | Скриншот |
| `time` | [epoch_seconds] | `{time}` | Получить/установить время |
| `sync` | protocol, datetime, timezone, [lang] | `{protocol, os, chip, time, uptime, battery, w, h}` | Handshake: синхронизация + инфо об устройстве |

**screen** аргументы:
- `color`: `rgb16` (default), `rgb8`, `bw`, `gray`, `pal`
- `scale`: 0 = без масштабирования (default), 2, 4, ...
- `mode`: `fixed` (default) — фиксированный scale; `tiny` — автоподбор scale чтобы влезть в один BLE фрейм
- **Формат данных: LZ4** — payload всегда сжат LZ4. `raw_size` = размер до сжатия, `bytes` = размер после
- BLE: данные через BIN characteristic
- Serial: base64

**info**, новые поля:
- `fw` — сборка прошивки: коммит, из которого она собрана, `fc686e0`; `+` — собрана с незакоммиченными
  изменениями. `dev` — не PlatformIO (симулятор);
- `ota` — прошивка, которая работает: `pending` (новая, ещё не оставлена), `valid`; `undefined` —
  залита по USB (otadata из `boot_app0.bin` Arduino); `none` — в otadata о ней нет записи.

Ответ `info` — одно уведомление BLE: при MTU 255 в нём не больше 252 байт. Остальное о загрузках — в `crash`.

**crash**, поля:
- `crashes` — строк в журнале падений;
- `reset` — почему часы перезагрузились в последний раз: `poweron`, `sw`, `panic`, `int_wdt`, `task_wdt`,
  `wdt`, `brownout`, `deepsleep`, `ext`, `sdio`, `unknown` (`esp_reset_reason()`);
- `ota_invalid` — раздел, от прошивки в котором загрузчик отказался (`app0`, `app1`), если такой есть.

**mem** — JSON текстом, ключи — как у `"mem"` экрана в симуляторе:

```json
{"dram": {"total": 327680, "free": 114452, "min_free": 107492, "largest": 113976, "blocks": 575,
          "failed": 0, "at_boot": 290000}, "psram": {...}}
```

DRAM — `MALLOC_CAP_INTERNAL`, как `ESP.getFreeHeap()`; PSRAM — `MALLOC_CAP_SPIRAM`. `min_free` —
самое низкое с загрузки, `largest` — самый большой блок, который выделится сейчас, `blocks` —
живые выделения, `failed` — выделения без памяти с загрузки, `at_boot` — свободно, когда прошивка
начала. Сверка с симулятором — `docs/SIMULATOR.md`, «Память часов».

### Падения и откат прошивки

**Журнал падений** — `/system/crashes.log`, последние 10 строк, новая — внизу. Строка — загрузка,
которая кончилась падением: исключение или `abort()` (`panic`), сторожевой таймер (`int_wdt`,
`task_wdt`, `wdt`), просадка питания (`brownout`). Пишется при следующей загрузке, JSON:

```json
{"reset":"panic","up":183,"app":"weather","fw":"fc686e0","part":"app1"}
```

- `up` — сколько та загрузка проработала, секунд; `app` — какое приложение было открыто (нет — лаунчер);
  `fw` — её прошивка; `part` — раздел, из которого она работала. Это из записи в RTC-памяти: сброс
  её сохраняет, выключение питания — нет, тогда в строке только `reset`;
- `"rollback":true` — загрузчик вернул прошлую прошивку (см. ниже). Такая строка пишется, чем бы
  загрузка ни кончилась, и перезагрузкой тоже.

`sys crash` отдаёт журнал как string payload, по строке JSON на падение; `crashes` — сколько строк.
Падений нет — payload нет. `sys crash clear` — удалить журнал.

**Откат.** После OTA загрузчик запускает новую прошивку один раз как «ожидающую» (`ota`: `pending`).
Прошивка, которая проработала 20 с, остаётся (`valid`). Любой сброс раньше — падение, сторожевой
таймер, `sys reboot` — и загрузчик запускает прошлую прошивку, а от новой отказывается: она
в `ota_invalid`, а если питание не выключали — и в журнале, строкой с `"rollback":true`. Пока прошивка ожидает, новое OTA
не начнётся (`esp_ota_begin`: `ESP_ERR_OTA_ROLLBACK_INVALID_STATE`). Прошивку, залитую по USB,
оставлять не нужно.

### app — приложения

| Команда | Аргументы | Ответ data | Описание |
|---|---|---|---|
| `list` | — | `{count}` + binary payload | Список имён (`\0`-separated) |
| `info` | name | `{name, size, files}` | Информация: файлы и размеры (`files: {"file": size}`) |
| `pull` | name, [file] | `{name, file, size}` + BIN | Скачать файл (default: {name}.bax) |
| `pull` | name, `*` | `{name, files}` + BIN | Скачать все файлы (конкатенированные) |
| `push` | name, [file], size | `{name, file, size}` | Загрузить файл (file default: {name}.bax) |
| `push` | name, `*`, files_json | `{name, files, size}` | Multi-file push |
| `delete` / `rm` | name | `{}` | Удалить приложение |
| `launch` / `run` | name | `{}` | Запустить приложение |
| `home` | — | `{}` | Вернуться в launcher |

**app list** — binary payload содержит имена, каждое завершается `\0` (null-terminated strings):
```
anki\0calculator\0clicker\0...
```

**app pull** — без аргумента отдаёт `{name}.bax`:
```
app pull weather
```
Ответ: `{name: "weather", file: "weather.bax", size: 1984}` + binary payload.

С конкретным файлом:
```
app pull weather icon.png
```
Ответ: `{name: "weather", file: "icon.png", size: 512}` + binary payload.

С `*` — все файлы приложения, конкатенированные:
```
app pull weather *
```
Ответ: `{name: "weather", files: {"weather.bax": 1984, "icon.png": 512}}` + binary blob.

**app push (single file):**
```json
[1, "app", "push", ["myapp", "1984"]]
```
Ответ: `[1, "ok", {"name":"myapp", "file":"myapp.bax", "size":1984}]` → клиент шлёт чанки через BIN.

С явным именем файла:
```json
[1, "app", "push", ["myapp", "calc.bax", "1984"]]
```

Порядок file/size гибкий — код определяет по наличию цифр и расширения.

**app push (multi-file):**
```json
[1, "app", "push", ["myapp", "*", "{\"myapp.bax\":1984,\"icon.png\":512}"]]
```
Ответ: `[1, "ok", {"name":"myapp", "files":{"myapp.bax":1984,"icon.png":512}, "size":2496}]`

Клиент конкатенирует все файлы в один blob и шлёт чанками.

### log — логирование

| Команда | Аргументы | Ответ | Описание |
|---|---|---|---|
| `show` | — | текущие уровни | Показать уровни |
| `<level>` | — | `{}` | Все категории → level |
| `<category>` `<level>` | — | `{}` | Конкретная категория |

**Категории:** `ui`, `lua`, `state`, `app`, `ble`, `crypto`, `sd`
**Уровни:** `disabled`, `error`, `warn`, `info`, `debug`, `verbose`

---

## Коды ошибок

| Code | Описание |
|---|---|
| `invalid` | Неизвестная команда, плохие аргументы |
| `not_found` | Приложение/переменная не найдена |
| `offline` | Нет интернета |
| `timeout` | Сервер не ответил |
| `server` | HTTP 5xx |
| `denied` | HTTP 401/403 |
| `busy` | Ресурс занят |
| `memory` | Нет памяти |

---

## Пример: полная сессия

### BLE

```
→ [1, "sys", "ping", []]
← [1, "ok", {}]

→ [2, "app", "list", []]
← [2, "ok", {"count": 19, "bytes": 140, "type": "binary"}]
← BIN: [0x00,0x00, "anki\0calculator\0clicker\0..."]

→ [3, "sys", "info", []]
← [3, "ok", {"heap_free":207904, "heap_min":70232, "psram_free":7845855, "psram_total":8375831, "chip":"ESP32-S3", "freq":240, "buf_lines":120, "stack_free":7208, "fw":"fc686e0", "ota":"valid", "ble":"on", "app":"pomodoro"}]

→ [4, "app", "run", ["pomodoro"]]
← [4, "ok", {}]

→ [5, "ui", "set", ["brightness", "80"]]
← [5, "ok", {}]

→ [6, "ui", "tap", ["120", "160"]]
← [6, "ok", {}]

→ [7, "sys", "screen", ["rgb16", "2"]]
← [7, "ok", {"w":240, "h":240, "color":"rgb16", "format":"lz4", "raw_size":115200, "bytes":14400, "type":"binary"}]
← BIN: 58 chunks × 250B
```

### Serial (те же команды)

```
> sys ping
[1] OK

> app list
[2] OK
  count = 19
  [string: 140 bytes]
anki
calculator
clicker
...

> sys info
[3] OK
  heap_free = 207904
  heap_min = 70232
  psram_free = 7845855
  ...

> app run pomodoro
[4] OK

> ui set brightness 80
[5] OK

> ui tap 120 160
[6] OK
```

---

## Для эмулятора: что реализовать

### Минимум (MVP)
1. **WebSerial** — подключение по USB, отправка текстовых команд, парсинг ответов
2. **Web Bluetooth** — подключение по BLE, отправка JSON массивов, получение ответов + BIN chunks
3. **BinTransfer receive** — сборка чанков в буфер по chunk_id, завершение по достижению `bytes`
4. **Базовые команды:** `sys ping`, `sys info`, `app list`, `app run`, `app home`, `ui set`/`get`

### Полная реализация
5. **BinReceive (push)** — отправка чанков для `app push`
6. **Screenshot** — `sys screen` + LZ4 декомпрессия + декодирование (RGB565/BW/gray/palette)
7. **Touch simulation** — `ui tap`, `ui swipe`, `ui hold`
8. **HTTP proxy** — перехват fetch-запросов от устройства, выполнение на стороне клиента
