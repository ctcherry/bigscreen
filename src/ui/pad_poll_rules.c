/* When to update the pads; see pad_poll_rules.h. */
#include "ui/pad_poll_rules.h"

static double earliest(double a, double b) { return a < 0 ? b : b < 0 ? a : a < b ? a : b; }

/* No pad open that a poll already updates, and nothing to say a new one
 * arrived: only the backstop would find it. */
static bool backstop_needed(const bs_pad_poll_in *in) { return !in->hotplug_source && in->unwatched == 0; }

void bs_pad_poll_init(bs_pad_poll *p)
{
    p->next_poll_ms = -1;
    p->next_enum_ms = -1;
    for (int i = 0; i < BS_PAD_MAX_RECHECKS; i++)
        p->recheck_ms[i] = -1;
}

void bs_pad_poll_hotplug(bs_pad_poll *p, double now_ms, const double *delays, int count)
{
    for (int i = 0; i < BS_PAD_MAX_RECHECKS; i++)
        p->recheck_ms[i] = -1;
    for (int i = 0; i < count && i < BS_PAD_MAX_RECHECKS && delays[i] > 0; i++)
        p->recheck_ms[i] = now_ms + delays[i];
}

bool bs_pad_poll_pass(bs_pad_poll *p, const bs_pad_poll_in *in)
{
    if (!in->pads_on) {
        bs_pad_poll_init(p);
        return false;
    }
    double now = in->now_ms;
    bool update = in->drawing && in->open > 0;
    if (in->unwatched > 0) {
        if (p->next_poll_ms < 0 || now >= p->next_poll_ms) {
            update = true;
            p->next_poll_ms = now + BS_PAD_POLL_MS;
        }
    } else {
        p->next_poll_ms = -1;
    }
    for (int i = 0; i < BS_PAD_MAX_RECHECKS; i++)
        if (p->recheck_ms[i] >= 0 && now >= p->recheck_ms[i]) {
            update = true;
            p->recheck_ms[i] = -1;
        }
    if (!backstop_needed(in)) {
        p->next_enum_ms = -1;
    } else if (p->next_enum_ms >= 0 && now >= p->next_enum_ms) {
        update = true;
        p->next_enum_ms = now + BS_PAD_ENUM_POLL_MS;
    } else if (p->next_enum_ms < 0 || update) {
        /* Starting, or an update just found what there is: a full period
         * from now. */
        p->next_enum_ms = now + BS_PAD_ENUM_POLL_MS;
    }
    return update;
}

double bs_pad_poll_next_ms(const bs_pad_poll *p, const bs_pad_poll_in *in)
{
    if (!in->pads_on)
        return -1;
    double next = -1;
    if (in->unwatched > 0)
        next = p->next_poll_ms < 0 ? in->now_ms : p->next_poll_ms;
    if (backstop_needed(in))
        next = earliest(next, p->next_enum_ms < 0 ? in->now_ms + BS_PAD_ENUM_POLL_MS : p->next_enum_ms);
    for (int i = 0; i < BS_PAD_MAX_RECHECKS; i++)
        next = earliest(next, p->recheck_ms[i]);
    return next;
}

const bs_device_class bs_device_class_hid = {0x4D1E55B2u, 0xF16F, 0x11CF, {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};

static bool same_class(const bs_device_class *a, const bs_device_class *b)
{
    if (a->d1 != b->d1 || a->d2 != b->d2 || a->d3 != b->d3)
        return false;
    for (int i = 0; i < 8; i++)
        if (a->d4[i] != b->d4[i])
            return false;
    return true;
}

bool bs_pad_device_change_is_pad(bs_device_change change, bool is_interface, const bs_device_class *cls)
{
    if (change != BS_DEVICE_ARRIVED && change != BS_DEVICE_REMOVED)
        return false;
    return is_interface && cls && same_class(cls, &bs_device_class_hid);
}
