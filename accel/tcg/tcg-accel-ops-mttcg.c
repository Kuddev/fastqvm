/*
 * QEMU TCG Multi Threaded vCPUs implementation
 *
 * Copyright (c) 2003-2008 Fabrice Bellard
 * Copyright (c) 2014 Red Hat Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qemu/osdep.h"
#include "system/tcg.h"
#include "system/replay.h"
#include "exec/icount.h"
#include "qemu/main-loop.h"
#include "qemu/notify.h"
#include "qemu/guest-random.h"
#include "hw/boards.h"
#include "tcg/startup.h"
#include "tcg-accel-ops.h"
#include "tcg-accel-ops-mttcg.h"

#ifdef _WIN32
#include "qemu/timer.h"
#include "tb-context.h"

__thread FastQVMProfile *fastqvm_profile;

static void schedule_probe(FastQVMProfile *probe)
{
    /* 23 ms 避免始终与 60 Hz 的同一帧相位重合。 */
    timer_mod(probe->timer, qemu_clock_get_ms(QEMU_CLOCK_REALTIME) + 23);
}

static void sample_vcpu(FastQVMProfile *p)
{
    CPUState *cpu = p->cpu;
    FILETIME born, exited, kernel, user;
    int64_t stamp = g_get_real_time();
    int index = cpu->cpu_index;
    uint64_t pc = cpu->cc->get_pc(cpu);
    unsigned flush = qatomic_read(&tb_ctx.tb_flush_count);
    unsigned invalid = qatomic_read(&tb_ctx.tb_phys_invalidate_count);
    uint64_t cpu_us;

    /* 在安全点记录 PC，释放全局锁后再写日志，避免慢设备拖住其他核。 */
    p->pending = false;
    bql_unlock();
    if (GetThreadTimes(GetCurrentThread(), &born, &exited, &kernel, &user)) {
        cpu_us = ((((uint64_t)kernel.dwHighDateTime << 32) | kernel.dwLowDateTime) +
                  (((uint64_t)user.dwHighDateTime << 32) | user.dwLowDateTime)) / 10;
        fprintf(stderr, "fqcpu %" PRId64 " %lu %d %" PRIx64 " %" PRIu64
                " %" PRIu64 " %" PRIu64 " %" PRIu64 " %u %u"
                " %" PRIu64 " %" PRIu64 " %" PRIu64 " %zu %zu %zu\n",
                stamp, GetCurrentProcessId(), index, pc, cpu_us, p->translations,
                p->translate_ns, p->code_bytes, flush, invalid,
                p->duplicates, p->rebuilt, p->temporary,
                qatomic_read(&cpu->neg.tlb.c.full_flush_count),
                qatomic_read(&cpu->neg.tlb.c.part_flush_count),
                qatomic_read(&cpu->neg.tlb.c.elide_flush_count));
    }
    bql_lock();
    schedule_probe(p);
}

static void request_probe(void *opaque)
{
    FastQVMProfile *probe = opaque;
    CPUState *cpu = probe->cpu;

    /* 只请求活跃核退出当前执行链。pending 与定时器均由全局锁保护。 */
    if (!cpu->unplug && qatomic_read(&cpu->running)) {
        probe->pending = true;
        cpu_exit(cpu);
    } else {
        schedule_probe(probe);
    }
}
#endif

typedef struct MttcgForceRcuNotifier {
    Notifier notifier;
    CPUState *cpu;
} MttcgForceRcuNotifier;

static void do_nothing(CPUState *cpu, run_on_cpu_data d)
{
}

static void mttcg_force_rcu(Notifier *notify, void *data)
{
    CPUState *cpu = container_of(notify, MttcgForceRcuNotifier, notifier)->cpu;

    /*
     * Called with rcu_registry_lock held, using async_run_on_cpu() ensures
     * that there are no deadlocks.
     */
    async_run_on_cpu(cpu, do_nothing, RUN_ON_CPU_NULL);
}

/*
 * In the multi-threaded case each vCPU has its own thread. The TLS
 * variable current_cpu can be used deep in the code to find the
 * current CPUState for a given thread.
 */

static void *mttcg_cpu_thread_fn(void *arg)
{
    MttcgForceRcuNotifier force_rcu;
    CPUState *cpu = arg;

    assert(tcg_enabled());
    assert(!icount_enabled());

    rcu_register_thread();
    force_rcu.notifier.notify = mttcg_force_rcu;
    force_rcu.cpu = cpu;
    rcu_add_force_rcu_notifier(&force_rcu.notifier);
    tcg_register_thread();

    bql_lock();
    qemu_thread_get_self(cpu->thread);

    cpu->thread_id = qemu_get_thread_id();
    cpu->neg.can_do_io = true;
    current_cpu = cpu;
    cpu_thread_signal_created(cpu);
    qemu_guest_random_seed_thread_part2(cpu->random_seed);

#ifdef _WIN32
    FastQVMProfile probe = { .cpu = cpu };
    if (cpu->cc->get_pc && !g_strcmp0(g_getenv("FASTQVM_CPU_PROFILE"), "1")) {
        fastqvm_profile = &probe;
        probe.timer = timer_new_ms(QEMU_CLOCK_REALTIME, request_probe, &probe);
        schedule_probe(&probe);
    }
#endif

    do {
        qemu_process_cpu_events(cpu);

        if (cpu_can_run(cpu)) {
            int r;
            bql_unlock();
            r = tcg_cpu_exec(cpu);
            bql_lock();
            switch (r) {
            case EXCP_DEBUG:
                cpu_handle_guest_debug(cpu);
                break;
            case EXCP_HALTED:
                /*
                 * Usually cpu->halted is set, but may have already been
                 * reset by another thread by the time we arrive here.
                 */
                break;
            case EXCP_ATOMIC:
                bql_unlock();
                cpu_exec_step_atomic(cpu);
                bql_lock();
            default:
                /* Ignore everything else? */
                break;
            }
#ifdef _WIN32
            if (unlikely(probe.pending) && !cpu->unplug) {
                sample_vcpu(&probe);
            }
#endif
        }
    } while (!cpu->unplug || cpu_can_run(cpu));

#ifdef _WIN32
    timer_free(probe.timer);
    fastqvm_profile = NULL;
#endif
    tcg_cpu_destroy(cpu);
    bql_unlock();
    rcu_remove_force_rcu_notifier(&force_rcu.notifier);
    rcu_unregister_thread();
    return NULL;
}

void mttcg_start_vcpu_thread(CPUState *cpu)
{
    char thread_name[VCPU_THREAD_NAME_SIZE];

    assert(tcg_enabled());
    tcg_cpu_init_cflags(cpu, current_machine->smp.max_cpus > 1);

    /* create a thread per vCPU with TCG (MTTCG) */
    snprintf(thread_name, VCPU_THREAD_NAME_SIZE, "CPU %d/TCG",
             cpu->cpu_index);

    qemu_thread_create(cpu->thread, thread_name, mttcg_cpu_thread_fn,
                       cpu, QEMU_THREAD_JOINABLE);
}
