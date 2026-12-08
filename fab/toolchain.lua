local toolchain_defs = {
    ["x86_64"] = {
        compiler = "clang",
        linker = "ld.lld",
        objcopy = "llvm-objcopy"
    },
    ["riscv64"] = {
        compiler = "clang",
        linker = "ld.lld",
        objcopy = "llvm-objcopy"
    }
}

local c = require("lang_c")
local linker = require("ld")

local compiler
local toolchain_is_clang

if toolchain_defs[opt_arch].compiler == "clang" then
    compiler = c.get_clang()
    toolchain_is_clang = true
else
    compiler = c.get_gcc(toolchain_defs[opt_arch].compiler)
end

local ld = linker.get_linker(toolchain_defs[opt_arch].linker)
local objcopy_binary = fab.which(toolchain_defs[opt_arch].objcopy)
local python = fab.which("python3")

assert(compiler ~= nil, "No C compiler found")
assert(ld ~= nil, "No linker found")
assert(objcopy_binary ~= nil, "No viable objcopy found")
assert(python ~= nil, "No python3 found")

return {
    ["toolchain_is_clang"] = toolchain_is_clang,
    ["compiler"] = compiler,
    ["ld"] = ld,
    ["objcopy_binary"] = objcopy_binary,
    ["python"] = python
}
