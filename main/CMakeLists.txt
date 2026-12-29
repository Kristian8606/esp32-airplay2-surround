# Streamer firmware: the AirPlay receiver the Apple TV plays to (mDNS,
# pairing, RTSP, PTP). It has no decoder and no I2S: strm_proxy.c implements
# the sound_engine.h API that RTSP calls and forwards every call and the
# raw audio to the speakers.
include("${CMAKE_CURRENT_LIST_DIR}/../common/common.cmake")

set(STREAMER_SRCS
    "main.c"
    "homekit_reset.c"
    "web_streamer.c"
    "airplay_identity.c"
    "strm_proxy.c"
    "strm_relay.c"
    "strm_fw.c"
    "strm_rt_relay.c"
    "strm_speakers.c"
    "strm_mic.c"
    "strm_calib.c"
    "strm_radio.c"
    "strm_rew.c"
    "strm_roomeq_store.c"
    "strm_local_volume.c"
)
if(CONFIG_STREAMER_AIRPLAY_TITLE)
    list(APPEND STREAMER_SRCS "strm_airplay_title.c")
endif()
if(CONFIG_STREAMER_AIRPLAY_ARTWORK)
    list(APPEND STREAMER_SRCS "strm_airplay_artwork.c")
endif()
if(CONFIG_STREAMER_PLAYER_BENCH)
    list(APPEND STREAMER_SRCS "strm_bench.c" "strm_bench_alac_lite.c")
elseif(CONFIG_STREAMER_PLAYER_TEST_RADIO_LANES OR CONFIG_STREAMER_USB_PLAYER)
    list(APPEND STREAMER_SRCS "strm_bench_alac_lite.c")
endif()
if(CONFIG_STREAMER_USB_PLAYER)
    list(APPEND STREAMER_SRCS "strm_player.c" "strm_player_decim.c" "strm_player_m4a.c" "strm_player_src.c" "strm_player_tags.c" "strm_nas.c")
endif()
if(CONFIG_STREAMER_USB_PLAYER_USB)
    list(APPEND STREAMER_SRCS "strm_usb.c")
    if(CONFIG_STREAMER_USB_AUDIO)
        list(APPEND STREAMER_SRCS "strm_uac.c" "strm_uac_src.c")
    endif()
    if(IDF_TARGET STREQUAL "esp32p4")
        list(APPEND STREAMER_SRCS "strm_cover_cache.c" "strm_cover_thumbnail.c")
    endif()
endif()
if(CONFIG_AIRPLAY_HARDWARE_BUTTONS)
    list(APPEND STREAMER_SRCS "playback_buttons.c")
endif()
# Wi-Fi through an ESP-Hosted co-processor (P4 + C6): the time comes from it.
# Requirements are read before sdkconfig, so esp_hosted (a dependency of the
# P4 only, main/idf_component.yml) goes by target.
if(CONFIG_ESP_HOSTED_HOST)
    list(APPEND STREAMER_SRCS "strm_c6_time.c" "strm_c6_fw.c")
endif()
set(STREAMER_TARGET_REQUIRES "")
if(IDF_TARGET STREQUAL "esp32p4")
    set(STREAMER_TARGET_REQUIRES espressif__esp_hosted esp_driver_jpeg esp_driver_ppa)
endif()

idf_component_register(
    SRCS ${AIRPLAY_COMMON_SRCS} ${STREAMER_SRCS}
    INCLUDE_DIRS "." ${AIRPLAY_COMMON_INCLUDE_DIRS}
    PRIV_INCLUDE_DIRS "${CMAKE_CURRENT_LIST_DIR}/../common/strm_c6"
    PRIV_REQUIRES ${AIRPLAY_COMMON_PRIV_REQUIRES} esp_driver_i2s esp_driver_i2c esp_partition
        ap2_core esp_driver_gptimer esp_http_client mbedtls ${STREAMER_TARGET_REQUIRES}
)

# The USB sound card: esp_tinyusb's tusb_config.h has no audio class, so
# TinyUSB (and strm_uac.c) take main/usb_audio/strm_tusb_config.h, which adds it.
if(CONFIG_STREAMER_USB_AUDIO)
    idf_component_get_property(strm_tusb_lib espressif__esp_tinyusb COMPONENT_LIB)
    target_include_directories(${strm_tusb_lib} PUBLIC "${CMAKE_CURRENT_LIST_DIR}/usb_audio")
    target_compile_definitions(${strm_tusb_lib} PUBLIC "CFG_TUSB_CONFIG_FILE=\"strm_tusb_config.h\"")
endif()

airplay_embed_web_pages(index logs speedtest speakers roomeq)
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../web/radio.js"
    BINARY RENAME_TO "web_radio_js")
if(CONFIG_AIRPLAY_SURROUND_PLAYER_STREAMS)
    # The REW mode (strm_rew.c) comes with protocol 15 (SURROUND_PROTO_MEASURE),
    # which needs this option.
    target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../web/rew.js"
        BINARY RENAME_TO "web_rew_js")
endif()
if(CONFIG_STREAMER_USB_PLAYER)
    target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../web/player.js"
        BINARY RENAME_TO "web_player_js")
endif()

# Embed the matching C6 application for the P4's ESP-Hosted transport.
if(CONFIG_ESP_HOSTED_HOST)
    file(GLOB strm_c6_fw "${CMAKE_CURRENT_LIST_DIR}/../coprocessor/c6/prebuilt/airplay-streamer-c6_v*.bin")
    list(LENGTH strm_c6_fw strm_c6_fw_count)
    if(NOT strm_c6_fw_count EQUAL 1)
        message(FATAL_ERROR "coprocessor/c6/prebuilt/ must hold exactly one airplay-streamer-c6_v*.bin")
    endif()
    target_add_binary_data(${COMPONENT_LIB} "${strm_c6_fw}" BINARY RENAME_TO strm_c6_fw_bin)
endif()
airplay_link_ap2_core()
# Local playback uses the same volume curve as the RTSP core.
idf_component_get_property(ap2_core_dir ap2_core COMPONENT_DIR)
target_include_directories(${COMPONENT_LIB} PRIVATE "${ap2_core_dir}/src/rtsp")
if(CONFIG_STREAMER_AIRPLAY_TITLE OR CONFIG_STREAMER_AIRPLAY_ARTWORK)
    # The RTSP core hands the track text to strm_airplay_title.c and the cover
    # to strm_airplay_artwork.c.
    idf_component_get_property(ap2_core_lib ap2_core COMPONENT_LIB)
    target_include_directories(${ap2_core_lib} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
airplay_link_web_server()
