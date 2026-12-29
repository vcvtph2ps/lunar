local c = require("lang_c")
local toolchain_flags = require("fab.flags")
local helpers = require("fab.helpers")

local uacpi = fab.dependency("uacpi")

local flags = toolchain_flags["dependency"]
if opt_arch == "ia64" then
    flags = helpers.with_flags(flags, { "-fno-sanitize=alignment" })
end
local sources = sources(uacpi:glob("source/*.c"))
local includes = { c.include_dir(uacpi / "include"), c.include_dir(fab.project_dir / "kernel/include"), }

local uacpi_objects = helpers.compile_sources(sources, flags, includes, "")

return {
    objects = uacpi_objects,
    includes = { c.include_dir(uacpi / "include") }
}
