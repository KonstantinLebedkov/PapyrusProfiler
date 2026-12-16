# Papyrus Profiler for Open Papyrus and Skyrim 1.7.104

This branch contains the source for **Unified 1.3.2** (SKSE plugin **2.5.2.0**), an unofficial adaptation of [Papyrus Profiler by Dennis Soemers](https://github.com/DennisSoemers/PapyrusProfiler). One DLL selects a profiling backend when Papyrus registers. The start and finish dialogs use the original English text.

## Requirements

Use Skyrim SE 1.7.104, SKSE 2.3.1, Address Library v5 and the scripts, ESP and settings from [Papyrus Profiler](https://www.nexusmods.com/skyrimspecialedition/mods/82770/). Use [NL_CMD](https://www.nexusmods.com/skyrimspecialedition/mods/62497) for console commands. Build the DLL below and let it override the original SKSE/Plugins/PapyrusProfiler.dll. Keep only one profiler DLL active.

[Open Papyrus](https://github.com/Nightfallstorm/OpenPapyrus) is optional. For full chains on Open Papyrus you need a VM build that exposes **GetOpenPapyrusAPI, ABI 3 and OP_CAP_PROFILE_ENTRY** (Native API 0.3.5). The base VM version string alone cannot confirm this. This repository includes the consumer header. The replacement VM and the API provider are separate projects.

| Active VM and capabilities | Backend in PapyrusProfiler.log | bEnableProfiling=1 |
| --- | --- | --- |
| Open Papyrus with synchronous profile entry | OpenPapyrusFullEntry | Optional |
| Open Papyrus with the ABI 1 profiling queue only | OpenPapyrusAPI | Optional |
| Open Papyrus without the native API export | IProfilePolicy | Required |
| Original Skyrim 1.7.104 VM | AttemptFunctionCall | Optional |

The plugin checks who owns the active VM. An invalid API or an unknown VM disables profiling. Full entry samples copy the parent chain while the VM owns the frames, including ancestors already active when recording starts. The queue backend can only reconstruct observed entries. The profiler cannot recover events before registration.

## Build on Windows

Use a VS x64 Native Tools prompt with MSVC, CMake, Ninja and vcpkg. Clone [Zzyxz/CommonLibSSE-NG](https://github.com/Zzyxz/CommonLibSSE-NG) at d4ee41104c391ac4e19093c97c3a76138bf6b55a. Set VCPKG_ROOT and COMMONLIB_SOURCE to your local directories. COMMONLIB_SOURCE must point to the extern/CommonLibSSE subdirectory of that checkout.

~~~bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCOMMONLIB_SOURCE=%COMMONLIB_SOURCE%" "-DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows-static-md
cmake --build build --target PapyrusProfiler
~~~

With dependencies already installed, replace the toolchain and triplet arguments with "-DCMAKE_PREFIX_PATH=%VCPKG_INSTALLED_DIR%/x64-windows-static-md". This produces build/PapyrusProfiler.dll. The build does not deploy to the game. The optional probe requires a separate Papyrus compilation.

## Check a capture

1. Check the VM selection in the SKSE log directory under PapyrusProfiler.log. For the full backend look for OpenPapyrusFullEntry.
2. Run `nl_cmd StartPapyrusProfiling()`, close the console, acknowledge the start dialog and play for a short interval.
3. Run `nl_cmd StopPapyrusProfiling()`. Check PapyrusProfiler/PapyrusProfilerOutput_N.log and the session counters in PapyrusProfiler.log. Look for lost=0, invalidChains=0, partial=0, failures=0 and incomplete=false on the full backend.

The output assigns one count to each distinct path per stack. Repeated entries within that stack contribute to duplicates. The weights do not measure CPU time. Treat an incomplete session as partial data.

For a controlled test, compile [PPUnifiedProbe.psc](probe/PPUnifiedProbe.psc) to Scripts/PPUnifiedProbe.pex and place [PPUnifiedTest.json](probe/PPUnifiedTest.json) in SKSE/Plugins. Run `nl_cmd StartPapyrusProfilingConfig(PPUnifiedTest.json)`, close the console, acknowledge the dialog, wait 10–15 seconds and stop profiling. Look for two results of 42 and PPUnifiedTest PASS with two stacks and eight unique stack/path pairs.

## Validation and credits

The preceding DLL 2.5.1.0 recorded 140,433 entries in a 52.7-second in-game capture on Skyrim 1.7.104 with Open Papyrus 1.1.0 and the full-entry API. It reported zero lost events, invalid chains and partial paths. DLL 2.5.2.0 changes the dialog language and version. Its checks were offline. Other VM versions and long sessions require separate validation.

The original profiler and our changes to it retain the [Apache 2.0 license](LICENSE). The standalone [OpenPapyrusAPI.h](include/OpenPapyrusAPI.h) comes from the Open Papyrus Native API 0.3.5 source distribution with its [separate license](LICENSE-OpenPapyrus.txt). Thanks to Dennis Soemers, Nightfallstorm and the CommonLibSSE-NG contributors. This is an independent fork.

See the [original README](README-upstream.md) for configuration and output examples. Its build instructions apply to the upstream project.
