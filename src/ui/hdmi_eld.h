/*
 * The HDMI sink's ELD (EDID-Like Data: its name, speaker allocation and
 * audio formats) for the log line at playback start (ticket 52), so a
 * change in what the AVR reports after refresh switches shows up there.
 * On Linux ALSA shows it in /proc/asound/card<N>/eld#<codec>.<pin>,
 * readable without root; Windows has no such file.
 */
#ifndef BS_HDMI_ELD_H
#define BS_HDMI_ELD_H

#include <stdbool.h>
#include <stddef.h>

/* One eld# file's text in a line: "KYREL-AVR, speakers [0x4f] FL/FR LFE
 * FC RL/RR RLC/RRC, LPCM up to 8 ch". False (and "" in out) when it holds
 * no valid ELD (nothing connected there). Pure, in tests/ui/. */
bool bs_hdmi_eld_summary(const char *text, char *out, size_t size);

/* Every valid ELD on this machine, "card0 eld#2.1: <summary>" joined with
 * "; ". False when there is none, or the OS has no ELD files. */
bool bs_hdmi_eld_describe(char *out, size_t size);

#endif
