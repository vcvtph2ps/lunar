local toolchain = require("fab.toolchain")

local function compile_sources(srcs, flags, directories, prefix)
    local objects = {}
    for _, source in ipairs(srcs) do
        local name = prefix .. generator_artifact_name(source) .. ".o"
        table.insert(objects, toolchain["compiler"]:compile_object(name, source, directories, flags, name .. ".d"))
    end
    return objects
end

-- @brief Return a copy of `flags` with `extra` appended.
local function with_flags(flags, extra)
    local result = {}
    table.extend(result, flags)
    table.extend(result, extra)
    return result
end

return {
    ["compile_sources"] = compile_sources,
    ["with_flags"] = with_flags
}
