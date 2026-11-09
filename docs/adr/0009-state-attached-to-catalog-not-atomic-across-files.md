# state.db is attached to the catalog connection; nothing relies on commits being atomic across the two files

The core opens `catalog.db` and ATTACHes `state.db` to the same connection as `state`, so Library Rules can join the catalog with Watch State, Follow State and Arrival in one query, and a sync can write both stores inside one `BEGIN IMMEDIATE … COMMIT`. Both stores use WAL, and in WAL mode SQLite only makes a commit atomic within each file, not across attached files. After a crash or power cut mid-commit, one store can hold the sync's changes and the other not.

We accept that rather than give up WAL (concurrent readers, cheap commits) or the joins. The rule that makes it safe: **what a sync writes to `state.db` is worked out from `state.db` and the fetched source data only, never from `catalog.db`'s previous contents.** For example, Arrival compares the fetched `hasFile` with the `has_file` last recorded in `state.db`. `catalog.db` is replaced from the source on each sync. So either half-commit heals itself on the next sync: a stale catalog is overwritten, and re-recording a sighting in `state.db` is idempotent. It's the same property that lets the cache be deleted at any time.

## Consequences

- Table names must be unique across both stores, because of the attach.
- Any future *sync* write to `state.db` that is derived from catalog rows has to keep this rule or carry its own repair. Reviews check for it.
- The Household's own actions are different: a bulk mark (ticket 16) reads `catalog.db` to find the Episodes with a file, but it writes only `state.db`, in one transaction of its own, so there is no half-commit across files to heal. (The Unplayable reason lives in `catalog.db`, so it's outside this rule too.)
