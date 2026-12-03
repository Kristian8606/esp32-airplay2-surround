cmake_minimum_required(VERSION 3.16)

# This folder is the Streamer project: `idf.py build flash` here builds the
# Streamer. Its own code is in main/; common/ holds the code shared with the
# speaker firmware (the project in speaker/), components/ the menuconfig
# options of both.

# Read VERSION as configuration data only.
# Do NOT register it as a CMake/Ninja configure dependency: on ESP-IDF/Ninja
# that can cause an endless "Re-running CMake" loop on some setups.
# If VERSION is edited in an existing build tree, run `idf.py reconfigure` once.

# Single source of truth for the firmware version.
# Change only VERSION (for example v2.0.0 -> v2.0.1).
file(READ "${CMAKE_SOURCE_DIR}/VERSION" AIRPLAY_PROJECT_VERSION)
string(STRIP "${AIRPLAY_PROJECT_VERSION}" AIRPLAY_PROJECT_VERSION)

if(NOT AIRPLAY_PROJECT_VERSION MATCHES "^v[0-9]+\\.[0-9]+\\.[0-9]+([.-][0-9A-Za-z]+)*$")
    message(FATAL_ERROR
        "Invalid VERSION '${AIRPLAY_PROJECT_VERSION}'. Expected e.g. v2.0.0 or v2.0.1-beta1")
endif()

# The Streamer role comes from sdkconfig.defaults.streamer, on top of the
# settings shared with the speakers.
if(NOT DEFINED SDKCONFIG_DEFAULTS)
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.defaults.streamer")
endif()
# An ESP32-P4 Streamer: the board and chip revision chosen in menuconfig set
# the ESP-IDF settings they need (console, chip revision, bootloader log).
include("${CMAKE_SOURCE_DIR}/common/cmake/p4_board.cmake")

# ESP-IDF stores PROJECT_VER in esp_app_desc_t::version.
set(PROJECT_VER "${AIRPLAY_PROJECT_VERSION}")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# One component lock file per chip: the dependencies differ (ESP-Hosted on
# the P4 only), so switching the target never rewrites the other's lock.
# The S3 keeps dependencies.lock.
if(NOT IDF_TARGET STREQUAL "esp32s3")
    idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_SOURCE_DIR}/dependencies.lock.${IDF_TARGET}")
endif()

# The project name is also the generated .bin basename:
# build/airplay-streamer_vX.Y.Z.bin, never to be confused with a speaker's.
# Until v4.5.122 it was airplay-gateway_; OTA takes either name as the same
# firmware (components/ota), so a Streamer on v4.5.122 or later updates
# from one to the other and back.
project("airplay-streamer_${AIRPLAY_PROJECT_VERSION}")

# 16 MB flash with the 8 MB partition table: a warning (see the file).
include("${CMAKE_SOURCE_DIR}/common/cmake/flash_layout.cmake")

# An ESP32-P4 Streamer: what common/cmake/p4_board.cmake set must have held;
# a check, should a setting it does not know about get in the way. The board
# is kept next to sdkconfig, so that the next run sees a change of board.
if(CONFIG_IDF_TARGET_ESP32P4 AND CONFIG_AIRPLAY_ROLE_STREAMER)
    foreach(airplay_board FIREBEETLE_P4 WAVESHARE_P4_NANO CUSTOM)
        if(CONFIG_AIRPLAY_STREAMER_BOARD_${airplay_board})
            set(airplay_board_file "${SDKCONFIG}.board")
            set(airplay_board_was "")
            if(EXISTS "${airplay_board_file}")
                file(READ "${airplay_board_file}" airplay_board_was)
                string(STRIP "${airplay_board_was}" airplay_board_was)
            endif()
            if(NOT airplay_board_was STREQUAL airplay_board)
                file(WRITE "${airplay_board_file}" "${airplay_board}\n")
            endif()
        endif()
    endforeach()
    if(CONFIG_AIRPLAY_P4_REV_V3 AND CONFIG_ESP32P4_SELECTS_REV_LESS_V3)
        message(FATAL_ERROR "ESP32-P4 chip revision is v3.x, but the build still targets v1.x: "
            "in menuconfig turn off Component config -> Hardware Settings -> Chip revision -> "
            "\"Select ESP32-P4 revisions <3.0\", or choose v1.x under Streamer board.")
    endif()
    if(CONFIG_AIRPLAY_P4_REV_V3 AND CONFIG_BOOTLOADER_LOG_LEVEL GREATER 2)
        message(FATAL_ERROR "ESP32-P4 v3.x: the bootloader logging at Info does not fit the 24 KiB "
            "before the partition table. In menuconfig set Bootloader config -> Bootloader log "
            "verbosity to Warning (keep the partition table offset: nvs starts at 0x9000).")
    endif()
    if(CONFIG_AIRPLAY_STREAMER_BOARD_WAVESHARE_P4_NANO AND CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG)
        message(FATAL_ERROR "Waveshare ESP32-P4-NANO: its Type-C port is a UART, so with the console "
            "on USB-Serial/JTAG it shows nothing. In menuconfig set Component config -> ESP-STDIO -> "
            "Channel for console output to Default: UART0 (secondary: USB_SERIAL_JTAG).")
    endif()
endif()
