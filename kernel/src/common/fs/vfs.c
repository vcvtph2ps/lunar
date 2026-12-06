#include <common/assert.h>
#include <common/fs/dentry.h>
#include <common/fs/io.h>
#include <common/fs/vfs.h>
#include <common/fs/vfs_inode.h>
#include <common/sync/lock.h>
#include <common/sync/rwspinlock.h>
#include <lib/string.h>
#include <memory/heap.h>
#include <uapi/limits.h>

spinlock_t g_vfs_list_lock;
list_t g_vfs_list;

vfs_dentry_t* g_root_dentry;

static vfs_result_t lookup_component(vfs_dentry_t* current, const char* component, vfs_dentry_t** out_next) {
    if(string_compare(component, ".") == 0) {
        *out_next = vfs_dentry_get(current);
        return VFS_RESULT_OK;
    }

    if(string_compare(component, "..") == 0) {
        *out_next = current->parent != nullptr ? vfs_dentry_get(current->parent) : vfs_dentry_get(current);
        return VFS_RESULT_OK;
    }

    vfs_dentry_t* dentry = vfs_dcache_lookup(current, component);
    if(dentry != nullptr) {
        if(dentry->negative) {
            vfs_dentry_put(dentry);
            return VFS_RESULT_ERR_NOT_FOUND;
        }
        *out_next = dentry;
        return VFS_RESULT_OK;
    }

    rwspinlock_write_t* dir_lock = rwspinlock_lock_write(&current->rwspinlock);

    dentry = vfs_dcache_lookup(current, component);
    if(dentry != nullptr) {
        rwspinlock_unlock_write(dir_lock);
        if(dentry->negative) {
            vfs_dentry_put(dentry);
            return VFS_RESULT_ERR_NOT_FOUND;
        }
        *out_next = dentry;
        return VFS_RESULT_OK;
    }

    vfs_node_t* next_node;
    lock_acquire(&current->node->lock);
    vfs_result_t res = current->node->ops->lookup(current->node, component, &next_node);
    lock_release(&current->node->lock);

    if(res == VFS_RESULT_OK && next_node == nullptr)
        res = VFS_RESULT_ERR_NOT_FOUND;

    if(res == VFS_RESULT_ERR_NOT_FOUND) {
        res = vfs_dentry_create(current, component, nullptr, true, &dentry);
        if(res == VFS_RESULT_OK) {
            vfs_dcache_insert(dentry);
            res = VFS_RESULT_ERR_NOT_FOUND;
        }
    } else if(res == VFS_RESULT_OK) {
        res = vfs_dentry_create(current, component, next_node, false, &dentry);
        vfs_node_put(next_node);
        if(res == VFS_RESULT_OK) {
            vfs_dcache_insert(dentry);
            *out_next = vfs_dentry_get(dentry);
        }
    }

    rwspinlock_unlock_write(dir_lock);
    return res;
}

static vfs_dentry_t* dentry_for_node(vfs_node_t* node) {
    lock_acquire(&node->lock);
    vfs_dentry_t* dentry = nullptr;
    if(node->dentries.head != nullptr) {
        dentry = CONTAINER_OF(node->dentries.head, vfs_dentry_t, alias_node);
        vfs_dentry_get(dentry);
    }
    lock_release(&node->lock);

    if(dentry != nullptr)
        return dentry;

    vfs_node_t* root_node;
    if(vfs_root_node(&root_node) != VFS_RESULT_OK)
        return nullptr;

    if(root_node != node) {
        vfs_node_put(root_node);
        return nullptr;
    }

    vfs_node_put(root_node);
    return vfs_dentry_get(g_root_dentry);
}

vfs_node_t* vfs_node_get(vfs_node_t* node) {
    if(node != nullptr) {
        ATOMIC_LOAD_ADD(&node->refcount, 1, ATOMIC_SEQ_CST);
    }
    return node;
}

void vfs_node_put(vfs_node_t* node) {
    if(node != nullptr) {
        size_t previous = ATOMIC_LOAD_SUB(&node->refcount, 1, ATOMIC_SEQ_CST);
        if(previous == 1) {
            if(node->inode != nullptr) {
                vfs_inode_put(node->inode);
            }
            if(node->ops && node->ops->release) {
                node->ops->release(node);
            } else {
                heap_free(node, sizeof(vfs_node_t));
            }
        }
    }
}

vfs_inode_t* vfs_node_get_inode(vfs_node_t* node) {
    if(node == nullptr)
        return nullptr;
    return node->inode;
}

vfs_result_t vfs_mount(const vfs_ops_t* ops, const vfs_path_t* mount_point, void* private_data) {
    vfs_t* vfs = heap_alloc(sizeof(vfs_t));

    vfs->ops = ops;
    vfs->private_data = private_data;

    ipl_t ipl = spinlock_lock(&g_vfs_list_lock);
    if(g_vfs_list.count == 0) {
        assert(mount_point == nullptr);

        vfs->mount_point = nullptr;
        vfs_result_t res = vfs->ops->mount(vfs);
        if(res != VFS_RESULT_OK) {
            heap_free(vfs, sizeof(vfs_t));
            spinlock_unlock(&g_vfs_list_lock, ipl);
            return res;
        }

        list_push_back(&g_vfs_list, &vfs->global_list_node);
        spinlock_unlock(&g_vfs_list_lock, ipl);
        return VFS_RESULT_OK;
    }
    spinlock_unlock(&g_vfs_list_lock, ipl);

    vfs_dentry_t* dentry;
    vfs_result_t res = vfs_lookup_dentry(mount_point, true, &dentry);
    if(res != VFS_RESULT_OK) {
        heap_free(vfs, sizeof(vfs_t));
        return res;
    }

    rwspinlock_write_t* write_lock = rwspinlock_lock_write(&dentry->rwspinlock);

    if(dentry->node == nullptr || dentry->node->type != VFS_NODE_TYPE_DIR) {
        heap_free(vfs, sizeof(vfs_t));
        rwspinlock_unlock_write(write_lock);
        vfs_dentry_put(dentry);
        return VFS_RESULT_ERR_NOT_DIR;
    }

    if(dentry->mounted_vfs != nullptr) {
        heap_free(vfs, sizeof(vfs_t));
        rwspinlock_unlock_write(write_lock);
        vfs_dentry_put(dentry);
        return VFS_RESULT_ERR_EXISTS;
    }

    dentry->mounted_vfs = vfs;
    vfs->mount_point = dentry;
    vfs->ops->mount(vfs);
    rwspinlock_unlock_write(write_lock);

    ipl = spinlock_lock(&g_vfs_list_lock);
    list_push_back(&g_vfs_list, &vfs->global_list_node);
    spinlock_unlock(&g_vfs_list_lock, ipl);
    return VFS_RESULT_OK;
}

vfs_result_t vfs_unmount(const vfs_path_t* path) {
    (void) path;
    ASSERT_TODO();
}

vfs_result_t vfs_root_node(vfs_node_t** out_root_node) {
    ipl_t ipl = spinlock_lock(&g_vfs_list_lock);
    if(g_vfs_list.count == 0) {
        spinlock_unlock(&g_vfs_list_lock, ipl);
        return VFS_RESULT_ERR_NOT_FOUND;
    }
    vfs_t* root_vfs = CONTAINER_OF(g_vfs_list.head, vfs_t, global_list_node);
    spinlock_unlock(&g_vfs_list_lock, ipl);

    vfs_node_t* root_node;
    vfs_result_t res = root_vfs->ops->get_root_node(root_vfs, &root_node);
    if(res != VFS_RESULT_OK)
        return res;

    if(g_root_dentry == nullptr) {
        vfs_dentry_t* root_dentry;
        res = vfs_dentry_create(nullptr, "", root_node, false, &root_dentry);
        if(res != VFS_RESULT_OK) {
            vfs_node_put(root_node);
            return res;
        }
        vfs_dcache_insert(root_dentry);
        vfs_dentry_get(root_dentry); // pinned for the kernel's lifetime
        g_root_dentry = root_dentry;
    }

    *out_root_node = root_node; // Transfers the reference to the caller
    return VFS_RESULT_OK;
}

/**
 * @brief Performs IO on a node while its lock is held
 * @note Vnodes backed by an inode is served entirely through the page cache, so its fs never has to tell read/write from mmap
 * @note Vnodes without an inode (devices, directories, ...) fall through to the fs's own perform_io
 */
static vfs_result_t node_perform_io_locked(vfs_node_t* node, io_request_t* request) {
    assert_lock_held(&node->lock);

    if(node->inode != nullptr) {
        if(request->type == IO_REQUEST_READ) {
            size_t read = 0;
            if(!vfs_inode_read(node->inode, request->read.offset, &request->read.buffer, request->read.count, &read))
                return VFS_RESULT_ERR_NO_SPACE;
            request->read.bytes_read = read;
            return VFS_RESULT_OK;
        } else if(request->type == IO_REQUEST_WRITE) {
            if(node->inode->ops->write_page == nullptr)
                return VFS_RESULT_ERR_READ_ONLY;

            size_t written = 0;
            if(!vfs_inode_write(node->inode, request->write.offset, &request->write.buffer, request->write.count, &written))
                return VFS_RESULT_ERR_NO_SPACE;
            request->write.bytes_written = written;
            return VFS_RESULT_OK;
        } else {
            // @note: Inodes can only process read/write
            return VFS_RESULT_ERR_UNSUPPORTED;
        }
    }

    if(node->ops->perform_io == nullptr)
        return VFS_RESULT_ERR_UNSUPPORTED;

    return node->ops->perform_io(node, request);
}

vfs_result_t vfs_perform_io(const vfs_path_t* path, io_request_t* request) {
    vfs_node_t* node;
    vfs_result_t res = vfs_lookup(path, true, &node);
    if(res != VFS_RESULT_OK)
        return res;

    // @todo: read/write lock
    lock_acquire(&node->lock);
    res = node_perform_io_locked(node, request);
    lock_release(&node->lock);

    vfs_node_put(node);
    return res;
}

vfs_result_t vfs_perform_io_node(vfs_node_t* node, io_request_t* request) {
    vfs_node_get(node);
    vfs_result_t res;

    // @todo: read/write lock
    lock_acquire(&node->lock);
    res = node_perform_io_locked(node, request);
    lock_release(&node->lock);

    vfs_node_put(node);
    return res;
}

vfs_result_t vfs_get_attributes(const vfs_path_t* path, vfs_node_attr_t* out_attr) {
    vfs_node_t* node;
    vfs_result_t res = vfs_lookup(path, true, &node);
    if(res != VFS_RESULT_OK)
        return res;

    // @todo: read/write lock
    lock_acquire(&node->lock);
    res = node->ops->get_attributes(node, out_attr);
    lock_release(&node->lock);

    vfs_node_put(node);
    return res;
}

vfs_result_t vfs_get_attributes_node(vfs_node_t* node, vfs_node_attr_t* out_attr) {
    vfs_node_get(node);

    // @todo: read/write lock
    lock_acquire(&node->lock);
    vfs_result_t res = node->ops->get_attributes(node, out_attr);
    lock_release(&node->lock);

    vfs_node_put(node);
    return res;
}

vfs_result_t vfs_poll_node(vfs_node_t* node, io_poll_state_t* out_state) {
    memory_zero(out_state, sizeof(*out_state));
    if(node == nullptr || node->ops == nullptr || node->ops->poll == nullptr) {
        out_state->readable = true;
        out_state->writable = true;
        out_state->read_available = 1;
        out_state->write_available = 1;
        return VFS_RESULT_OK;
    }

    lock_acquire(&node->lock);
    vfs_result_t result = node->ops->poll(node, out_state);
    lock_release(&node->lock);
    return result;
}

poll_head_t* vfs_get_poll_head_node(vfs_node_t* node, bool write) {
    if(node == nullptr || node->ops == nullptr || node->ops->get_poll_head == nullptr) {
        return nullptr;
    }
    return node->ops->get_poll_head(node, write);
}

vfs_result_t vfs_truncate_node(vfs_node_t* node, size_t size) {
    if(node == nullptr)
        return VFS_RESULT_ERR_NOT_FOUND;

    vfs_node_get(node);

    lock_acquire(&node->lock);

    vfs_result_t res;
    if(node->type == VFS_NODE_TYPE_DIR) {
        res = VFS_RESULT_ERR_IS_DIR;
    } else if(node->inode == nullptr || node->inode->ops->resize == nullptr) {
        res = VFS_RESULT_ERR_UNSUPPORTED;
    } else if(!vfs_inode_resize(node->inode, size)) {
        res = VFS_RESULT_ERR_NO_SPACE;
    } else {
        res = VFS_RESULT_OK;
    }

    lock_release(&node->lock);
    vfs_node_put(node);
    return res;
}

static vfs_dentry_t* root_dentry(void) {
    vfs_node_t* root_node;
    if(vfs_root_node(&root_node) != VFS_RESULT_OK)
        return nullptr;

    vfs_dentry_t* dentry = dentry_for_node(root_node);
    vfs_node_put(root_node);
    return dentry;
}

static vfs_result_t read_link_target(vfs_node_t* node, char** out_buf, size_t* out_size) {
    lock_acquire(&node->lock);

    vfs_node_attr_t attr;
    vfs_result_t res = node->ops->get_attributes(node, &attr);
    if(res != VFS_RESULT_OK) {
        lock_release(&node->lock);
        return res;
    }

    size_t size = attr.size + 1;
    char* buf = heap_alloc(size);

    io_request_t io_req;
    io_req.type = IO_REQUEST_READ;
    io_req.read.buffer = IO_BUFFER_CREATE_KERNEL(buf, size);
    io_req.read.count = attr.size;
    io_req.read.offset = 0;
    io_req.read.bytes_read = 0;
    io_req.no_block = false;
    res = node_perform_io_locked(node, &io_req);
    lock_release(&node->lock);

    if(res != VFS_RESULT_OK) {
        heap_free(buf, size);
        return res;
    }

    buf[attr.size] = '\0';
    *out_buf = buf;
    *out_size = size;
    return VFS_RESULT_OK;
}

/// @brief Crosses any mounts stacked on `*inout`, leaving it at the inner-most root
static vfs_result_t traverse_mounts(vfs_dentry_t** inout) {
    while((*inout)->mounted_vfs != nullptr) {
        vfs_dentry_t* current = *inout;

        vfs_dentry_t* mount_root = vfs_dcache_lookup(current, "");
        if(mount_root != nullptr) {
            vfs_dentry_put(current);
            *inout = mount_root;
            continue;
        }

        vfs_node_t* root_node;
        vfs_result_t res = current->mounted_vfs->ops->get_root_node(current->mounted_vfs, &root_node);
        if(res != VFS_RESULT_OK)
            return res;

        res = vfs_dentry_create(current, "", root_node, false, &mount_root);
        vfs_node_put(root_node);
        if(res != VFS_RESULT_OK)
            return res;

        vfs_dcache_insert(mount_root);
        vfs_dentry_get(mount_root); // the dentry cache's reference
        vfs_dentry_put(current);
        *inout = mount_root;
    }
    return VFS_RESULT_OK;
}

/// @brief Walks `path` from `current` (owned by this function), following symlinks in intermediate components and, when `follow_final` is set, in the final one too
static vfs_result_t resolve_path(vfs_dentry_t* current, const char* path, bool follow_final, unsigned depth, vfs_dentry_t** out) {
    if(depth > UAPI_LIMITS_MAX_SYMLINKS) {
        vfs_dentry_put(current);
        return VFS_RESULT_ERR_LOOP;
    }

    int comp_start = 0, comp_end = 0;

    do {
        switch(path[comp_end]) {
            case '\0': [[fallthrough]];
            case '/':
                if(comp_start == comp_end) {
                    comp_start++;
                    break;
                }
                bool final = path[comp_end] == '\0';

                int comp_length = comp_end - comp_start;
                char* component = heap_alloc(comp_length + 1);
                memory_copy(component, path + comp_start, comp_length);
                component[comp_length] = 0;
                comp_start = comp_end + 1;

                vfs_dentry_t* next_dentry;
                vfs_result_t res = lookup_component(current, component, &next_dentry);
                heap_free(component, comp_length + 1);

                if(res != VFS_RESULT_OK) {
                    vfs_dentry_put(current);
                    return res;
                }

                vfs_dentry_put(current);
                current = next_dentry;

                res = traverse_mounts(&current);
                if(res != VFS_RESULT_OK) {
                    vfs_dentry_put(current);
                    return res;
                }

                if(current->node != nullptr && current->node->type == VFS_NODE_TYPE_LINK && (follow_final || !final)) {
                    char* target;
                    size_t target_size;
                    res = read_link_target(current->node, &target, &target_size);
                    if(res != VFS_RESULT_OK) {
                        vfs_dentry_put(current);
                        return res;
                    }

                    // The new path is the target followed by the remainder of the path,
                    size_t target_length = string_length(target);
                    size_t remaining_length = string_length(path + comp_end);
                    size_t new_length = target_length + remaining_length;
                    char* new_path = heap_alloc(new_length + 1);
                    memory_copy(new_path, target, target_length);
                    memory_copy(new_path + target_length, path + comp_end, remaining_length + 1);
                    heap_free(target, target_size);

                    vfs_dentry_t* base = new_path[0] == '/' ? root_dentry() : vfs_dentry_get(current->parent != nullptr ? current->parent : current);

                    vfs_dentry_put(current);

                    if(base == nullptr) {
                        heap_free(new_path, new_length + 1);
                        return VFS_RESULT_ERR_NOT_FOUND;
                    }

                    res = resolve_path(base, new_path, follow_final, depth + 1, out);
                    heap_free(new_path, new_length + 1);
                    return res;
                }
                break;
        }
    } while(path[comp_end++]);

    *out = current;
    return VFS_RESULT_OK;
}

vfs_result_t vfs_lookup_dentry(const vfs_path_t* path, bool follow_final, vfs_dentry_t** out_result_dentry) {
    vfs_dentry_t* base;
    if(path->node == nullptr || path->rel_path[0] == '/') {
        base = root_dentry();
    } else {
        base = dentry_for_node(path->node);
    }

    if(base == nullptr)
        return VFS_RESULT_ERR_NOT_FOUND;

    vfs_result_t res = traverse_mounts(&base);
    if(res != VFS_RESULT_OK) {
        vfs_dentry_put(base);
        return res;
    }

    return resolve_path(base, path->rel_path, follow_final, 0, out_result_dentry);
}

vfs_result_t vfs_lookup(const vfs_path_t* path, bool follow_symlinks, vfs_node_t** out_result_node) {
    vfs_dentry_t* dentry;
    vfs_result_t res = vfs_lookup_dentry(path, follow_symlinks, &dentry);
    if(res != VFS_RESULT_OK)
        return res;

    if(dentry->node == nullptr) {
        vfs_dentry_put(dentry);
        return VFS_RESULT_ERR_NOT_FOUND;
    }

    *out_result_node = vfs_node_get(dentry->node);
    vfs_dentry_put(dentry);
    return VFS_RESULT_OK;
}

vfs_result_t vfs_path_to(vfs_node_t* node, char** out_buf, size_t* out_size) {
    vfs_dentry_t* dentry = dentry_for_node(node);
    if(dentry == nullptr)
        return VFS_RESULT_ERR_NOT_FOUND;

    size_t name_bytes = 0;
    size_t depth = 0;
    for(vfs_dentry_t* d = dentry; d != nullptr; d = d->parent) {
        if(d->name_length > 0) {
            name_bytes += d->name_length;
            depth++;
        }
    }

    size_t path_size = name_bytes + depth + 1;
    if(path_size < 2)
        path_size = 2;
    char* buf = heap_alloc(path_size);

    size_t end = path_size - 1;
    buf[end] = '\0';

    size_t pos = end;
    for(vfs_dentry_t* d = dentry; d != nullptr; d = d->parent) {
        if(d->name_length == 0)
            continue;

        pos -= d->name_length;
        memory_copy(buf + pos, d->name, d->name_length);
        buf[--pos] = '/';
    }
    if(pos == end) {
        buf[0] = '/';
    }

    vfs_dentry_put(dentry);
    *out_buf = buf;
    *out_size = path_size;
    return VFS_RESULT_OK;
}

vfs_result_t vfs_read_dir(vfs_path_t* path, size_t* offset, vfs_dentry_t** out_dentry) {
    vfs_node_t* node;
    vfs_result_t res = vfs_lookup(path, true, &node);
    if(res != VFS_RESULT_OK)
        return res;

    vfs_dentry_t* dir_dentry = dentry_for_node(node);
    if(dir_dentry == nullptr) {
        vfs_node_put(node);
        return VFS_RESULT_ERR_NOT_FOUND;
    }

    vfs_node_t* child_node = nullptr;
    const char* child_name = nullptr;

    lock_acquire(&node->lock);
    res = node->ops->read_dir(node, offset, &child_node, &child_name);
    lock_release(&node->lock);

    if(res != VFS_RESULT_OK) {
        vfs_dentry_put(dir_dentry);
        vfs_node_put(node);
        return res;
    }

    if(child_name == nullptr) {
        *out_dentry = nullptr;
        vfs_dentry_put(dir_dentry);
        vfs_node_put(node);
        return VFS_RESULT_OK;
    }

    rwspinlock_write_t* dir_lock = rwspinlock_lock_write(&dir_dentry->rwspinlock);

    vfs_dentry_t* child_dentry = vfs_dcache_lookup(dir_dentry, child_name);
    if(child_dentry == nullptr) {
        res = vfs_dentry_create(dir_dentry, child_name, child_node, false, &child_dentry);
        if(child_node)
            vfs_node_put(child_node);
        if(res == VFS_RESULT_OK) {
            vfs_dcache_insert(child_dentry);
            vfs_dentry_get(child_dentry);
        }
    } else {
        if(child_node)
            vfs_node_put(child_node);
        if(child_dentry->negative) {
            vfs_dentry_put(child_dentry);
            child_dentry = nullptr;
            res = VFS_RESULT_ERR_NOT_FOUND;
        }
    }

    rwspinlock_unlock_write(dir_lock);

    vfs_dentry_put(dir_dentry);
    vfs_node_put(node);
    *out_dentry = child_dentry;
    return res;
}

static vfs_result_t split_path(const vfs_path_t* path, char** out_parent_path, const char** out_name) {
    const char* rel_path = path->rel_path;
    size_t rel_length = string_length(rel_path);

    if(rel_length == 0 || rel_path[rel_length - 1] == '/')
        return VFS_RESULT_ERR_NOT_DIR;

    size_t name_start = 0;
    for(size_t i = 0; i < rel_length; i++) {
        if(rel_path[i] == '/')
            name_start = i + 1;
    }

    const char* name = rel_path + name_start;
    if(string_compare(name, ".") == 0 || string_compare(name, "..") == 0)
        return VFS_RESULT_ERR_UNSUPPORTED;

    char* parent_path = heap_alloc(name_start + 1);
    if(parent_path == nullptr)
        return VFS_RESULT_ERR_NO_SPACE;
    memory_copy(parent_path, rel_path, name_start);
    parent_path[name_start] = '\0';

    *out_parent_path = parent_path;
    *out_name = name;
    return VFS_RESULT_OK;
}

static vfs_result_t lookup_parent(vfs_node_t* base, const char* parent_path, vfs_dentry_t** out_parent) {
    vfs_dentry_t* parent_dentry;
    vfs_result_t res = vfs_lookup_dentry(&VFS_MAKE_REL_PATH(base, parent_path), true, &parent_dentry);
    if(res != VFS_RESULT_OK)
        return res;

    if(parent_dentry->node == nullptr) {
        vfs_dentry_put(parent_dentry);
        return VFS_RESULT_ERR_NOT_FOUND;
    }

    if(parent_dentry->node->type != VFS_NODE_TYPE_DIR) {
        vfs_dentry_put(parent_dentry);
        return VFS_RESULT_ERR_NOT_DIR;
    }

    *out_parent = parent_dentry;
    return VFS_RESULT_OK;
}

vfs_result_t vfs_create(const vfs_path_t* path, vfs_node_type_t type, vfs_node_permissions_t permissions, vfs_node_t** out_node) {
    char* parent_path;
    const char* name;
    vfs_result_t res = split_path(path, &parent_path, &name);
    if(res != VFS_RESULT_OK)
        return res;

    vfs_dentry_t* parent_dentry;
    res = lookup_parent(path->node, parent_path, &parent_dentry);
    heap_free(parent_path, string_length(parent_path) + 1);
    if(res != VFS_RESULT_OK)
        return res;

    rwspinlock_write_t* parent_lock = rwspinlock_lock_write(&parent_dentry->rwspinlock);

    if(parent_dentry->node->ops->create == nullptr) {
        rwspinlock_unlock_write(parent_lock);
        vfs_dentry_put(parent_dentry);
        return VFS_RESULT_ERR_UNSUPPORTED;
    }

    vfs_node_t* new_node = nullptr;
    lock_acquire(&parent_dentry->node->lock);
    res = parent_dentry->node->ops->create(parent_dentry->node, name, type, permissions, &new_node);
    lock_release(&parent_dentry->node->lock);

    if(res != VFS_RESULT_OK) {
        rwspinlock_unlock_write(parent_lock);
        vfs_dentry_put(parent_dentry);
        return res;
    }

    /// The name was previously a cached lookup miss, forget it so the new entry is visible to lookups
    vfs_dcache_invalidate(parent_dentry, name);

    vfs_dentry_t* new_dentry;
    res = vfs_dentry_create(parent_dentry, name, new_node, false, &new_dentry);
    if(res == VFS_RESULT_OK) {
        /// vfs_dcache_insert takes ownership of the reference
        vfs_dcache_insert(new_dentry);
    }

    rwspinlock_unlock_write(parent_lock);
    vfs_dentry_put(parent_dentry);

    if(res != VFS_RESULT_OK) {
        vfs_node_put(new_node);
        return res;
    }

    if(out_node != nullptr) {
        *out_node = new_node;
    } else {
        vfs_node_put(new_node);
    }

    return VFS_RESULT_OK;
}

vfs_result_t vfs_rename(const vfs_path_t* old_path, const vfs_path_t* new_path) {
    char* old_parent_path;
    char* new_parent_path;
    const char* old_name;
    const char* new_name;

    vfs_result_t res = split_path(old_path, &old_parent_path, &old_name);
    if(res != VFS_RESULT_OK)
        return res;

    res = split_path(new_path, &new_parent_path, &new_name);
    if(res != VFS_RESULT_OK) {
        heap_free(old_parent_path, string_length(old_parent_path) + 1);
        return res;
    }

    if(old_path->node == new_path->node && string_compare(old_parent_path, new_parent_path) == 0 && string_compare(old_name, new_name) == 0) {
        res = VFS_RESULT_OK;
        goto cleanup_paths;
    }

    vfs_dentry_t* old_parent;
    res = lookup_parent(old_path->node, old_parent_path, &old_parent);
    if(res != VFS_RESULT_OK)
        goto cleanup_paths;

    vfs_dentry_t* new_parent;
    res = lookup_parent(new_path->node, new_parent_path, &new_parent);
    if(res != VFS_RESULT_OK)
        goto cleanup_parents;

    if(old_parent->node->ops->rename == nullptr) {
        res = VFS_RESULT_ERR_UNSUPPORTED;
        goto cleanup_all;
    }

    /// lookup_component() returns a cached dentry (including negative ones) for the final component
    vfs_dentry_t* old_dentry = nullptr;
    res = lookup_component(old_parent, old_name, &old_dentry);
    if(res != VFS_RESULT_OK)
        goto cleanup_all;
    if(old_dentry->node == nullptr) {
        vfs_dentry_put(old_dentry);
        old_dentry = nullptr;
        res = VFS_RESULT_ERR_NOT_FOUND;
        goto cleanup_all;
    }

    vfs_dentry_t* new_dentry = nullptr;
    res = lookup_component(new_parent, new_name, &new_dentry);
    if(res != VFS_RESULT_OK && res != VFS_RESULT_ERR_NOT_FOUND)
        goto cleanup_entries;
    if(res == VFS_RESULT_ERR_NOT_FOUND)
        new_dentry = nullptr;
    if(new_dentry != nullptr && new_dentry->node == nullptr) {
        vfs_dentry_put(new_dentry);
        new_dentry = nullptr;
    }
    if(new_dentry == old_dentry) {
        new_dentry = nullptr;
        res = VFS_RESULT_OK;
        goto cleanup_entries;
    }

    /// Two directories can be involved in one rename, always take their locks in the same order
    bool same_parent = old_parent == new_parent;
    vfs_dentry_t* first = same_parent || old_parent < new_parent ? old_parent : new_parent;
    vfs_dentry_t* second = same_parent || old_parent < new_parent ? new_parent : old_parent;

    rwspinlock_write_t* first_lock = rwspinlock_lock_write(&first->rwspinlock);
    rwspinlock_write_t* second_lock = same_parent ? nullptr : rwspinlock_lock_write(&second->rwspinlock);

    lock_acquire(&old_parent->node->lock);
    res = old_parent->node->ops->rename(old_parent->node, old_name, new_parent->node, new_name);
    lock_release(&old_parent->node->lock);

    if(res == VFS_RESULT_OK) {
        /// Both names must be re-resolved from the filesystem after the rename
        vfs_dcache_invalidate(old_parent, old_name);
        vfs_dcache_invalidate(new_parent, new_name);

        vfs_dentry_t* renamed_dentry;
        res = vfs_dentry_create(new_parent, new_name, old_dentry->node, false, &renamed_dentry);
        if(res == VFS_RESULT_OK) {
            /// vfs_dcache_insert takes ownership of the reference
            vfs_dcache_insert(renamed_dentry);
        }
    }

    if(second_lock != nullptr)
        rwspinlock_unlock_write(second_lock);
    rwspinlock_unlock_write(first_lock);

cleanup_entries:
    if(new_dentry != nullptr)
        vfs_dentry_put(new_dentry);
    if(old_dentry != nullptr)
        vfs_dentry_put(old_dentry);
cleanup_all:
    vfs_dentry_put(new_parent);
cleanup_parents:
    vfs_dentry_put(old_parent);
cleanup_paths:
    heap_free(new_parent_path, string_length(new_parent_path) + 1);
    heap_free(old_parent_path, string_length(old_parent_path) + 1);
    return res;
}

vfs_result_t vfs_unlink(const vfs_path_t* path) {
    char* parent_path;
    const char* name;

    vfs_result_t res = split_path(path, &parent_path, &name);
    if(res != VFS_RESULT_OK)
        return res;

    vfs_dentry_t* parent;
    res = lookup_parent(path->node, parent_path, &parent);
    heap_free(parent_path, string_length(parent_path) + 1);
    if(res != VFS_RESULT_OK)
        return res;

    if(parent->node->ops->unlink == nullptr) {
        vfs_dentry_put(parent);
        return VFS_RESULT_ERR_UNSUPPORTED;
    }

    vfs_dentry_t* entry = nullptr;
    res = lookup_component(parent, name, &entry);
    if(res != VFS_RESULT_OK)
        goto cleanup_parent;

    if(entry->node == nullptr) {
        res = VFS_RESULT_ERR_NOT_FOUND;
        goto cleanup_entry;
    }

    rwspinlock_write_t* parent_lock = rwspinlock_lock_write(&parent->rwspinlock);

    lock_acquire(&parent->node->lock);
    res = parent->node->ops->unlink(parent->node, name);
    lock_release(&parent->node->lock);

    if(res == VFS_RESULT_OK)
        vfs_dcache_invalidate(parent, name);

    rwspinlock_unlock_write(parent_lock);

cleanup_entry:
    vfs_dentry_put(entry);
cleanup_parent:
    vfs_dentry_put(parent);
    return res;
}
