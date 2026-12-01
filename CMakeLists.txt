cmake_minimum_required(VERSION 3.16)

# This folder is the Gateway project: `idf.py build flash` here builds the
# Gateway. Its own code is in main/; common/ holds the code shared with the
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

# The Gateway role comes from sdkconfig.defaults.gateway, on top of the
# settings shared with the speakers.
if(NOT DEFINED SDKCONFIG_DEFAULTS)
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.defaults.gateway")
endif()
# An ESP32-P4 board's defaults (boards/), for a fresh configuration:
#   idf.py -D AIRPLAY_BOARD=waveshare_p4_nano set-target esp32p4
# They count only for settings sdkconfig does not have yet; the board can
# also be chosen in menuconfig (Gateway board).
if(DEFINED AIRPLAY_BOARD AND NOT AIRPLAY_BOARD STREQUAL "")
    set(airplay_board_defaults "${CMAKE_SOURCE_DIR}/boards/sdkconfig.defaults.${AIRPLAY_BOARD}")
    if(NOT EXISTS "${airplay_board_defaults}")
        file(GLOB airplay_boards RELATIVE "${CMAKE_SOURCE_DIR}/boards" "${CMAKE_SOURCE_DIR}/boards/sdkconfig.defaults.*")
        string(REPLACE "sdkconfig.defaults." "" airplay_boards "${airplay_boards}")
        message(FATAL_ERROR "AIRPLAY_BOARD=${AIRPLAY_BOARD}: no boards/sdkconfig.defaults.${AIRPLAY_BOARD}. Boards: ${airplay_boards}")
    endif()
    list(APPEND SDKCONFIG_DEFAULTS "${airplay_board_defaults}")
endif()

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
# build/airplay-gateway_vX.Y.Z.bin, never to be confused with a speaker's.
project("airplay-gateway_${AIRPLAY_PROJECT_VERSION}")

# 16 MB flash with the 8 MB partition table: a warning (see the file).
include("${CMAKE_SOURCE_DIR}/common/cmake/flash_layout.cmake")

# An ESP32-P4 Gateway: settings of ESP-IDF that a board needs but that keep
# the value an earlier configuration gave them (menuconfig: Gateway board).
if(CONFIG_IDF_TARGET_ESP32P4 AND CONFIG_AIRPLAY_ROLE_GATEWAY)
    if(CONFIG_AIRPLAY_P4_REV_V3 AND CONFIG_ESP32P4_SELECTS_REV_LESS_V3)
        message(FATAL_ERROR "ESP32-P4 chip revision is v3.x, but the build still targets v1.x: "
            "in menuconfig turn off Component config -> Hardware Settings -> Chip revision -> "
            "\"Select ESP32-P4 revisions <3.0\", or choose v1.x under Gateway board.")
    endif()
    if(CONFIG_AIRPLAY_P4_REV_V3 AND CONFIG_BOOTLOADER_LOG_LEVEL GREATER 2)
        message(FATAL_ERROR "ESP32-P4 v3.x: the bootloader logging at Info does not fit the 24 KiB "
            "before the partition table. In menuconfig set Bootloader config -> Bootloader log "
            "verbosity to Warning (keep the partition table offset: nvs starts at 0x9000).")
    endif()
    if(CONFIG_AIRPLAY_GW_BOARD_WAVESHARE_P4_NANO AND CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG)
        message(FATAL_ERROR "Waveshare ESP32-P4-NANO: its Type-C port is a UART, so with the console "
            "on USB-Serial/JTAG it shows nothing. In menuconfig set Component config -> ESP-STDIO -> "
            "Channel for console output to Default: UART0 (secondary: USB_SERIAL_JTAG), or start "
            "fresh with: idf.py -D AIRPLAY_BOARD=waveshare_p4_nano set-target esp32p4")
    endif()
endif()
