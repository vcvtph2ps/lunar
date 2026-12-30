opt_arch = fab.option("arch", { "x86_64", "riscv64", "ia64" }) or "x86_64"
opt_build_type = fab.option("buildtype", { "debug", "debugopt", "release" }) or "debug"

local c = require("lang_c")
local toolchain = require("fab.toolchain")
local flags = require("fab.flags")
local helpers = require("fab.helpers")

---@type table[]
local deps = {
    require("fab.deps.prekernel-protocol"),
    require("fab.deps.flanterm"),
    require("fab.deps.uacpi"),
    require("fab.deps.zstd")
}

if opt_arch == "riscv64" then
    deps[#deps + 1] = require("fab.deps.libfdt")
end

local function include_dirs()
    local result = {
        c.include_dir(fab.project_dir / "kernel/include"),
        c.include_dir(fab.project_dir / "third_party"),
    }

    for _, dep in ipairs(deps) do
        if dep.includes ~= nil then
            table.extend(result, dep.includes)
        end
    end

    return result
end

local kernel_include_dirs = include_dirs()

local common_sources = sources((fab.project_dir / "kernel/src/"):glob("**/*.c", "!arch/**"))
local arch_sources = sources((fab.project_dir / "kernel/src/arch/" / opt_arch):glob("**/*.c"))
local arch_asm_sources = sources((fab.project_dir / "kernel/src/arch/" / opt_arch):glob("**/*.S"))

local kernel_c_sources = {}
table.extend(kernel_c_sources, common_sources)
table.extend(kernel_c_sources, arch_sources)

local objects = helpers.compile_sources(kernel_c_sources, flags["kernel"], kernel_include_dirs, "")
table.extend(objects, helpers.compile_sources(arch_asm_sources, flags["asm"], kernel_include_dirs, ""))
for _, dep in ipairs(deps) do
    if dep.objects ~= nil then
        table.extend(objects, dep.objects)
    end
end

local kernel = toolchain["ld"]:link("kernel.elf", objects, {
    "-znoexecstack",
}, fab.resolve_source(fab.project_dir / "support" / (opt_arch .. ".lds")))

return {
    ["kernel.elf"] = kernel,
}
