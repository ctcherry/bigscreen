/*
 * The display timeouts that depend on each other, in one place (DC-13),
 * with the inequality they must satisfy. Plain #defines: the Display
 * adapter (platform/display_port.c), the Supervisor (cli/watcher_linux.c)
 * and the instance layer (platform/instance.h) read them.
 *
 * KWin answers a mode change in about 10 ms; these are for a stuck
 * compositor. The core's own hold for a switch's answer,
 * BS_DISPLAY_ANSWER_TIMEOUT_MS (10 s, core/tunables.h), is in-session
 * only: past it the core plays at the current rate, and the adapter
 * decides a request still unanswered 12 s after it was asked from the
 * Display's mode (display_port.c's PENDING_TIMEOUT_MS, DC-6).
 * display_port.c checks the core's hold is no shorter than the adapter's
 * own wait, and ends before the adapter's decision.
 */
#ifndef BS_DISPLAY_TIMEOUTS_H
#define BS_DISPLAY_TIMEOUTS_H

/* The Display adapter's wait for one answer outside the loop: at exit,
 * Settle's wait for the request in flight, then the restore; at start and
 * when the Display is back, the backstop's restore. */
#define BS_DISPLAY_ADAPTER_ANSWER_MS 3000
/* The Supervisor's wait for its restore, after "closing" or the app's
 * death (Linux): connecting to the compositor and the restore's answer,
 * one deadline for both (Codex PX-4). */
#define BS_DISPLAY_SUPERVISOR_RESTORE_MS 10000
/* The longest a closing app keeps the single-instance lock held: Settle
 * waits for the request in flight and then restores (two adapter waits)
 * before the app lets go, and the Supervisor restores once more before it
 * lets go of its copy. */
#define BS_DISPLAY_CLOSING_HOLD_MS (2 * BS_DISPLAY_ADAPTER_ANSWER_MS + BS_DISPLAY_SUPERVISOR_RESTORE_MS)
/* How long a second launch waits for a closing app's lock before it gives
 * up (bs_instance_acquire). It must outlast the hold, with room for the
 * rest of the closing order (stopping the raise listener; the
 * Supervisor's connecting is inside its restore wait, PX-4):
 *
 *     BS_INSTANCE_LOCK_WAIT_MS > BS_DISPLAY_CLOSING_HOLD_MS
 *
 * 18 s; it was 12 s, under the 16 s hold (DC-13). */
#define BS_INSTANCE_LOCK_WAIT_MS (BS_DISPLAY_CLOSING_HOLD_MS + 2000)

_Static_assert(BS_INSTANCE_LOCK_WAIT_MS > BS_DISPLAY_CLOSING_HOLD_MS,
               "a second launch must wait out a closing app's longest hold on the lock");

#endif
