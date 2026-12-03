# ESP32-P4 Streamer: what the board and chip revision chosen in menuconfig
# (the menu Streamer board (ESP32-P4): Board, Chip revision) need from
# ESP-IDF's own settings. ESP-IDF keeps every value sdkconfig already has, so
# choosing another board in menuconfig would leave these as they were. This
# sets them in sdkconfig before ESP-IDF reads it; a configuration that
# already fits is left untouched. Include it before project().
#
# - The chip revision: v1.x needs "Select ESP32-P4 revisions <3.0" and the
#   lowest revision v1.0; v3.x needs that option off and the bootloader log
#   at Warning (at Info a v3.x bootloader does not fit the 24 KiB before the
#   partition table at 0x8000; nvs starts at 0x9000).
# - The console: the FireBeetle 2's USB-C is the P4's USB-Serial/JTAG; the
#   Waveshare ESP32-P4-NANO's Type-C is a UART, with USB-Serial/JTAG as the
#   secondary output. Custom keeps what menuconfig says.

if(DEFINED SDKCONFIG)
    get_filename_component(p4_board_sdkconfig "${SDKCONFIG}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
else()
    set(p4_board_sdkconfig "${CMAKE_SOURCE_DIR}/sdkconfig")
endif()

# Sets CONFIG_<name> to y (or off) in the text, whatever it was.
function(p4_board_set text_var name state)
    set(text "${${text_var}}")
    string(REGEX REPLACE "\n(CONFIG_${name}=[^\n]*|# CONFIG_${name} is not set)\n" "\n" text "${text}")
    if(state)
        string(APPEND text "CONFIG_${name}=y\n")
    else()
        string(APPEND text "# CONFIG_${name} is not set\n")
    endif()
    set(${text_var} "${text}" PARENT_SCOPE)
endfunction()

if(EXISTS "${p4_board_sdkconfig}")
    file(READ "${p4_board_sdkconfig}" p4_board_old)
    # Option names up to v4.5.123, when the Streamer was the Gateway: ESP-IDF
    # renames them (components/airplay_options/sdkconfig.rename), but only
    # after this reads sdkconfig, so the names are moved here first.
    set(p4_board_moved "${p4_board_old}")
    foreach(pair "CONFIG_AIRPLAY_GW_|CONFIG_AIRPLAY_STREAMER_"
                 "CONFIG_AIRPLAY_ROLE_GATEWAY|CONFIG_AIRPLAY_ROLE_STREAMER"
                 "CONFIG_AIRPLAY_SURROUND_GATEWAY_HOST|CONFIG_AIRPLAY_SURROUND_STREAMER_HOST"
                 "CONFIG_GATEWAY_|CONFIG_STREAMER_")
        string(REPLACE "|" ";" pair "${pair}")
        list(GET pair 0 from)
        list(GET pair 1 to)
        string(REPLACE "${from}" "${to}" p4_board_moved "${p4_board_moved}")
    endforeach()
    if(p4_board_moved MATCHES "\nCONFIG_IDF_TARGET=\"esp32p4\"" AND
       p4_board_moved MATCHES "\nCONFIG_AIRPLAY_ROLE_STREAMER=y")
        set(p4_board_new "${p4_board_moved}")
        set(p4_board_what "")
        if(NOT p4_board_moved STREQUAL p4_board_old)
            list(APPEND p4_board_what "option names of the Streamer (were Gateway)")
        endif()

        if(p4_board_new MATCHES "\nCONFIG_AIRPLAY_P4_REV_V3=y")
            if(p4_board_new MATCHES "\nCONFIG_ESP32P4_SELECTS_REV_LESS_V3=y")
                p4_board_set(p4_board_new ESP32P4_SELECTS_REV_LESS_V3 OFF)
                list(APPEND p4_board_what "chip revision v3.x")
            endif()
            if(p4_board_new MATCHES "\nCONFIG_BOOTLOADER_LOG_LEVEL_(INFO|DEBUG|VERBOSE)=y")
                foreach(level INFO DEBUG VERBOSE)
                    p4_board_set(p4_board_new BOOTLOADER_LOG_LEVEL_${level} OFF)
                endforeach()
                p4_board_set(p4_board_new BOOTLOADER_LOG_LEVEL_WARN ON)
                list(APPEND p4_board_what "bootloader log at Warning")
            endif()
        elseif(p4_board_new MATCHES "\nCONFIG_AIRPLAY_P4_REV_V1=y")
            if(NOT p4_board_new MATCHES "\nCONFIG_ESP32P4_REV_MIN_(0|1|100)=y")
                foreach(rev 300 301 302 303)
                    p4_board_set(p4_board_new ESP32P4_REV_MIN_${rev} OFF)
                endforeach()
                p4_board_set(p4_board_new ESP32P4_REV_MIN_100 ON)
                list(APPEND p4_board_what "chip revision v1.x")
            endif()
        endif()

        if(p4_board_new MATCHES "\nCONFIG_AIRPLAY_STREAMER_BOARD_FIREBEETLE_P4=y")
            if(NOT p4_board_new MATCHES "\nCONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y")
                foreach(ch UART_DEFAULT UART_CUSTOM NONE)
                    p4_board_set(p4_board_new ESP_CONSOLE_${ch} OFF)
                endforeach()
                p4_board_set(p4_board_new ESP_CONSOLE_USB_SERIAL_JTAG ON)
                p4_board_set(p4_board_new ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG OFF)
                p4_board_set(p4_board_new ESP_CONSOLE_SECONDARY_NONE ON)
                list(APPEND p4_board_what "console on USB-Serial/JTAG")
            endif()
        elseif(p4_board_new MATCHES "\nCONFIG_AIRPLAY_STREAMER_BOARD_WAVESHARE_P4_NANO=y")
            if(NOT p4_board_new MATCHES "\nCONFIG_ESP_CONSOLE_UART_DEFAULT=y" OR
               NOT p4_board_new MATCHES "\nCONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG=y")
                foreach(ch USB_SERIAL_JTAG UART_CUSTOM NONE)
                    p4_board_set(p4_board_new ESP_CONSOLE_${ch} OFF)
                endforeach()
                p4_board_set(p4_board_new ESP_CONSOLE_UART_DEFAULT ON)
                p4_board_set(p4_board_new ESP_CONSOLE_SECONDARY_NONE OFF)
                p4_board_set(p4_board_new ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG ON)
                string(REGEX REPLACE "\nCONFIG_ESP_CONSOLE_UART_BAUDRATE=[0-9]+" "\nCONFIG_ESP_CONSOLE_UART_BAUDRATE=115200"
                       p4_board_new "${p4_board_new}")
                list(APPEND p4_board_what "console on UART0 (USB-Serial/JTAG second)")
            endif()
        endif()

        # A board changed in menuconfig: the old board's own microphone moves
        # to the new board's own (another microphone picked by hand stays).
        # The last board is kept next to sdkconfig.
        set(p4_board_now "")
        foreach(b FIREBEETLE_P4 WAVESHARE_P4_NANO CUSTOM)
            if(p4_board_new MATCHES "\nCONFIG_AIRPLAY_STREAMER_BOARD_${b}=y")
                set(p4_board_now "${b}")
            endif()
        endforeach()
        set(p4_board_file "${p4_board_sdkconfig}.board")
        set(p4_board_last "")
        if(EXISTS "${p4_board_file}")
            file(READ "${p4_board_file}" p4_board_last)
            string(STRIP "${p4_board_last}" p4_board_last)
        endif()
        if(p4_board_now AND p4_board_last AND NOT p4_board_now STREQUAL p4_board_last AND
           p4_board_new MATCHES "\nCONFIG_AIRPLAY_SURROUND_CAL_MIC=y")
            if(p4_board_last STREQUAL "FIREBEETLE_P4" AND p4_board_now STREQUAL "WAVESHARE_P4_NANO" AND
               p4_board_new MATCHES "\nCONFIG_AIRPLAY_SURROUND_CAL_MIC_PDM=y")
                p4_board_set(p4_board_new AIRPLAY_SURROUND_CAL_MIC_PDM OFF)
                p4_board_set(p4_board_new AIRPLAY_SURROUND_CAL_MIC_ES8311 ON)
                p4_board_set(p4_board_new AIRPLAY_SURROUND_CAL_MIC_ES8311_COMPONENTS ON)
                list(APPEND p4_board_what "the board's ES8311 microphone")
            elseif(p4_board_last STREQUAL "WAVESHARE_P4_NANO" AND p4_board_now STREQUAL "FIREBEETLE_P4" AND
                   p4_board_new MATCHES "\nCONFIG_AIRPLAY_SURROUND_CAL_MIC_ES8311=y")
                p4_board_set(p4_board_new AIRPLAY_SURROUND_CAL_MIC_ES8311 OFF)
                p4_board_set(p4_board_new AIRPLAY_SURROUND_CAL_MIC_PDM ON)
                list(APPEND p4_board_what "the board's PDM microphone")
            endif()
        endif()
        if(p4_board_now AND NOT p4_board_now STREQUAL p4_board_last)
            file(WRITE "${p4_board_file}" "${p4_board_now}\n")
        endif()

        if(NOT p4_board_new STREQUAL p4_board_old)
            file(WRITE "${p4_board_sdkconfig}" "${p4_board_new}")
            # The component manager reads the last run's config: without it
            # it waits for this run's, so a microphone switched on here is
            # fetched now (its component, esp_codec_dev).
            file(REMOVE "${CMAKE_BINARY_DIR}/config/sdkconfig.json")
            string(REPLACE ";" ", " p4_board_what "${p4_board_what}")
            message(STATUS "Streamer board: set in sdkconfig: ${p4_board_what}")
        endif()
    endif()
endif()
