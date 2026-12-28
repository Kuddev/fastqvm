/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Standalone QHT reset test. Link with qemuutil, with assertions enabled. */
#include "qemu/osdep.h"
#include "qemu/qht.h"
#include "qemu/rcu.h"

typedef struct ResetTest {
    struct qht ht;
    QemuEvent entered;
    QemuEvent resume;
    int keys[17]; /* Force multiple overflow buckets even on 32-bit hosts. */
} ResetTest;

static bool same_key(const void *a, const void *b)
{
    return a == b;
}

static bool pause_lookup(const void *obj, const void *opaque)
{
    ResetTest *t = (ResetTest *)opaque;

    if (obj == &t->keys[0]) {
        qemu_event_set(&t->entered);
        qemu_event_wait(&t->resume);
    }
    return obj == &t->keys[ARRAY_SIZE(t->keys) - 1];
}

static void *reader(void *opaque)
{
    ResetTest *t = opaque;
    int *last = &t->keys[ARRAY_SIZE(t->keys) - 1];
    void *p;

    rcu_register_thread();
    rcu_read_lock();
    p = qht_lookup_custom(&t->ht, t, 0, pause_lookup);
    /* Only the overlapping lookup may see the old entry. */
    g_assert(p == NULL || p == last);
    g_assert_null(qht_lookup(&t->ht, last, 0));
    rcu_read_unlock();
    rcu_unregister_thread();
    return NULL;
}

static void check_reset(size_t from, size_t to, bool resized)
{
    ResetTest t = { 0 };
    QemuThread thread;
    struct qht_stats stats;

    qemu_event_init(&t.entered, false);
    qemu_event_init(&t.resume, false);
    qht_init(&t.ht, same_key, from, 0);
    for (size_t i = 0; i < ARRAY_SIZE(t.keys); i++) {
        g_assert_true(qht_insert(&t.ht, &t.keys[i], 0, NULL));
    }
    qemu_thread_create(&thread, "qht-reader", reader, &t, QEMU_THREAD_JOINABLE);
    qemu_event_wait(&t.entered);
    g_assert_cmpint(qht_reset_size(&t.ht, to), ==, resized);
    qemu_event_set(&t.resume);
    qemu_thread_join(&thread);

    qht_statistics_init(&t.ht, &stats);
    g_assert_cmpuint(stats.entries, ==, 0);
    qht_statistics_destroy(&stats);
    g_assert_false(qht_resize(&t.ht, to));
    g_assert_true(qht_insert(&t.ht, &t.keys[0], 0, NULL));
    g_assert_true(qht_resize(&t.ht, to * 2));
    rcu_read_lock();
    g_assert_true(qht_lookup(&t.ht, &t.keys[0], 0) == &t.keys[0]);
    rcu_read_unlock();
    qht_destroy(&t.ht);
    qemu_event_destroy(&t.resume);
    qemu_event_destroy(&t.entered);
}

int main(void)
{
    check_reset(64, 64, false);
    check_reset(64, 65, false); /* Same bucket count after rounding. */
    check_reset(64, 16, true);
    check_reset(16, 64, true);
    drain_call_rcu();
    return 0;
}
