#pragma once

#include <common/sync/spinlock.h>
#include <common/sync/wait_obj.h>
#include <lib/list.h>

/// @brief A registration of interest on a poll_head
typedef struct poll_head_entry poll_head_entry_t;

struct poll_head_entry {
    /// @brief Node in the owning poll_head's registration list
    list_node_t node;

    /// @brief Called when the owning source is notified
    /// @note Runs with the source's poll_head lock held
    void (*notify)(poll_head_entry_t* entry);
};

/**
 * @brief The readiness channel of a pollable source
 */
typedef struct poll_head {
    /// @brief Protects @p entries
    spinlock_t lock;

    /// @brief Entries watching this source, through their @c poll_head_entry_t::node
    list_t entries;

    /// @brief Threads blocked on this source's readiness
    wait_obj_t wait;
} poll_head_t;

#define POLL_HEAD_INIT() ((poll_head_t) { .lock = SPINLOCK_INIT, .entries = LIST_INIT, .wait = WAIT_OBJ_INIT_NOTIFICATION() })

/// @brief Initialises @p head in place
void poll_head_init(poll_head_t* head);

/// @brief Registers @p entry as watching @p head
/// @note The caller must keep @p entry alive until it is deregistered
void poll_head_register(poll_head_t* head, poll_head_entry_t* entry);

/// @brief Removes @p entry from @p head
void poll_head_deregister(poll_head_t* head, poll_head_entry_t* entry);

/// @brief Wakes every thread blocked on @p head and invokes every entry watching it
void poll_head_notify(poll_head_t* head);
