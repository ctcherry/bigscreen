# state.db is attached to the catalog connection; nothing relies on commits being atomic across the two files

The core opens `catalog.db` and ATTACHes `state.db` to the same connection as `state`, so Library Rules can join the catalog with Watch State, Follow State and Arrival in one query, and a sync can write both stores inside one `BEGIN IMMEDIATE … COMMIT`. Both stores use WAL, and in WAL mode SQLite only makes a commit atomic within each file, not across attached files. After a crash or power cut mid-commit, one store can hold the sync's changes and the other not.

We accept that rather than give up WAL (concurrent readers, cheap commits) or the joins. The rule that makes it safe: **what a sync writes to `state.db` is worked out from `state.db` and the fetched source data only, never from `catalog.db`'s previous contents.** For example, Arrival compares the fetched `hasFile` with the `has_file` last recorded in `state.db`. `catalog.db` is replaced from the source on each sync. So either half-commit heals itself on the next sync: a stale catalog is overwritten, and re-recording a sighting in `state.db` is idempotent. It's the same property that lets the cache be deleted at any time.

## Consequences

- Table names must be unique across both stores, because of the attach.
- Any future *sync* write to `state.db` that is derived from catalog rows has to keep this rule or carry its own repair. Reviews check for it.
- The Household's own actions are different: a bulk mark (ticket 16) reads `catalog.db` to find the Episodes with a file, but it writes only `state.db`, in one transaction of its own, so there is no half-commit across files to heal.
- Unplayable marks live in `catalog.db`, keyed on the file that failed (its Movie or Episode, source path, size and dateAdded). A sync deletes the marks that match no current file inside its own transaction, on `catalog.db` alone, so nothing here relies on a commit across the two files. Marks are lost with the cache and come back when the file fails to play again.

## Amendment: durability, one connection, and a cache the core replaces itself (code review CD-2, CD-5)

- **Durability.** Both stores run WAL at `synchronous=NORMAL`. That pragma is per schema, so `bs_db_attach` sets it on `state` too; before, the attached `state.db` ran at FULL and every Watch State write fsynced on the loop thread. With NORMAL a power cut can lose the last few commits (a Resume Point a few seconds old, a mark just made) but never corrupts either file.
- **One connection.** `state.db`'s own connection only applies its migrations and is closed; from then on it is read and written only through the catalog connection's attach.
- **A playback save is one transaction.** `bs_pb_save` writes every Episode a multi-episode file covers, and the Series' activity, in one `BEGIN IMMEDIATE … COMMIT`, so a periodic save is one commit and the Episodes of one file are saved together or not at all.
- **The cache replaces itself.** A `catalog.db` made by a newer build (`user_version` above this build's migration count) or damaged (SQLite says it is not a database, or corrupt) is deleted with its `-wal` and `-shm`, logged at warn, and made again once; the next sync fills it. Any other failure (permissions, a full disk, a lock) leaves it alone and reaches the Error page as before. `state.db` is never deleted: one from a newer build stops the app with a sentence that says to install that newer build again.

## Amendment: what heals a half-commit, and what Catalog Sync keeps beside the catalog (code review CD-1, CD-3, CD-8)

"Heals itself on the next sync" was only true where the next sync rewrites everything. Sonarr's light sync fetches the Episodes of some Series. So each Sonarr sync commit that changes anything also writes one mark (`sync_mark_sonarr`) to `store_info` in both stores, inside its transaction, worked out from `state.db` alone (its value + 1). A light sync that finds the two marks differ does the whole job: it fetches every Series. A deleted `state.db` is healed the same way. Radarr's light sync skips a reply it has already stored, so each Radarr commit writes its own mark (`sync_mark_radarr`) to both stores in the same way, worked out from the fetched body (the catalog's migration count, the body's length and a hash of it). A light sync skips the parse and the commit only when both stores hold the mark of the reply it got; when they differ, it commits the reply in full, which heals the half-commit. A full sweep never skips. (Code review CD-7.)

The Series whose Episodes must be fetched whatever their statistics are recorded in `catalog.db` (`series.stats` is NULL): a Series named by Sonarr's history, or whose fetch failed. That only decides what to fetch, and losing it with the cache loses nothing.

`store_info` is the one table name both stores share; every statement on it names its schema.
