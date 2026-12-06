#include <common/assert.h>
#include <common/sync/lock.h>
#include <common/sync/spinlock.h>
#include <lib/helpers.h>
#include <memory/ptm_internal.h>
#include <memory/vmu.h>

static spinlock_t g_ptm_kernel_lock = SPINLOCK_INIT;

static ipl_t ptm_kernel_lock(vma_ptm_t* ptm) {
    (void) ptm;
    return spinlock_acquire(&g_ptm_kernel_lock);
}

static void ptm_kernel_unlock(vma_ptm_t* ptm, ipl_t ipl) {
    (void) ptm;
    spinlock_release(&g_ptm_kernel_lock, ipl);
}

static bool ptm_kernel_is_locked(vma_ptm_t* ptm) {
    (void) ptm;
    return spinlock_is_held_by_self(&g_ptm_kernel_lock);
}

static ipl_t ptm_user_lock(vma_ptm_t* ptm) {
    vma_address_space_t* as = CONTAINER_OF(ptm, vma_address_space_t, ptm);
    vmu_address_space_t* vmu_as = CONTAINER_OF(as, vmu_address_space_t, address_space);

    ipl_t ipl = ipl_read();
    lock_acquire(&vmu_as->ptm_lock);
    return ipl;
}

static void ptm_user_unlock(vma_ptm_t* ptm, ipl_t ipl) {
    (void) ipl;
    vma_address_space_t* as = CONTAINER_OF(ptm, vma_address_space_t, ptm);
    vmu_address_space_t* vmu_as = CONTAINER_OF(as, vmu_address_space_t, address_space);
    lock_release(&vmu_as->ptm_lock);
}

static bool ptm_user_is_locked(vma_ptm_t* ptm) {
    vma_address_space_t* as = CONTAINER_OF(ptm, vma_address_space_t, ptm);
    vmu_address_space_t* vmu_as = CONTAINER_OF(as, vmu_address_space_t, address_space);
    return lock_is_held_by_current_thread(&vmu_as->ptm_lock);
}

void ptm_internal_init_kernel_lock(vma_ptm_t* ptm) {
    ptm->lock = ptm_kernel_lock;
    ptm->unlock = ptm_kernel_unlock;
    ptm->is_locked = ptm_kernel_is_locked;
}

void ptm_internal_user_lock(vma_ptm_t* ptm) {
    ptm->lock = ptm_user_lock;
    ptm->unlock = ptm_user_unlock;
    ptm->is_locked = ptm_user_is_locked;
}

ipl_t ptm_internal_acquire_lock(vma_ptm_t* ptm) {
    assert(ptm->lock != nullptr);
    return ptm->lock(ptm);
}

void ptm_internal_release_lock(vma_ptm_t* ptm, ipl_t ipl) {
    assert(ptm->unlock != nullptr);
    ptm->unlock(ptm, ipl);
}

bool ptm_internal_is_locked(vma_ptm_t* ptm) {
    assert(ptm->is_locked != nullptr);
    return ptm->is_locked(ptm);
}
