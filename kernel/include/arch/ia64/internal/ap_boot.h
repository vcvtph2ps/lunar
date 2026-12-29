#pragma once
#include <lib/helpers.h>
#include <stdint.h>

typedef struct {
    uint64_t lid_key;
    uint64_t core_id;
    uint64_t stack_top;
    uint64_t stack_rbs;
    uint64_t cpu_local_virt;
    uint64_t cpu_local_phys;
    uint64_t ivt_va;
    uint64_t ivt_tc;
    uint64_t root_pa;
    ATOMIC uint64_t ack;
} arch_ap_boot_t;
