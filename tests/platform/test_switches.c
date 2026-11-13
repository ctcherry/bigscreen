/* The environment switches (src/platform/switches.c, XC-16): one rule for
 * reading every BIGSCREEN_* variable, the table sorted, and the start-up
 * line. Pure; runs on every OS (under Wine for Windows). */
#include <string.h>

#include "../test.h"
#include "platform/switches.h"

static void test_a_boolean_reads_its_default_unless_0_or_set(void)
{
    for (int d = 0; d < 2; d++) {
        bool def = d == 1;
        CHECK(bs_switch_value_on(NULL, def) == def);
        CHECK(bs_switch_value_on("", def) == def);
        CHECK(!bs_switch_value_on("0", def));
        CHECK(bs_switch_value_on("1", def));
        CHECK(bs_switch_value_on("yes", def)); /* anything else is on */
    }
}

static void test_an_automatic_one_is_unset_off_or_on(void)
{
    CHECK_INT(bs_switch_value_auto(NULL), -1);
    CHECK_INT(bs_switch_value_auto(""), -1);
    CHECK_INT(bs_switch_value_auto("0"), 0);
    CHECK_INT(bs_switch_value_auto("1"), 1);
    CHECK_INT(bs_switch_value_auto("yes"), 1); /* XC-16: =yes is on, as for every switch */
}

static void test_the_table_is_sorted_without_duplicates(void)
{
    CHECK(bs_switch_count > 0);
    for (size_t i = 0; i < bs_switch_count; i++) {
        CHECK(!strncmp(bs_switches[i].name, "BIGSCREEN_", 10));
        if (i)
            CHECK_AT(strcmp(bs_switches[i - 1].name, bs_switches[i].name) < 0, __FILE__, __LINE__,
                     "%s before %s", bs_switches[i - 1].name, bs_switches[i].name);
        CHECK(bs_switch_find(bs_switches[i].name) == &bs_switches[i]);
        CHECK(bs_switches[i].kind == BS_SWITCH_BOOL || !bs_switches[i].on_by_default);
    }
    CHECK(bs_switch_find("BIGSCREEN_NO_SUCH") == NULL);
    CHECK(bs_switch_find(NULL) == NULL);
    const bs_switch *fit = bs_switch_find("BIGSCREEN_ART_FIT");
    CHECK(fit && fit->kind == BS_SWITCH_BOOL && fit->on_by_default);
    const bs_switch *up = bs_switch_find("BIGSCREEN_UPLOAD_THREAD");
    CHECK(up && up->kind == BS_SWITCH_AUTO);
}

static const char *describe(const char *const *env, size_t n)
{
    static char line[512];
    bs_switches_describe(env, n, line, sizeof line);
    return line;
}

static void test_the_start_up_line(void)
{
    const char *env[] = {"HOME=/home/x", "BIGSCREEN_UPLOAD_THREAD=0", "BIGSCREEN_EXP_OCCLUDE=1",
                         "BIGSCREEN_EXP_PREFETCH=yes", "BIGSCREEN_OUTPUT=", "BIGSCREEN_BENCH_JSON=/tmp/b.json"};
    CHECK_STR(describe(env, 6), "environment switches: BIGSCREEN_UPLOAD_THREAD=0, BIGSCREEN_EXP_PREFETCH=yes (read as "
                                "on), BIGSCREEN_OUTPUT= (read as unset), BIGSCREEN_BENCH_JSON=/tmp/b.json; not read by "
                                "this build: BIGSCREEN_EXP_OCCLUDE=1");
    CHECK_STR(describe(env, 1), "environment switches: none set");
    CHECK_STR(describe(NULL, 0), "environment switches: none set");
    const char *only_unknown[] = {"BIGSCREEN_BENCH_LOCK=/run/x", "PATH=/bin"};
    CHECK_STR(describe(only_unknown, 2), "environment switches: none set; not read by this build: "
                                         "BIGSCREEN_BENCH_LOCK=/run/x");
    /* A short buffer stays terminated; the length wanted comes back. */
    char small[16];
    size_t want = bs_switches_describe(env, 2, small, sizeof small);
    CHECK_INT((int)strlen(small), 15);
    CHECK(want > sizeof small);
}

int main(void)
{
    RUN(test_a_boolean_reads_its_default_unless_0_or_set);
    RUN(test_an_automatic_one_is_unset_off_or_on);
    RUN(test_the_table_is_sorted_without_duplicates);
    RUN(test_the_start_up_line);
    return test_report();
}
