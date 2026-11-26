# USB звукова карта — Фаза 0: проучване

Към `ROADMAP_USB_AUDIO.md`. Тук няма код: само отговорите на въпросите от
Фаза 0, с препоръка за всеки, и въпросите към Кристиан накрая.

Решено вече (2026-11-26): USB портът се превключва между „флашка“ (по
подразбиране) и „звукова карта“. Това важи и за S3, и за P4. Протоколът не
се променя.

## 1. Компонентите за ESP-IDF v6.1

**`espressif/usb_device_uac`** 1.3.2 (Apache 2.0, S2/S3/P4, на TinyUSB):
- API: `uac_device_init(&cfg)` с `output_cb`, `input_cb`, `set_mute_cb` и
  `set_volume_cb`. Има и `skip_tinyusb_init` за проект със собствен TinyUSB.
- Feedback endpoint по броя в FIFO-то (`AUDIO_FEEDBACK_METHOD_FIFO_COUNT`).
- Битове 16, 24 или 32 (от 1.3.0). До 8 канала за изход и 4 за вход.

Ограниченията му са сериозни за нас:
- **Една честота**, фиксирана при компилиране (`UAC_SAMPLE_RATE`). Ако
  компютърът поиска друга, отказва („For now, we only support one sample
  rate“). Не може да има и 44.1, и 48 kHz.
- **Няма deinit.** Веднъж пуснат, не може да се спре.
- Ръководството му пише: „Cannot be compatible with both Windows and Linux
  simultaneously“. За macOS иска `UAC_SUPPORT_MACOS`, с който „may make the
  device unrecognizable by Windows“. Причината не е описана; вероятно е
  форматът на feedback-а при full speed (10.14 срещу 16.16).
- Силата на звука е 0–100, от −50 до 0 dB.

**TinyUSB направо** (`espressif/esp_tinyusb` + `espressif/tinyusb` 0.21,
audio class UAC2), с наш дескриптор, както в примера на TinyUSB
`uac2_speaker_fb`:
- Този пример има 44.1 и 48 kHz при full speed (и 88.2/96 kHz при high
  speed).
- Има явен асинхронен feedback endpoint по броя в FIFO-то.
- Работи с `aplay`/`speaker-test` на Linux.

**Препоръка: TinyUSB направо, с наш дескриптор.**
- Така имаме 44.1 и 48 kHz (компютърът избира) и един образ за Windows,
  Linux и macOS.
- Изход стерео и вход (микрофонът), с volume и mute.
- Кодът на `usb_device_uac` е добър образец за callback-ите и за FIFO-то,
  но самият компонент не ни трябва.
- Проверка във Фаза 1: картата да се разпознава и на трите ОС от един и
  същ образ. При S3 (full speed) рискът е форматът на feedback-а за
  macOS. TinyUSB има корекция за това (`CFG_TUD_AUDIO_ENABLE_FEEDBACK_FORMAT_CORRECTION`).
  Ако не стигне, macOS не е задължителен: целта са Windows и Linux.

Версиите (точните за v6.1) се фиксират във Фаза 1 с проба на build. Тогава
се проверява и че TinyUSB не се бие с `espressif/usb` (стека на флашката).
В режим „звукова карта“ стекът на флашката изобщо не се пуска (т. 2).

## 2. Превключването

Сега `gw_usb_start()` пуска `usb_host_install`, после `msc_host_install` и
задачите на флашката.

- Обратният път в движение е възможен на теория: `msc_host_uninstall`,
  после `usb_host_uninstall`, после TinyUSB. Обратно към флашката обаче
  TinyUSB трябва да се спре чисто, а за `usb_device_uac` това е
  невъзможно (няма deinit).
- **Препоръка: режимът се пази в NVS и Gateway се рестартира в него** (около
  5 s). При старт се пуска или стекът на флашката, или TinyUSB, никога и
  двете. Това е просто и надеждно. В режим „звукова карта“ паметта на
  стека на флашката е свободна.
- Рестартът прекъсва AirPlay сесия, ако има такава. Страницата предупреждава
  преди превключването.

**Важно за хардуера (S3).** На S3 флашката получава 5 V на VBUS от платката
(README: „needs 5 V from the board“). Ако компютърът се включи в същия порт,
докато платката подава 5 V на VBUS, две захранвания се свързват едно срещу
друго. Във Фаза 1:
- провери на DevKitC как е подаден 5 V към VBUS (джъмпер или мост за
  USB-OTG);
- в режим „звукова карта“ подаването трябва да е прекъснато, или платката
  да се захранва само от този порт;
- документацията трябва да го казва ясно.

Същото се проверява на схемата на FireBeetle P4 за бързия порт: дали VBUS
се подава винаги и дали има ключ.

## 3. Часовникът

**Gateway е господарят.** Колоните вече свирят по часовника на Gateway (TIME
носи неговата линия, когато свири местен източник, `gw_local_src_clock_line`).
Gateway изпраща към колоните с номиналната честота по своя кварц. FIFO-то
между USB и релето показва дали компютърът праща повече или по-малко.
Feedback endpoint-ът казва на компютъра точната честота:
- UAC2 asynchronous;
- методът по броя в FIFO-то на TinyUSB.

Така няма пресемплиране и няма изпуснати или повторени семпли.

Резервен вариант, ако feedback-ът не върви на някоя ОС: адаптивно
пресемплиране по нивото на FIFO-то (±0.1 %). Не е нужен по подразбиране.

Микрофонът (входът) е на същия кварц, I2S на 48 kHz. Затова в REW записът и
пускането са на един часовник.

## 4. Форматите

- **Предлагат се** 44.1 и 48 kHz, 16 и 24 бита, стерео. Компютърът избира.
- **По подразбиране:**
  - Windows 10/11 ползва вградения UAC2 драйвер (usbaudio2.sys) и формата,
    избран в Sound settings. Обикновено най-високия предложен, тоест 48 kHz.
  - Linux (PipeWire или PulseAudio) обикновено е на 48 kHz.
  - macOS: Audio MIDI Setup.
- **Към колоните** е както при радиото: 48 kHz като ALAC 24 бита, 44.1 kHz
  като ALAC 16 бита (`gw_radio.c`). При смяна на честотата от компютъра
  сесията към колоните се отваря наново, както радиото прави.
- **96 kHz не си струва сега.** Full speed на S3 го позволява само на
  границата (576 B/ms при 1023 B на пакет). Колоните и Wi-Fi-ят носят
  повече трафик, а за REW и за слушане от компютър 48 kHz стига. Може да се
  добави по-късно само за P4.

## 5. Микрофонът като вход

- `gw_mic` сега записва в един блок в PSRAM за калибровката, 16 бита, 48 kHz.
- **Промяна:** режим „поток“ с малък кръгов буфер, около 100 ms. Оттам
  TinyUSB взима пакетите за IN endpoint-а.
- INMP441 дава 24 бита в 32-битов слот. За USB входа пазим 24-те бита.
  Записът за калибровката остава на 16 бита, както е сега.
- **Вход моно или стерео:** стерео, с еднакъв сигнал в двата канала.
  Java драйверите на REW под Windows дават само стерео връзки. Вторият
  канал може да служи и за loopback (т. 8).
- **Изключване:** докато компютърът чете входа, Room EQ, Calibrate и Check
  levels не тръгват, и обратно. Пише се ясно съобщение.

## 6. Памет и процесор (S3)

- В режим „звукова карта“ стекът на флашката и MSC не са пуснати.
  Освобождава се повече памет, отколкото взема TinyUSB device с два
  endpoint-а и FIFO-та от няколко KB.
- ALAC енкодерът и релето са същите като при радиото, което вече върви на
  S3. Декодер няма (PCM идва наготово), така че натоварването е по-малко
  от радиото.
- Задачи: TinyUSB (около 4 KB стек), USB → FIFO → реле, микрофон → FIFO.
  Точните числа идват от build-а във Фаза 1 и от `web_log_memory`.

## 7. Забавянето

- Радиото и плейърът трупат преднина до 20 s (`RADIO_MAX_LEAD_NS`), защото
  четат по-бързо от реалното време.
- **USB звукът идва точно в реално време.** Преднината към колоните е
  фиксирана при старта и е равна на забавянето. Предложение: да се започне
  с около 0.5 s и да се мери във Фаза 2. Под 250 ms радиото вече спира
  (`RADIO_MIN_LEAD_NS`), защото Wi-Fi-ят трябва да има време за
  повторения.
- **Музика:** 0.5 s не се усеща.
- **Видео:** не става без закъснение на картината. Плейъри като VLC и mpv
  имат настройка за audio delay.
- **REW:** забавянето е постоянно през цялото мерене, а REW намира импулса
  и без timing reference. Така мерихме и през AirPlay.

## 8. REW на Windows и Linux

От помощта на REW:
- **Windows, Java драйвери:** стерео, 16 бита, 44.1/48/88.2/96/192 kHz.
  Изход и вход от едно устройство е обичайното.
- **Windows, WASAPI exclusive:** входовете с „EXCL:“ се виждат, ако в
  свойствата на устройството е разрешено „Allow applications to take
  exclusive control“.
- **Windows, ASIO:** чрез FlexASIO. Едно ASIO устройство и за вход, и за
  изход, и REW не управлява нивата.
- **Linux:** Java с ALSA.
- **Timing reference** може да е loopback (изход → вход на картата),
  акустичен или никакъв.

За нас:
- **Без timing reference** REW мери честотната характеристика правилно.
- **Loopback** може да се направи цифрово: вторият входен канал връща
  сигнала от изхода точно в момента, в който колоната го пуска. Gateway
  знае времето на всяко семпле по линията TIME. Тогава REW вижда и
  абсолютното време до всяка колона, тоест подравняването между колоните,
  както Calibrate. Това е извън Фаза 5 като задължение: по избор.

## Въпроси към Кристиан

1. **Превключването:** с рестарт в избрания режим (препоръка), или в
   движение (повече работа и риск)?
2. **Компонентът:** TinyUSB с наш дескриптор, с 44.1 и 48 kHz и един образ
   за всички ОС (препоръка), или готовият `usb_device_uac` (една честота,
   Windows или Linux при компилиране)?
3. **Забавянето:** започваме с около 0.5 s и мерим във Фаза 2 (препоръка),
   или по-голямо за повече сигурност при слаб Wi-Fi?
4. **Форматите:** 44.1 и 48 kHz, 16 и 24 бита, на двата чипа (препоръка).
   96 kHz по-късно, само за P4.
5. **Loopback за REW** (вторият входен канал като timing reference): да
   влезе ли във Фаза 5?
6. **Захранването на S3:** падът на платката за 5 V към VBUS е запоен и
   остава, за флашката. Така 5 V на платката и VBUS на порта са свързани.
   **Решение: към компютъра се ползва USB power blocker** (адаптер или кабел,
   който прекъсва VBUS):
   - Gateway остава на своето захранване, а компютърът вижда само данните.
     TinyUSB на S3 не иска VBUS, за да се разпознае.
   - Страницата го казва при превключването, а документацията го казва
     ясно.
   - Фаза 1 проверява същото на бързия порт на FireBeetle P4 по схемата.
   - Отхвърлено засега: отделен конектор през външен USB PHY на GPIO
     (`usb_phy_ext_io_conf_t`, например TUSB1106). Изисква запояване и е
     само за S3; може да стане по-късна стъпка.
   - Gateway без пада (захранван само от компютъра) също работи.

7. **macOS също е задължителен,** не само Windows и Linux.
   - **На P4** (high speed) форматът на feedback-а е 16.16 по стандарт и
     няма разлика между ОС.
   - **На S3** (full speed) стандартът е 10.14 (3 байта), а macOS чака
     16.16. Това е причината за „или Windows, или Linux/macOS“ при
     готовите компоненти.
   - **Изискване към Фаза 1:** един образ на S3 да се разпознава и да
     свири на трите ОС, с проба на всяка. Начинът:
     - корекцията на TinyUSB (`CFG_TUD_AUDIO_ENABLE_FEEDBACK_FORMAT_CORRECTION`,
       `tud_audio_feedback_format_correction_cb`), с разпознаване на ОС
       по заявките при enumeration;
     - ако това не е надеждно, резервът на S3 е endpoint без feedback
       (adaptive/synchronous). Тогава Gateway пресемплира леко по нивото
       на FIFO-то (±0.1 %, т. 3). Това работи еднакво навсякъде.

## Източници

- usb_device_uac 1.3.2: [readme](https://components.espressif.com/components/espressif/usb_device_uac/versions/1.3.2/readme),
  [changelog](https://components.espressif.com/components/espressif/usb_device_uac/versions/1.3.1/changelog),
  [dependencies](https://components.espressif.com/components/espressif/usb_device_uac/versions/1.3.2/dependencies),
  [документация](https://docs.espressif.com/projects/esp-iot-solution/en/latest/usb/usb_device/usb_device_uac.html),
  [Kconfig](https://github.com/espressif/esp-iot-solution/blob/master/components/usb/usb_device_uac/Kconfig.uac),
  [usb_device_uac.c](https://github.com/espressif/esp-iot-solution/blob/master/components/usb/usb_device_uac/usb_device_uac.c)
- TinyUSB: [uac2_speaker_fb](https://github.com/hathach/tinyusb/tree/master/examples/device/uac2_speaker_fb);
  Espressif [tinyusb guide](https://docs.espressif.com/projects/esp-iot-solution/en/latest/usb/usb_overview/tinyusb_guide.html);
  [esp_tinyusb](https://components.espressif.com/components/espressif/esp_tinyusb)
- REW: [Soundcard preferences](https://www.roomeqwizard.com/help/help/html/soundcard.html),
  [Getting set up for measuring](https://www.roomeqwizard.com/help/help/html/calsoundcard.html)
- Нашият код: `main/gw_usb.c` (`gw_usb_start`), `main/gw_mic.c`,
  `main/gw_radio.c` (`RADIO_MIN_LEAD_NS`, `RADIO_MAX_LEAD_NS`, форматите),
  `main/gw_local_src.h`.
