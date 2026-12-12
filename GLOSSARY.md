# bigscreen

A native, TV-optimised 10-foot interface for browsing and playing a household's movie and TV library, whose catalog comes from Sonarr and Radarr and whose files live on a network share.

## Library

**Library**:
Everything bigscreen can browse and play: the Movies and Series known to the Catalog Sources that have something to play (a Movie with a file, a Series with at least one Episode file). A wanted Title with no files yet is not in the Library.
_Avoid_: Collection, media server

**Catalog Source**:
An external service that tells bigscreen what titles exist, their metadata, artwork, and file locations: Sonarr for Series, Radarr for Movies. bigscreen only reads from it.
_Avoid_: Backend, provider, indexer

**Path Mapping**:
A configured rule that rewrites a file path as a Catalog Source reports it into the path of the same file on the Media Share as this machine sees it.
_Avoid_: Path translation, remote path

**Media Share**:
The network share (possibly on the local machine) where the playable video files live.
_Avoid_: NAS, storage, mount

**Title**:
Either a Movie or a Series; the unit shown as a poster when browsing.
_Avoid_: Item, show, media

**Movie**:
A single standalone film, sourced from Radarr.
_Avoid_: Film

**Series**:
A TV show made of Seasons, sourced from Sonarr.
_Avoid_: Show, TV show

**Season**:
A numbered group of Episodes within a Series.

**Episode**:
A single playable instalment of a Series, identified by its Season and episode number.

**Title card**:
The poster bigscreen makes itself, from a Title's name and year, when the Catalog Source has no poster for it. It is cached and fades in like any other art.
_Avoid_: placeholder (the plain card shown until a Title's art arrives)

**Media Facts**:
What a Movie's or Episode's file is, as the Catalog Source measured it: resolution, HDR type, video codec, the first audio track's codec and channels, how many audio and subtitle tracks, size and average bitrate. Shown before Play on the Movie page and the Series page; read from the catalog, never from the file.
_Avoid_: Media info, tech specs, file details

## Viewing

**Household**:
The single, shared viewer of bigscreen; there is one watch history, no per-person profiles.
_Avoid_: User, profile, account

**Watch State**:
What bigscreen records about whether a Movie or Episode has been watched, and how far into it playback got. Kept locally; never synced with other players.
_Avoid_: Progress, history, scrobble

**Resume Point**:
The position in a partly watched Movie or Episode that playback restarts from. Resume starts 5 s before it on purpose (the resume rewind, `BS_RESUME_REWIND_MS`), so the viewer catches the moment they left; a Resume Point under 5 s starts from the beginning.
_Avoid_: Bookmark, progress

**Watched**:
A Movie or Episode is Watched once playback passes the watched threshold (90% by default) or plays to the end of its file, or it is marked watched by hand.
_Avoid_: Seen, played, completed

**Continue Watching**:
The partly watched Movies, plus at most one partly watched Episode per Series, offered so the Household can pick up where it left off.
_Avoid_: In progress, on deck

**Next Up**:
For each Series the Household is following or has recently watched, the first regular Episode after the furthest-along Watched one.
_Avoid_: Up next, on deck

**Missing Episode**:
An Episode that has aired but has no file in the Library.
_Avoid_: Gap, unavailable

**Unplayable**:
A Movie or Episode whose Catalog Source says it has a file, but whose file bigscreen has failed to play from the Media Share, for a known reason (not there, not readable, not a video it can play). It stays in the Library.
_Avoid_: Unavailable, broken, corrupt

**Follow State**:
The Household's standing choice about a Series: Automatic (bigscreen decides from watch activity), Following (always offered in Next Up), or Ignored (never offered in Next Up or Recently Added).
_Avoid_: Subscription, dropped, hidden

**Arrival**:
The moment a Movie or Episode first has a file in the Library; replacing that file with a better copy is not an Arrival.
_Avoid_: Download, import

**Recently Added**:
Movies and Series with a recent Arrival that the Household hasn't watched yet.
_Avoid_: New, latest

## Playback

**Playback Overlay**:
bigscreen's own controls drawn over a playing Movie or Episode: what's playing, where it is, and the play, track and next-Episode actions.
_Avoid_: OSD, OSC, controls bar

**Info Panel**:
The panel the Playback Overlay's Info button opens over a playing Movie or Episode: what the file is and how it is playing (decoder, colour and HDR output, refresh rate, dropped frames, audio output, cache), refreshed each second. It doesn't take the keys, so it stays while the film plays.
_Avoid_: Stats overlay, diagnostics, OSD

**Auto-play**:
Playing the following regular Episode of a Series straight after one ends, without returning to the Series page; it never crosses into a new Season on its own.
_Avoid_: Binge mode, continuous play

**Next Episode prompt**:
The card offered near the end of an Episode, counting down to Auto-play of the following Episode.
_Avoid_: Up next, autoplay countdown

**Display**:
The screen bigscreen is shown on and whose mode it switches during playback, normally the Household's TV.
_Avoid_: Output, monitor, screen
