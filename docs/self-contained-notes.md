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

## Открити бъгове (не са поправяни)

(няма засега)
