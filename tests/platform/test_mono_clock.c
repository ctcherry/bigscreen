/* The one monotonic clock (osfile/mono.h, XC-14): the host's Clock port
 * (the core's deadlines) and the loop's bs_mono_ms (ui/mono.h) read the
 * same clock from the same origin, so a deadline the core sets compares
 * with the loop's time directly. On every OS (under Wine on Windows). */
#include "../test.h"
#include "osfile/mono.h"
#include "platform/platform.h"
#include "ui/mono.h"

static void test_the_clock_port_reads_the_one_clock(void)
{
    const bs_clock_port *clock = bs_host_clock();
    for (int i = 0; i < 1000; i++) {
        int64_t before = bs_mono_ns() / 1000000;
        int64_t port = clock->monotonic_ms(clock->self);
        int64_t after = bs_mono_ns() / 1000000;
        if (port < before || port > after) {
            fprintf(stderr, "the Clock port says %lld ms, between %lld and %lld\n", (long long)port,
                    (long long)before, (long long)after);
            CHECK(false);
            return;
        }
    }
}

static void test_the_loop_reads_the_one_clock(void)
{
    for (int i = 0; i < 1000; i++) {
        int64_t before = bs_mono_ns();
        double loop = bs_mono_ms();
        int64_t after = bs_mono_ns();
        CHECK(loop * 1e6 >= (double)before - 1 && loop * 1e6 <= (double)after + 1);
        if (loop * 1e6 < (double)before - 1 || loop * 1e6 > (double)after + 1)
            return;
    }
}

static void test_it_never_goes_back(void)
{
    int64_t last = bs_mono_ns();
    CHECK(last > 0);
    for (int i = 0; i < 100000; i++) {
        int64_t now = bs_mono_ns();
        if (now < last) {
            CHECK(now >= last);
            return;
        }
        last = now;
    }
}

int main(void)
{
    RUN(test_the_clock_port_reads_the_one_clock);
    RUN(test_the_loop_reads_the_one_clock);
    RUN(test_it_never_goes_back);
    return test_report();
}
