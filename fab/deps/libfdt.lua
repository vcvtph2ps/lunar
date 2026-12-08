local c = require("lang_c")
local libfdt = fab.dependency("libfdt")

return {
    includes = { c.include_dir(libfdt / "libfdt"), c.include_dir(libfdt) },
}
