# Самостоятелен проект: бележки (ROADMAP_SELF_CONTAINED)

Клон `self-contained`. Целта: `git clone` → `idf.py build` без нашите други
хранилища, без patch-ове и без промяна на кода при build.

## Фаза 0: опис (2026-11-30, от `cf3f6e8`)

### Какво се тегли

| Проект | Файл | Какво | Версия |
|---|---|---|---|
| Gateway, S3 | `main/idf_component.yml`, `dependencies.lock` | `ap2_core`, `apple_clock` от `https://github.com/Kristian8606/esp-airplay2-core.git` (`path: components/ap2_core`, `components/apple_clock`) | tag `v1.2.2` = commit `fd6bd0e3a7a1db0fa79ad6db6ccff2346b121bf7` |
| Gateway, P4 | същият `main/idf_component.yml`, `dependencies.lock.esp32p4` | същото | същият commit |
| Колонка | `speaker/main/idf_component.yml`, `speaker/dependencies.lock` | същото | същият commit |

Няма `override_path`, `.gitmodules`, абсолютни пътища, `ExternalProject` или
`FetchContent`. `managed_components/` и `build*` са в `.gitignore` и нищо от
`managed_components/` не е commit-нато.

Пътната карта споменава commit `e72edfd` за колонката. Това е по-стара точка:
`v1.2.2` е `e72edfd` плюс два commit-а само с `.gitattributes` (LF на Windows)
и два реда в README. Кодът е еднакъв.

Собствените зависимости на ядрото (`components/ap2_core/idf_component.yml`):
`espressif/libsodium ^1.0.21` и `espressif/mdns ^1.14.1`. И двете вече са в
`main/idf_component.yml` и в `speaker/main/idf_component.yml`.
`apple_clock` има само `idf: >=6.1`.

### Какво се компилира и ползва

`ap2_core` е един компонент. Компилират се всичките му файлове:

- HAP pairing: `src/hap/`;
- plist: `src/plist/`;
- audio crypto: `src/audio_crypto.c`;
- FairPlay: `src/fairplay/`;
- RTSP сървърът: `src/rtsp/`;
- mDNS обявата: `src/mdns/`.

`apple_clock` е PTP часовникът към Apple.

- **Gateway-ят** ползва всичко: RTSP сървъра, HAP, FairPlay, plist, mDNS
  обявата, `apple_clock`. Освен това включва частния `src/rtsp` на ядрото
  (`main/CMakeLists.txt`, ред 99) за кривата на силата на звука.
- **Колонката** не стартира RTSP сървъра (в `speaker/main` няма
  `rtsp_server_*`). Тя ползва `ap2_audio_crypto.h` (декриптиране на звука),
  `rtsp_events.h` и `apple_clock.h`. Останалото се компилира, но не се
  извиква.

### Механизми, които променят код при build

- `main/ap2_formats.cmake`, включен от `main/CMakeLists.txt` (ред 97):
  - копира `src/rtsp/rtsp_core.c` и `src/rtsp/rtsp_tables.c` от
    `managed_components/ap2_core` в `build/esp-idf/main/ap2_formats/` (`configure_file`);
  - прилага `main/ap2_formats.patch` с `patch` (`find_program(... patch REQUIRED)`, `execute_process`);
  - подменя файловете в `SOURCES` на `ap2_core`. Затова на Windows без
    `patch` в PATH build-ът пада.
- `main/ap2_artwork.cmake`: само при `CONFIG_GATEWAY_AIRPLAY_ARTWORK`.
  - Добавя `src/rtsp/rtsp_msg.c` и `src/plist/bplist_parser.c` към
    копираните файлове и `main/ap2_artwork.patch` към patch-овете.
  - Дава на `ap2_core` include пътя на `main/` заради `gw_airplay_artwork.h`.
- `main/CMakeLists.txt`, ред 99: `target_include_directories(... "${ap2_formats_dir}/src/rtsp")`.
  Променливата идва от `ap2_formats.cmake`.
- `speaker/CMakeLists.txt` вече има
  `set(EXTRA_COMPONENT_DIRS "${AIRPLAY_ROOT}/components")`, заради общите
  menuconfig опции в `components/airplay_options`.

### Какво променят patch-овете

`ap2_formats.patch`:

- `rtsp_tables.c`, `rtsp_format_lookup()`: буфериран поток (тип 103) с
  формат извън `AIRPLAY_SUPPORTED_BUFFER_STREAM` се отказва. На Gateway-я
  тази маска се чете при всяка сесия (`airplay_gateway_buffer_formats()`,
  настройката за 7.1). Иначе изпращачът можеше да избере формат, който вече
  не се предлага.
- `rtsp_core.c`: нова функция `airplay_gateway_disconnect_sender()`, само при
  `CONFIG_AIRPLAY_ROLE_GATEWAY` и `CONFIG_AIRPLAY_MULTICHANNEL` (вече е в
  `#if`). Затваря връзката на изпращача, който държи сесията. Тогава той се
  свързва наново и вижда новото ограничение на форматите.

`ap2_artwork.patch` (обложки, само P4 Gateway):

- `rtsp_core.c`:
  - включва `gw_airplay_artwork.h`;
  - в края на сесията вика `gw_airplay_artwork_clear()`;
  - `do_set_parameter()` приема `rtsp_msg_t *` без `const`. Тялото на
    `image/*` (буферът в PSRAM на четеца) се дава на
    `gw_airplay_artwork_receive()` и `m->body = NULL`, тоест собствеността
    се прехвърля без копие;
  - `do_command(c, m)`: за изпращача, който държи сесията, търси обложка в
    `updateMRNowPlayingInfo` (bplist). При `mergePolicy replace` без
    картинка я чисти;
  - `handle()` приема `rtsp_msg_t *` без `const`.
- `rtsp_msg.c`, четецът: тялото на `SET_PARAMETER image/*` вече се пази до
  `RTSP_ARTWORK_MAX`, вместо да се изхвърля. Тялото на `POST /command` с
  binary plist се пази до `RTSP_ARTWORK_MAX + 32 KiB`.
- `bplist_parser.c`: нова функция `gw_airplay_artwork_plist()`, която
  намира `kMRMediaRemoteNowPlayingInfoArtworkData`.

### Еднаква ли е версията

Да. Gateway-ят (S3 и P4) и колонката ползват един и същ commit `fd6bd0e`.
Причина за спиране няма.

### Изпълнява ли колонката променения код

- **Ограничението на форматите и `airplay_gateway_disconnect_sender()`:** не.
  Колонката не стартира RTSP сървъра. Промените влизат като обикновен код.
  `airplay_gateway_disconnect_sender()` и без това е в `#if` за ролята
  Gateway.
- **Обложките:** колонката не ги изпълнява. Но кодът вика функции на
  Gateway-я (`main/gw_airplay_artwork.c`) и включва негов header, а S3
  Gateway-ят днес също е без тях. Затова той влиза в
  `#if CONFIG_GATEWAY_AIRPLAY_ARTWORK`. Това е съществуваща опция
  (`components/airplay_options/Kconfig.projbuild`: `ENABLE_AIRPLAY_ARTWORK &&
  AIRPLAY_ROLE_GATEWAY && IDF_TARGET_ESP32P4`). Изключена е за колонката и за
  S3 Gateway-я, така че те се build-ват както сега. Нова Kconfig опция не
  трябва. Разделянето е чисто, причина за спиране няма.

## Фаза 2: Gateway-ят

- `components/ap2_core` и `components/apple_clock` са `v1.2.2` (`fd6bd0e`),
  взети с `git archive v1.2.2` от esp-airplay2-core. Преди копирането:
  `diff -r` спрямо `managed_components/` на Gateway-я е празен, освен
  `.component_hash`.
- Запазени: `LICENSE`, `NOTICE`, `PROVENANCE.md`, `README.md` на всеки
  компонент. Лиценз на Remi в ядрото няма: това име не се среща нито в
  `v1.2.2`, нито в компонентите. Изключението е FairPlay таблицата,
  описана в `components/ap2_core/NOTICE`.
- Не са копирани `.component_hash` и `.gitattributes` на компонентите.
  `.gitattributes` в корена покрива всичко.
- **`idf_component.yml` на компонентите остава.** В него са собствените
  зависимости на `ap2_core` (`espressif/libsodium`, `espressif/mdns`).
  Component manager-ът добавя от него `libsodium` към изискванията на
  `ap2_core`, а `CMakeLists.txt` на ядрото не го изброява. Без файла
  build-ът пада с `sodium.h: No such file or directory`, дори когато
  зависимостта е в `main/idf_component.yml` (там вече е). Във файла има
  само зависимости, без метаданни за registry-то.
- Двата patch-а са в кода на копието:
  - `ap2_formats.patch` е като обикновен код в `rtsp_tables.c` и `rtsp_core.c`;
  - `ap2_artwork.patch` е в `#if CONFIG_GATEWAY_AIRPLAY_ARTWORK` в
    `rtsp_core.c`, `rtsp_msg.c` и `bplist_parser.c`. Където промяната
    заменя код, старият код е в `#else`.
  - Управлението на PSRAM е същото: `m->body` се дава на
    `gw_airplay_artwork_receive()` и става `NULL`, без копие.
- `main/CMakeLists.txt`:
  - `include(ap2_formats.cmake)` и `${ap2_formats_dir}` са махнати;
  - include пътят към `src/rtsp` на ядрото (кривата на силата) идва от
    `idf_component_get_property(... COMPONENT_DIR)`;
  - при `CONFIG_GATEWAY_AIRPLAY_ARTWORK` ядрото получава include пътя на
    `main/` за `gw_airplay_artwork.h`, както го даваше
    `ap2_artwork.cmake`.
- Изтрити: `main/ap2_formats.patch`, `main/ap2_artwork.patch`,
  `main/ap2_formats.cmake`, `main/ap2_artwork.cmake`.
- `dependencies.lock` и `dependencies.lock.esp32p4`: махнати са само
  `ap2_core` и `apple_clock`. Всички други версии са същите.
  - Първият опит беше изтриване и нов файл от build-а. Тогава S3 изтегли
    `espressif/led_strip` 3.1.1 вместо 3.0.3 и `.bin` порасна с 2.5 KB.
  - Затова новите lock файлове са старите без двата компонента, а build-ът
    само обновява `manifest_hash`.

### Проверка за еднаквост (Б8)

Сравнени са с `unifdef` срещу копията с приложени patch-ове, които старият
build генерираше в `build/esp-idf/main/ap2_formats/`.

- **P4** (`-DCONFIG_GATEWAY_AIRPLAY_ARTWORK=1`): `rtsp_core.c`, `rtsp_msg.c`
  и `rtsp_tables.c` са еднакви. `bplist_parser.c` се различава само по
  `#include "sdkconfig.h"`, нужен за проверката на опцията.
- **S3** (`-UCONFIG_GATEWAY_AIRPLAY_ARTWORK`):
  - `rtsp_tables.c` е еднакъв;
  - `rtsp_msg.c` е еднакъв с оригинала;
  - `bplist_parser.c` е като оригинала, освен `#include "sdkconfig.h"`;
  - `rtsp_core.c` се различава само по сигнатури: `do_set_parameter()` и
    `handle()` приемат `rtsp_msg_t *` без `const`, `do_command(c, m)`
    приема и връзката (`(void)c;` без обложки). Това е, за да няма
    различни сигнатури в `#if`. Поведението е същото.
- `apple_clock` е еднакъв с изтегления.

### Размер на `.bin` (чист build)

| | Преди (`cf3f6e8`) | След | Разлика |
|---|---|---|---|
| Gateway S3 | 2 279 600 B | 2 279 648 B | +48 B |
| Gateway P4 | 3 557 264 B | 3 557 232 B | −32 B |
| Колонка S3 | 1 868 144 B | 1 868 144 B | 0 |

Разликите на Gateway-я са от пътищата на файловете в двоичния файл
(`components/ap2_core/...` вместо `build/esp-idf/main/ap2_formats/...`).

## Фаза 3: колонката

- `speaker/CMakeLists.txt` вече имаше `EXTRA_COMPONENT_DIRS` към
  `../components` за menuconfig опциите. Сега оттам идва и общото ядро.
  Само за Gateway-я в `components/` няма нищо, затова пътят не е стеснен.
- `speaker/main/idf_component.yml`: махнати `ap2_core` и `apple_clock`.
  `speaker/dependencies.lock`: махнати само двата, другите версии са същите.
- Изтегленото ядро на колонката (`managed_components/ap2_core` от
  `fd6bd0e`) е еднакво с това на Gateway-я. Разликата спрямо общото копие
  е само промяната на Gateway-я (фаза 2).
- Нови Kconfig опции няма. `CONFIG_GATEWAY_AIRPLAY_ARTWORK` не е включена в
  колонката, защото зависи от `AIRPLAY_ROLE_GATEWAY`.
- `.bin` е байт по байт със същия размер (1 868 144 B).

## Фаза 6: build тестове (2026-11-30, macOS, ESP-IDF v6.1)

Тестовете са върху чисти clone-ове на клоновете `self-contained` (без
`build/`, `managed_components/` и `sdkconfig`).

| # | Тест | Резултат |
|---|---|---|
| Б1 | Чист clone, после `set-target esp32s3` и `build` за Gateway, колонка и airplay-esp32 | ✓. В логовете няма заявки към наши хранилища. Component manager-ът тегли само от registry-то на Espressif |
| Б2 | Windows 11, `core.autocrlf=true`, без `patch` | чака. Първи опит на Кристиан (P4, 2026-11-30): component manager-ът спира при разархивиране на `espressif/esp_hosted` 3.1.0, защото пътят в кеша му е над 260 знака (`FileNotFoundError`). Не е от тази промяна: `esp_hosted` си е зависимост от registry-то само за P4. Решението е в README: long paths или къс път |
| Б3 | Gateway S3, 8 MB и 16 MB (`partitions_16mb.csv`) | ✓ и двете |
| Б4 | Колонка без и с `CONFIG_SPK_AMP_TAS5805M` | ✓ и двете (1 868 224 B и 1 899 136 B) |
| Б5 | Gateway P4 | ✓ |
| Б6 | `grep -rniE "airplay2-core\|\.patch\|ap2_formats.cmake"` без `docs/` | ✓ в нашия код. Остават редове само в копираните файлове на ядрото, които казват откъде идва: `components/ap2_core/NOTICE`, `components/apple_clock/NOTICE`, `components/ap2_core/README.md` и коментар в `components/ap2_core/CMakeLists.txt`. Оставени са нарочно, защото са лиценз и произход. Кристиан решава дали да се пипат |
| Б7 | `managed_components/` и `dependencies.lock*` без `ap2_core` и `apple_clock` | ✓ |
| Б8 | `diff -r` от фази 2–4 | ✓. Разликите са описани по-горе: `#include "sdkconfig.h"`, `#if` за обложките и сигнатурите без `const` |
| Б9 | Размер на `.bin` | ✓, под 1 KB разлика. Таблиците са по-горе |
| Б10 | Втори build без промени | ✓. Пускат се само проверките на размера, нищо не се компилира и не се конфигурира наново |

Хардуер: не е флашвано. Платките на Кристиан са в употреба, затова Ф и К
тестовете остават за него.

## Зависимости само за P4 и дълги пътища на Windows (2026-11-30)

- **Само за P4:**
  - единствената зависимост само за P4 в трите проекта е `espressif/esp_hosted`,
    само в `main/idf_component.yml` на Gateway-я. Правилото ѝ е
    `if: "target == esp32p4"`;
  - `esp_wifi_remote` не е зависимост: в ESP-IDF v6.1 е вграден;
  - колонката и airplay-esp32 нямат такива зависимости;
  - `coprocessor/c6` е отделен проект за C6 и не е от трите.
- **Чист clone и `set-target esp32s3` → `build`:** минава и за трите
  проекта. В `managed_components/` няма `esp_hosted` и `esp_wifi_remote`:
  - Gateway: cjson, esp_audio_codec, esp_tinyusb, led_strip, libsodium,
    mdns, usb, usb_host_msc;
  - колонката и airplay-esp32: cjson, esp_audio_codec, led_strip, libsodium,
    mdns.
- **Пътищата на Windows за S3** са изчислени от тези build-ове, с проекта в
  `C:\Users\<20 знака>\Desktop\` и ESP-IDF в `C:\esp\v6.1.1\esp-idf`:
  - в кеша на component manager-а най-дълъг е libsodium: 234 знака;
  - в проекта най-дълъг е обектен файл на mbedtls в `speaker/build`: 258
    знака. Това е под 260, но на ръба. Той е от ESP-IDF, не от нашия код,
    а CMake скъсява твърде дълги обектни пътища;
  - с име `User` (4 знака) най-дългият е 242 знака;
  - над 260 стига само `esp_hosted` на P4: 285 знака в кеша. Бележката за
    long paths в README остава.
- Б2 за S3 на истински Windows: чака теста на Кристиан.

## Открити бъгове (не са поправяни)

(няма засега)
