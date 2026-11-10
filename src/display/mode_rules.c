/* The Win32 Display backend's pure rules; see mode_rules.h. */
#include "display/mode_rules.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int32_t bs_display_legacy_mhz(uint32_t hz)
{
    if (hz <= 1 || hz > 1000)
        return 0;
    uint32_t n = hz + 1;
    if (n % 24 == 0 || n % 30 == 0)
        return bs_display_rational_mhz(n * 1000, 1001);
    return (int32_t)(hz * 1000);
}

int32_t bs_display_rational_mhz(uint32_t numerator, uint32_t denominator)
{
    if (!denominator)
        return 0;
    uint64_t mhz = ((uint64_t)numerator * 1000 + denominator / 2) / denominator;
    return mhz > INT32_MAX ? 0 : (int32_t)mhz;
}

static bool same_mode(const bs_display_os_mode *x, const bs_display_os_mode *y)
{
    return x->width == y->width && x->height == y->height && x->refresh_mhz == y->refresh_mhz;
}

bool bs_display_modes_add(bs_display_os_mode *modes, size_t *count, size_t cap, const bs_display_os_mode *m)
{
    if (m->width <= 0 || m->height <= 0 || m->refresh_mhz <= 0 || *count >= cap)
        return false;
    for (size_t i = 0; i < *count; i++)
        if (same_mode(&modes[i], m))
            return false;
    modes[(*count)++] = *m;
    return true;
}

static int by_size_then_rate(const void *a, const void *b)
{
    const bs_display_os_mode *x = a, *y = b;
    if (x->width != y->width)
        return x->width > y->width ? -1 : 1;
    if (x->height != y->height)
        return x->height > y->height ? -1 : 1;
    if (x->refresh_mhz != y->refresh_mhz)
        return x->refresh_mhz < y->refresh_mhz ? -1 : 1;
    return 0;
}

void bs_display_modes_sort(bs_display_os_mode *modes, size_t count)
{
    if (count > 1)
        qsort(modes, count, sizeof *modes, by_size_then_rate);
}

int bs_display_modes_pick(const bs_display_os_mode *modes, size_t count, const bs_display_os_mode *want)
{
    int best = -1;
    int64_t best_diff = 0;
    for (size_t i = 0; i < count; i++) {
        const bs_display_os_mode *m = &modes[i];
        if (m->width != want->width || m->height != want->height || m->refresh_mhz <= 0)
            continue;
        int64_t diff = (int64_t)m->refresh_mhz - want->refresh_mhz;
        if (diff < 0)
            diff = -diff;
        if (diff * 200 > (int64_t)want->refresh_mhz) /* more than 0.5% off */
            continue;
        if (best < 0 || diff < best_diff) {
            best = (int)i;
            best_diff = diff;
        }
    }
    return best;
}

static char ascii_lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

static bool equal_ignoring_case(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (ascii_lower(*a) != ascii_lower(*b))
            return false;
    return *a == *b;
}

static bool contains_ignoring_case(const char *text, const char *part)
{
    size_t n = strlen(part);
    for (; *text; text++) {
        size_t i = 0;
        while (i < n && text[i] && ascii_lower(text[i]) == ascii_lower(part[i]))
            i++;
        if (i == n)
            return true;
    }
    return false;
}

bool bs_display_device_is_virtual(const char *device, bool mirroring, bool has_path, uint32_t current_hz)
{
    return mirroring || !has_path || current_hz <= 1 || contains_ignoring_case(device, "DISPLAYV");
}

void bs_display_device_name(char *out, size_t size, const char *friendly, const char *device)
{
    snprintf(out, size, "%s", friendly && friendly[0] ? friendly : device);
}

bool bs_display_device_matches(const char *wanted, const char *name, const char *device)
{
    return equal_ignoring_case(wanted, name) || equal_ignoring_case(wanted, device);
}

bool bs_display_blocked_reason(char *out, size_t size, bool screensaver, const char *input_desktop,
                               const char *code)
{
    if (screensaver || (input_desktop && equal_ignoring_case(input_desktop, "Screen-saver")))
        snprintf(out, size, "the screensaver is up, and Windows changes no modes behind it (%s)", code);
    else if (!input_desktop || equal_ignoring_case(input_desktop, "Winlogon"))
        snprintf(out, size,
                 "the lock screen or another secure desktop is up, and Windows changes no modes behind it (%s)", code);
    else if (!equal_ignoring_case(input_desktop, "Default"))
        snprintf(out, size, "another desktop (%s) is in front, and Windows changes no modes behind it (%s)",
                 input_desktop, code);
    else
        return false;
    return true;
}
