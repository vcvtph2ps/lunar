/// do not include from outside kernel/src
#pragma once
#include <memory/ptm.h>

void ptm_internal_init_kernel_lock(vma_ptm_t* ptm);
void ptm_internal_user_lock(vma_ptm_t* ptm);

ipl_t ptm_internal_acquire_lock(vma_ptm_t* ptm);
void ptm_internal_release_lock(vma_ptm_t* ptm, ipl_t ipl);
bool ptm_internal_is_locked(vma_ptm_t* ptm);
