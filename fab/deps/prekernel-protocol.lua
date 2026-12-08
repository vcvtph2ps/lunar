local c = require("lang_c")
local prekernel_protocol = fab.dependency("prekernel-protocol")

return {
    includes = { c.include_dir(prekernel_protocol / "pre_kernel/public") },
}
