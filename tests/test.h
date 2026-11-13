/*
 * Minimal in-repo test asserts (ADR 0007). Each test file is one Meson test
 * executable:
 *
 *     static void test_something(void) { CHECK(1 + 1 == 2); }
 *     int main(void) { RUN(test_something); return test_report(); }
 *
 * A failed CHECK prints the location and carries on with the next check;
 * the executable exits non-zero if anything failed.
 */
#ifndef BS_TEST_H
#define BS_TEST_H

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/* Atomic: a threaded test's CHECKs must not lose a count (or a failure). */
static atomic_int test_failures;
static atomic_int test_checks;
static const char *test_current = "";

#define CHECK_AT(cond, file, line, ...)                                                    \
    do {                                                                                   \
        atomic_fetch_add(&test_checks, 1);                                                 \
        if (!(cond)) {                                                                     \
            atomic_fetch_add(&test_failures, 1);                                           \
            fprintf(stderr, "%s:%d: %s: ", file, line, test_current);                      \
            fprintf(stderr, __VA_ARGS__);                                                  \
            fputc('\n', stderr);                                                           \
        }                                                                                  \
    } while (0)

#define CHECK(cond) CHECK_AT((cond), __FILE__, __LINE__, "CHECK(%s) failed", #cond)

/* Integers only: a floating side would be truncated (CHECK_INT(1.9, 1)
 * would pass), so it doesn't compile; use CHECK_NUM. */
#define CHECK_IS_INTEGER_(x) _Generic((x), float: 0, double: 0, long double: 0, default: 1)
#define CHECK_INT(actual, expected)                                                        \
    do {                                                                                   \
        _Static_assert(CHECK_IS_INTEGER_(actual) && CHECK_IS_INTEGER_(expected),           \
                       "CHECK_INT on a floating value: use CHECK_NUM");                    \
        long long a_ = (long long)(actual), e_ = (long long)(expected);                    \
        CHECK_AT(a_ == e_, __FILE__, __LINE__, "%s == %lld, expected %lld", #actual, a_, e_); \
    } while (0)

/* Floating values, equal within `tolerance`. */
#define CHECK_NUM(actual, expected, tolerance)                                             \
    do {                                                                                   \
        double a_ = (actual), e_ = (expected), t_ = (tolerance);                           \
        CHECK_AT(a_ >= e_ - t_ && a_ <= e_ + t_, __FILE__, __LINE__,                       \
                 "%s == %g, expected %g (within %g)", #actual, a_, e_, t_);                \
    } while (0)

#define CHECK_STR(actual, expected)                                                        \
    do {                                                                                   \
        const char *a_ = (actual), *e_ = (expected);                                       \
        CHECK_AT(a_ && e_ && strcmp(a_, e_) == 0, __FILE__, __LINE__,                      \
                 "%s == \"%s\", expected \"%s\"", #actual, a_ ? a_ : "(null)", e_);        \
    } while (0)

#define CHECK_CONTAINS(haystack, needle)                                                   \
    do {                                                                                   \
        const char *h_ = (haystack), *n_ = (needle);                                       \
        CHECK_AT(h_ && strstr(h_, n_), __FILE__, __LINE__, "%s does not contain \"%s\":\n%s", \
                 #haystack, n_, h_ ? h_ : "(null)");                                       \
    } while (0)

#define CHECK_NOT_CONTAINS(haystack, needle)                                               \
    do {                                                                                   \
        const char *h_ = (haystack), *n_ = (needle);                                       \
        CHECK_AT(h_ && !strstr(h_, n_), __FILE__, __LINE__, "%s contains \"%s\":\n%s",     \
                 #haystack, n_, h_ ? h_ : "(null)");                                       \
    } while (0)

#define RUN(fn)                                                                            \
    do {                                                                                   \
        test_current = #fn;                                                                \
        int before_ = atomic_load(&test_failures);                                         \
        fn();                                                                              \
        fprintf(stderr, "%s %s\n", atomic_load(&test_failures) == before_ ? "ok  " : "FAIL", #fn); \
    } while (0)

static inline int test_report(void)
{
    fprintf(stderr, "%d checks, %d failed\n", atomic_load(&test_checks), atomic_load(&test_failures));
    return atomic_load(&test_failures) ? 1 : 0;
}

#endif
