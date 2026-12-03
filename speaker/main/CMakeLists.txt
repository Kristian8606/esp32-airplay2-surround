# Speaker firmware: follows the Streamer and plays one channel through I2S.
# It is not an AirPlay receiver (no RTSP, pairing or PTP). Its own code is
# the audio engine (audio/), the link to the Streamer (spk_link.c,
# spk_time.c) and its pages (web_speaker.c).
include("${CMAKE_CURRENT_LIST_DIR}/../../common/common.cmake")

set(SPEAKER_SRCS
    "${AIRPLAY_COMMON_DIR}/network/ptp_clock.c"
    "main.c"
    "web_speaker.c"
    "audio/sound_engine.c"
    "audio/ap2_buffered_fifo.c"
    "audio/audio_eq.c"
    "audio/audio_loudness.c"
    "audio/aac_decoder.c"
    "audio/alac_decoder.c"
    "audio/realtime_receiver.c"
    "audio/pcm_fifo.c"
    "audio/pcm_rtp_ring.c"
    "audio/audio_playout.c"
    "spk_link.c"
    "spk_time.c"
    "spk_update.c"
)
# Output latency: the pure analysis is always built (tiny), the ADC
# capture only with the wired measurement option.
list(APPEND SPEAKER_SRCS "audio/latency_cal_dsp.c")
if(CONFIG_AIRPLAY_LATENCY_CAL)
    list(APPEND SPEAKER_SRCS "audio/latency_cal.c")
endif()
# TAS5805M amplifier backend (amp/): only with its option; without it no
# TAS code is built. esp_driver_i2c is listed always: the component
# requirements are read before the Kconfig values exist, and nothing of the
# driver is linked when no code calls it.
if(CONFIG_SPK_AMP_TAS5805M)
    list(APPEND SPEAKER_SRCS "amp/amp_tas5805m.c" "amp/web_amp.c")
endif()

idf_component_register(
    SRCS ${AIRPLAY_COMMON_SRCS} ${SPEAKER_SRCS}
    INCLUDE_DIRS "." "audio" "amp" ${AIRPLAY_COMMON_INCLUDE_DIRS}
    PRIV_REQUIRES
        ${AIRPLAY_COMMON_PRIV_REQUIRES}
        esp_driver_i2s
        esp_driver_i2c
        esp_adc
        fdk_aac
        ap2_core
)

airplay_embed_web_pages(index logs speedtest eq)
airplay_link_ap2_core()
airplay_link_web_server()
