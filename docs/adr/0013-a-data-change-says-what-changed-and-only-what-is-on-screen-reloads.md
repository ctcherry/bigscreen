# A data change says what changed, and only what is on screen reloads at once

When the stores change, the core tells its screens with a set of coarse causes (Watch State, Titles, Unplayable marks, Notices). Each screen lists the causes it reloads for. The content screen, and an overlay over it, reload at once. Every other screen, under another screen or parked, only has the cause recorded and reloads when it is next shown, before its `on_shown`. The rule is in `core.c`, not in the screens.

We chose this over reloading everything (a watched mark re-ran Home's rules and both grids' queries, and a sync did so during playback) and over finer events (which screens would then have to interpret). A deferred reload is told it happened while the screen was hidden; Home uses that to take its rows' real order instead of holding the focused row.

## Consequences

- Playback notifies before it pops its screen, so the page beneath reloads once, as it is shown.
- A screen that was hidden through several changes sees them as one.
- A new write path must pass the right cause. A missing bit shows as a screen that does not update until something else reloads it.
- A screen must not rely on `on_data_changed` running while it is hidden.
