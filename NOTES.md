# Roadmap (обновлено 2026-12-26, коммит f12dac4)

## Плеер — уже работает
- Перемотка по прогресс-бару (`esp_audio_seek`, на ходу и на паузе; запрос из UI
  применяет play_task — гранулярность 1 сек, гонок нет)
- Нативные пауза/resume: пауза только из RUNNING, resume ретраится до 3 раз,
  фолбэк — перезапуск трека (звук не пропадает)
- Экран плеера (трек, N/M, время/бар, транспорт, громкость), инфо-экран ⚙
  (WiFi/IP/MAC/SD), команды pplay/ppause/pprev/pstop/plist/psd
- Стоп не сбрасывает инфо трека (заморозка, как у обычного плеера)
- Подсказка на главном экране: «Алекса недоступна - играет музыка» ↔
  «Скажи 'Алекса' для старта!» (wake word реально глушится во время игры)

## Инварианты плеера (не нарушать)
- ВСЕ вызовы esp_audio — только из play_task; остальные потоки ставят флаги
  (cancel/skip/paused/volume_req/s_seek_req_ms). Параллельные esp_audio_stop
  из UI рвут пайплайн (симптом: play после stop живёт ~1 сек и затихает).
- `pd->volume_req` инициализировать -1: 0 — валидная громкость, calloc даёт 0,
  и первый тик цикла глушит звук через esp_audio_vol_set(0).
- Буферы, возвращённые `sdcard_list_next/prev/current`, НЕ освобождать — это
  внутренний `playlist->cur_url`, оператор сам его освобождает/заменяет
  (причина всех прошлых heap-corruption крашей).

## Планы
- **Релиз: собрать EN и RU образы**. Язык = Kconfig `CONFIG_WILLOW_UI_LANG` (EN|RU,
  main/Kconfig.projbuild:19 → main/CMakeLists.txt:58 определяет WILLOW_UI_LANG_RU/EN).
  Механика: (1) закоммитить+тег (версия в образе = git describe, «-dirty» уберётся);
  (2) СБРОСИТЬ CONFIG_WIFI_SSID/CONFIG_WIFI_PASSWORD в заглушки — иначе креды
  запекутся в публичный образ (на устройстве WiFi задаётся при первом запуске);
  (3) build RU (текущий sdkconfig) → сохранить build/willow-dist.bin как
  willow-<ver>-JC3636W518EN-ru.bin; (4) CONFIG_WILLOW_UI_LANG="EN" → build →
  сохранить -en.bin; (5) вернуть реальные WiFi-креды в локальный sdkconfig.
  dist.bin (0x0, 16MB) содержит всё: bootloader, таблицу, ota_data, app,
  srmodels (wakenet/multinet), user.bin (SPIFFS с willow.json).
- **esp_audio upgrade**: сейчас v1.8.0 (esp-adf-libs @ f1b8cdb, 2024-08). Upstream:
  v1.8.1 (поле resample_ch в esp_audio_cfg_t), v1.8.2 (b85e8b95, 2026-01 — последний
  классический; в 2026-04 классический esp_audio выпилен из esp-adf-libs совсем,
  дальше только новая архитектура esp-adf master). Апгрейд = сдвинуть submodule
  esp-adf-libs на b85e8b95 (API совместим); шанс починить resume с сохранением
  позиции и play(pos>0) — тогда переменотка станет точной (сейчас 1 сек).
- **Плеер, этап 3**: async play + события (убрать цикл опроса), shuffle/повтор,
  выбор трека/папки, автопересканирование плейлиста.
- **FTP-сервер для SD-карты**: заливка музыки без извлечения карты (FileZilla и т.п.).
  Команды: `pftp start|stop`, `prescan` (пересборка плейлиста после заливки).
  Пишем через FATFS самой ESP — конфликтов с ФС нет. Карта USB MSC «как флешка» отложена:
  единственный USB занят консолью (USB-Serial/JTAG), MSC потребует композит CDC+MSC на TinyUSB.
- **WAS**: восстановить доступность сервера (192.168.133.x vs 192.168.144.x — разные подсети)
  или перевести распознавание на локальный multinet.
- **BT-колонка**: на ESP32-S3 невозможно нативно (нет BT Classic/A2DP, LE Audio не поддерживается чипом).
  Варианты: (а) BT-трансмиттер в линейный выход — ноль кода, рекомендуется;
  (б) UART BT-аудио модуль (JDY-31/32 и т.п.) — A2DP source по AT-командам, аудио из ES8388 line-out.

# Testing without API

Using [intray](https://github.com/Gowee/intray/):
```
./intray-x86_64-unknown-linux-musl --dir /tmp
```

Point CONFIG_SERVER_URI to http://192.168.0.10:8080/upload/full/willow.raw.
If the file already exists, intray will add a suffix. These files can be
played with ffplay:

```
ffplay -f s16le -ac 1 -ar 16000 willow.raw
```

The options depend on what is configured in the ESP firmware.

# Using addr2line

When you're experiencing crashes, you can use addr2line to lookup where the crash happens. Example:

```
Guru Meditation Error: Core  0 panic'ed (LoadProhibited). Exception was unhandled.

Core  0 register dump:
PC      : 0x42043aff  PS      : 0x00060f30  A0      : 0x82042b4d  A1      : 0x3fcaf490
A2      : 0xffffffff  A3      : 0x00000002  A4      : 0x00000020  A5      : 0x0000ff00
A6      : 0x00ff0000  A7      : 0xff000000  A8      : 0x820429a8  A9      : 0x3fcaf440
A10     : 0x00000023  A11     : 0x3fcafc88  A12     : 0x000001ef  A13     : 0x00000000
A14     : 0x00000003  A15     : 0xff000000  SAR     : 0x00000004  EXCCAUSE: 0x0000001c
EXCVADDR: 0xffffffff  LBEG    : 0x42042990  LEND    : 0x4204299c  LCOUNT  : 0x00000000


Backtrace: 0x42043afc:0x3fcaf490 0x42042b4a:0x3fcaf4b0 0x420245f6:0x3fcaf4d0 0x42024637:0x3fcaf840 0x420105ea:0x3fcaf860 0x42008b20:0x3fcaf890 0x4211bd17:0x3fcafac0
```

```
$ /opt/esp/tools/xtensa-esp32s3-elf/esp-2021r2-patch5-8.4.0/xtensa-esp32s3-elf/bin/xtensa-esp32s3-elf-addr2line -e build/willow.elf 0x42043afc:0x3fcaf490 0x42042b4a:0x3fcaf4b0 0x420245f6:0x3fcaf4d0 0x42024637:0x3fcaf840 0x420105ea:0x3fcaf860 0x42008b20:0x3fcaf890 0x4211bd17:0x3fcafac0
/home/sunxiangyu/workspace/esp_sr_lib/build/../components/fst/subword.c:112
/home/sunxiangyu/workspace/esp_sr_lib/build/../components/fst/command.c:203
/home/sunxiangyu/workspace/esp_sr_lib/build/../components/multinet/multinet6_quantized.c:344
/home/sunxiangyu/workspace/esp_sr_lib/build/../components/multinet/multinet6_quantized.c:1831
/willow/deps/esp-adf/components/audio_recorder/recorder_sr.c:556 (discriminator 2)
/willow/main/main.c:558
/opt/esp/idf/components/freertos/port/port_common.c:141
```

# Generate NVS partition

nvs.csv:
```
key,type,encoding,value
WIFI,namespace,,
PSK,data,string,mypassword
SSID,data,string,myssid
```

```
/opt/esp/idf/components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py generate --version 2 nvs.csv nvs.bin 0x24000
```
