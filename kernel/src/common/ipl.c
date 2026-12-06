#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/interrupts/dpc.h>
#include <common/ipl.h>
#include <common/sched/sched.h>
#include <lib/helpers.h>

ipl_t ipl_read(void) {
    return (ipl_t) CPU_LOCAL_READ(ipl.current);
}

ipl_t ipl_raise(ipl_t new_ipl) {
    arch_cpu_local_t* local = CPU_LOCAL_GET_SELF();
    ipl_t old = (ipl_t) local->ipl.current;

    assert((uint32_t) new_ipl >= (uint32_t) old && "ipl_raise must not lower the IPL");
    local->ipl.current = (uint32_t) new_ipl;

    return old;
}

ipl_t ipl_ensure(ipl_t min_ipl) {
    arch_cpu_local_t* local = CPU_LOCAL_GET_SELF();
    ipl_t old = (ipl_t) local->ipl.current;

    if((uint32_t) min_ipl > (uint32_t) old) {
        local->ipl.current = (uint32_t) min_ipl;
    }

    return old;
}

void ipl_pending_add(uint16_t vector) {
    arch_cpu_local_t* local = CPU_LOCAL_GET_SELF();
    local->ipl.pending[vector / 64] |= 1ull << (vector % 64);
}

void ipl_hw_raise(void) {
    arch_cpu_local_t* local = CPU_LOCAL_GET_SELF();
    ipl_t current = (ipl_t) local->ipl.current;

    if(local->ipl.hw < (uint32_t) current) {
        local->ipl.hw = (uint32_t) current;
        ipl_arch_set_hw(current);
    }
}

static bool pending_take_above(arch_cpu_local_t* local, ipl_t current, uint16_t* out_vector) {
    for(size_t i = 0; i < sizeof(local->ipl.pending) / sizeof(local->ipl.pending[0]); i++) {
        uint64_t bits = local->ipl.pending[i];
        while(bits != 0) {
            uint32_t bit = (uint32_t) COUNT_TRAILING_ZEROS(bits);
            uint16_t vector = (uint16_t) (i * 64 + bit);
            bits &= bits - 1;

            if((uint32_t) ipl_arch_vector_ipl(vector) > (uint32_t) current) {
                local->ipl.pending[i] &= ~(1ull << bit);
                *out_vector = vector;
                return true;
            }
        }
    }

    return false;
}

static void ipl_process_deferred(void) {
    arch_cpu_local_t* local = CPU_LOCAL_GET_SELF();

    for(;;) {
        ipl_t current = (ipl_t) local->ipl.current;

        uint16_t vector;
        if(pending_take_above(local, current, &vector)) {
            ipl_t level = ipl_arch_vector_ipl(vector);
            ipl_t saved = ipl_raise(level);
            ipl_arch_dispatch(vector);
            ipl_lower(saved);
            continue;
        }

        if(local->ipl.hw > (uint32_t) current) {
            local->ipl.hw = (uint32_t) current;
            ipl_arch_set_hw(current);
        }

        if((uint32_t) current < (uint32_t) IPL_DISPATCH && dpc_has_pending()) {
            dpc_process();
            continue;
        }

        break;
    }
}

void ipl_lower(ipl_t old_ipl) {
    arch_cpu_local_t* local = CPU_LOCAL_GET_SELF();
    assert((uint32_t) old_ipl <= local->ipl.current && "ipl_lower must not raise IPL");

    assert((!local->ipl.in_dpc || (uint32_t) old_ipl >= (uint32_t) IPL_DISPATCH) && "IPL was lowered below IPL_DISPATCH during a dpc!!");

    local->ipl.current = (uint32_t) old_ipl;

    if(local->ipl.dispatching) {
        if(local->ipl.hw > (uint32_t) old_ipl) {
            local->ipl.hw = (uint32_t) old_ipl;
            ipl_arch_set_hw(old_ipl);
        }
        return;
    }

    local->ipl.dispatching = true;
    ipl_process_deferred();
    local->ipl.dispatching = false;

    if(local->ipl.current == IPL_PASSIVE && CPU_LOCAL_READ(scheduler.yield_pending) && CPU_LOCAL_READ(scheduler.threaded)) {
        CPU_LOCAL_WRITE(scheduler.yield_pending, false);
        sched_yield();
    }
}

void ipl_assert_minimum(ipl_t min_ipl) {
    assert(ipl_read() >= min_ipl);
}

void ipl_init(void) {
    arch_cpu_local_t* local = CPU_LOCAL_GET_SELF();

    local->ipl.current = IPL_DISPATCH;
    local->ipl.hw = IPL_PASSIVE;
    local->ipl.dispatching = false;
    local->ipl.in_dpc = false;

    for(size_t i = 0; i < sizeof(local->ipl.pending) / sizeof(local->ipl.pending[0]); i++) {
        local->ipl.pending[i] = 0;
    }
}
