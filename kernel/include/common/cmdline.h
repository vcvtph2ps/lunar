#pragma once

#include <common/init.h>
#include <stdbool.h>

void cmdline_parse(const char* cmdline);

[[nodiscard]] bool cmdline_get_stop_at_stage(init_stage_t* stage);

/// @brief Get the init binary/script path requested with init=, if any
/// @param path If not null, receives a pointer to the requested path
/// @return Whether an init= option was supplied
[[nodiscard]] bool cmdline_get_init_path(const char** path);
