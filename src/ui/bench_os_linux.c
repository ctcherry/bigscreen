/* `--bench` on Linux; see bench_os.h. /proc makes this Linux, not POSIX
 * (macOS gets its own file). */
#include "ui/bench_os.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "core/log.h"
#include "ui/bench_rules.h"

const char bs_bench_os_switches_label[] = "voluntary context switches";
const char bs_bench_os_wakeup_bar[] = "idle wakeups per second, bigscreen's own threads";
const char bs_bench_os_display_off_how[] = "kscreen-doctor";
const char bs_bench_os_manual_hint[] = " (second terminal: kscreen-doctor --dpms off)";

static bool read_stat_of(const char *path, double *cpu_ms, double *start_s)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    char buf[2048];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = '\0';
    char *p = strrchr(buf, ')');
    if (!p)
        return false;
    /* After ")": state is field 3; utime 14, stime 15, starttime 22. */
    unsigned long long ut = 0, st = 0, start = 0;
    int field = 3;
    char *save = NULL;
    for (char *tok = strtok_r(p + 2, " ", &save); tok; tok = strtok_r(NULL, " ", &save), field++) {
        if (field == 14)
            ut = strtoull(tok, NULL, 10);
        else if (field == 15)
            st = strtoull(tok, NULL, 10);
        else if (field == 22) {
            start = strtoull(tok, NULL, 10);
            break;
        }
    }
    double tck = (double)sysconf(_SC_CLK_TCK);
    if (cpu_ms)
        *cpu_ms = (double)(ut + st) * 1000.0 / tck;
    if (start_s)
        *start_s = (double)start / tck;
    return true;
}

static bool read_stat(double *cpu_ms, double *start_s) { return read_stat_of("/proc/self/stat", cpu_ms, start_s); }

/* A plain launch forks off the watcher (cli/watcher.h) after the exe and
 * its libraries are loaded, and carries on in the child: the launch began
 * when the parent, the same exe, started. */
static bool launch_start(double *start_s)
{
    char self[512], parent[512], path[64];
    snprintf(path, sizeof path, "/proc/%ld/exe", (long)getppid());
    ssize_t a = readlink("/proc/self/exe", self, sizeof self - 1), b = readlink(path, parent, sizeof parent - 1);
    if (a <= 0 || a != b || memcmp(self, parent, (size_t)a) != 0)
        return false;
    snprintf(path, sizeof path, "/proc/%ld/stat", (long)getppid());
    return read_stat_of(path, NULL, start_s);
}

double bs_bench_os_cpu_ms(void)
{
    double ms = 0;
    read_stat(&ms, NULL);
    return ms;
}

/* Each DRM client is counted once (a client's fd may be open several
 * times: dup'd, or the render node opened again by another library). */
double bs_bench_os_gpu_busy_ms(void)
{
    DIR *d = opendir("/proc/self/fdinfo");
    if (!d)
        return -1;
    unsigned long long ids[16];
    int nids = 0;
    double ns = 0;
    bool any = false;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9')
            continue;
        char path[300];
        snprintf(path, sizeof path, "/proc/self/fdinfo/%.255s", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f)
            continue;
        char line[256];
        unsigned long long id = 0, busy = 0;
        bool have_id = false, have_busy = false;
        while (fgets(line, sizeof line, f)) {
            if (sscanf(line, "drm-client-id: %llu", &id) == 1)
                have_id = true;
            else if (sscanf(line, "drm-engine-render: %llu", &busy) == 1 ||
                     sscanf(line, "drm-engine-gfx: %llu", &busy) == 1)
                have_busy = true;
        }
        fclose(f);
        if (!have_id || !have_busy)
            continue;
        bool seen = false;
        for (int i = 0; i < nids; i++)
            seen = seen || ids[i] == id;
        if (seen || nids == 16)
            continue;
        ids[nids++] = id;
        ns += (double)busy;
        any = true;
    }
    closedir(d);
    return any ? ns / 1e6 : -1;
}

/* i915: cardN/gt_act_freq_mhz and gt_RP0_freq_mhz; xe: cardN/device/tile0/gt0/freq0/act_freq and rp0_freq.
 * The first card that has them; opened once, read with pread. */
static int freq_fd = -2;
static double freq_max = -1;

static double read_mhz(int fd)
{
    char buf[32];
    ssize_t n = pread(fd, buf, sizeof buf - 1, 0);
    if (n <= 0)
        return -1;
    buf[n] = 0;
    return atof(buf);
}

static void open_freq(void)
{
    freq_fd = -1;
    static const char *const files[][2] = {{"gt_act_freq_mhz", "gt_RP0_freq_mhz"},
                                           {"device/tile0/gt0/freq0/act_freq", "device/tile0/gt0/freq0/rp0_freq"}};
    for (int card = 0; card < 8 && freq_fd < 0; card++) {
        for (size_t k = 0; k < sizeof files / sizeof files[0] && freq_fd < 0; k++) {
            char path[128];
            snprintf(path, sizeof path, "/sys/class/drm/card%d/%s", card, files[k][1]);
            int mfd = open(path, O_RDONLY | O_CLOEXEC);
            if (mfd < 0)
                continue;
            double max = read_mhz(mfd);
            close(mfd);
            snprintf(path, sizeof path, "/sys/class/drm/card%d/%s", card, files[k][0]);
            int fd = open(path, O_RDONLY | O_CLOEXEC);
            if (fd >= 0 && max > 0 && read_mhz(fd) >= 0) {
                freq_fd = fd;
                freq_max = max;
                BS_LOG_I("bench", "GPU clock from /sys/class/drm/card%d (%s), top %.0f MHz", card, files[k][0], max);
            } else if (fd >= 0) {
                close(fd);
            }
        }
    }
}

double bs_bench_os_gpu_mhz(double *max_mhz)
{
    if (freq_fd == -2)
        open_freq();
    *max_mhz = freq_max;
    return freq_fd >= 0 ? read_mhz(freq_fd) : -1;
}

static double read_mhz_at(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    double v = read_mhz(fd);
    close(fd);
    return v;
}

/* Ticket 60: the same card's limits. i915: cardN/gt_{min,max,RPn,RP0}_freq_mhz;
 * xe: cardN/device/tile0/gt0/freq0/{min,max,rpn,rp0}_freq. */
void bs_bench_os_gpu_clocks(bs_bench_gpu_clocks *out)
{
    static const struct {
        const char *driver, *dir, *min, *max, *floor, *top;
    } kinds[] = {{"i915", "", "gt_min_freq_mhz", "gt_max_freq_mhz", "gt_RPn_freq_mhz", "gt_RP0_freq_mhz"},
                 {"xe", "device/tile0/gt0/freq0/", "min_freq", "max_freq", "rpn_freq", "rp0_freq"}};
    memset(out, 0, sizeof *out);
    for (int card = 0; card < 8; card++) {
        for (size_t k = 0; k < sizeof kinds / sizeof kinds[0]; k++) {
            char path[160];
            snprintf(path, sizeof path, "/sys/class/drm/card%d/%s%s", card, kinds[k].dir, kinds[k].top);
            double top = read_mhz_at(path);
            if (top <= 0)
                continue;
            snprintf(path, sizeof path, "/sys/class/drm/card%d/%s%s", card, kinds[k].dir, kinds[k].floor);
            out->floor_mhz = read_mhz_at(path);
            snprintf(out->min_path, sizeof out->min_path, "/sys/class/drm/card%d/%s%s", card, kinds[k].dir,
                     kinds[k].min);
            snprintf(out->max_path, sizeof out->max_path, "/sys/class/drm/card%d/%s%s", card, kinds[k].dir,
                     kinds[k].max);
            out->min_mhz = read_mhz_at(out->min_path);
            out->max_mhz = read_mhz_at(out->max_path);
            out->top_mhz = top;
            out->driver = kinds[k].driver;
            out->known = out->min_mhz > 0 && out->max_mhz > 0;
            return;
        }
    }
}

const char bs_bench_os_gpu_clock_hint[] = "";

/* starttime in /proc/self/stat is clock ticks since boot, so the clock to
 * hold it against is CLOCK_BOOTTIME. */
double bs_bench_os_since_start_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    double start_s = 0;
    if (!launch_start(&start_s))
        read_stat(NULL, &start_s);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6 - start_s * 1000.0;
}

int bs_bench_os_thread_switches(bs_bench_os_switches *out, int max)
{
    DIR *d = opendir("/proc/self/task");
    if (!d)
        return 0;
    int n = 0;
    struct dirent *e;
    while (n < max && (e = readdir(d))) {
        int tid = atoi(e->d_name);
        if (tid <= 0)
            continue;
        char path[64];
        snprintf(path, sizeof path, "/proc/self/task/%d/status", tid);
        FILE *f = fopen(path, "r");
        if (!f)
            continue;
        char line[256];
        while (fgets(line, sizeof line, f)) {
            if (strncmp(line, "voluntary_ctxt_switches:", 24) == 0) {
                out[n].tid = (unsigned long)tid;
                out[n].count = atoll(line + 24);
                n++;
                break;
            }
        }
        fclose(f);
    }
    closedir(d);
    return n;
}

void bs_bench_os_thread_info(unsigned long tid, bs_bench_os_thread *out)
{
    char path[64];
    snprintf(path, sizeof path, "/proc/self/task/%lu/comm", tid);
    FILE *f = fopen(path, "r");
    if (!f || !fgets(out->name, (int)sizeof out->name, f))
        snprintf(out->name, sizeof out->name, "?");
    if (f)
        fclose(f);
    out->name[strcspn(out->name, "\n")] = '\0';
    snprintf(out->origin, sizeof out->origin, "%.63s", out->name); /* comm is 15 at most */
    out->compositor = bs_bench_comm_is_wayland_cursor(out->name);
    out->ours = !out->compositor && !bs_bench_comm_is_driver(out->name);
}

/* The loop runs on the main thread, whose tid is the pid. */
unsigned long bs_bench_os_main_thread_id(void) { return (unsigned long)getpid(); }

static bool executable(const char *path, void *ctx)
{
    (void)ctx;
    return access(path, X_OK) == 0;
}

/* kscreen-doctor runs in the background (it may take a moment while the
 * loop draws on), so system() can't say whether it ran: it is looked for
 * on PATH first, and its absence is logged (the Flatpak has none; the
 * standby phase then fails on frames, and the log says why). */
static void dpms(const char *state)
{
    if (!bs_bench_path_has(getenv("PATH"), "kscreen-doctor", executable, NULL)) {
        BS_LOG_W("bench", "couldn't turn the display %s: kscreen-doctor isn't on PATH (not in the Flatpak); turn "
                 "it %s by hand, or leave BIGSCREEN_BENCH_DPMS unset", state, state);
        return;
    }
    char cmd[96];
    snprintf(cmd, sizeof cmd, "kscreen-doctor --dpms %s >/dev/null 2>&1 &", state);
    BS_LOG_I("bench", "kscreen-doctor --dpms %s", state);
    if (system(cmd))
        BS_LOG_W("bench", "couldn't run kscreen-doctor");
}

void bs_bench_os_display_off(SDL_Window *window)
{
    (void)window;
    dpms("off");
}

void bs_bench_os_display_on(SDL_Window *window)
{
    (void)window;
    dpms("on");
}
