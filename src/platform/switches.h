/*
 * The environment switches (docs/environment.md; XC-16): one
 * table of every BIGSCREEN_* variable the code reads, one rule for reading
 * them, and one start-up line that says which were set.
 *
 * The rule, for all of them:
 *   - boolean: unset or empty means its default; "0" means off; anything
 *     else means on;
 *   - automatic: unset or empty means "let the code choose" (-1); "0" is
 *     off (0); anything else is on (1);
 *   - number and text: the value, or NULL if unset or empty.
 *
 * The accessors take the full name as a string, so the call site shows the
 * variable and `grep -rhoE 'BIGSCREEN_[A-Z0-9_]+' src` lists them all. A
 * name not in the table logs an error once and reads as unset.
 * tools/check-switches.sh checks the table against the code and docs/environment.md.
 */
#ifndef BS_PLATFORM_SWITCHES_H
#define BS_PLATFORM_SWITCHES_H

#include <stdbool.h>
#include <stddef.h>

typedef enum bs_switch_kind { BS_SWITCH_BOOL, BS_SWITCH_AUTO, BS_SWITCH_NUMBER, BS_SWITCH_TEXT } bs_switch_kind;

typedef struct bs_switch {
    const char *name; /* "BIGSCREEN_ART_FIT" */
    bs_switch_kind kind;
    bool on_by_default; /* BOOL only */
} bs_switch;

extern const bs_switch bs_switches[]; /* sorted by name */
extern const size_t bs_switch_count;

bool bs_switch_on(const char *name);          /* BOOL */
int bs_switch_auto(const char *name);         /* AUTO: -1, 0 or 1 */
const char *bs_switch_text(const char *name); /* NUMBER, TEXT: NULL = unset or empty */

/* Pure, for tests: */
const bs_switch *bs_switch_find(const char *name);
bool bs_switch_value_on(const char *value, bool on_by_default);
int bs_switch_value_auto(const char *value);
/* The start-up line for an environment of n "NAME=value" strings (into buf,
 * always terminated); returns the length it wanted, as snprintf. */
size_t bs_switches_describe(const char *const *env, size_t n, char *buf, size_t size);

/* Reads the process's environment (environ_os.h) and logs the line, once
 * per process. */
void bs_switches_log(void);

#endif
