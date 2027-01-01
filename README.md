# Elden Rim - Nightreign Duchess Skills

Source for **NightreignDuchessSkills.dll** [1.4.0](version.txt), the SKSE plugin behind the Duchess’s **Restage** and **Finale** in Skyrim Special Edition.

The [src](src/) directory contains the plugin source. To play, install the full mod with its matching ESP, animations, models, sounds and effect data. These assets are distributed separately from the source.

## How the skills work

- **[Restage](src/Restage.cpp)** records the last three seconds of damage dealt by the player, followers and summons. Each nearby eligible enemy takes 50% of each hit again, with the original intervals preserved. [Phantoms](src/RestageArt.cpp) retrace the movements of up to five enemies. The visual limit does not cap damage targets.
- **[Finale](src/Finale.cpp)** conceals the player, nearby followers and summons for 15 seconds. Attacking and casting do not break concealment. [Detection](src/Detection.cpp) handles how enemies lose track of concealed targets. [StageDirector](src/StageDirector.cpp) coordinates the cast and its effects.
- **[Elden Rim integration](src/Rim.cpp)** manages Incantation costs and independent cooldowns. [Equipment handling](src/GearDisplay.cpp) temporarily stows held items during the animations.

## 女爵技能

这里提供《上古卷轴 5》女爵技能的 SKSE 主插件源码。游玩时需要完整 Mod、环战技及配套前置。插件入口见 [main.cpp](src/main.cpp)，运行时版本判断见 [DuchessLayout.h](src/DuchessLayout.h)。

| 技能 | 咒术消耗 | 冷却 | 效果 |
| --- | ---: | ---: | --- |
| 重演 | 1 | 12 秒 | 按原命中间隔逐笔追加最近 3 秒有效伤害的 50%。最多显示五个幻影，其他有效目标照常结算。 |
| 落幕之章 | 5 | 60 秒 | 第三人称地面施放。自身、附近随从和召唤物隐匿 15 秒，攻击和施法不会破隐。 |

## Build / 构建

Use Windows x64, Visual Studio C++ tools with a Windows SDK, Git and xmake 3.1.3. Run these commands from the repository root in a fresh checkout. The dependency is pinned to [CommonLibSSE-NG at ade595f](https://github.com/alandtse/CommonLibSSE-NG/commit/ade595f0019b01995f92dc5806cebacbca4edb35).

```powershell
git clone --no-checkout --filter=blob:none https://github.com/alandtse/CommonLibSSE-NG lib/commonlibsse-ng
git -C lib/commonlibsse-ng checkout --detach ade595f0019b01995f92dc5806cebacbca4edb35
git -C lib/commonlibsse-ng submodule update --init --recursive
xmake f -y -p windows -a x64 -m releasedbg --skyrim_vr=n
xmake -y
```

Output is `build/windows/x64/releasedbg/NightreignDuchessSkills.dll`. CommonLibSSE-NG generates the plugin metadata and the SKSE query and version exports. The load entry point is in [main.cpp](src/main.cpp).

[构建配置](xmake.lua)使用与 1.4.0 相同的 CommonLibSSE-NG 提交。[手动构建工作流](.github/workflows/build.yml)检查版本、DLL 属性和 SKSE 导出，只读访问仓库。运行游戏时还需要匹配游戏版本的 SKSE 和 Address Library。
