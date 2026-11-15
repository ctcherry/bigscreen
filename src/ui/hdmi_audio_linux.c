/* The HDMI audio line's readings on Linux; see hdmi_audio.h. ALSA's
 * /proc/asound/card<N>/pcm<D>p/{info,sub0/status,sub0/hw_params} (mode
 * 0444), and the PCM's 'Playback Channel Map' control read from
 * /dev/snd/controlC<N> with one ioctl, as amixer's cget does, without
 * libasound. The Flatpak sandbox sees both (--socket=pulseaudio binds
 * /dev/snd). */
#include "ui/hdmi_audio.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sound/asound.h>
#include <unistd.h>

#include "ui/hdmi_eld.h"

_Static_assert(SNDRV_CHMAP_FL == 3 && SNDRV_CHMAP_LFE == 8 && SNDRV_CHMAP_SR == 10 && SNDRV_CHMAP_LAST == 36,
               "hdmi_audio.c's channel names follow the kernel's SNDRV_CHMAP_* order");

#define MAX_CARDS 8

static bool elds(void *ctx, char *out, size_t size)
{
    (void)ctx;
    return bs_hdmi_eld_describe(out, size);
}

static int by_card_then_device(const void *a, const void *b)
{
    const int *x = a, *y = b;
    return x[0] != y[0] ? (x[0] > y[0]) - (x[0] < y[0]) : (x[1] > y[1]) - (x[1] < y[1]);
}

static size_t pcms(void *ctx, int *cards, int *devices, size_t max)
{
    (void)ctx;
    int found[64][2];
    size_t n = 0;
    for (int card = 0; card < MAX_CARDS; card++) {
        char path[64];
        snprintf(path, sizeof path, "/proc/asound/card%d", card);
        DIR *dir = opendir(path);
        if (!dir)
            continue;
        struct dirent *e;
        while ((e = readdir(dir)) != NULL && n < sizeof found / sizeof found[0]) {
            int device;
            char p, end;
            if (sscanf(e->d_name, "pcm%d%c%c", &device, &p, &end) == 2 && p == 'p' && device >= 0) {
                found[n][0] = card;
                found[n][1] = device;
                n++;
            }
        }
        closedir(dir);
    }
    qsort(found, n, sizeof found[0], by_card_then_device);
    if (n > max)
        n = max;
    for (size_t i = 0; i < n; i++) {
        cards[i] = found[i][0];
        devices[i] = found[i][1];
    }
    return n;
}

static bool pcm_file(void *ctx, int card, int device, const char *name, char *buf, size_t size)
{
    (void)ctx;
    char path[128];
    snprintf(path, sizeof path, "/proc/asound/card%d/pcm%dp/%s", card, device, name);
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    size_t n = fread(buf, 1, size - 1, f);
    fclose(f);
    buf[n] = '\0';
    return n > 0;
}

static int chmap(void *ctx, int card, int device, long *map, size_t max)
{
    (void)ctx;
    char path[64];
    snprintf(path, sizeof path, "/dev/snd/controlC%d", card);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -errno;
    struct snd_ctl_elem_id id = {.iface = SNDRV_CTL_ELEM_IFACE_PCM, .device = (unsigned)device};
    snprintf((char *)id.name, sizeof id.name, "Playback Channel Map");
    struct snd_ctl_elem_info info = {.id = id};
    int rc = 0;
    if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) {
        rc = -errno;
    } else if (info.type != SNDRV_CTL_ELEM_TYPE_INTEGER) {
        rc = -EINVAL;
    } else {
        struct snd_ctl_elem_value *v = calloc(1, sizeof *v);
        if (!v) {
            rc = -ENOMEM;
        } else {
            v->id = id;
            if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_READ, v) < 0) {
                rc = -errno;
            } else {
                size_t n = info.count;
                size_t cap = sizeof v->value.integer.value / sizeof v->value.integer.value[0];
                if (n > cap)
                    n = cap;
                if (n > max)
                    n = max;
                for (size_t i = 0; i < n; i++)
                    map[i] = v->value.integer.value[i];
                rc = (int)n;
            }
            free(v);
        }
    }
    close(fd);
    return rc;
}

static const bs_hdmi_audio_reader reader = {
    .elds = elds,
    .pcms = pcms,
    .pcm_file = pcm_file,
    .chmap = chmap,
};

const bs_hdmi_audio_reader *bs_hdmi_audio_os_reader(void) { return &reader; }
