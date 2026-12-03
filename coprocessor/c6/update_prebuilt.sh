#!/bin/sh
# Builds the C6 firmware and puts it in prebuilt/ as airplay-streamer-c6_<VERSION>.bin,
# the file the P4 Streamer build embeds. Run it after a change here (and a new
# VERSION), with ESP-IDF in the environment (get_idf), then commit prebuilt/.
# The target (esp32c6) comes from sdkconfig.defaults; reconfigure takes a
# changed VERSION into the build.
set -e
cd "$(dirname "$0")"
idf.py reconfigure build
version=$(tr -d ' \r\n' < VERSION)
rm -f prebuilt/airplay-streamer-c6_*.bin
mkdir -p prebuilt
cp build/airplay-streamer-c6.bin "prebuilt/airplay-streamer-c6_${version}.bin"
echo "prebuilt/airplay-streamer-c6_${version}.bin"
