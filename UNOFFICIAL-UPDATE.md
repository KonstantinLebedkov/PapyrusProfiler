> Historical notes for the earlier 1.0.0 branch. See [Unified 1.3.2](README.md) for current instructions.

# Unofficial Update - Papyrus Profiler 1.0.0

This branch contains the C++ source used for the DLL in the [Nexus Mods package](https://www.nexusmods.com/skyrimspecialedition/mods/201163). It is an unofficial update of [Papyrus Profiler](https://github.com/DennisSoemers/PapyrusProfiler) by Dennis Soemers. The source remains under the upstream Apache-2.0 license; see `LICENSE`. The package version is 1.0.0; the SKSE plugin reports version 2.1.1.

## Changes

- Builds against CommonLibSSE-NG with Address Library v5 support for Skyrim 1.7.104 and SKSE 2.3.1.
- Exports `SKSEPlugin_Version` with Address Library and v5 flags, retaining the legacy query/load exports.
- Updates CMake and dependency calls for current CommonLibSSE-NG, SimpleIni, yaml-cpp and fmt.
- Keeps the profiler's original hook and profiling behavior; this is a native DLL overlay for the original mod. The original mod supplies its INI, scripts, and ESP.

## Build reference

The published DLL was built on Windows with MSVC 19.51, CMake/Ninja Release, vcpkg, and [Zzyxz/CommonLibSSE-NG](https://github.com/Zzyxz/CommonLibSSE-NG) commit `d4ee41104c391ac4e19093c97c3a76138bf6b55a` (`extern/CommonLibSSE` source). Set `COMMONLIB_SOURCE` to that directory and `CMAKE_TOOLCHAIN_FILE` to the vcpkg toolchain when configuring this project. The `COMMONLIB_SOURCE` default in `CMakeLists.txt` reflects the original build workspace and should be overridden on other machines. The vcpkg registry baselines are recorded in `vcpkg-configuration.json`.

Only `SKSE/Plugins/PapyrusProfiler.dll` from this build is installed by the update. The Nexus package also contains FOMOD/Vortex metadata, an image and license notices; it is not a source archive. The DLL was statically checked, but loading and profiling in-game have not been verified.
