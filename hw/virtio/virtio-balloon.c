/*
 * Virtio Balloon Device
 *
 * Copyright IBM, Corp. 2008
 * Copyright (C) 2011 Red Hat, Inc.
 * Copyright (C) 2011 Amit Shah <amit.shah@redhat.com>
 *
 * Authors:
 *  Anthony Liguori   <aliguori@us.ibm.com>
 *
 * This work is licensed under the terms of the GNU GPL, version 2.  See
 * the COPYING file in the top-level directory.
 *
 */

#include "qemu/osdep.h"
#include "qemu/iov.h"
#include "qemu/timer.h"
#include "qemu-common.h"
#include "hw/virtio/virtio.h"
#include "hw/mem/pc-dimm.h"
#include "sysemu/balloon.h"
#include "hw/virtio/virtio-balloon.h"
#include "sysemu/kvm.h"
#include "exec/address-spaces.h"
#include "qapi/error.h"
#include "qapi/qapi-events-misc.h"
#include "qapi/visitor.h"
#include "trace.h"
#include "qemu/error-report.h"
#include "qemu/bitmap.h"
#include "sysemu/hvf.h"
#include "aemu/base/logging/CLog.h"

#include "hw/virtio/virtio-bus.h"
#include "hw/virtio/virtio-access.h"
#include "exec/cpu-common.h"

#define BALLOON_PAGE_SIZE  (1 << VIRTIO_BALLOON_PFN_SHIFT)
#define BALLOON_REPORT_LOG_INTERVAL_MS 5000

typedef struct PartiallyBalloonedPage {
    ram_addr_t base_gpa;
    unsigned long *bitmap;
} PartiallyBalloonedPage;

static void virtio_balloon_pbp_free(PartiallyBalloonedPage *pbp)
{
    if (!pbp) {
        return;
    }
    g_free(pbp->bitmap);
    g_free(pbp);
}

static PartiallyBalloonedPage *virtio_balloon_pbp_alloc(ram_addr_t base_gpa,
                                                        long subpages)
{
    PartiallyBalloonedPage *pbp = g_new0(PartiallyBalloonedPage, 1);

    pbp->base_gpa = base_gpa;
    pbp->bitmap = bitmap_new(subpages);

    return pbp;
}

static bool virtio_balloon_pbp_matches(PartiallyBalloonedPage *pbp,
                                       ram_addr_t base_gpa)
{
    return pbp->base_gpa == base_gpa;
}

static bool virtio_balloon_range_exceeds_ramblock(RAMBlock *rb,
                                                  ram_addr_t offset,
                                                  size_t size)
{
    ram_addr_t used_length = qemu_ram_get_used_length(rb);

    return size > used_length || offset > used_length - size;
}

static void balloon_inflate_page(MemoryRegion *mr, hwaddr mr_offset,
                                 PartiallyBalloonedPage **pbp)
{
    void *addr = memory_region_get_ram_ptr(mr) + mr_offset;
    ram_addr_t rb_offset, rb_aligned_offset, base_gpa;
    RAMBlock *rb;
    size_t rb_page_size;
    long subpages;
    static bool warned;

    rb = qemu_ram_block_from_host(addr, false, &rb_offset);
    if (!rb) {
        return;
    }

    rb_page_size = qemu_ram_pagesize(rb);
    if (rb_page_size == BALLOON_PAGE_SIZE) {
        ram_block_discard_range(rb, rb_offset, rb_page_size);
        return;
    }

    if (rb_page_size < BALLOON_PAGE_SIZE ||
        !QEMU_IS_ALIGNED(rb_page_size, BALLOON_PAGE_SIZE)) {
        return;
    }

    if (!warned) {
        warn_report("Balloon used with backing page size > 4KiB, "
                    "this may not be reliable");
        warned = true;
    }

    rb_aligned_offset = QEMU_ALIGN_DOWN(rb_offset, rb_page_size);
    subpages = rb_page_size / BALLOON_PAGE_SIZE;
    base_gpa = memory_region_get_ram_addr(mr) + mr_offset -
               (rb_offset - rb_aligned_offset);

    if (*pbp && !virtio_balloon_pbp_matches(*pbp, base_gpa)) {
        virtio_balloon_pbp_free(*pbp);
        *pbp = NULL;
    }

    if (!*pbp) {
        *pbp = virtio_balloon_pbp_alloc(base_gpa, subpages);
    }

    set_bit((rb_offset - rb_aligned_offset) / BALLOON_PAGE_SIZE,
            (*pbp)->bitmap);

    if (bitmap_full((*pbp)->bitmap, subpages)) {
        ram_block_discard_range(rb, rb_aligned_offset, rb_page_size);
        virtio_balloon_pbp_free(*pbp);
        *pbp = NULL;
    }
}

static void balloon_deflate_page(MemoryRegion *mr, hwaddr mr_offset)
{
    void *addr = memory_region_get_ram_ptr(mr) + mr_offset;

    if (!kvm_enabled() || kvm_has_sync_mmu()) {
        qemu_madvise(addr, BALLOON_PAGE_SIZE, QEMU_MADV_WILLNEED);
    }
}

/*
 * All stats up to VIRTIO_BALLOON_S_NR must have a non-NULL name because
 * these strings are used as QDict keys.
 */
static const char *balloon_stat_names[] = {
   [VIRTIO_BALLOON_S_SWAP_IN] = "stat-swap-in",
   [VIRTIO_BALLOON_S_SWAP_OUT] = "stat-swap-out",
   [VIRTIO_BALLOON_S_MAJFLT] = "stat-major-faults",
   [VIRTIO_BALLOON_S_MINFLT] = "stat-minor-faults",
   [VIRTIO_BALLOON_S_MEMFREE] = "stat-free-memory",
   [VIRTIO_BALLOON_S_MEMTOT] = "stat-total-memory",
   [VIRTIO_BALLOON_S_AVAIL] = "stat-available-memory",
   [VIRTIO_BALLOON_S_CACHES] = "stat-disk-caches",
   [VIRTIO_BALLOON_S_HTLB_PGALLOC] = "stat-htlb-pgalloc",
   [VIRTIO_BALLOON_S_HTLB_PGFAIL] = "stat-htlb-pgfail",
   [VIRTIO_BALLOON_S_OOM_KILL] = "stat-oom-kills",
   [VIRTIO_BALLOON_S_ALLOC_STALL] = "stat-alloc-stalls",
   [VIRTIO_BALLOON_S_ASYNC_SCAN] = "stat-async-scans",
   [VIRTIO_BALLOON_S_DIRECT_SCAN] = "stat-direct-scans",
   [VIRTIO_BALLOON_S_ASYNC_RECLAIM] = "stat-async-reclaims",
   [VIRTIO_BALLOON_S_DIRECT_RECLAIM] = "stat-direct-reclaims",
};
G_STATIC_ASSERT(G_N_ELEMENTS(balloon_stat_names) == VIRTIO_BALLOON_S_NR);

/*
 * reset_stats - Mark all items in the stats array as unset
 *
 * This function needs to be called at device initialization and before
 * updating to a set of newly-generated stats.  This will ensure that no
 * stale values stick around in case the guest reports a subset of the supported
 * statistics.
 */
static inline void reset_stats(VirtIOBalloon *dev)
{
    int i;
    for (i = 0; i < VIRTIO_BALLOON_S_NR; dev->stats[i++] = -1);
}

static bool balloon_stats_supported(const VirtIOBalloon *s)
{
    VirtIODevice *vdev = VIRTIO_DEVICE(s);
    return virtio_vdev_has_feature(vdev, VIRTIO_BALLOON_F_STATS_VQ);
}

static bool balloon_stats_enabled(const VirtIOBalloon *s)
{
    return s->stats_poll_interval > 0;
}

static void balloon_stats_destroy_timer(VirtIOBalloon *s)
{
    if (balloon_stats_enabled(s)) {
        timer_del(s->stats_timer);
        timer_free(s->stats_timer);
        s->stats_timer = NULL;
        s->stats_poll_interval = 0;
    }
}

static void balloon_stats_change_timer(VirtIOBalloon *s, int64_t secs)
{
    timer_mod(s->stats_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + secs * 1000);
}

static void balloon_stats_poll_cb(void *opaque)
{
    VirtIOBalloon *s = opaque;
    VirtIODevice *vdev = VIRTIO_DEVICE(s);

    if (s->stats_vq_elem == NULL || !balloon_stats_supported(s)) {
        /* re-schedule */
        balloon_stats_change_timer(s, s->stats_poll_interval);
        return;
    }

    virtqueue_push(s->svq, s->stats_vq_elem, 0);
    virtio_notify(vdev, s->svq);
    g_free(s->stats_vq_elem);
    s->stats_vq_elem = NULL;
}

static void balloon_stats_get_all(Object *obj, Visitor *v, const char *name,
                                  void *opaque, Error **errp)
{
    Error *err = NULL;
    VirtIOBalloon *s = opaque;
    int i;

    visit_start_struct(v, name, NULL, 0, &err);
    if (err) {
        goto out;
    }
    visit_type_int(v, "last-update", &s->stats_last_update, &err);
    if (err) {
        goto out_end;
    }

    visit_start_struct(v, "stats", NULL, 0, &err);
    if (err) {
        goto out_end;
    }
    for (i = 0; i < VIRTIO_BALLOON_S_NR; i++) {
        visit_type_uint64(v, balloon_stat_names[i], &s->stats[i], &err);
        if (err) {
            goto out_nested;
        }
    }
    visit_check_struct(v, &err);
out_nested:
    visit_end_struct(v, NULL);

    if (!err) {
        visit_check_struct(v, &err);
    }
out_end:
    visit_end_struct(v, NULL);
out:
    error_propagate(errp, err);
}

static void balloon_stats_get_poll_interval(Object *obj, Visitor *v,
                                            const char *name, void *opaque,
                                            Error **errp)
{
    VirtIOBalloon *s = opaque;
    visit_type_int(v, name, &s->stats_poll_interval, errp);
}

static void balloon_stats_set_poll_interval(Object *obj, Visitor *v,
                                            const char *name, void *opaque,
                                            Error **errp)
{
    VirtIOBalloon *s = opaque;
    Error *local_err = NULL;
    int64_t value;

    visit_type_int(v, name, &value, &local_err);
    if (local_err) {
        error_propagate(errp, local_err);
        return;
    }

    if (value < 0) {
        error_setg(errp, "timer value must be greater than zero");
        return;
    }

    if (value > UINT32_MAX) {
        error_setg(errp, "timer value is too big");
        return;
    }

    if (value == s->stats_poll_interval) {
        return;
    }

    if (value == 0) {
        /* timer=0 disables the timer */
        balloon_stats_destroy_timer(s);
        return;
    }

    if (balloon_stats_enabled(s)) {
        /* timer interval change */
        s->stats_poll_interval = value;
        balloon_stats_change_timer(s, value);
        return;
    }

    /* create a new timer */
    g_assert(s->stats_timer == NULL);
    s->stats_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL, balloon_stats_poll_cb, s);
    s->stats_poll_interval = value;
    balloon_stats_change_timer(s, 0);
}

static void virtio_balloon_handle_output(VirtIODevice *vdev, VirtQueue *vq)
{
    VirtIOBalloon *s = VIRTIO_BALLOON(vdev);
    PartiallyBalloonedPage *pbp = NULL;
    VirtQueueElement *elem;
    MemoryRegionSection section;

    for (;;) {
        size_t offset = 0;
        uint32_t pfn;
        elem = virtqueue_pop(vq, sizeof(VirtQueueElement));
        if (!elem) {
            break;
        }

        while (iov_to_buf(elem->out_sg, elem->out_num, offset, &pfn, 4) == 4) {
            hwaddr pa;
            hwaddr addr;
            int p = virtio_ldl_p(vdev, &pfn);

            pa = (hwaddr) p << VIRTIO_BALLOON_PFN_SHIFT;
            offset += 4;

            section = memory_region_find(get_system_memory(), pa,
                                         BALLOON_PAGE_SIZE);
            if (!section.mr) {
                trace_virtio_balloon_bad_addr(pa);
                continue;
            }
            if (!memory_region_is_ram(section.mr) ||
                memory_region_is_rom(section.mr) ||
                memory_region_is_romd(section.mr)) {
                trace_virtio_balloon_bad_addr(pa);
                memory_region_unref(section.mr);
                continue;
            }

            trace_virtio_balloon_handle_output(memory_region_name(section.mr),
                                               pa);
            /* Using memory_region_get_ram_ptr is bending the rules a bit, but
               should be OK because we only want a single page.  */
            addr = section.offset_within_region;
            if (!qemu_balloon_is_inhibited()) {
                if (vq == s->ivq) {
                    balloon_inflate_page(section.mr, addr, &pbp);
                } else if (vq == s->dvq) {
                    balloon_deflate_page(section.mr, addr);
                } else {
                    g_assert_not_reached();
                }
            }
            memory_region_unref(section.mr);
        }

        virtqueue_push(vq, elem, 0);
        virtio_notify(vdev, vq);
        g_free(elem);
    }

    virtio_balloon_pbp_free(pbp);
}

static void virtio_balloon_receive_stats(VirtIODevice *vdev, VirtQueue *vq)
{
    VirtIOBalloon *s = VIRTIO_BALLOON(vdev);
    VirtQueueElement *elem;
    VirtIOBalloonStat stat;
    size_t offset = 0;
    qemu_timeval tv;

    elem = virtqueue_pop(vq, sizeof(VirtQueueElement));
    if (!elem) {
        goto out;
    }

    if (s->stats_vq_elem != NULL) {
        /* This should never happen if the driver follows the spec. */
        virtqueue_push(vq, s->stats_vq_elem, 0);
        virtio_notify(vdev, vq);
        g_free(s->stats_vq_elem);
    }

    s->stats_vq_elem = elem;

    /* Initialize the stats to get rid of any stale values.  This is only
     * needed to handle the case where a guest supports fewer stats than it
     * used to (ie. it has booted into an old kernel).
     */
    reset_stats(s);

    while (iov_to_buf(elem->out_sg, elem->out_num, offset, &stat, sizeof(stat))
           == sizeof(stat)) {
        uint16_t tag = virtio_tswap16(vdev, stat.tag);
        uint64_t val = virtio_tswap64(vdev, stat.val);

        offset += sizeof(stat);
        if (tag < VIRTIO_BALLOON_S_NR)
            s->stats[tag] = val;
    }
    s->stats_vq_offset = offset;

    if (qemu_gettimeofday(&tv) < 0) {
        warn_report("%s: failed to get time of day", __func__);
        goto out;
    }

    s->stats_last_update = tv.tv_sec;

out:
    if (balloon_stats_enabled(s)) {
        balloon_stats_change_timer(s, s->stats_poll_interval);
    }
}

static bool virtio_balloon_page_poison_supported(void *opaque)
{
    VirtIOBalloon *s = opaque;
    VirtIODevice *vdev = VIRTIO_DEVICE(s);

    return virtio_vdev_has_feature(vdev, VIRTIO_BALLOON_F_PAGE_POISON);
}

static uint64_t virtio_balloon_reported_bytes(const VirtQueueElement *elem)
{
    uint64_t total = 0;
    unsigned int i;

    for (i = 0; i < elem->in_num; i++) {
        total += elem->in_sg[i].iov_len;
    }

    return total;
}

static uint64_t virtio_balloon_bytes_to_mb_x100(uint64_t bytes)
{
    return (bytes * 100) >> 20;
}

#define VIRTIO_BALLOON_LOG_ENV "AEMU_BALLOON_LOG"

static bool virtio_balloon_env_enabled(const char *name)
{
    const char *value = getenv(name);

    if (!value || !value[0]) {
        return false;
    }
    return !g_ascii_strcasecmp(value, "1") ||
        !g_ascii_strcasecmp(value, "true") ||
        !g_ascii_strcasecmp(value, "yes") ||
        !g_ascii_strcasecmp(value, "on");
}

static bool virtio_balloon_log_enabled(void)
{
    static int enabled = -1;

    if (enabled < 0) {
        enabled = virtio_balloon_env_enabled(VIRTIO_BALLOON_LOG_ENV);
    }
    return enabled;
}

static void virtio_balloon_log(const char *fmt, ...) GCC_FMT_ATTR(1, 2);

static void virtio_balloon_log(const char *fmt, ...)
{
    va_list ap;
    char *message;

    if (!virtio_balloon_log_enabled()) {
        return;
    }

    va_start(ap, fmt);
    message = g_strdup_vprintf(fmt, ap);
    va_end(ap);

    dinfo("%s", message);
    g_free(message);
}

#define VIRTIO_BALLOON_MB_ARGS(mb_x100) \
    (mb_x100) / 100, (mb_x100) % 100

typedef struct VirtIOBalloonReportStats {
    unsigned int in_num;
    uint64_t reported_bytes;
    uint64_t madvise_ok_bytes;
    uint64_t madvise_fail_bytes;
    uint64_t bad_addr_bytes;
    uint64_t unaligned_bytes;
    uint64_t skipped_bytes;
    uint64_t hvf_reclaim_bytes;
} VirtIOBalloonReportStats;

static void virtio_balloon_maybe_log_report_summary(
    VirtIOBalloon *s,
    const VirtIOBalloonReportStats *stats)
{
    int64_t now_ms = qemu_clock_get_ms(QEMU_CLOCK_REALTIME);
    uint64_t accounted_bytes;
    uint64_t missing_bytes;
    uint64_t over_accounted_bytes;
    uint64_t reported_mb_x100;
    uint64_t accounted_mb_x100;
    uint64_t missing_mb_x100;
    uint64_t over_accounted_mb_x100;
    uint64_t madvise_ok_mb_x100;
    uint64_t madvise_fail_mb_x100;
    uint64_t bad_addr_mb_x100;
    uint64_t unaligned_mb_x100;
    uint64_t skipped_mb_x100;
    uint64_t hvf_reclaim_mb_x100;
    bool report_anomaly;

    if (!s->report_log_last_ms) {
        s->report_log_last_ms = now_ms;
    }

    s->report_log_count++;
    s->report_log_in_num += stats->in_num;
    s->report_log_reported_bytes += stats->reported_bytes;
    s->report_log_madvise_ok_bytes += stats->madvise_ok_bytes;
    s->report_log_madvise_fail_bytes += stats->madvise_fail_bytes;
    s->report_log_bad_addr_bytes += stats->bad_addr_bytes;
    s->report_log_unaligned_bytes += stats->unaligned_bytes;
    s->report_log_skipped_bytes += stats->skipped_bytes;
    s->report_log_hvf_reclaim_bytes += stats->hvf_reclaim_bytes;

    if (now_ms - s->report_log_last_ms < BALLOON_REPORT_LOG_INTERVAL_MS) {
        return;
    }

    accounted_bytes = s->report_log_madvise_ok_bytes +
        s->report_log_madvise_fail_bytes +
        s->report_log_bad_addr_bytes +
        s->report_log_unaligned_bytes +
        s->report_log_skipped_bytes;
    missing_bytes = s->report_log_reported_bytes > accounted_bytes ?
        s->report_log_reported_bytes - accounted_bytes : 0;
    over_accounted_bytes = accounted_bytes > s->report_log_reported_bytes ?
        accounted_bytes - s->report_log_reported_bytes : 0;
    report_anomaly = missing_bytes || over_accounted_bytes ||
        s->report_log_madvise_fail_bytes ||
        s->report_log_bad_addr_bytes ||
        s->report_log_unaligned_bytes ||
        s->report_log_skipped_bytes;

    reported_mb_x100 =
        virtio_balloon_bytes_to_mb_x100(s->report_log_reported_bytes);
    accounted_mb_x100 = virtio_balloon_bytes_to_mb_x100(accounted_bytes);
    missing_mb_x100 = virtio_balloon_bytes_to_mb_x100(missing_bytes);
    over_accounted_mb_x100 =
        virtio_balloon_bytes_to_mb_x100(over_accounted_bytes);
    madvise_ok_mb_x100 =
        virtio_balloon_bytes_to_mb_x100(s->report_log_madvise_ok_bytes);
    madvise_fail_mb_x100 =
        virtio_balloon_bytes_to_mb_x100(s->report_log_madvise_fail_bytes);
    bad_addr_mb_x100 =
        virtio_balloon_bytes_to_mb_x100(s->report_log_bad_addr_bytes);
    unaligned_mb_x100 =
        virtio_balloon_bytes_to_mb_x100(s->report_log_unaligned_bytes);
    skipped_mb_x100 =
        virtio_balloon_bytes_to_mb_x100(s->report_log_skipped_bytes);
    hvf_reclaim_mb_x100 =
        virtio_balloon_bytes_to_mb_x100(s->report_log_hvf_reclaim_bytes);

    virtio_balloon_log("virtio-balloon report summary: reports=%" PRIu64
                       " in_num=%" PRIu64 " reported_mb=%" PRIu64 ".%02" PRIu64
                       " madvise_ok_mb=%" PRIu64 ".%02" PRIu64
                       " hvf_reclaim_mb=%" PRIu64 ".%02" PRIu64,
                       s->report_log_count, s->report_log_in_num,
                       VIRTIO_BALLOON_MB_ARGS(reported_mb_x100),
                       VIRTIO_BALLOON_MB_ARGS(madvise_ok_mb_x100),
                       VIRTIO_BALLOON_MB_ARGS(hvf_reclaim_mb_x100));
    if (report_anomaly) {
        virtio_balloon_log("virtio-balloon report anomaly:"
                           " accounted_mb=%" PRIu64 ".%02" PRIu64
                           " missing_mb=%" PRIu64 ".%02" PRIu64
                           " over_accounted_mb=%" PRIu64 ".%02" PRIu64
                           " madvise_fail_mb=%" PRIu64 ".%02" PRIu64
                           " bad_addr_mb=%" PRIu64 ".%02" PRIu64
                           " unaligned_mb=%" PRIu64 ".%02" PRIu64
                           " skipped_mb=%" PRIu64 ".%02" PRIu64,
                           VIRTIO_BALLOON_MB_ARGS(accounted_mb_x100),
                           VIRTIO_BALLOON_MB_ARGS(missing_mb_x100),
                           VIRTIO_BALLOON_MB_ARGS(over_accounted_mb_x100),
                           VIRTIO_BALLOON_MB_ARGS(madvise_fail_mb_x100),
                           VIRTIO_BALLOON_MB_ARGS(bad_addr_mb_x100),
                           VIRTIO_BALLOON_MB_ARGS(unaligned_mb_x100),
                           VIRTIO_BALLOON_MB_ARGS(skipped_mb_x100));
    }

    s->report_log_last_ms = now_ms;
    s->report_log_count = 0;
    s->report_log_in_num = 0;
    s->report_log_reported_bytes = 0;
    s->report_log_madvise_ok_bytes = 0;
    s->report_log_madvise_fail_bytes = 0;
    s->report_log_bad_addr_bytes = 0;
    s->report_log_unaligned_bytes = 0;
    s->report_log_skipped_bytes = 0;
    s->report_log_hvf_reclaim_bytes = 0;
}

static void virtio_balloon_handle_report(VirtIODevice *vdev, VirtQueue *vq)
{
    VirtIOBalloon *s = VIRTIO_BALLOON(vdev);
    VirtQueueElement *elem;

    while ((elem = virtqueue_pop(vq, sizeof(VirtQueueElement)))) {
        unsigned int i;
        bool inhibited = qemu_balloon_is_inhibited();
        VirtIOBalloonReportStats stats = {
            .in_num = elem->in_num,
            .reported_bytes = virtio_balloon_reported_bytes(elem),
        };

        trace_virtio_balloon_report_elem(elem->in_num);
        // virtio_balloon_log("virtio-balloon report: in_num=%u reported=0x%" PRIx64
        //                    " reported_mb=%" PRIu64 ".%02" PRIu64,
        //                    elem->in_num, stats.reported_bytes,
        //                    virtio_balloon_bytes_to_mb_x100(stats.reported_bytes) / 100,
        //                    virtio_balloon_bytes_to_mb_x100(stats.reported_bytes) % 100);

        /*
         * Discarding zeroes the backing page on next touch. Keep poisoned
         * guest pages intact unless the guest reports a zero poison value.
         */
        if (inhibited || s->poison_val) {
            trace_virtio_balloon_report_skip(inhibited, s->poison_val);
            stats.skipped_bytes = stats.reported_bytes;
            virtio_balloon_maybe_log_report_summary(s, &stats);
            goto skip_element;
        }

        for (i = 0; i < elem->in_num; i++) {
            void *addr = elem->in_sg[i].iov_base;
            size_t size = elem->in_sg[i].iov_len;
            ram_addr_t ram_offset;
            RAMBlock *rb;
            int ret;
            uint64_t page_size;
            bool hvf_reclaimed = false;

            rb = qemu_ram_block_from_host(addr, false, &ram_offset);
            if (!rb) {
                trace_virtio_balloon_bad_addr(elem->in_addr[i]);
                stats.bad_addr_bytes += size;
                continue;
            }

            page_size = qemu_ram_pagesize(rb);
            if (!QEMU_IS_ALIGNED(ram_offset | size, page_size) ||
                virtio_balloon_range_exceeds_ramblock(rb, ram_offset, size)) {
                trace_virtio_balloon_report_unaligned(qemu_ram_get_idstr(rb), ram_offset,
                                                      size,
                                                      page_size);
                stats.unaligned_bytes += size;
                continue;
            }

            /* mincore() does not reflect residency held only by the HVF map. */
            if (hvf_reclaim_guest_pages(addr, elem->in_addr[i], size)) {
                hvf_reclaimed = true;
                stats.hvf_reclaim_bytes += size;
            }
            ret = ram_block_discard_range(rb, ram_offset, size);
            trace_virtio_balloon_report_discard(qemu_ram_get_idstr(rb), ram_offset, size,
                                                ret);
            if (ret == 0) {
                stats.madvise_ok_bytes += size;
            } else {
                if (hvf_reclaimed) {
                    (void)hvf_restore_reclaimed_guest_page(elem->in_addr[i]);
                }
                stats.madvise_fail_bytes += size;
            }
            /*
             * Keep per-range flow available for local debugging, but avoid
             * spamming qemu.log during normal FPR runs.
             */
            /*
             * virtio_balloon_log("virtio-balloon report discard: rb=%s offset=0x%" PRIx64
             *                    " size=0x%zx ret=%d",
             *                    qemu_ram_get_idstr(rb), ram_offset, size, ret);
             */
        }

        virtio_balloon_maybe_log_report_summary(s, &stats);

skip_element:
        virtqueue_push(vq, elem, 0);
        virtio_notify(vdev, vq);
        g_free(elem);
    }
}

static void virtio_balloon_get_config(VirtIODevice *vdev, uint8_t *config_data)
{
    VirtIOBalloon *dev = VIRTIO_BALLOON(vdev);
    struct virtio_balloon_config config = {};

    config.num_pages = cpu_to_le32(dev->num_pages);
    config.actual = cpu_to_le32(dev->actual);
    config.poison_val = cpu_to_le32(dev->poison_val);

    trace_virtio_balloon_get_config(config.num_pages, config.actual);
    memcpy(config_data, &config, sizeof(struct virtio_balloon_config));
}

static int build_dimm_list(Object *obj, void *opaque)
{
    GSList **list = opaque;

    if (object_dynamic_cast(obj, TYPE_PC_DIMM)) {
        DeviceState *dev = DEVICE(obj);
        if (dev->realized) { /* only realized DIMMs matter */
            *list = g_slist_prepend(*list, dev);
        }
    }

    object_child_foreach(obj, build_dimm_list, opaque);
    return 0;
}

static ram_addr_t get_current_ram_size(void)
{
    GSList *list = NULL, *item;
    ram_addr_t size = ram_size;

    build_dimm_list(qdev_get_machine(), &list);
    for (item = list; item; item = g_slist_next(item)) {
        Object *obj = OBJECT(item->data);
        if (!strcmp(object_get_typename(obj), TYPE_PC_DIMM)) {
            size += object_property_get_int(obj, PC_DIMM_SIZE_PROP,
                                            &error_abort);
        }
    }
    g_slist_free(list);

    return size;
}

static void virtio_balloon_set_config(VirtIODevice *vdev,
                                      const uint8_t *config_data)
{
    VirtIOBalloon *dev = VIRTIO_BALLOON(vdev);
    struct virtio_balloon_config config;
    uint32_t oldactual = dev->actual;
    ram_addr_t vm_ram_size = get_current_ram_size();

    memcpy(&config, config_data, sizeof(struct virtio_balloon_config));
    dev->actual = le32_to_cpu(config.actual);
    if (dev->actual != oldactual) {
        qapi_event_send_balloon_change(vm_ram_size -
                        ((ram_addr_t) dev->actual << VIRTIO_BALLOON_PFN_SHIFT),
                        &error_abort);
    }
    dev->poison_val = 0;
    if (virtio_balloon_page_poison_supported(dev)) {
        dev->poison_val = le32_to_cpu(config.poison_val);
    }
    trace_virtio_balloon_set_config(dev->actual, oldactual);
}

static uint64_t virtio_balloon_get_features(VirtIODevice *vdev, uint64_t f,
                                            Error **errp)
{
    VirtIOBalloon *dev = VIRTIO_BALLOON(vdev);
    f |= dev->host_features;
    virtio_add_feature(&f, VIRTIO_BALLOON_F_STATS_VQ);
    return f;
}

static void virtio_balloon_stat(void *opaque, BalloonInfo *info)
{
    VirtIOBalloon *dev = opaque;
    info->actual = get_current_ram_size() - ((uint64_t) dev->actual <<
                                             VIRTIO_BALLOON_PFN_SHIFT);
}

static void virtio_balloon_to_target(void *opaque, ram_addr_t target)
{
    VirtIOBalloon *dev = VIRTIO_BALLOON(opaque);
    VirtIODevice *vdev = VIRTIO_DEVICE(dev);
    ram_addr_t vm_ram_size = get_current_ram_size();

    if (target > vm_ram_size) {
        target = vm_ram_size;
    }
    if (target) {
        dev->num_pages = (vm_ram_size - target) >> VIRTIO_BALLOON_PFN_SHIFT;
        virtio_notify_config(vdev);
    }
    trace_virtio_balloon_to_target(target, dev->num_pages);
}

static int virtio_balloon_post_load_device(void *opaque, int version_id)
{
    VirtIOBalloon *s = VIRTIO_BALLOON(opaque);

    if (balloon_stats_enabled(s)) {
        balloon_stats_change_timer(s, s->stats_poll_interval);
    }
    return 0;
}

static const VMStateDescription vmstate_virtio_balloon_page_poison = {
    .name = "virtio-balloon-device/page-poison",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = virtio_balloon_page_poison_supported,
    .fields = (VMStateField[]) {
        VMSTATE_UINT32(poison_val, VirtIOBalloon),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_virtio_balloon_device = {
    .name = "virtio-balloon-device",
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = virtio_balloon_post_load_device,
    .fields = (VMStateField[]) {
        VMSTATE_UINT32(num_pages, VirtIOBalloon),
        VMSTATE_UINT32(actual, VirtIOBalloon),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * []) {
        &vmstate_virtio_balloon_page_poison,
        NULL
    }
};

static void virtio_balloon_device_realize(DeviceState *dev, Error **errp)
{
    VirtIODevice *vdev = VIRTIO_DEVICE(dev);
    VirtIOBalloon *s = VIRTIO_BALLOON(dev);
    int ret;

    virtio_init(vdev, "virtio-balloon", VIRTIO_ID_BALLOON,
                sizeof(struct virtio_balloon_config));

    ret = qemu_add_balloon_handler(virtio_balloon_to_target,
                                   virtio_balloon_stat, s);

    if (ret < 0) {
        error_setg(errp, "Only one balloon device is supported");
        virtio_cleanup(vdev);
        return;
    }

    s->ivq = virtio_add_queue(vdev, 128, virtio_balloon_handle_output);
    s->dvq = virtio_add_queue(vdev, 128, virtio_balloon_handle_output);
    s->svq = virtio_add_queue(vdev, 128, virtio_balloon_receive_stats);
    if (virtio_has_feature(s->host_features, VIRTIO_BALLOON_F_REPORTING)) {
        s->reporting_vq = virtio_add_queue(vdev, 32,
                                           virtio_balloon_handle_report);
    }

    reset_stats(s);
}

static void virtio_balloon_device_unrealize(DeviceState *dev, Error **errp)
{
    VirtIODevice *vdev = VIRTIO_DEVICE(dev);
    VirtIOBalloon *s = VIRTIO_BALLOON(dev);

    balloon_stats_destroy_timer(s);
    qemu_remove_balloon_handler(s);
    virtio_cleanup(vdev);
}

static void virtio_balloon_device_reset(VirtIODevice *vdev)
{
    VirtIOBalloon *s = VIRTIO_BALLOON(vdev);

    if (s->stats_vq_elem != NULL) {
        virtqueue_unpop(s->svq, s->stats_vq_elem, 0);
        g_free(s->stats_vq_elem);
        s->stats_vq_elem = NULL;
    }
    s->poison_val = 0;
    s->report_log_last_ms = 0;
    s->report_log_count = 0;
    s->report_log_in_num = 0;
    s->report_log_reported_bytes = 0;
    s->report_log_madvise_ok_bytes = 0;
    s->report_log_madvise_fail_bytes = 0;
    s->report_log_bad_addr_bytes = 0;
    s->report_log_unaligned_bytes = 0;
    s->report_log_skipped_bytes = 0;
    s->report_log_hvf_reclaim_bytes = 0;
}

static void virtio_balloon_set_status(VirtIODevice *vdev, uint8_t status)
{
    VirtIOBalloon *s = VIRTIO_BALLOON(vdev);

    if (!s->stats_vq_elem && vdev->vm_running &&
        (status & VIRTIO_CONFIG_S_DRIVER_OK) && virtqueue_rewind(s->svq, 1)) {
        /* poll stats queue for the element we have discarded when the VM
         * was stopped */
        virtio_balloon_receive_stats(vdev, s->svq);
    }
}

static void virtio_balloon_instance_init(Object *obj)
{
    VirtIOBalloon *s = VIRTIO_BALLOON(obj);

    object_property_add(obj, "guest-stats", "guest statistics",
                        balloon_stats_get_all, NULL, NULL, s, NULL);

    object_property_add(obj, "guest-stats-polling-interval", "int",
                        balloon_stats_get_poll_interval,
                        balloon_stats_set_poll_interval,
                        NULL, s, NULL);
}

static const VMStateDescription vmstate_virtio_balloon = {
    .name = "virtio-balloon",
    .minimum_version_id = 1,
    .version_id = 1,
    .fields = (VMStateField[]) {
        VMSTATE_VIRTIO_DEVICE,
        VMSTATE_END_OF_LIST()
    },
};

static Property virtio_balloon_properties[] = {
    DEFINE_PROP_BIT("deflate-on-oom", VirtIOBalloon, host_features,
                    VIRTIO_BALLOON_F_DEFLATE_ON_OOM, false),
    DEFINE_PROP_BIT("page-poison", VirtIOBalloon, host_features,
                    VIRTIO_BALLOON_F_PAGE_POISON, false),
    DEFINE_PROP_BIT("free-page-reporting", VirtIOBalloon, host_features,
                    VIRTIO_BALLOON_F_REPORTING, false),
    DEFINE_PROP_END_OF_LIST(),
};

static void virtio_balloon_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    VirtioDeviceClass *vdc = VIRTIO_DEVICE_CLASS(klass);

    dc->props = virtio_balloon_properties;
    dc->vmsd = &vmstate_virtio_balloon;
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
    vdc->realize = virtio_balloon_device_realize;
    vdc->unrealize = virtio_balloon_device_unrealize;
    vdc->reset = virtio_balloon_device_reset;
    vdc->get_config = virtio_balloon_get_config;
    vdc->set_config = virtio_balloon_set_config;
    vdc->get_features = virtio_balloon_get_features;
    vdc->set_status = virtio_balloon_set_status;
    vdc->vmsd = &vmstate_virtio_balloon_device;
}

static const TypeInfo virtio_balloon_info = {
    .name = TYPE_VIRTIO_BALLOON,
    .parent = TYPE_VIRTIO_DEVICE,
    .instance_size = sizeof(VirtIOBalloon),
    .instance_init = virtio_balloon_instance_init,
    .class_init = virtio_balloon_class_init,
};

static void virtio_register_types(void)
{
    type_register_static(&virtio_balloon_info);
}

type_init(virtio_register_types)
