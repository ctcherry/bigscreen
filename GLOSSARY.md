# bigscreen

A native, TV-optimised 10-foot interface for browsing and playing a household's movie and TV library, whose catalog comes from Sonarr and Radarr and whose files live on a network share.

## Library

**Library**:
Everything bigscreen can browse and play: all Movies and Series known to the Catalog Sources.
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

## Viewing

**Household**:
The single, shared viewer of bigscreen; there is one watch history, no per-person profiles.
_Avoid_: User, profile, account

**Watch State**:
What bigscreen records about whether a Movie or Episode has been watched, and how far into it playback got. Kept locally; never synced with other players.
_Avoid_: Progress, history, scrobble

**Resume Point**:
The position in a partly watched Movie or Episode that playback restarts from.
_Avoid_: Bookmark, progress

**Watched**:
A Movie or Episode is Watched once playback passes the watched threshold (90% by default) or it is marked watched by hand.
_Avoid_: Seen, played, completed

**Continue Watching**:
The Movies and Episodes with a Resume Point, offered so the Household can pick up where it left off.
_Avoid_: In progress, on deck

**Next Up**:
For each recently watched Series, the single Episode it makes most sense to watch next.
_Avoid_: Up next, on deck

**Recently Added**:
Titles whose Movie or Episode files arrived in the Library recently.
_Avoid_: New, latest
