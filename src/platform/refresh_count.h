/*
 * Refresh-rate switches since the machine booted (ticket 261), for the log:
 * linuxbox's HDMI surround came out in the wrong order once after about 52
 * switches since boot, and only a reboot fixed it. Every mode request the
 * Display adapter sends (a switch or a put-back) adds one, and the answer's
 * log line and the HDMI audio line say the number.
 *
 * The count is kept in the cache folder beside the display-mode marker,
 * as "<boot_id> <count>\n", replaced whole (temp file and rename). A
 * missing or unreadable file, or one from another boot, starts at 0. With
 * no boot id (Windows, or /proc unreadable) the counter is off: no file,
 * and nothing in the log. Logging only: nothing decides by it.
 */
#ifndef BS_REFRESH_COUNT_H
#define BS_REFRESH_COUNT_H

#include <stdbool.h>
#include <stddef.h>

#define BS_REFRESH_COUNT_FILE "refresh-switches"
#define BS_BOOT_ID_MAX 64

typedef struct bs_refresh_count {
    char *path; /* NULL: off */
    char boot_id[BS_BOOT_ID_MAX];
    unsigned count;
    bool warned; /* a failed write was logged (once) */
} bs_refresh_count;

/* This boot's id (Linux: /proc/sys/kernel/random/boot_id), trimmed. False
 * where there is none (Windows): the counter is off. Per OS
 * (refresh_count_linux.c, refresh_count_win32.c). */
bool bs_boot_id_read(char *out, size_t size);

/* The count in `text` for `boot_id`: false (and 0) when the text is
 * another boot's, or not "<boot_id> <count>". Pure. */
bool bs_refresh_count_parse(const char *text, const char *boot_id, unsigned *count);

/* Loads the count kept in `dir` for `boot_id`; NULL or "" boot_id: off.
 * Makes it the process's count (bs_refresh_count_since_boot). */
void bs_refresh_count_open(bs_refresh_count *c, const char *dir, const char *boot_id);
/* One more request sent: counts it, writes the file and returns the new
 * count. 0 when off. A failed write is logged once and changes nothing
 * else. */
unsigned bs_refresh_count_bump(bs_refresh_count *c);
void bs_refresh_count_close(bs_refresh_count *c);

/* The process's count, from any thread: -1 when off (or not opened). */
int bs_refresh_count_since_boot(void);

/* " (switch 53 since boot)" for the answer lines, or "" for 0 (off). */
void bs_refresh_count_suffix(unsigned count, char *out, size_t size);

#endif
