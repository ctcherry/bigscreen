/*
 * The first-launch config template.
 *
 * Convention (checked by tests/core/test_config.c): a line "#key = value"
 * or "#[[table]]" is a real setting at its real default, ready to
 * uncomment; prose lines start with "# ". Uncommenting every setting must
 * give a valid config with no warnings. Table headers ([playback], [ui],
 * [mpv], [keys]) are not commented out (ticket 49), so a key uncommented
 * by itself lands in its own table, not the one above it.
 *
 * The prose naming files, folders and commands (chmod, the log folder,
 * /var/mnt) differs by path style; the macros below are the shared rest.
 */
#include "core/config.h"

#define INTRO \
    "# bigscreen config\n" \
    "#\n" \
    "# Fill in [sonarr] and [radarr], then run `bigscreen paths` to get the\n" \
    "# [[path_map]] rules for this machine, and `bigscreen --check` to\n" \
    "# check everything. Lines starting with \"#key = \" show the default;\n" \
    "# remove the \"#\" to change one. Durations are strings with a unit:\n" \
    "# \"500ms\", \"30s\", \"15m\", \"24h\", \"3d\", or combined like \"1h30m\".\n" \
    "#\n"

#define SYNC \
    "\n" \
    "# ---- Library and sync ------------------------------------------------------\n" \
    "\n" \
    "# How far into a Movie or Episode counts as Watched, in percent (50-100).\n" \
    "#watched_threshold = 90\n" \
    "\n" \
    "# How long after an Episode airs without a file before Next Up shows it as\n" \
    "# Missing (0s-365d).\n" \
    "#missing_grace = \"3d\"\n" \
    "\n" \
    "# How often to ask Sonarr and Radarr what changed (1m-1d).\n" \
    "#quick_check_interval = \"15m\"\n" \
    "\n" \
    "# How often to re-read the whole catalog (1h-30d).\n" \
    "#full_sweep_interval = \"24h\"\n" \
    "\n"

#define SOURCES \
    "#log_level = \"info\"\n" \
    "\n" \
    "# ---- Catalog Sources (required) ------------------------------------------\n" \
    "# Sonarr and Radarr show their API key in Settings > General. Instead of\n" \
    "# api_key you can write api_key_file = \"/path/to/file\" (relative paths\n" \
    "# are next to this file); the file holds just the key.\n" \
    "\n" \
    "[sonarr]\n" \
    "#url = \"http://nas:8989\"\n" \
    "#api_key = \"paste-your-sonarr-api-key-here\"\n" \
    "\n" \
    "[radarr]\n" \
    "#url = \"http://nas:7878\"\n" \
    "#api_key = \"paste-your-radarr-api-key-here\"\n" \
    "\n" \
    "# ---- Path Mapping ----------------------------------------------------------\n" \
    "# Each rule rewrites a folder as Sonarr or Radarr reports it (from) into the\n" \
    "# same folder on the Media Share as this machine sees it (to). The longest\n" \
    "# matching from wins. Add source = \"sonarr\" or \"radarr\" to limit a rule\n"

#define PATH_MAP \
    "\n" \
    "#[[path_map]]\n" \
    "#from = \"/data/tv\"\n"

#define REST \
    "#source = \"sonarr\"\n" \
    "\n" \
    "# ---- Playback ----------------------------------------------------------------\n" \
    "\n" \
    "[playback]\n" \
    "# Play the next Episode of a Season when one ends.\n" \
    "#auto_play = true\n" \
    "# Ask \"Still watching?\" after this many Auto-played Episodes with no\n" \
    "# input (0-50; 0 never asks).\n" \
    "#still_watching_after = 3\n" \
    "# With no credits chapter, offer the next Episode this long before the end\n" \
    "# (0s-10m), counting down to the end of the file: Auto-play starts when\n" \
    "# the file ends, so nothing is cut.\n" \
    "#credits_fallback = \"15s\"\n" \
    "# Preferred audio languages, in order, such as [\"en\", \"ja\"]. Empty tries\n" \
    "# subtitle_languages in its order, then the file's default track.\n" \
    "#audio_languages = []\n" \
    "# The Household's subtitle languages: forced subtitles in these are always\n" \
    "# on, and full ones come on when the audio is in another language.\n" \
    "#subtitle_languages = [\"en\"]\n" \
    "# Switch the TV to the content's frame rate.\n" \
    "#refresh_rate_switching = true\n" \
    "# How long to hold the start after a switch while the TV and AVR re-lock\n" \
    "# (0s-30s): into a film rate, back to 60 Hz, and between 59.94 and 60.\n" \
    "#relock_delay_film = \"5.5s\"\n" \
    "#relock_delay_60 = \"4.5s\"\n" \
    "#relock_delay_59_60 = \"4s\"\n" \
    "# The hold when hdr_switching turns the TV's HDR on or off as well: the\n" \
    "# TV changes picture mode and the AVR re-locks its audio (0s-30s).\n" \
    "#relock_delay_hdr = \"8s\"\n" \
    "# How far ahead mpv reads the file into memory, in MiB (0-4096), for\n" \
    "# every file, local or on the Media Share. 0 leaves it to mpv, which\n" \
    "# reads only about a second ahead unless it counts the file as a\n" \
    "# network stream. Up to this much RAM is used while playing.\n" \
    "#cache_mb = 500\n" \
    "# Send HDR films (HDR10, HLG) to the TV as HDR10 when the desktop is in\n" \
    "# HDR (Linux, Plasma's HDR switch for the TV). false tone-maps them to\n" \
    "# SDR, as the Playback Overlay's HDR item does for one title.\n" \
    "#hdr_output = true\n" \
    "# Turn the TV's HDR on for an HDR film when the desktop is in SDR, with\n" \
    "# the refresh-rate switch, and back off when it ends (Linux, Plasma).\n" \
    "# Needs hdr_output. A title whose HDR item is off stays SDR.\n" \
    "#hdr_switching = false\n" \
    "\n" \
    "# ---- Look and window ---------------------------------------------------------\n" \
    "\n" \
    "[ui]\n" \
    "# The accent colour of the focus ring, progress bars and the Play button:\n" \
    "# \"#RRGGBB\" (the # is optional) or [red, green, blue], each 0-255, such\n" \
    "# as \"#3CC8C8\" for teal. Labels on it turn light when it is dark.\n" \
    "#accent = \"#FFBD5C\"\n" \
    "# Start fullscreen (borderless, on top while it has the focus); false\n" \
    "# starts in a normal window. F switches between the two.\n" \
    "#fullscreen = true\n" \
    "\n" \
    "# ---- mpv options -------------------------------------------------------------\n" \
    "# Any mpv option, applied after bigscreen's own, for example:\n" \
    "# sub-font-size = 52\n" \
    "# deband = true\n" \
    "\n" \
    "[mpv]\n" \
    "\n" \
    "# ---- Keys ----------------------------------------------------------------------\n" \
    "# Rebind an action to SDL key names or \"scancode:N\" (run `bigscreen keys`\n" \
    "# to see what a remote sends). A listed action replaces its defaults.\n" \
    "# Actions: up down left right select back menu search home first last\n" \
    "# page_up page_down play_pause stop seek_forward seek_back fast_forward\n" \
    "# rewind next_chapter prev_chapter fast_modifier toggle_fullscreen show_help\n" \
    "\n" \
    "[keys]\n" \
    "#select = [\"Return\", \"KP_Enter\"]\n"

static const char posix_text[] =
    INTRO
    "# This file holds API keys: keep it private (chmod 600).\n"
    SYNC
    "# \"error\", \"warn\", \"info\" or \"debug\". The log is written to stderr and\n"
    "# to bigscreen.log in $XDG_STATE_HOME/bigscreen (~/.local/state/bigscreen).\n"
    SOURCES
    "# to one of them. Run `bigscreen paths --share-root /var/mnt` for\n"
    "# ready-to-paste rules.\n"
    PATH_MAP
    "#to = \"/var/mnt/nas/tv\"\n"
    REST;

static const char windows_text[] =
    INTRO
    "# This file holds API keys: keep it private (`bigscreen --check` warns\n"
    "# when other accounts can read it).\n"
    SYNC
    "# \"error\", \"warn\", \"info\" or \"debug\". The log is written to stderr and\n"
    "# to bigscreen.log in %LOCALAPPDATA%\\bigscreen.\n"
    SOURCES
    "# to one of them. Run `bigscreen paths` for ready-to-paste rules.\n"
    PATH_MAP
    "#to = 'Z:\\TV'\n"
    REST;

const char *bs_config_template(bs_path_style style)
{
    return style == BS_PATH_WINDOWS ? windows_text : posix_text;
}
