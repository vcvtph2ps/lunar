local c = require("lang_c")
local toolchain_flags = require("fab.flags")
local helpers = require("fab.helpers")

local flanterm = fab.dependency("flanterm")

local flags = helpers.with_flags(toolchain_flags["dependency"], { "-DFLANTERM_FB_DISABLE_BUMP_ALLOC" })
local sources = sources(flanterm:glob("src/*.c"))
local includes = { c.include_dir(flanterm / "src") }

local objects = helpers.compile_sources(sources, flags, includes, "")

return {
    objects = objects,
    includes = { c.include_dir(flanterm / "src") }
}
