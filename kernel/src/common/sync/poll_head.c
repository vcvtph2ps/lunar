#include <common/assert.h>
#include <common/sync/poll_head.h>
#include <lib/helpers.h>

void poll_head_init(poll_head_t* head) {
    head->lock = SPINLOCK_INIT;
    head->entries = LIST_INIT;
    head->wait = WAIT_OBJ_INIT_NOTIFICATION();
}

void poll_head_register(poll_head_t* head, poll_head_entry_t* entry) {
    ipl_t ipl = spinlock_acquire(&head->lock);
    list_push_back(&head->entries, &entry->node);
    spinlock_release(&head->lock, ipl);
}

void poll_head_deregister(poll_head_t* head, poll_head_entry_t* entry) {
    ipl_t ipl = spinlock_acquire(&head->lock);
    list_node_delete(&head->entries, &entry->node);
    spinlock_release(&head->lock, ipl);
}

void poll_head_notify(poll_head_t* head) {
    /// Wake anyone sleeping directly on this source
    wait_obj_signal(&head->wait, 1);

    /// Then let every registration know the source changed
    ipl_t ipl = spinlock_acquire(&head->lock);
    LIST_FOR_EACH(&head->entries, node) {
        poll_head_entry_t* entry = CONTAINER_OF(node, poll_head_entry_t, node);
        entry->notify(entry);
    }
    spinlock_release(&head->lock, ipl);
}
