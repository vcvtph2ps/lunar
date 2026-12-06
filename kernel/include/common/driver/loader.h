#pragma once

#include <common/fs/vfs.h>

/**
 * @brief Load and execute a kernel driver from the given VFS node
 * @param node VFS node of the driver object
 * @return true if the driver was loaded and executed, else false
 */
bool loader_load_driver(vfs_node_t* node);
