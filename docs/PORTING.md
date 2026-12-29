# Porting fixes between the two projects

esp32-airplay2-surround and airplay-esp32 each carry their own copy of the
AirPlay core: here it is components/ap2_core and components/apple_clock, one copy for the Streamer and the speakers (speaker/ takes it through EXTRA_COMPONENT_DIRS). Until 2026-11-30 both took it from
esp-airplay2-core v1.2.2 through the component manager; that repository is
no longer used.

The copies are no longer kept in step by a tag. A fix in the link with Apple
(RTSP, mDNS, HAP pairing, FairPlay, plists, audio crypto, apple_clock) is
made in one project and carried over by hand to the other one:

1. Mark the commit with `[port]` in its message, for example
   `[port] ap2_core: answer GET /info before pairing`.
2. In the other project, list what is still to carry over:

   ```bash
   git -C ../airplay-esp32 log --oneline --grep "\[port\]"
   ```

3. Apply it there by hand (the files differ where each project needs its
   own code) and refer to the original commit in the message.

Code that only one project needs (for example, the Streamer's format
limit, and the artwork and track text under `CONFIG_STREAMER_AIRPLAY_ARTWORK`
and `CONFIG_STREAMER_AIRPLAY_TITLE` in esp32-airplay2-surround) is not ported.
