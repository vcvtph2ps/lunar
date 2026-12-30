local helpers = require("fab.helpers")
local toolchain = require("fab.toolchain")
local base_flags = {
    "-std=gnu23",
    "-ffreestanding",
    "-fno-strict-aliasing",
    "-Wimplicit-fallthrough",
    "-Wmissing-field-initializers",
    "-fdiagnostics-color=always",
    "-DUACPI_OVERRIDE_CONFIG",
}

local warning_flags
if toolchain["toolchain_is_clang"] then
    warning_flags = {
        "-Wall",
        "-Wextra",
        "-Wvla",
        "-Werror",
        "-Wno-language-extension-token",
        "-Wno-gnu-zero-variadic-macro-arguments",
        "-Wno-gnu-statement-expression-from-macro-expansion",
        "-Wno-extra-semi",
        "-Wno-error=unused-function",
        "-Wmissing-prototypes",
        "-Wdocumentation",
        "-Wno-error=documentation",
        "-Wmissing-noreturn",
    }
else
    warning_flags = {
        "-Wall",
        "-Wextra",
        "-Wvla",
        "-Werror",
        "-Wno-error=unused-function",
        "-Wmissing-prototypes",
        "-Wno-error=maybe-uninitialized"
    }
end

local optmization_flags
if opt_build_type == "debug" then
    table.insert(base_flags, "-D__DEBUG__")
    optmization_flags = { "-Og", "-g", "-fno-lto", "-fno-omit-frame-pointer" }
elseif opt_build_type == "debugopt" then
    table.insert(base_flags, "-D__DEBUG__")
    optmization_flags = { "-O2", "-g", "-fno-lto", "-fno-omit-frame-pointer" }
else
    table.insert(base_flags, "-D__RELEASE__")
    optmization_flags = { "-O3", "-g" }

    if opt_arch ~= "ia64" then
        table.insert(optmization_flags, "-flto")
    else
        table.insert(optmization_flags, "-fno-lto")
    end
end

local target_flags
if opt_arch == "x86_64" then
    target_flags = {
        "--target=x86_64-none-elf",
        "-mno-red-zone",
        "-mgeneral-regs-only",
        "-mabi=sysv",
        "-mcmodel=kernel",
    }
elseif opt_arch == "riscv64" then
    target_flags = {
        "--target=riscv64-none-elf",
        "-march=rv64imac_zicsr_zifencei_zihintpause",
        "-mabi=lp64",
        "-mcmodel=medlow",
        "-mstrict-align"
    }
elseif opt_arch == "ia64" then
    target_flags = {
        "-fno-optimize-sibling-calls",
        "-ffixed-r13",
        "-mconstant-gp",
        "-mfixed-range=f16-f127",
    }
end


local protection_flags
if opt_build_type == "debug" then
    if opt_arch == "ia64" then
        protection_flags = { "-fsanitize=undefined" }
    else
        protection_flags = { "-fsanitize=undefined", "-fstack-protector-all" }
    end
elseif opt_build_type == "debugopt" then
    if opt_arch == "ia64" then
        protection_flags = { "-fsanitize=alignment" }
    else
        protection_flags = { "-fsanitize=alignment", "-fstack-protector-strong" }
    end
else
    if opt_arch == "ia64" then
        protection_flags = { "-fsanitize=alignment" }
    else
        protection_flags = { "-fsanitize=alignment", "-fstack-protector-strong" }
    end
end

table.extend(base_flags, target_flags)
table.extend(base_flags, protection_flags)
local dependency_flags = helpers.with_flags(base_flags, optmization_flags)

local kernel_flags = {}
table.extend(kernel_flags, base_flags)
table.extend(kernel_flags, warning_flags)
table.extend(kernel_flags, optmization_flags)

local asm_flags = {}
table.extend(asm_flags, kernel_flags)
if opt_arch == "ia64" then
    table.insert(asm_flags, "-Wa,--fatal-warnings")
end

if opt_arch == "ia64" then
    local nofp_clz_shim = {
        "-include",
        tostring(fab.project_dir / "kernel/include/arch/ia64/internal/nofp_clz.h"),
    }
    table.extend(kernel_flags, nofp_clz_shim)
    table.extend(base_flags, nofp_clz_shim)
    table.extend(dependency_flags, nofp_clz_shim)
end

return {
    ["base"] = base_flags,
    ["dependency"] = dependency_flags,
    ["kernel"] = kernel_flags,
    ["asm"] = asm_flags,
}
