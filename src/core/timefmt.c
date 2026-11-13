#include "core/timefmt.h"

#include <ctype.h>
#include <stdio.h>
#include <time.h>

#include "core/util.h"

bool bs_parse_iso8601_ms(const char *text, int64_t *out)
{
    if (!text)
        return false;
    int year, mon, day, hour, min, sec, used = 0;
    if (sscanf(text, "%4d-%2d-%2dT%2d:%2d:%2d%n", &year, &mon, &day, &hour, &min, &sec, &used) != 6 || used != 19)
        return false;
    if (mon < 1 || mon > 12 || day < 1 || day > 31 || year < 0 || hour < 0 || min < 0 || sec < 0 || hour > 23 || min > 59 || sec > 60)
        return false;
    const char *p = text + used;
    int64_t ms = 0;
    if (*p == '.') {
        p++;
        int digits = 0;
        int64_t scale = 100;
        while (isdigit((unsigned char)*p)) {
            if (digits++ < 3) {
                ms += (*p - '0') * scale;
                scale /= 10;
            }
            p++;
        }
        if (!digits)
            return false;
    }
    int64_t offset_s = 0;
    if (*p == 'Z' || *p == 'z') {
        p++;
    } else if (*p == '+' || *p == '-') {
        int oh, om, n = 0;
        if (sscanf(p + 1, "%2d:%2d%n", &oh, &om, &n) != 2 || n != 5 || oh < 0 || om < 0)
            return false;
        offset_s = (oh * 3600 + om * 60) * (*p == '-' ? -1 : 1);
        p += 6;
    }
    if (*p)
        return false;
    struct tm tm = {
        .tm_year = year - 1900,
        .tm_mon = mon - 1,
        .tm_mday = day,
        .tm_hour = hour,
        .tm_min = min,
        .tm_sec = sec,
    };
    *out = (bs_timegm(&tm) - offset_s) * 1000 + ms;
    return true;
}

void bs_format_position(int64_t ms, char *buf, size_t size)
{
    long long s = ms > 0 ? (long long)(ms / 1000) : 0;
    if (s >= 3600)
        snprintf(buf, size, "%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
    else
        snprintf(buf, size, "%lld:%02lld", s / 60, s % 60);
}

/* A date as Sonarr writes it ("2025-01-10"). */
static bool parse_ymd(const char *ymd, int *year, int *mon, int *day)
{
    int used = 0;
    if (!ymd || sscanf(ymd, "%4d-%2d-%2d%n", year, mon, day, &used) != 3 || used != 10)
        return false;
    return *mon >= 1 && *mon <= 12 && *day >= 1 && *day <= 31;
}

static const char *const month_names[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

bool bs_format_air_date(const char *ymd, char *buf, size_t size)
{
    int year, mon, day;
    if (!parse_ymd(ymd, &year, &mon, &day))
        return false;
    snprintf(buf, size, "%s %d, %d", month_names[mon - 1], day, year);
    return true;
}

bool bs_format_day_month(const char *ymd, int64_t now_ms, char *buf, size_t size)
{
    int year, mon, day;
    if (!parse_ymd(ymd, &year, &mon, &day))
        return false;
    struct tm tm;
    if (bs_gmtime(now_ms / 1000, &tm) && tm.tm_year + 1900 == year)
        snprintf(buf, size, "%d %s", day, month_names[mon - 1]);
    else
        snprintf(buf, size, "%d %s %d", day, month_names[mon - 1], year);
    return true;
}

void bs_format_age(int64_t ms, char *buf, size_t size)
{
    int64_t minutes = ms / 60000;
    if (minutes < 1) {
        snprintf(buf, size, "a moment ago");
    } else if (minutes < 60) {
        snprintf(buf, size, "%lld minute%s ago", (long long)minutes, minutes == 1 ? "" : "s");
    } else if (minutes < 60 * 24) {
        int64_t hours = minutes / 60;
        snprintf(buf, size, "%lld hour%s ago", (long long)hours, hours == 1 ? "" : "s");
    } else {
        int64_t days = minutes / (60 * 24);
        snprintf(buf, size, "%lld day%s ago", (long long)days, days == 1 ? "" : "s");
    }
}

void bs_format_iso8601(int64_t ms, char *buf, size_t size)
{
    struct tm tm;
    if (bs_gmtime(ms / 1000, &tm))
        snprintf(buf, size, "%04d-%02d-%02dT%02d:%02d:%02dZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                 tm.tm_hour, tm.tm_min, tm.tm_sec);
    else
        snprintf(buf, size, "1970-01-01T00:00:00Z");
}
