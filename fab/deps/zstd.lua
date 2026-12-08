local c = require("lang_c")
local toolchain = require("fab.toolchain")
local toolchain_flags = require("fab.flags")
local helpers = require("fab.helpers")

local zstd = fab.dependency("zstd")

local zstd_gen_rule = fab.define_rule(
    "gen_zstd_decoder",
    toolchain["python"].path:gsub("@", "@@") .. " @IN@ " .. tostring(zstd) .. " @OUT@",
    "Generating freestanding zstd decoder @OUT@"
)

local zstd_gen_script = fab.resolve_source(fab.project_dir / "scripts/zstd/gen-decoder.py")
local zstd_decoder = zstd_gen_rule:build("zstddeclib.c", { zstd_gen_script }, {}, {
    fab.resolve_source(zstd / "lib/common/zstd_deps.h"),
    fab.resolve_source(zstd / "lib/common/xxhash.h"),
    fab.resolve_source(zstd / "build/single_file_libs/zstddeclib-in.c"),
    fab.resolve_source(zstd / "build/single_file_libs/combine.py"),
})

-- We don't use flags.dependency here, because zstd would be stupidly large and slow at Og
local zstd_flags = helpers.with_flags(toolchain_flags["base"], {
    "-Os",
    "-g0",
    "-fomit-frame-pointer",
    "-fno-sanitize=undefined",
    "-fno-stack-protector",
})


local zstd_object = toolchain["compiler"]:compile_object("zstddeclib.o", zstd_decoder, {}, zstd_flags, "zstddeclib.o.d")

return {
    objects = { zstd_object },
    includes = { c.include_dir(zstd / "lib") }
}
