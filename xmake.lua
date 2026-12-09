if not _config_project then
    function _config_project(config)
        local batch_size = config["batch_size"]
        if type(batch_size) == "number" and batch_size > 1 and (not _disable_unity_build) then
            add_rules("c.unity_build", {
                batchsize = batch_size
            })
            add_rules("c++.unity_build", {
                batchsize = batch_size
            })
        end
        if type(_config_rules) == "table" then
            add_rules(_config_rules, config)
        end
    end
end

target("mimalloc")
_config_project({
	project_kind = "object",
	no_rtti = true
})
on_load(function(target)
	local function rela(p)
		return path.relative(path.absolute(p, os.scriptdir()), os.projectdir())
	end
	target:add("includedirs", rela("include"), {
		public = true
	})
	-- This is an object target whose objects are merged into the final image (like the CMake
	-- `mimalloc-static` target), so mimalloc is always linked statically: do not define
	-- `MI_SHARED_LIB`/`MI_SHARED_LIB_EXPORT` (that would make the API `__declspec(dllimport)` in
	-- consumers and `dllexport` here, giving LNK4217 "locally defined symbol imported" warnings).
	target:add("defines", "MI_XMALLOC=1", "MI_WIN_NOREDIRECT")
	if is_plat("windows") then
		target:add("syslinks","advapi32", "bcrypt", {public = true})
		target:add("defines", "_CRT_SECURE_NO_WARNINGS")
	elseif is_plat("linux") then
		target:add("syslinks","pthread", "atomic", {public = true})
		-- Compile the explicit MADV_HUGEPAGE advice out of the OS mapping path (this is what
		-- avoids the THP memory bloat/defrag stalls). This is the same single macro that the
		-- CMake build sets through its `MI_NO_THP` option (see `CMakeLists.txt`), which defaults
		-- to ON on Linux -- parity between the build systems means exactly this macro.
		-- It does *not* change the runtime THP policy: `MI_ALLOW_THP` keeps its default (FULL on
		-- Linux), so THP detection, PR_SET_THP_DISABLE, and the minimal purge size are left
		-- untouched (use `MI_ALLOW_THP=OFF` / `MIMALLOC_ALLOW_THP=0` for the irreversible one).
		-- Keep both build files in sync when changing this.
		target:add("defines", "MI_NO_THP")
	else
		target:add("syslinks","pthread", {public = true})
	end
end)
add_headerfiles("include/*.h")
add_files("src/static.c")
target_end()
