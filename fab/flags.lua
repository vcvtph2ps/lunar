local helpers = require("fab.helpers")

local base_flags = {
    "-std=gnu23",
    "-ffreestanding",
    "-fno-strict-aliasing",
    "-Wimplicit-fallthrough",
    "-Wmissing-field-initializers",
    "-fdiagnostics-color=always",
    "-DUACPI_OVERRIDE_CONFIG",
}

local warning_flags = {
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
    "-Wmissing-noreturn",
}

local optmization_flags
if opt_build_type == "debug" then
    table.insert(base_flags, "-D__DEBUG__")
    optmization_flags = { "-Og", "-g", "-fno-lto", "-fno-omit-frame-pointer" }
else
    table.insert(base_flags, "-D__RELEASE__")
    optmization_flags = { "-O3", "-flto", "-g" }
end

local target_flags
if opt_arch == "riscv64" then
    target_flags = {
        "--target=riscv64-none-elf",
        "-march=rv64imac_zicsr_zifencei_zihintpause",
        "-mabi=lp64",
        "-mcmodel=medlow",
        "-mstrict-align"
    }
else
    target_flags = {
        "--target=x86_64-none-elf",
        "-mno-red-zone",
        "-mgeneral-regs-only",
        "-mabi=sysv",
        "-mcmodel=kernel",
    }
end

local protection_flags
if opt_build_type == "debug" then
    protection_flags = { "-fsanitize=undefined", "-fstack-protector-all" }
else
    protection_flags = { "-fsanitize=alignment", "-fstack-protector-strong" }
end

table.extend(base_flags, target_flags)
table.extend(base_flags, protection_flags)

local dependency_flags = helpers.with_flags(base_flags, optmization_flags)
local kernel_flags = helpers.with_flags(base_flags, warning_flags)
table.extend(kernel_flags, optmization_flags)

return {
    ["base"] = base_flags,
    ["dependency"] = dependency_flags,
    ["kernel"] = kernel_flags,
}
