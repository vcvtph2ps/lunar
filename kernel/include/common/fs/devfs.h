#pragma once
#include <common/fs/io.h>
#include <common/fs/vfs.h>

/**
 * @brief Operations provided by a device driver registered with devfs
 */
typedef struct devfs_device_ops {
    /// @brief Performs IO on the device
    /// @param ctx The opaque context pointer supplied at bind time
    vfs_result_t (*perform_io)(void* ctx, io_request_t* request);

    /// @brief Returns the attributes of the device node (optional)
    /// @note When nullptr the devfs provides sensible defaults (size = 0, rw perms)
    /// @param ctx The opaque context pointer supplied at bind time
    vfs_result_t (*get_attributes)(void* ctx, vfs_node_attr_t* out_attr);

    /// @brief Poll device without blocking (optional)
    vfs_result_t (*poll)(void* ctx, io_poll_state_t* out_state);

    /// @brief Returns a notification object signalled on changes (optional)
    wait_obj_t* (*get_poll_wait_obj)(void* ctx, bool write);
} devfs_device_ops_t;

/// @brief Describes the kind of device a devfs entry exposes
typedef struct {
    /// @brief The node type presented to userspace
    vfs_node_type_t type;

    /// @brief The device major number
    uint32_t major;

    /// @brief The device minor number
    uint32_t minor;
} devfs_device_info_t;

/**
 * @brief Bind a device to devfs, making it accessible as /dev/<name>
 *
 * The devfs must already be mounted before calling this function The
 * @p name must be unique, a second bind with the same name returns
 * VFS_RESULT_ERR_EXISTS
 *
 * @param info The device's type and major/minor numbers
 * @param ops Pointer to the device operation table (must remain valid)
 * @param ctx Opaque pointer forwarded to every ops callback
 * @return VFS_RESULT_OK on success
 */
vfs_result_t devfs_bind(const char* name, devfs_device_info_t info, const devfs_device_ops_t* ops, void* ctx);

/**
 * @brief Unbind a device from devfs
 * @return VFS_RESULT_OK if the entry was found and removed, VFS_RESULT_ERR_NOT_FOUND if no such entry exists
 * @note Any vnodes that are still open will function until their last reference is dropped, new lookups for the name will fail
 */
vfs_result_t devfs_unbind(const char* name);
