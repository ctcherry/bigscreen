# Catalog Sources are read-only; Watch State is local

bigscreen only ever reads from Sonarr and Radarr and never changes them (no requesting, searching for releases, or triggering downloads), and it keeps Watch State in its own local store with no syncing to Plex, Jellyfin, Kodi or any other player. bigscreen is a player and browser, not a library manager, and a single Household with one local history keeps the model simple.
