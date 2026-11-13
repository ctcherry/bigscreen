/* The information area's title size (src/ui/title_fit.c, US-6): a long
 * title's one line takes one of eight fixed steps, not a size per Title. */
#include "../test.h"
#include "ui/title_fit.h"

/* Home's numbers (info_area.c at scale 0.84): a line 860 wide, full size
 * 80.64, two lines fit at about 36.8. The Series page's: full 96, two 64. */
typedef struct screen {
    float w, full, two;
} screen;
static const screen HOME = {860, 80.64f, 36.8f};
static const screen SERIES = {1340, 96, 64};

static bs_title_fit fit(const screen *s, float tw) { return bs_title_fit_for(s->w, s->full, s->two, tw); }

static void test_a_title_that_fits_takes_the_full_size(void)
{
    bs_title_fit f = fit(&HOME, 500);
    CHECK(f.size == HOME.full);
    CHECK_INT(f.lines, 1);
    f = fit(&HOME, HOME.w);
    CHECK(f.size == HOME.full);
    CHECK_INT(f.lines, 1);
}

/* Every long title, 1 to 5 times the line, at most eight sizes (the steps;
 * two lines use the first), each one line that fits, the largest step that
 * does, and two lines exactly when no step fits. */
static void test_long_titles_take_fixed_steps_that_fit(void)
{
    const screen *screens[] = {&HOME, &SERIES};
    for (int k = 0; k < 2; k++) {
        const screen *s = screens[k];
        float seen[64];
        int n = 0;
        for (float tw = s->w + 0.5f; tw < 5 * s->w; tw += 0.37f) {
            bs_title_fit f = fit(s, tw);
            float one = s->full * s->w / tw * BS_TITLE_FIT_MARGIN; /* the largest size one line fits at */
            if (f.lines == 1) {
                CHECK(f.size <= one);                 /* it fits */
                CHECK(f.size >= s->two && f.size < s->full);
                int step = -1;
                for (int i = 0; i < BS_TITLE_FIT_STEPS; i++)
                    if (bs_title_fit_step(s->full, s->two, i) == f.size)
                        step = i;
                CHECK(step >= 0);                     /* it is a step */
                if (step + 1 < BS_TITLE_FIT_STEPS)    /* and the largest that fits */
                    CHECK(bs_title_fit_step(s->full, s->two, step + 1) > one);
            } else {
                CHECK_INT(f.lines, 2);
                CHECK(f.size == s->two);
                CHECK(one < s->two); /* one line only below the two-line size */
            }
            int j = 0;
            while (j < n && seen[j] != f.size)
                j++;
            if (j == n && n < 64)
                seen[n++] = f.size;
        }
        CHECK(n <= BS_TITLE_FIT_STEPS);
        CHECK(n >= 4); /* the sweep reaches several steps */
    }
}

static void test_the_steps_run_from_the_two_line_size_to_under_the_full(void)
{
    CHECK(bs_title_fit_step(HOME.full, HOME.two, 0) == HOME.two);
    float last = bs_title_fit_step(HOME.full, HOME.two, BS_TITLE_FIT_STEPS - 1);
    CHECK(last < HOME.full);
    CHECK(last > HOME.full - (HOME.full - HOME.two) / BS_TITLE_FIT_STEPS - 0.01f);
    /* A two-line size above the full one is held to it. */
    bs_title_fit f = bs_title_fit_for(100, 50, 70, 1000);
    CHECK_INT(f.lines, 2);
    CHECK(f.size == 50);
}

int main(void)
{
    RUN(test_a_title_that_fits_takes_the_full_size);
    RUN(test_long_titles_take_fixed_steps_that_fit);
    RUN(test_the_steps_run_from_the_two_line_size_to_under_the_full);
    return test_report();
}
