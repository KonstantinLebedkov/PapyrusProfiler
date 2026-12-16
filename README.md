# Papyrus Profiler for Open Papyrus and Skyrim 1.7.104

This branch contains the source for **Unofficial Update - Papyrus Profiler 1.4.1 RC1** (SKSE plugin **2.6.0.0**), an unofficial adaptation of [Papyrus Profiler by Dennis Soemers](https://github.com/DennisSoemers/PapyrusProfiler). One DLL selects a profiling backend when Papyrus registers. The start and finish dialogs use the original English text.

## Requirements

Use Skyrim SE 1.7.104, SKSE 2.3.1, Address Library v5 and the scripts, ESP and settings from [Papyrus Profiler](https://www.nexusmods.com/skyrimspecialedition/mods/82770/). Use [NL_CMD](https://www.nexusmods.com/skyrimspecialedition/mods/62497) for console commands. Install the [release candidate](https://github.com/KonstantinLebedkov/PapyrusProfiler/releases/tag/v1.4.1-rc.1) after the original mod or build the DLL below. Let the new DLL override the original SKSE/Plugins/PapyrusProfiler.dll. Keep only one profiler DLL active.

[Open Papyrus](https://github.com/Nightfallstorm/OpenPapyrus) is optional. For full chains on Open Papyrus you need a VM build that exposes **GetOpenPapyrusAPI, ABI 3 and OP_CAP_PROFILE_ENTRY** (introduced in Native API 0.3.5). The base VM version string alone cannot confirm this. This repository includes the consumer header. The replacement VM and the API provider are separate projects.

| Active VM and capabilities | Backend in PapyrusProfiler.log | bEnableProfiling=1 |
| --- | --- | --- |
| Open Papyrus with synchronous profile entry | OpenPapyrusFullEntry | Optional |
| Open Papyrus with the ABI 1 profiling queue only | OpenPapyrusAPI | Optional |
| Open Papyrus without the native API export | IProfilePolicy | Required |
| Original Skyrim 1.7.104 VM | AttemptFunctionCall | Optional |

The plugin checks who owns the active VM. An invalid API or an unknown VM disables profiling. Full entry samples copy the parent chain while the VM owns the frames, including ancestors already active when recording starts. The queue backend can only reconstruct observed entries. The profiler cannot recover events before registration.

## CPU profiling

The RC installer includes three JSON files and the compiled probe. When building manually, copy all three JSON files from [probe](probe) to Data/SKSE/Plugins and compile PPUnifiedProbe.psc into Data/Scripts/PPUnifiedProbe.pex for the two tests.

CPU capture is optional. Use a [separate Open Papyrus provider](https://github.com/KonstantinLebedkov/OpenPapyrus/releases) with execution intervals. **Check for CPU execution intervals available=true in PapyrusProfiler.log.** The original VM and ordinary Native API 0.3.7 lack this feature. The CPU prototype was tested on Open Papyrus 1.1.0. Follow the provider's new-game instructions if switching VMs. See [the interval contract](CPU.md).

| Console command | Purpose |
| --- | --- |
| `nl_cmd StartPapyrusProfilingConfig(PPCPU.json)` | Profile CPU for up to 60 seconds. Recording stops automatically. |
| `nl_cmd StartPapyrusProfilingConfig(PPCPUTest.json)` | Run the controlled CPU probe. Stop manually after 10–15 seconds. Expect PPCPUTest PASS and 16 calls. |
| `nl_cmd StartPapyrusProfilingConfig(PPUnifiedTest.json)` | Run the ordinary call-path probe. Stop manually after 10–15 seconds. |
| `nl_cmd StopPapyrusProfiling()` | Stop the current capture early or end a manual test. |

Close the console and acknowledge the dialog promptly. The CPU timer includes time spent in menus. Wait for the finish dialog and **CPU report saved** before starting another session.

Find PPCPU_N files in the PapyrusProfiler subfolder of your SKSE logs. Start with **.functions.tsv** for functions and **.paths.tsv** for call chains. Sort by self_cycles to find expensive work or inclusive_cycles to include child calls. Adding inclusive values across rows double counts shared work. Short intervals can show zero milliseconds because Windows reports thread time in discrete increments. Cycles can help compare repeated captures of the same scene. They do not measure the whole process or time waiting for latent results.

The **.log** summary should show incomplete=false. The three FlameGraph inputs use actual entries including repeats (.calls.folded), thread CPU time in 100 ns units (.cpu100ns.folded) and cycles (.cycles.folded). The ordinary capture below uses a different counting rule.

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

The 2.6.0 development build recorded 77,664 calls in a CPU capture on Skyrim 1.7.104 with the 1.1.0 CPU prototype. No dropped intervals or clock errors were reported. A separate ordinary capture recorded 152,067 entries with no reported losses or partial paths. The RC was rebuilt from the same profiling code and checked offline. The final archive, other providers and measurement overhead still need in-game testing.

The original profiler and our changes to it retain the [Apache 2.0 license](LICENSE). The standalone [OpenPapyrusAPI.h](include/OpenPapyrusAPI.h) adapts the Open Papyrus Native API header for the CPU extension with its [separate license](LICENSE-OpenPapyrus.txt). Thanks to Dennis Soemers, Nightfallstorm and the CommonLibSSE-NG contributors. This is an independent fork.

See the [original README](README-upstream.md) for configuration and output examples. Its build instructions apply to the upstream project.
