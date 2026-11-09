# Presentation animations live in the renderer; the core keeps behavioural timers

The spec has the core "schedule time-based animations, each declaring when it ends". In practice the renderer owns layout (where a card is, how far the grid has scrolled), so it is the only place that can tween positions. Presentation-only animations therefore live in the renderer: the focus outline slide and the grid scroll that goes with it (~120 ms, ease-out cubic, retargeting from the current value when input arrives mid-flight), screen fade-ins (~150 ms), and the art fade-ins and fanart cross-fades (~300 ms) that come later. Each screen's painter reports when its animations end. The core keeps only behavioural timers (sync schedules, repeat and long-press, Notice toasts, overlay hide, Auto-play countdowns, burn-in, the hung-share watchdog), which change the Screen Model and are reported through `bs_core_next_deadline_ms`. The Screen Model never holds an in-between animation value, so core tests stay exact.

## Consequences

- The Platform Loop draws while the Screen Model's `revision` has moved or a painter is animating, plus one trailing frame so the last frame shows the exact end state. Otherwise it sleeps until the earliest of an event, the core's next deadline and, while the output is stalled, the 250 ms poll (ADR 0004).
- Tween clocks read the same monotonic clock as the Clock port and keep running through a stall, so the screen comes back at the end state.
- Animations aren't covered by the core seam. Their timing maths is pure (`src/ui/tween.c`, `grid_layout.c`) and unit-tested without SDL or GL, and the look is checked by eye and by `--bench`.
- A timer whose end changes what the Household can do (for example the Next Episode prompt's countdown) is behaviour and belongs in the core, even if the renderer also animates it.
