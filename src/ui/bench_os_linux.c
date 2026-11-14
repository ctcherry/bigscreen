/* `--bench` on Linux; see bench_os.h. /proc makes this Linux, not POSIX
 * (macOS gets its own file). */
#include "ui/bench_os.h"

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "core/log.h"
#include "ui/bench_rules.h"
#include "ui/dynlib.h"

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

/* Ticket 251: the clock of the card that draws, chosen once at create
 * (bs_bench_os_gpu_select) and never another card's.
 *   - Which card: EGL's own DRM device (EGL_EXT_device_query and
 *     EGL_EXT_device_drm, through SDL's EGL display; NVIDIA's and Mesa's
 *     EGL both have them), else the only card of GL_VENDOR's PCI vendor
 *     (bs_bench_gpu_card). Nothing else: no "first card with a clock".
 *   - How: by its driver (bs_bench_gpu_clock_kind). i915 and xe: their act
 *     freq files; amdgpu: device/pp_dpm_sclk's marked level; all three read
 *     with pread at the swap, as before. NVIDIA's proprietary driver has no
 *     clock in sysfs: NVML (libnvidia-ml.so.1, opened at run time) on a
 *     thread of its own, which reads the clock when a swap asks and sleeps
 *     otherwise (so idle draws no wakeups); the swap takes the latest
 *     reading, a frame old at most, and never calls NVML itself.
 *   - Otherwise -1: the report says the clock is n/a. */
#define MAX_CARDS 16
static int gpu_card = -2; /* -2 not chosen yet, -1 none */
static bs_bench_clock_kind gpu_kind = BS_BENCH_CLOCK_NONE;
static int freq_fd = -1;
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

static double read_mhz_at(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    double v = read_mhz(fd);
    close(fd);
    return v;
}

/* cardN's PCI vendor (0 when none), its driver's name and its PCI address
 * ("0000:01:00.0"). */
static unsigned card_vendor(int card)
{
    char path[64], buf[16] = "";
    snprintf(path, sizeof path, "/sys/class/drm/card%d/device/vendor", card);
    FILE *f = fopen(path, "re");
    if (!f)
        return 0;
    if (!fgets(buf, sizeof buf, f))
        buf[0] = 0;
    fclose(f);
    return (unsigned)strtoul(buf, NULL, 16);
}

static bool card_link(int card, const char *what, char *out, size_t n)
{
    char path[80], target[256];
    snprintf(path, sizeof path, "/sys/class/drm/card%d/%s", card, what);
    ssize_t len = readlink(path, target, sizeof target - 1);
    if (len <= 0)
        return false;
    target[len] = 0;
    const char *base = strrchr(target, '/');
    base = base ? base + 1 : target;
    size_t len_base = strlen(base);
    if (len_base >= n)
        return false;
    memcpy(out, base, len_base + 1);
    return true;
}

/* EGL_EXT_device_query's names (no EGL headers: SDL's types). */
#define BENCH_EGL_DEVICE_EXT 0x322C
#define BENCH_EGL_DRM_DEVICE_FILE_EXT 0x3233
typedef unsigned (*query_display_attrib_fn)(SDL_EGLDisplay, SDL_EGLint, SDL_EGLAttrib *);
typedef const char *(*query_device_string_fn)(void *, SDL_EGLint);

/* The card EGL draws with ("/dev/dri/cardN"), or -1 (GLX, an EGL without
 * the extensions, or a device without a DRM node). */
static int egl_card(void)
{
    SDL_EGLDisplay dpy = SDL_EGL_GetCurrentDisplay();
    if (!dpy)
        return -1;
    query_display_attrib_fn attrib = (query_display_attrib_fn)SDL_EGL_GetProcAddress("eglQueryDisplayAttribEXT");
    query_device_string_fn string = (query_device_string_fn)SDL_EGL_GetProcAddress("eglQueryDeviceStringEXT");
    SDL_EGLAttrib dev = 0;
    if (!attrib || !string || !attrib(dpy, BENCH_EGL_DEVICE_EXT, &dev) || !dev)
        return -1;
    const char *file = string((void *)dev, BENCH_EGL_DRM_DEVICE_FILE_EXT);
    int card = -1;
    if (!file || sscanf(file, "/dev/dri/card%d", &card) != 1)
        return -1;
    return card;
}

/* ---- NVML, on its own thread ---- */
typedef int (*nvml_init_fn)(void);
typedef int (*nvml_by_bus_fn)(const char *, void **);
typedef int (*nvml_clock_fn)(void *, int, unsigned *);
#define NVML_CLOCK_GRAPHICS 0
static struct {
    pthread_mutex_t lock;
    pthread_cond_t ask;
    bool asked;
    char bus[32];
    _Atomic double mhz, max;
} nv = {.lock = PTHREAD_MUTEX_INITIALIZER, .ask = PTHREAD_COND_INITIALIZER, .mhz = -1, .max = -1};

static void *nvml_main(void *arg)
{
    (void)arg;
    char why[160] = "";
    void *lib = bs_dynlib_open("libnvidia-ml.so.1", why, sizeof why);
    nvml_init_fn init = lib ? (nvml_init_fn)bs_dynlib_sym(lib, "nvmlInit_v2") : NULL;
    nvml_by_bus_fn by_bus = lib ? (nvml_by_bus_fn)bs_dynlib_sym(lib, "nvmlDeviceGetHandleByPciBusId_v2") : NULL;
    nvml_clock_fn clock = lib ? (nvml_clock_fn)bs_dynlib_sym(lib, "nvmlDeviceGetClockInfo") : NULL;
    nvml_clock_fn max_clock = lib ? (nvml_clock_fn)bs_dynlib_sym(lib, "nvmlDeviceGetMaxClockInfo") : NULL;
    void *dev = NULL;
    unsigned top = 0, now = 0;
    if (!init || !by_bus || !clock || !max_clock || init() != 0 || by_bus(nv.bus, &dev) != 0 ||
        max_clock(dev, NVML_CLOCK_GRAPHICS, &top) != 0 || clock(dev, NVML_CLOCK_GRAPHICS, &now) != 0) {
        BS_LOG_I("bench", "GPU clock n/a: NVML %s for %s", lib ? "didn't answer" : why, nv.bus);
        return NULL;
    }
    atomic_store(&nv.max, (double)top);
    atomic_store(&nv.mhz, (double)now);
    BS_LOG_I("bench", "GPU clock from NVML (%s), top %u MHz", nv.bus, top);
    for (;;) {
        pthread_mutex_lock(&nv.lock);
        while (!nv.asked)
            pthread_cond_wait(&nv.ask, &nv.lock);
        nv.asked = false;
        pthread_mutex_unlock(&nv.lock);
        if (clock(dev, NVML_CLOCK_GRAPHICS, &now) == 0)
            atomic_store(&nv.mhz, (double)now);
    }
    return NULL;
}

static const char *const freq_files[][2] = {{"gt_act_freq_mhz", "gt_RP0_freq_mhz"},
                                            {"device/tile0/gt0/freq0/act_freq", "device/tile0/gt0/freq0/rp0_freq"}};

void bs_bench_os_gpu_select(const char *gl_vendor, const char *gl_renderer)
{
    if (gpu_card != -2)
        return;
    unsigned vendors[MAX_CARDS];
    for (int i = 0; i < MAX_CARDS; i++)
        vendors[i] = card_vendor(i);
    int egl = egl_card();
    unsigned glv = bs_bench_gl_pci_vendor(gl_vendor, gl_renderer);
    gpu_card = bs_bench_gpu_card(egl, glv, vendors, MAX_CARDS);
    char driver[32] = "", bus[32] = "";
    if (gpu_card >= 0) {
        card_link(gpu_card, "device/driver", driver, sizeof driver);
        card_link(gpu_card, "device", bus, sizeof bus);
    }
    gpu_kind = gpu_card >= 0 ? bs_bench_gpu_clock_kind(driver) : BS_BENCH_CLOCK_NONE;
    const char *how = egl >= 0 && gpu_card == egl ? "EGL's DRM device" : "GL_VENDOR's PCI vendor";
    if (gpu_card < 0) {
        BS_LOG_I("bench", "GPU clock n/a: the drawing card isn't known (EGL card %d, GL \"%s\" / \"%s\")", egl,
                 gl_vendor ? gl_vendor : "?", gl_renderer ? gl_renderer : "?");
        return;
    }
    BS_LOG_I("bench", "the GPU that draws: card%d (%s, %s, PCI %04x), from %s", gpu_card, driver, bus,
             vendors[gpu_card], how);
    if (gpu_kind == BS_BENCH_CLOCK_I915 || gpu_kind == BS_BENCH_CLOCK_XE) {
        size_t k = gpu_kind == BS_BENCH_CLOCK_I915 ? 0 : 1;
        char path[128];
        snprintf(path, sizeof path, "/sys/class/drm/card%d/%s", gpu_card, freq_files[k][1]);
        freq_max = read_mhz_at(path);
        snprintf(path, sizeof path, "/sys/class/drm/card%d/%s", gpu_card, freq_files[k][0]);
        freq_fd = open(path, O_RDONLY | O_CLOEXEC);
        if (freq_fd >= 0 && freq_max > 0 && read_mhz(freq_fd) >= 0) {
            BS_LOG_I("bench", "GPU clock from /sys/class/drm/card%d (%s), top %.0f MHz", gpu_card, freq_files[k][0],
                     freq_max);
        } else {
            if (freq_fd >= 0)
                close(freq_fd);
            freq_fd = -1;
            gpu_kind = BS_BENCH_CLOCK_NONE;
        }
    } else if (gpu_kind == BS_BENCH_CLOCK_AMDGPU) {
        char path[96];
        snprintf(path, sizeof path, "/sys/class/drm/card%d/device/pp_dpm_sclk", gpu_card);
        freq_fd = open(path, O_RDONLY | O_CLOEXEC);
        char buf[512];
        ssize_t n = freq_fd >= 0 ? pread(freq_fd, buf, sizeof buf - 1, 0) : -1;
        double cur = -1;
        if (n > 0) {
            buf[n] = 0;
            bs_bench_parse_dpm_sclk(buf, &cur, &freq_max);
        }
        if (cur > 0) {
            BS_LOG_I("bench", "GPU clock from %s, top %.0f MHz", path, freq_max);
        } else {
            if (freq_fd >= 0)
                close(freq_fd);
            freq_fd = -1;
            gpu_kind = BS_BENCH_CLOCK_NONE;
        }
    } else if (gpu_kind == BS_BENCH_CLOCK_NVML) {
        snprintf(nv.bus, sizeof nv.bus, "%s", bus);
        pthread_t t;
        pthread_attr_t a;
        pthread_attr_init(&a);
        pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&t, &a, nvml_main, NULL) != 0)
            gpu_kind = BS_BENCH_CLOCK_NONE;
        else
            pthread_setname_np(t, "bench-gpuclk");
        pthread_attr_destroy(&a);
    }
    if (gpu_kind == BS_BENCH_CLOCK_NONE)
        BS_LOG_I("bench", "GPU clock n/a: card%d's driver (%s) gives no clock the bench reads", gpu_card,
                 driver[0] ? driver : "?");
}

double bs_bench_os_gpu_mhz(double *max_mhz)
{
    *max_mhz = -1;
    switch (gpu_kind) {
    case BS_BENCH_CLOCK_I915:
    case BS_BENCH_CLOCK_XE:
        *max_mhz = freq_max;
        return read_mhz(freq_fd);
    case BS_BENCH_CLOCK_AMDGPU: {
        char buf[512];
        ssize_t n = pread(freq_fd, buf, sizeof buf - 1, 0);
        double cur = -1, top = -1;
        if (n <= 0)
            return -1;
        buf[n] = 0;
        bs_bench_parse_dpm_sclk(buf, &cur, &top);
        *max_mhz = freq_max;
        return cur;
    }
    case BS_BENCH_CLOCK_NVML:
        /* The latest reading; the thread takes the next one now. */
        pthread_mutex_lock(&nv.lock);
        nv.asked = true;
        pthread_cond_signal(&nv.ask);
        pthread_mutex_unlock(&nv.lock);
        *max_mhz = atomic_load(&nv.max);
        return atomic_load(&nv.mhz);
    default:
        return -1;
    }
}

const char *bs_bench_os_gpu_clock_source(void)
{
    return gpu_kind == BS_BENCH_CLOCK_NVML ? "NVML" : "sysfs";
}

/* Ticket 60: the drawing card's limits, i915 or xe only (the capacity
 * diagnostic's pin commands write their files): cardN/gt_{min,max,RPn,RP0}_freq_mhz;
 * xe: cardN/device/tile0/gt0/freq0/{min,max,rpn,rp0}_freq. */
void bs_bench_os_gpu_clocks(bs_bench_gpu_clocks *out)
{
    static const struct {
        const char *driver, *dir, *min, *max, *floor, *top;
    } kinds[] = {{"i915", "", "gt_min_freq_mhz", "gt_max_freq_mhz", "gt_RPn_freq_mhz", "gt_RP0_freq_mhz"},
                 {"xe", "device/tile0/gt0/freq0/", "min_freq", "max_freq", "rpn_freq", "rp0_freq"}};
    memset(out, 0, sizeof *out);
    if (gpu_kind != BS_BENCH_CLOCK_I915 && gpu_kind != BS_BENCH_CLOCK_XE)
        return;
    size_t k = gpu_kind == BS_BENCH_CLOCK_I915 ? 0 : 1;
    int card = gpu_card;
    char path[160];
    snprintf(path, sizeof path, "/sys/class/drm/card%d/%s%s", card, kinds[k].dir, kinds[k].top);
    double top = read_mhz_at(path);
    if (top <= 0)
        return;
    snprintf(path, sizeof path, "/sys/class/drm/card%d/%s%s", card, kinds[k].dir, kinds[k].floor);
    out->floor_mhz = read_mhz_at(path);
    snprintf(out->min_path, sizeof out->min_path, "/sys/class/drm/card%d/%s%s", card, kinds[k].dir, kinds[k].min);
    snprintf(out->max_path, sizeof out->max_path, "/sys/class/drm/card%d/%s%s", card, kinds[k].dir, kinds[k].max);
    out->min_mhz = read_mhz_at(out->min_path);
    out->max_mhz = read_mhz_at(out->max_path);
    out->top_mhz = top;
    out->driver = kinds[k].driver;
    out->known = out->min_mhz > 0 && out->max_mhz > 0;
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
