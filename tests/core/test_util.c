/* Portable core helpers (ADR 0012): the two-pass formatter, timegm and
 * gmtime by days-from-civil arithmetic, ASCII case-insensitive compares,
 * and the time formatting built on them. Every epoch below was checked
 * with `date -u -d ... +%s`. */
#include <stdlib.h>
#include <string.h>

#include "../test.h"
#include "core/duration.h"
#include "core/timefmt.h"
#include "core/util.h"

static struct tm utc(int year, int mon, int day, int hour, int min, int sec)
{
    return (struct tm){
        .tm_year = year - 1900,
        .tm_mon = mon - 1,
        .tm_mday = day,
        .tm_hour = hour,
        .tm_min = min,
        .tm_sec = sec,
    };
}

static int64_t timegm_of(int year, int mon, int day, int hour, int min, int sec)
{
    struct tm tm = utc(year, mon, day, hour, min, sec);
    return bs_timegm(&tm);
}

static void test_xasprintf(void)
{
    char *s = bs_xasprintf("%s-%d", "abc", 42);
    CHECK_STR(s, "abc-42");
    free(s);

    s = bs_xasprintf("%s", "");
    CHECK_STR(s, "");
    free(s);

    s = bs_xasprintf("%lld/%u/%c/%.2f", -9000000000LL, 7u, 'x', 1.5);
    CHECK_STR(s, "-9000000000/7/x/1.50");
    free(s);

    char *big = malloc(5001);
    memset(big, 'q', 5000);
    big[5000] = '\0';
    s = bs_xasprintf("<%s>", big);
    CHECK_INT(strlen(s), 5002);
    CHECK(s[0] == '<' && s[5001] == '>' && strncmp(s + 1, big, 5000) == 0);
    free(s);
    free(big);
}

static void test_xstrdup(void)
{
    char *s = bs_xstrdup("hello");
    CHECK_STR(s, "hello");
    free(s);
    s = bs_xstrdup(NULL);
    CHECK_STR(s, "");
    free(s);
    s = bs_xstrndup("hello", 3);
    CHECK_STR(s, "hel");
    free(s);
    s = bs_xstrndup("hi", 10);
    CHECK_STR(s, "hi");
    free(s);
    s = bs_xstrndup(NULL, 4);
    CHECK_STR(s, "");
    free(s);
}

static void test_timegm_known_epochs(void)
{
    CHECK_INT(timegm_of(1970, 1, 1, 0, 0, 0), 0);
    CHECK_INT(timegm_of(2000, 1, 1, 0, 0, 0), 946684800);
    CHECK_INT(timegm_of(2000, 2, 29, 0, 0, 0), 951782400);
    CHECK_INT(timegm_of(1900, 3, 1, 0, 0, 0), -2203891200LL);
    CHECK_INT(timegm_of(2100, 3, 1, 0, 0, 0), 4107542400LL);
    CHECK_INT(timegm_of(2100, 2, 28, 0, 0, 0), 4107456000LL);
    CHECK_INT(timegm_of(2100, 2, 28, 0, 0, 0) + 86400, timegm_of(2100, 3, 1, 0, 0, 0));
    CHECK_INT(timegm_of(2024, 2, 29, 12, 34, 56), 1709210096);
    CHECK_INT(timegm_of(2038, 1, 19, 3, 14, 8), 2147483648LL);
    CHECK_INT(timegm_of(1969, 12, 31, 23, 59, 59), -1);
    CHECK_INT(timegm_of(1960, 5, 4, 3, 2, 1), -304894679);
    CHECK_INT(timegm_of(1600, 1, 1, 0, 0, 0), -11676096000LL);
}

static void test_timegm_normalises(void)
{
    CHECK_INT(timegm_of(2023, 2, 31, 0, 0, 0), timegm_of(2023, 3, 3, 0, 0, 0));
    CHECK_INT(timegm_of(2023, 2, 31, 0, 0, 0), 1677801600);
    CHECK_INT(timegm_of(2023, 2, 28, 23, 59, 60), 1677628800);
    CHECK_INT(timegm_of(2023, 1, 0, 0, 0, 0), timegm_of(2022, 12, 31, 0, 0, 0));
    CHECK_INT(timegm_of(2023, 13, 1, 0, 0, 0), timegm_of(2024, 1, 1, 0, 0, 0));
    CHECK_INT(timegm_of(2023, 0, 1, 0, 0, 0), timegm_of(2022, 12, 1, 0, 0, 0));
    CHECK_INT(timegm_of(2023, -11, 1, 0, 0, 0), timegm_of(2022, 1, 1, 0, 0, 0));
    CHECK_INT(timegm_of(2023, -12, 1, 0, 0, 0), timegm_of(2021, 12, 1, 0, 0, 0));

    struct tm tm = utc(2023, 2, 31, 25, 61, 61);
    struct tm before = tm;
    bs_timegm(&tm);
    CHECK(memcmp(&tm, &before, sizeof tm) == 0);
}

static void test_gmtime_known_values(void)
{
    struct tm tm;
    CHECK(bs_gmtime(-1, &tm));
    CHECK_INT(tm.tm_year, 69);
    CHECK_INT(tm.tm_mon, 11);
    CHECK_INT(tm.tm_mday, 31);
    CHECK_INT(tm.tm_hour, 23);
    CHECK_INT(tm.tm_min, 59);
    CHECK_INT(tm.tm_sec, 59);
    CHECK_INT(tm.tm_wday, 3);
    CHECK_INT(tm.tm_yday, 364);
    CHECK_INT(tm.tm_isdst, 0);

    CHECK(bs_gmtime(946684800, &tm));
    CHECK_INT(tm.tm_year, 100);
    CHECK_INT(tm.tm_mon, 0);
    CHECK_INT(tm.tm_mday, 1);
    CHECK_INT(tm.tm_wday, 6);
    CHECK_INT(tm.tm_yday, 0);

    CHECK(bs_gmtime(1735603200, &tm)); /* 2024-12-31 */
    CHECK_INT(tm.tm_yday, 365);
    CHECK_INT(tm.tm_wday, 2);

    CHECK(bs_gmtime(1709210096, &tm)); /* 2024-02-29T12:34:56 */
    CHECK_INT(tm.tm_mon, 1);
    CHECK_INT(tm.tm_mday, 29);
    CHECK_INT(tm.tm_hour, 12);
    CHECK_INT(tm.tm_min, 34);
    CHECK_INT(tm.tm_sec, 56);
    CHECK_INT(tm.tm_wday, 4);

    CHECK(bs_gmtime(-2203891200LL, &tm)); /* 1900-03-01 */
    CHECK_INT(tm.tm_year, 0);
    CHECK_INT(tm.tm_mon, 2);
    CHECK_INT(tm.tm_mday, 1);
    CHECK_INT(tm.tm_wday, 4);

    CHECK(!bs_gmtime(INT64_MAX, &tm));
}

/* Every day from 1600 to 2400: round-trips and steps by exactly one day. */
static void test_gmtime_timegm_round_trip(void)
{
    int64_t first = timegm_of(1600, 1, 1, 0, 0, 0);
    int64_t last = timegm_of(2400, 12, 31, 0, 0, 0);
    CHECK_INT(last, 13601001600LL);
    int bad = 0, prev_wday = -1, prev_yday = -1;
    for (int64_t t = first; t <= last; t += 86400) {
        struct tm tm;
        if (!bs_gmtime(t + 3723, &tm) || bs_timegm(&tm) != t + 3723 || tm.tm_hour != 1 || tm.tm_min != 2 ||
            tm.tm_sec != 3)
            bad++;
        if (prev_wday >= 0 && tm.tm_wday != (prev_wday + 1) % 7)
            bad++;
        if (prev_yday >= 0 && tm.tm_yday != prev_yday + 1 && !(tm.tm_yday == 0 && tm.tm_mon == 0 && tm.tm_mday == 1))
            bad++;
        struct tm next_day = tm;
        next_day.tm_mday++;
        if (bs_timegm(&next_day) != t + 3723 + 86400)
            bad++;
        prev_wday = tm.tm_wday;
        prev_yday = tm.tm_yday;
    }
    CHECK_INT(bad, 0);
}

static void test_strcasecmp(void)
{
    CHECK_INT(bs_strcasecmp("Radarr", "rADARR"), 0);
    CHECK_INT(bs_strcasecmp("", ""), 0);
    CHECK(bs_strcasecmp("apple", "Banana") < 0);
    CHECK(bs_strcasecmp("Banana", "apple") > 0);
    CHECK(bs_strcasecmp("abc", "ABCD") < 0);
    CHECK(bs_strcasecmp("ABCD", "abc") > 0);
    CHECK(bs_strcasecmp("\xC3\x89", "\xC3\xA9") != 0);
    CHECK(bs_strcasecmp("a\xFF", "A\x01") > 0);
    CHECK(bs_strcasecmp("[", "a") < 0); /* '[' sorts below 'a', not 'A' */

    CHECK_INT(bs_strncasecmp("Sonarr v4", "SONARR v3", 7), 0);
    CHECK(bs_strncasecmp("Sonarr v4", "SONARR v3", 9) > 0);
    CHECK_INT(bs_strncasecmp("abc", "xyz", 0), 0);
    CHECK_INT(bs_strncasecmp("abc", "ABC", 10), 0);
    CHECK(bs_strncasecmp("ab", "ABC", 3) < 0);
}

static void test_strcasestr(void)
{
    const char *title = "End Credits";
    CHECK(bs_strcasestr(title, "credit") == title + 4);
    CHECK(bs_strcasestr(title, "END") == title);
    CHECK(bs_strcasestr(title, "opening") == NULL);
    CHECK(bs_strcasestr(title, "creditss") == NULL);
    CHECK(bs_strcasestr(title, "") == title);
    CHECK(bs_strcasestr("", "") != NULL);
    CHECK(bs_strcasestr("", "a") == NULL);
    CHECK(bs_strcasestr("caf\xC3\xA9", "\xC3\x89") == NULL);
}

static void test_duration_parse_saturates(void)
{
    int64_t ms = 0;
    CHECK(bs_duration_parse("1h30m", &ms));
    CHECK_INT(ms, 5400000);
    /* CF-17: about 107 parts of 1000000000d overflow an int64 ms total. */
    char text[16 * 200 + 1] = "";
    for (int i = 0; i < 200; i++)
        strcat(text, "1000000000d");
    CHECK(bs_duration_parse(text, &ms));
    CHECK_INT(ms, INT64_MAX);
}

static void test_url_display_drops_userinfo(void)
{
    const char *cases[][2] = {
        {"http://user:pw@nas:8989", "http://nas:8989"},
        {"https://user@nas/sonarr", "https://nas/sonarr"},
        {"http://nas:8989/sonarr", "http://nas:8989/sonarr"},
        {"http://a:b@c@nas:8989", "http://nas:8989"},
        {"http://nas/x@y", "http://nas/x@y"},
        {"user:pw@nas:8989", "nas:8989"},
        {"", ""},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        char *got = bs_url_display(cases[i][0]);
        CHECK_AT(strcmp(got, cases[i][1]) == 0, __FILE__, __LINE__, "\"%s\" -> \"%s\", expected \"%s\"", cases[i][0],
                 got, cases[i][1]);
        free(got);
    }
}

static void test_timefmt(void)
{
    int64_t ms = 0;
    CHECK(bs_parse_iso8601_ms("2024-02-29T12:34:56Z", &ms));
    CHECK_INT(ms, 1709210096000LL);
    CHECK(bs_parse_iso8601_ms("2026-06-15T10:00:00.250+02:00", &ms));
    CHECK_INT(ms, 1781510400250LL);
    CHECK(bs_parse_iso8601_ms("1960-05-04T03:02:01Z", &ms));
    CHECK_INT(ms, -304894679000LL);
    CHECK(!bs_parse_iso8601_ms("2024-13-01T00:00:00Z", &ms));
    /* CF-17: "%2d" takes a sign, so lower bounds need their own check. */
    CHECK(!bs_parse_iso8601_ms("2024-03-01T-1:-2:-3Z", &ms));
    CHECK(!bs_parse_iso8601_ms("2024-03-01T10:-2:00Z", &ms));
    CHECK(!bs_parse_iso8601_ms("2024-03-01T10:00:-3Z", &ms));
    CHECK(!bs_parse_iso8601_ms("2024-03-01T10:00:00+-1:00", &ms));
    CHECK(!bs_parse_iso8601_ms("2024-03-01T10:00:00+01:-5", &ms));

    char buf[32];
    bs_format_iso8601(1709210096789LL, buf, sizeof buf);
    CHECK_STR(buf, "2024-02-29T12:34:56Z");
    bs_format_iso8601(0, buf, sizeof buf);
    CHECK_STR(buf, "1970-01-01T00:00:00Z");
    bs_format_iso8601(-304894679000LL, buf, sizeof buf);
    CHECK_STR(buf, "1960-05-04T03:02:01Z");
    bs_format_iso8601(INT64_MAX, buf, sizeof buf); /* as glibc gmtime_r + strftime */
    CHECK_STR(buf, "292278994-08-17T07:12:55Z");

    CHECK(bs_format_day_month("2024-03-05", 1709210096000LL, buf, sizeof buf));
    CHECK_STR(buf, "5 Mar");
    CHECK(bs_format_day_month("2025-03-05", 1709210096000LL, buf, sizeof buf));
    CHECK_STR(buf, "5 Mar 2025");
    CHECK(bs_format_day_month("1969-12-31", -1000, buf, sizeof buf));
    CHECK_STR(buf, "31 Dec");
}

/* D-sync step 9: the hash that tells a Radarr /movie body from the last. */
static void test_hash64_tells_bodies_apart(void)
{
    const char a[] = "[{\"id\":1,\"title\":\"Alien\",\"hasFile\":true}]";
    char b[sizeof a];
    memcpy(b, a, sizeof a);
    b[20] ^= 1; /* one byte differs */
    CHECK(bs_hash64(a, sizeof a - 1) != bs_hash64(b, sizeof b - 1));
    /* Two lengths of the same prefix, inside the 8-byte words and the tail. */
    CHECK(bs_hash64(a, 16) != bs_hash64(a, 17));
    CHECK(bs_hash64(a, 16) != bs_hash64(a, 24));
    CHECK(bs_hash64(a, 0) != bs_hash64(a, 1));
    /* The same bytes at another address. */
    char *copy = bs_xstrdup(a);
    CHECK(bs_hash64(copy, sizeof a - 1) == bs_hash64(a, sizeof a - 1));
    free(copy);
}

int main(void)
{
    RUN(test_xasprintf);
    RUN(test_xstrdup);
    RUN(test_timegm_known_epochs);
    RUN(test_timegm_normalises);
    RUN(test_gmtime_known_values);
    RUN(test_gmtime_timegm_round_trip);
    RUN(test_strcasecmp);
    RUN(test_strcasestr);
    RUN(test_timefmt);
    RUN(test_duration_parse_saturates);
    RUN(test_url_display_drops_userinfo);
    RUN(test_hash64_tells_bodies_apart);
    return test_report();
}
