"""The fixture's Sonarr: 16 made-up Series in Sonarr v4's /series and
/episode shapes, built at start-up so air dates sit around today (a Missing
Episode aired last week, the next one airs in six days). Used by
serve_sources.py (which serves it) and make_art.py (which draws its art).

What it covers:
    North of Night     two Seasons and specials with a file; S2 has a
                       Missing Episode, one airing in 6 days and one with
                       no air date (the reference image's Series)
    Double Feature     multi-episode files (S1E1-E2, S2E1-E3)
    The Quiet Harbour  three complete Seasons, ended
    Unlucky Signal     S1E1 Missing, the rest have files
    Paper Lanterns     Episodes without tvdbIds (fallback keys)
    Atlas Station      specials with files
    Midnight Kitchen   no files at all (not in the Library)
    Glass Orchard      five Seasons, gaps in the last
    The Long Coast     airing now: last week's Episodes Missing, next unaired
    Borrowed Time      no poster (title card) and no fanart (blurred backdrop)
    Copper and Salt    one long Season (24 Episodes)
    Small Hours        one short Season
    Wild Meridian      Season 1 all Missing, Season 2 with files
    Hollow Creek       files only in Season 3
    Echo Valley        its poster download fails (HTTP 500)
    Starfall Academy   two Seasons, a clearlogo

Sonarr ids start at 101, so mediacover requests can't be mistaken for
Radarr's (1-52) on the shared port.
"""

import datetime as dt

DAY = dt.timedelta(days=1)

WORDS = ("Signal Outpost Lantern Harbour Ember Frost Cinder Echo Hollow Meridian Atlas Copper Salt Glass "
         "Orchard Passage Tide Comet Rook Willow Thorn Ashes Mirror Drift Harbor Quarry Lodestar Vigil").split()



# Media Facts: made-up files varied by Episode, so a Season mixes 4K HDR,
# 1080p and 720p.
def episode_media(season, number):
    info = {"audioCodec": "EAC3", "audioChannels": 5.1, "audioLanguages": "eng", "audioStreamCount": 1,
            "videoCodec": "x265", "videoBitDepth": 8, "videoFps": 23.976, "resolution": "1920x1080",
            "videoDynamicRangeType": "", "runTime": "45:00", "subtitles": "eng"}
    kind = (season + number) % 4
    if kind == 0:
        info.update(resolution="3840x2160", videoDynamicRangeType="HDR10", videoBitDepth=10,
                    audioCodec="TrueHD Atmos", audioChannels=7.1, audioStreamCount=3, subtitles="eng/fre/spa")
    elif kind == 2:
        info.update(audioCodec="EAC3 Atmos")
    elif kind == 3:
        info.update(resolution="1280x720", videoCodec="x264", audioCodec="AAC", audioChannels=2, subtitles="")
    return info

def episode_title(series_index, season, number):
    a = WORDS[(series_index * 7 + season * 3 + number) % len(WORDS)]
    b = WORDS[(series_index * 11 + season * 5 + number * 2 + 3) % len(WORDS)]
    return "The %s and the %s" % (a, b) if number % 3 == 0 else "%s %s" % (a, b) if number % 2 else "%s Road" % a


# (title, year, network, status, seasons spec, options)
# seasons spec: {season: count}; options tweak files and dates.
SERIES = [
    ("North of Night", 2025, "Nordvision", "continuing", {0: 2, 1: 6, 2: 6}, {"logo": 0, "recent": 2}),
    ("Double Feature", 2023, "Fake TV", "continuing", {1: 6, 2: 5}, {"multi": {(1, 1): 2, (2, 1): 3}}),
    ("The Quiet Harbour", 2018, "BBC Fiction", "ended", {1: 8, 2: 8, 3: 8}, {"logo": 1}),
    ("Unlucky Signal", 2024, "Fake TV", "continuing", {1: 8}, {"missing": [(1, 1)]}),
    ("Paper Lanterns", 2021, "Lantern+", "ended", {1: 6}, {"no_tvdb": True}),
    ("Atlas Station", 2022, "Orbit", "continuing", {0: 3, 1: 8}, {"specials_files": True}),
    ("Midnight Kitchen", 2026, "Fake TV", "upcoming", {1: 6}, {"no_files": True}),
    ("Glass Orchard", 2016, "Orchard Network", "ended", {1: 10, 2: 10, 3: 10, 4: 10, 5: 10},
     {"gaps": 5, "logo": 2}),
    ("The Long Coast", 2026, "Coastline", "continuing", {1: 10}, {"airing": True, "recent": 2}),
    ("Borrowed Time", 2019, "Fake TV", "ended", {1: 6, 2: 6}, {"no_poster": True, "no_fanart": True}),
    ("Copper and Salt", 2020, "Kaze", "ended", {1: 24}, {}),
    ("Small Hours", 2023, "Fake TV", "ended", {1: 6}, {}),
    ("Wild Meridian", 2017, "Meridian", "ended", {1: 8, 2: 8}, {"season_missing": 1}),
    ("Hollow Creek", 2015, "Fake TV", "ended", {1: 6, 2: 6, 3: 6}, {"only_season": 3}),
    ("Echo Valley", 2022, "Fake TV", "ended", {1: 8}, {"poster_fails": True}),
    ("Starfall Academy", 2024, "Orbit", "continuing", {1: 10, 2: 10}, {"logo": 3}),
]

FIRST_ID = 101


def iso(t):
    return t.strftime("%Y-%m-%dT%H:%M:%SZ")


def build(today=None):
    """Returns (series list, {series id: episode list}) as Sonarr would."""
    now = today or dt.datetime.now(dt.timezone.utc).replace(hour=0, minute=0, second=0, microsecond=0)
    series_out, episodes_out = [], {}
    file_id = 5000
    ep_id = 90000
    for si, (title, year, network, status, seasons, opt) in enumerate(SERIES):
        sid = FIRST_ID + si
        tvdb = 700000 + si * 10
        eps = []
        files = {}
        regular = [s for s in sorted(seasons) if s > 0]
        # Air dates: weekly, Seasons a year apart, ending around now for an
        # airing Series, long ago otherwise.
        last_season = regular[-1] if regular else 1
        for season in sorted(seasons):
            count = seasons[season]
            multi_left = 0
            shared = None
            for number in range(1, count + 1):
                ep_id += 1
                if season == 0:
                    air = dt.datetime(year - 1, 12, 1, 2, tzinfo=dt.timezone.utc) + number * 30 * DAY
                elif opt.get("airing") or opt.get("recent"):
                    # The Series' last Season airs weekly up to now.
                    # The last `recent` Episodes are still to air.
                    recent = opt.get("recent", 2)
                    if season == last_season:
                        offset = number - (count - recent)
                        air = now + dt.timedelta(hours=2) + (offset * 7 - 1) * DAY
                    else:
                        air = now - (last_season - season) * 365 * DAY + (number - count) * 7 * DAY
                else:
                    air = dt.datetime(year + season - 1, 1, 10, 2, tzinfo=dt.timezone.utc) + (number - 1) * 7 * DAY
                aired = air <= now
                has_file = aired
                if opt.get("no_files"):
                    has_file = False
                if season == 0 and not opt.get("specials_files") and not (title == "North of Night" and number == 1):
                    has_file = False
                if (season, number) in opt.get("missing", []):
                    has_file = False
                if opt.get("gaps") == season and number % 4 == 0:
                    has_file = False
                if opt.get("season_missing") == season:
                    has_file = False
                if opt.get("only_season") and season != opt["only_season"]:
                    has_file = False
                if opt.get("airing") and season == last_season and aired and air > now - 8 * DAY:
                    has_file = False  # last week's Episodes, not downloaded yet
                if title == "North of Night" and season == 2 and number == 3:
                    has_file = False  # Missing
                air_known = not (title == "North of Night" and season == 2 and number == 6)
                if not air_known:
                    has_file = False
                # Multi-episode files.
                if (season, number) in opt.get("multi", {}):
                    multi_left = opt["multi"][(season, number)]
                    file_id += 1
                    shared = file_id
                this_file = 0
                if has_file:
                    if multi_left > 0:
                        this_file = shared
                    else:
                        file_id += 1
                        this_file = file_id
                if multi_left > 0:
                    multi_left -= 1
                ep = {
                    "seriesId": sid,
                    "tvdbId": 0 if opt.get("no_tvdb") else 9000000 + si * 1000 + season * 100 + number,
                    "episodeFileId": this_file,
                    "seasonNumber": season,
                    "episodeNumber": number,
                    "title": episode_title(si, season, number) if title != "North of Night" else NORTH_TITLES.get(
                        (season, number), episode_title(si, season, number)),
                    "runtime": 24 if title == "Copper and Salt" else 44 + (number * 3) % 11,
                    "overview": "Episode %d of %s's Season %d." % (number, title, season),
                    "hasFile": bool(this_file),
                    "monitored": season > 0,
                    "unverifiedSceneNumbering": False,
                    "id": ep_id,
                }
                if air_known:
                    ep["airDate"] = air.strftime("%Y-%m-%d")
                    ep["airDateUtc"] = iso(air)
                if this_file:
                    if this_file not in files:
                        files[this_file] = {
                            "seriesId": sid,
                            "seasonNumber": season,
                            "relativePath": "Season %02d/%s - S%02dE%02d.mkv" % (season, title, season, number),
                            "path": "/tv/%s/Season %02d/%s - S%02dE%02d.mkv" % (title, season, title, season, number),
                            "size": 1500000000 + number * 1000,
                            "dateAdded": iso(min(air + DAY, now - dt.timedelta(hours=1))),
                            "releaseGroup": "FIXTURE",
                            "quality": {"quality": {"id": 7, "name": "Bluray-1080p", "resolution": 1080}},
                            "mediaInfo": episode_media(season, number),
                            "id": this_file,
                        }
                    ep["episodeFile"] = files[this_file]
                eps.append(ep)
        episodes_out[sid] = eps

        images = []
        if not opt.get("no_poster"):
            images.append({"coverType": "poster", "url": "/MediaCover/%d/poster.jpg?lastWrite=638600000000000000" % sid})
        if not opt.get("no_fanart"):
            images.append({"coverType": "fanart", "url": "/MediaCover/%d/fanart.jpg?lastWrite=638600000000000000" % sid})
        if "logo" in opt:
            images.append({"coverType": "clearlogo",
                           "url": "/MediaCover/%d/clearlogo.png?lastWrite=638600000000000000" % sid})
        images.append({"coverType": "banner", "url": "/MediaCover/%d/banner.jpg?lastWrite=1" % sid})

        def stats(selected):
            with_file = [e for e in selected if e["hasFile"]]
            monitored = [e for e in selected if e["monitored"]]
            return {
                "episodeFileCount": len({e["episodeFileId"] for e in with_file}),
                "episodeCount": len(monitored),
                "totalEpisodeCount": len(selected),
                "sizeOnDisk": sum(files[f]["size"] for f in {e["episodeFileId"] for e in with_file}),
                "releaseGroups": ["FIXTURE"] if with_file else [],
                "percentOfEpisodes": 100.0 * len(with_file) / len(monitored) if monitored else 0,
            }

        season_list = [{"seasonNumber": s, "monitored": s > 0,
                        "statistics": stats([e for e in eps if e["seasonNumber"] == s])} for s in sorted(seasons)]
        total = stats(eps)
        total["seasonCount"] = len(regular)
        series_out.append({
            "title": title,
            "alternateTitles": [],
            "sortTitle": title.lower()[4:] if title.startswith("The ") else title.lower(),
            "status": status,
            "ended": status == "ended",
            "overview": OVERVIEWS.get(title, "A made-up Series for bigscreen's fixture, about %s." % title.lower()),
            "network": network,
            "airTime": "21:00",
            "images": images,
            "originalLanguage": {"id": 1, "name": "English"},
            "seasons": season_list,
            "year": year,
            "path": "/tv/%s" % title,
            "qualityProfileId": 1,
            "seasonFolder": True,
            "monitored": True,
            "runtime": 45,
            "tvdbId": tvdb,
            "firstAired": iso(dt.datetime(year, 1, 10, tzinfo=dt.timezone.utc)),
            "seriesType": "standard",
            "cleanTitle": title.lower().replace(" ", ""),
            "titleSlug": title.lower().replace(" ", "-"),
            "certification": ["TV-14", "TV-MA", "TV-PG"][si % 3],
            "genres": [["Drama", "Mystery"], ["Comedy"], ["Drama"], ["Thriller"]][si % 4],
            "tags": [],
            "added": iso(dt.datetime(2024, 1, 1, tzinfo=dt.timezone.utc) + si * DAY),
            "ratings": {"votes": 1000 + si, "value": round(6.5 + (si * 37 % 30) / 10, 1)},
            "statistics": total,
            "id": sid,
        })
    return series_out, episodes_out


NORTH_TITLES = {
    (0, 1): "Into the White: Making North of Night",
    (0, 2): "The Eclipse Diaries",
    (1, 1): "First Light",
    (1, 2): "The Cairn",
    (1, 3): "Whiteout",
    (1, 4): "Old Roads",
    (1, 5): "The Lamp",
    (1, 6): "Eclipse",
    (2, 1): "The Last Outpost",
    (2, 2): "A Voice in the Snow",
    (2, 3): "White Silence",
    (2, 4): "The Signal Below",
    (2, 5): "The Long Night",
    (2, 6): "Beyond the Pass",
}

OVERVIEWS = {
    "North of Night": "A lone surveyor crosses a frozen range toward an eclipse that never ends, following a "
                      "signal no one else can hear.",
    "Double Feature": "Two projectionists keep a failing cinema alive one double bill at a time.",
}
