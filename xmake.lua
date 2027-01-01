-- 女爵主插件。依赖提交及编译命令见 README.md 与 .github/workflows/build.yml。
set_xmakever("3.0.0")
includes("lib/commonlibsse-ng")

set_project("NightreignDuchessSkills")
set_version("1.4.0")
set_languages("c++23")
set_encodings("utf-8")
add_rules("mode.debug", "mode.releasedbg")
add_cxflags("/Zc:preprocessor", "/bigobj")

target("NightreignDuchessSkills")
    add_deps("commonlibsse-ng")
    add_rules("commonlibsse-ng.plugin", {
        name = "NightreignDuchessSkills",
        author = "Hyperionxu",
        description = "Duchess - Restage and Finale"
    })
    add_mrcflags("-c65001", {force = true})
    add_includedirs("src")
    add_files("src/*.cpp")
    add_headerfiles("src/*.h", "src/*.inc")
    set_pcxxheader("src/pch.h")
