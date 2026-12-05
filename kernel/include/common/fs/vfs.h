#pragma once
#include <common/fs/io.h>
#include <common/sync/lock.h>
#include <common/sync/poll_head.h>
#include <common/sync/rwspinlock.h>
#include <common/sync/spinlock.h>
#include <common/sync/wait_obj.h>
#include <lib/helpers.h>
#include <lib/list.h>

typedef enum : uint8_t {
    VFS_RESULT_OK = 0,
    VFS_RESULT_ERR_NOT_FOUND,
    VFS_RESULT_ERR_EXISTS,
    VFS_RESULT_ERR_LOOP,

    VFS_RESULT_ERR_NOT_DIR,
    VFS_RESULT_ERR_IS_DIR,

    VFS_RESULT_ERR_READ_ONLY,

    VFS_RESULT_ERR_WOULD_BLOCK,
    VFS_RESULT_ERR_NO_SPACE,

    VFS_RESULT_ERR_PIPE,

    VFS_RESULT_ERR_INTERRUPTED,

    VFS_RESULT_ERR_UNSUPPORTED,
    VFS_RESULT_ERR_UNSUPPORTED_IOCTL,

    VFS_RESULT_ERR_FAULT
} vfs_result_t;

typedef enum : uint8_t {
    VFS_NODE_TYPE_DIR,
    VFS_NODE_TYPE_FILE,
    VFS_NODE_TYPE_LINK,
    VFS_NODE_TYPE_FIFO,
    VFS_NODE_TYPE_CHAR_DEVICE
} vfs_node_type_t;

typedef struct vfs vfs_t;
typedef struct vfs_node vfs_node_t;
typedef struct vfs_ops vfs_ops_t;
typedef struct vfs_node_ops vfs_node_ops_t;
typedef struct vfs_dentry vfs_dentry_t;
typedef struct vfs_dentry_ops vfs_dentry_ops_t;
typedef struct vfs_inode vfs_inode_t;

typedef uint8_t vfs_permissions_t;

#define VFS_PERM_READ (1 << 2)
#define VFS_PERM_WRITE (1 << 1)
#define VFS_PERM_EXECUTE (1 << 0)

/// @brief A device number, encoding a (major, minor) pair
typedef uint64_t vfs_dev_t;

/// @brief Packs a major/minor pair into a device number
#define VFS_DEV_MAKE(MAJOR_NUM, MINOR_NUM) ((vfs_dev_t) ((MINOR_NUM) & 0xffu) | ((vfs_dev_t) ((MAJOR_NUM) & 0xfffu) << 8) | ((vfs_dev_t) ((MINOR_NUM) & ~0xffu) << 12) | ((vfs_dev_t) ((MAJOR_NUM) & ~0xfffu) << 32))

/// @brief Extracts the major number from a device number
#define VFS_DEV_MAJOR(NUM) ((((vfs_dev_t) (NUM) >> 8) & 0xfffu) | (((vfs_dev_t) (NUM) >> 32) & ~0xfffu))

/// @brief Extracts the minor number from a device number
#define VFS_DEV_MINOR(NUM) (((vfs_dev_t) (NUM) & 0xffu) | (((vfs_dev_t) (NUM) >> 12) & ~0xffu))

/// @brief The permission bits of a node, split by the class they apply to
typedef struct {
    vfs_permissions_t user;
    vfs_permissions_t group;
    vfs_permissions_t other;
} vfs_node_permissions_t;

typedef struct {
    /// The size of the node in bytes, or 0 for directories
    size_t size;

    /// The type of the node (file or directory)
    vfs_node_type_t type;

    /// The filesystem's inode number for this vnode
    uint64_t inode;

    /// The device number of a device node, 0 for non devices
    vfs_dev_t rdev;

    vfs_node_permissions_t permissions;
} vfs_node_attr_t;

struct vfs_ops {
    /// Constant name of the vfs
    const char* name;

    /// @brief Mounts the VFS instance, called once per instance when mounted...
    vfs_result_t (*mount)(vfs_t* vfs);

    /// @brief Unmounts the VFS instance, called once per instance when unmounted...
    vfs_result_t (*unmount)(vfs_t* vfs);


    /// @brief Gets the root node of the filesystem represented by the instance
    vfs_result_t (*get_root_node)(vfs_t* vfs, vfs_node_t** out_root);

    /// optional dentry operations (hashing, comparing) for this filesystem
    const vfs_dentry_ops_t* dentry_ops;
};

struct vfs {
    /// The vfs_ops_t instance for this vfs
    const vfs_ops_t* ops;

    /// The dentry that this vfs is mounted at
    struct vfs_dentry* mount_point;

    /// The list node for the global list of vfs instances
    list_node_t global_list_node;

    /// The private data for this vfs, used by the filesystem implementation
    void* private_data;
};

struct vfs_node_ops {
    /// @brief Looks up a child node by name in the given node
    vfs_result_t (*lookup)(vfs_node_t* node, const char* name, vfs_node_t** out_node);

    /// @brief Reads the next entry in the directory represented by the given node, starting at the given offset
    vfs_result_t (*read_dir)(vfs_node_t* node, size_t* offset, vfs_node_t** out_node, const char** out_name);

    /**
     * @brief Creates a new child node named name inside the given directory node
     * @param node The directory node to create the child in
     * @param name The name of the child to create
     * @param type The type of node to create
     * @param permissions The permission bits to create the node with
     * @param out_node Receives the newly created node, with a reference owned by the caller
     * @return VFS_RESULT_ERR_EXISTS if a node with that name already exists
     * @note May be nullptr for read only filesystems
     */
    vfs_result_t (*create)(vfs_node_t* node, const char* name, vfs_node_type_t type, vfs_node_permissions_t permissions, vfs_node_t** out_node);

    /**
     * @brief Renames a child of `node` to `new_name` in `new_node`, replacing any existing entry
     * @return VFS_RESULT_ERR_NOT_FOUND if the source does not exist, VFS_RESULT_ERR_UNSUPPORTED if the source and destination are on different filesystems
     * @note May be nullptr for read only filesystems
     */
    vfs_result_t (*rename)(vfs_node_t* node, const char* old_name, vfs_node_t* new_node, const char* new_name);

    /**
     * @brief Removes the child of `node` named `name`
     * @return VFS_RESULT_ERR_NOT_FOUND if the child does not exist, or VFS_RESULT_ERR_IS_DIR if it is a directory
     * @note May be nullptr for read only filesystems
     * @note The child's inode is released once the last reference to it is dropped
     */
    vfs_result_t (*unlink)(vfs_node_t* node, const char* name);

    /// @brief Performs IO on the given node
    vfs_result_t (*perform_io)(vfs_node_t* node, io_request_t* request);

    /// @brief Gets the attributes of the given node
    vfs_result_t (*get_attributes)(vfs_node_t* node, vfs_node_attr_t* out_attr);

    /// @brief Poll vnode without blocking (optional)
    vfs_result_t (*poll)(vfs_node_t* node, io_poll_state_t* out_state);

    /// @brief Returns the readiness channel signalled on changes (optional)
    /// @param write Whether the write side (rather than the read side) is queried
    poll_head_t* (*get_poll_head)(vfs_node_t* node, bool write);

    /// @brief Called when the node's reference count drops to zero
    void (*release)(vfs_node_t* node);
};

struct vfs_node {
    lock_t lock;

    ATOMIC size_t refcount;

    /// The type of the node (file or directory)
    vfs_node_type_t type;

    /// The vfs instance that this node belongs to
    vfs_t* current_vfs;

    /// The operations for this node
    vfs_node_ops_t* ops;

    /// The inode backing this node's contents, or nullptr if the node is not backed by a cacheable file
    /// @note The vnode holds a reference on it
    vfs_inode_t* inode;

    /// dentries aliased to this node, one per hardlink
    list_t dentries;

    /// The private data for this node, used by the filesystem implementation
    void* private_data;
};

typedef struct {
    /// The node to start the path from, or nullptr for the root node
    vfs_node_t* node;

    /// The relative path to the node from the starting node, or an absolute path if node is nullptr
    const char* rel_path;
} vfs_path_t;

#define VFS_MAKE_ABS_PATH(__path)               \
    (vfs_path_t) {                              \
        .node = (nullptr), .rel_path = (__path) \
    }

#define VFS_MAKE_REL_PATH(__node, __path)      \
    (vfs_path_t) {                             \
        .node = (__node), .rel_path = (__path) \
    }

#include <common/fs/dentry.h>

/**
 * @brief Create and mount a new vfs instance from ops at mount_point
 * @param ops The vfs_ops_t instance to use for the new vfs
 * @param mount_point The path to mount the vfs at
 * @param private_data A pointer to private data to pass to the vfs_ops_t instance
 */
vfs_result_t vfs_mount(const vfs_ops_t* ops, const vfs_path_t* mount_point, void* private_data);

/**
 * @brief Unmounts the vfs that is currently mounted at the specified path
 * @param path The path to unmount the vfs from
 */
vfs_result_t vfs_unmount(const vfs_path_t* path);

/**
 * @brief Retrieves the root node of the VFS
 * @param out_root_node A pointer to a vfs_node_t* that will be set to the root node of the VFS
 */
vfs_result_t vfs_root_node(vfs_node_t** out_root_node);

/**
 * @brief Looks up the dentry at the specified path and returns a pointer to it in out_result_dentry
 * @param path The path to look up the dentry at
 * @param follow_final Whether to follow a symlink in the final path component. Symlinks in intermediate components are always followed
 * @param out_result_dentry A pointer to a vfs_dentry_t* that will be set to the dentry at the specified path if it exists
 */
vfs_result_t vfs_lookup_dentry(const vfs_path_t* path, bool follow_final, vfs_dentry_t** out_result_dentry);

/**
 * @brief Looks up the node at the specified path and returns a pointer to it in out_result_node
 * @param follow_symlinks Whether to follow symlinks or not
 * @param out_result_node A pointer to a vfs_node_t* that will be set to the node at the specified path if it exists
 */
vfs_result_t vfs_lookup(const vfs_path_t* path, bool follow_symlinks, vfs_node_t** out_result_node);

/**
 * @brief Performs IO on the specified node
 * @param path The path to find the node to perform the IO on
 */
vfs_result_t vfs_perform_io(const vfs_path_t* path, io_request_t* request);

/**
 * @brief Performs IO on the specified node
 */
vfs_result_t vfs_perform_io_node(vfs_node_t* node, io_request_t* request);

/**
 * @brief Gets the attributes of the given node
 * @param path The path to the node to get the attributes of
 * @param out_attr A pointer to a vfs_node_attr_t variable to receive the node attributes
 */
vfs_result_t vfs_get_attributes(const vfs_path_t* path, vfs_node_attr_t* out_attr);

/**
 * @brief Gets the attributes of the given node
 * @param out_attr A pointer to a vfs_node_attr_t variable to receive the node attributes
 */
vfs_result_t vfs_get_attributes_node(vfs_node_t* node, vfs_node_attr_t* out_attr);

/**
 * @brief Reports whether a node is ready for IO without blocking
 * @note Nodes without a poll operation are assumed to always be ready
 */
vfs_result_t vfs_poll_node(vfs_node_t* node, io_poll_state_t* out_state);

/// @brief Gets the readiness channel signalled when a node's readiness changes, or nullptr
poll_head_t* vfs_get_poll_head_node(vfs_node_t* node, bool write);

/**
 * @brief Changes the size of the file backing the given node
 * @param size The new size of the file in bytes
 * @return VFS_RESULT_ERR_IS_DIR if the node is a directory, VFS_RESULT_ERR_UNSUPPORTED if the node is not a resizable file, or VFS_RESULT_ERR_NO_SPACE if the backing store could not be resized
 * @note Extending reads back as zeroes, shrinking discards the cached pages past the new end
 */
vfs_result_t vfs_truncate_node(vfs_node_t* node, size_t size);

/**
 * @brief Unlinks a vnode from a dirent name
 * @param path Path to the direntry to unlink
 */
vfs_result_t vfs_unlink(const vfs_path_t* path);

/**
 * @brief Constructs a path representing the absolute path to the given node
 * @param node The vfs_node_t to construct the absolute path for
 * @param out_buf A pointer to a char* variable to receive the path. The caller is responsible for freeing this buffer using heap_free()
 * @param out_size A pointer to a size_t variable to receive the size of the path string in bytes, including the null terminator
 */
vfs_result_t vfs_path_to(vfs_node_t* node, char** out_buf, size_t* out_size);

/**
 * @brief Reads the next entry in the directory at the given path, starting at the given offset
 * @param offset A pointer to a size_t variable that will be updated to the next offset to read from
 * @param out_dentry A pointer to a vfs_dentry_t* variable that will be set to the next entry in the directory
 * @note The caller is responsible for releasing the reference to this dentry using vfs_dentry_put()
 */
vfs_result_t vfs_read_dir(vfs_path_t* path, size_t* offset, vfs_dentry_t** out_dentry);

/**
 * @brief Creates a new node at the given path
 * @param type The type of node to create
 * @param permissions The permission bits to create the node with
 * @param out_node Optional. Receives the newly created node with a reference owned by the caller
 * @return VFS_RESULT_ERR_EXISTS if the final path component already exists, or VFS_RESULT_ERR_NOT_FOUND if the parent does not exist
 * @note The final path component must not already exist and the parent must be a directory
 */
vfs_result_t vfs_create(const vfs_path_t* path, vfs_node_type_t type, vfs_node_permissions_t permissions, vfs_node_t** out_node);

/// @brief Renames the node at `old_path` to `new_path`, atomically replacing the destination
vfs_result_t vfs_rename(const vfs_path_t* old_path, const vfs_path_t* new_path);

/// @brief The global list of vfs instances
extern spinlock_t g_vfs_list_lock;
extern list_t g_vfs_list;

/// @brief The vfs_ops_t instance for the rdsk initramfs
extern const vfs_ops_t g_vfs_rdsk_ops;

/// @brief The vfs_ops_t instance for devfs (/dev)
extern const vfs_ops_t g_vfs_devfs_ops;

/// @brief The vfs_ops_t instance for tmpfs (default /tmp, but mountable anywhere)
extern const vfs_ops_t g_vfs_tmpfs_ops;

/**
 * @brief Increment the reference count of a VFS node
 * @return The same node
 */
vfs_node_t* vfs_node_get(vfs_node_t* node);

/**
 * @brief Decrement the reference count of a VFS node, freeing it if it reaches zero
 */
void vfs_node_put(vfs_node_t* node);

/**
 * @brief Gets the inode backing the contents of the given node
 * @return The inode, or nullptr if the node is not backed by a cacheable file
 */
vfs_inode_t* vfs_node_get_inode(vfs_node_t* node);
