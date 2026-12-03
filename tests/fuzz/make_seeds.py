#!/usr/bin/env python3
"""Writes the fuzz targets' seed corpora (tests/fuzz/corpus/<name>/), small on
purpose: a few files of a few KB each, from tests/fixtures/ where there is
one. Run it again after changing a format; the output is deterministic.

    python3 tests/fuzz/make_seeds.py

The images need ImageMagick (`magick`); without it their seeds are kept."""

import datetime as dt
import json
import os
import shutil
import struct
import subprocess
import sys
import zlib

here = os.path.dirname(os.path.abspath(__file__))
fixtures = os.path.join(here, "..", "fixtures")
sys.path.insert(0, fixtures)
import sonarr_fixture  # noqa: E402

out_root = os.path.join(here, "corpus")


def put(target, name, data):
    d = os.path.join(out_root, target)
    os.makedirs(d, exist_ok=True)
    if isinstance(data, str):
        data = data.encode()
    with open(os.path.join(d, name), "wb") as f:
        f.write(data)


def compact(v):
    return json.dumps(v, separators=(",", ":"), ensure_ascii=False)


# ---- Radarr and Sonarr ---------------------------------------------------------
with open(os.path.join(fixtures, "radarr", "movie.json"), encoding="utf-8") as f:
    movies = json.load(f)
with_file = [m for m in movies if m.get("hasFile")][:1]
without = [m for m in movies if not m.get("hasFile")][:1]
put("radarr_movies", "two", compact(with_file + without))
put("radarr_movies", "empty", "[]")
put("radarr_movies", "imdb-only", compact([{"id": 7, "imdbId": "tt0133093", "title": "M", "year": 1999,
                                            "images": [{"coverType": "poster", "url": "/p.jpg?lastWrite=1"}],
                                            "ratings": {"tmdb": {"value": 8.1}}}]))

series, episodes = sonarr_fixture.build(dt.datetime(2026, 1, 15, tzinfo=dt.timezone.utc))
put("sonarr_series", "two", compact(series[:2]))
put("sonarr_series", "empty", "[]")
by_size = sorted(episodes.items(), key=lambda kv: len(kv[1]))
put("sonarr_episodes", "short", compact(by_size[0][1]))
multi = next(eps for eps in episodes.values() if sum(1 for e in eps if e.get("episodeFile")) >= 2)
put("sonarr_episodes", "with-files", compact(multi[:4]))
put("sonarr_episodes", "fallback-keys", compact([{"id": 1, "seasonNumber": 1, "episodeNumber": 2,
                                                  "airDateUtc": "2025-01-10T02:00:00Z", "episodeFileId": 0}]))

put("record_json", "movie", compact(with_file))
put("record_json", "images", compact({"images": [{"coverType": "fanart", "url": "/f.jpg?h=abc&x=1"},
                                                 {"coverType": "logo", "url": "/l.png"}],
                                      "genres": ["Drama", ""], "alternateTitles": [{"title": "A"}]}))

# ---- config.toml --------------------------------------------------------------
put("config", "minimal.toml", '[sonarr]\nurl = "http://nas:8989"\napi_key = "0123456789abcdef"\n'
                              '[radarr]\nurl = "http://nas:7878"\napi_key_file = "~/radarr.key"\n')
put("config", "full.toml", """watched_threshold = 85
missing_grace = "3d"
quick_check_interval = "15m"
full_sweep_interval = "24h"
log_level = "debug"

[sonarr]
url = "https://nas.local:8989/"
api_key = "abc"

[radarr]
url = "http://192.0.2.1:7878"
api_key_file = "keys/radarr"

[[path_map]]
from = "/data/tv"
to = "/var/mnt/nas/tv"
source = "sonarr"

[[path_map]]
from = '/data/movies'
to = 'Z:\\Movies'

[playback]
auto_play = false
still_watching_after = 2
credits_fallback = "15s"
audio_languages = ["ja", "en"]
subtitle_languages = ["en"]
refresh_rate_switching = true
relock_delay_film = "5.5s"
relock_delay_60 = "4.5s"
relock_delay_59_60 = "4s"
relock_delay_hdr = "8s"
cache_mb = 500

[ui]
accent = "#FFBD5C"
fullscreen = false

[mpv]
sub-font-size = 52
deband = true
hwdec = "auto-safe"

[keys]
select = ["Return", "KP_Enter"]
back = ["Escape", "BackSpace"]
""")
put("config", "bad.toml", '[sonarr\nurl = 3\n')

# ---- A key's name for the suggested [keys] line (ticket 178) -------------------
put("keys_line", "backslash", "\\")
put("keys_line", "quote", '"')
put("keys_line", "return", "Return")
put("keys_line", "e-acute", "\u00e9")
put("keys_line", "controls", "Keypad \x7f\t\n")

# ---- The display-mode marker and the ELD --------------------------------------
put("display_marker", "v1", "# bigscreen: the display mode to put back (ADR 0006)\nversion=1\n"
                            "display=HDMI-A-2\nwidth=3840\nheight=2160\nrefresh_mhz=60000\n")
# Windows: the friendly name and the device it is kept by (ticket 186).
put("display_marker", "device", "# bigscreen: the display mode to put back (ADR 0006)\nversion=1\n"
                                "display=KYREL-AVR\ndevice=\\\\.\\DISPLAY2\nwidth=1920\nheight=1080\nrefresh_mhz=60000\n")
put("display_marker", "old-output", "version=1\r\noutput=DP-1\r\nwidth=1920\r\nheight=1080\r\nrefresh_mhz=59940\r\n")
put("hdmi_eld", "avr", "monitor_present\t\t1\neld_valid\t\t1\nmonitor_name\t\tKYREL-AVR\n"
                       "connection_type\t\tHDMI\nspeakers\t\t[0x4f] FL/FR LFE FC RL/RR RLC/RRC\nsad_count\t\t3\n"
                       "sad0_coding_type\t[0x1] LPCM\nsad0_channels\t\t8\nsad1_coding_type\t[0x2] AC-3\n"
                       "sad1_channels\t\t8\nsad2_coding_type\t[0x1] LPCM\nsad2_channels\t\t2\n")
put("hdmi_eld", "none", "monitor_present\t\t0\neld_valid\t\t0\ncodec_pin_nid\t\t0x5\n")

# ---- The art store's pack (art_store_pack.c's format) -------------------------
REC_MAGIC = 0x31524142


def rec(kind, key, v, data=b"", w=0, h=0):
    body = struct.pack("<HBBIII", len(key), v, kind, w, h, len(data)) + key + data
    return struct.pack("<II", REC_MAGIC, zlib.crc32(body)) + body


def pack(records, gen=0):
    out = b"BSARTPK1" + struct.pack("<II", 1, gen)
    offs = []
    for r in records:
        offs.append(len(out))
        out += r
    return out, offs


def idx(pack_bytes, offs, entries, dead=0, done=False, gen=0):
    body = b"BSARTIX1" + struct.pack("<IIQQQII", 1, gen, len(pack_bytes), offs[-1] if offs else 0, dead,
                                     len(entries), 1 if done else 0)
    for off, key, v, dlen, w, h in entries:
        body += struct.pack("<QIIIHBB", off, dlen, w, h, len(key), v, 0) + key
    return body + struct.pack("<I", zlib.crc32(body))


def pack_input(flags, p, i=b""):
    return bytes([flags]) + struct.pack("<H", len(p)) + p + i


img = b"\xff\xd8\xff\xe0" + b"x" * 40
records = [rec(0, b"tvdb-81189-poster-abc", 0, img, 240, 360), rec(0, b"tmdb-603-fanart", 1, img[:20], 1920, 1080),
           rec(1, b"tvdb-81189-poster-abc", 0), rec(0, b"tmdb-603-logo", 2, b"\x89PNG", 400, 155), rec(2, b"", 0)]
p, offs = pack(records)
live = [(offs[1], b"tmdb-603-fanart", 1, 20, 1920, 1080), (offs[3], b"tmdb-603-logo", 2, 4, 400, 155)]
put("art_pack", "scan", pack_input(0, p))
put("art_pack", "with-idx", pack_input(1, p, idx(p, offs, live, dead=len(records[0]) + len(records[2]) + 24,
                                                 done=True)))
put("art_pack", "compact", pack_input(4 | 1, p, idx(p, offs, live, dead=10 ** 6)))
torn = p[:-30]
put("art_pack", "torn", pack_input(2, torn))
put("art_pack", "empty", pack_input(0, b""))
# An idx entry whose offset overflows the bounds check (ticket 63's finding).
one = rec(0, b"k", 0, b"abcd")
p1, offs1 = pack([one])
put("art_pack", "idx-huge-offset", pack_input(1, p1, idx(p1, offs1, [(0x7fffffffffffffff, b"k", 0, 4, 1, 1)])))

# ---- Images ----------------------------------------------------------------------
magick = shutil.which("magick")
if magick:
    def image(name, spec, fmt):
        data = subprocess.run([magick, "-size", spec, "gradient:#ffbd5c-#203040", "-strip", fmt + ":-"],
                              check=True, stdout=subprocess.PIPE).stdout
        put("image_header", name, data)
    image("poster.jpg", "16x24", "jpeg")
    image("progressive.jpg", "24x16", "pjpeg")
    image("rgb.png", "8x12", "png24")
    image("logo.webp", "12x8", "webp")
    put("image_header", "rgba.png", subprocess.run(
        [magick, "-size", "6x4", "xc:rgba(255,0,0,0.5)", "-strip", "png32:-"], check=True,
        stdout=subprocess.PIPE).stdout)
