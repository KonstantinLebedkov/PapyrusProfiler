// Modified for Papyrus Profiler Unified by EvilCreator (2026).
#include <filesystem>
#include <fstream>
#include <thread>
#include <SKSE/SKSE.h>
#include "ProfilingHook.h"

using namespace Profiling;

ProfilingHook& ProfilingHook::GetSingleton() noexcept {
    static ProfilingHook instance;
    return instance;
}

#include "FrameCollector.h"
#include "OpenPapyrusAPI.h"
namespace {
using Policy = RE::BSScript::IProfilePolicy;
using Str = const RE::BSFixedString&;
using Var = const RE::BSScript::Variable&;
using ID = std::uint32_t;
using Callback = void (*)(Policy*, ID, ID, Var, Str, Str, Str);
Callback originalPush{}, originalPop{};
std::atomic<uint64_t> epoch{}; // odd while recording
std::atomic<bool> first{};
FrameCollector frames;
#ifdef PROFILER_OFFLINE_TEST
std::string dialogEvents;
#endif
void showProfileDialog(bool starting) {
#ifdef PROFILER_OFFLINE_TEST
    dialogEvents += starting ? 'S' : 'F';
#else
    // Recording and automatic stop can run on VM workers or a timer.
    if (auto* tasks = SKSE::GetTaskInterface()) {
        tasks->AddTask([starting] {
            RE::DebugMessageBox(starting ? "Papyrus Profiling starts now." :
                                           "Papyrus Profiling is now finished.");
        });
    } else {
        logger::warn("Cannot queue Papyrus profiling dialog without SKSE tasks");
    }
#endif
}
#include "Unified.inl"

template<bool Push>
void collect(ID id, ID depth, const char* type, const char* fn, const std::string* full=nullptr) {
    auto session = epoch.load();
    if (!(session & 1)) return;
    auto& hook = ProfilingHook::GetSingleton();
    std::lock_guard lock(hook.callCountsMapMutex);
    if (epoch.load() != session || !hook.activeConfig) return;
    try {
        if constexpr (!Push) { frames.pop(id, depth); return; }
        using Result = ProfilingHook::ProfilerCallResponse;
        auto response = hook.GetNextCallResponse();
        if (response == Result::LimitHit) {
            if (selected.mode!=Mode::nativeAPI) hook.StopCurrentConfig();
            return;
        }
        auto& cfg = *hook.activeConfig;
        if (response == Result::Record && !hook.printedStartProfileMessage) {
            logger::info("Recording profiler events");
            hook.printedStartProfileMessage = true;
            showProfileDialog(true);
        }
        auto emit=[&](const std::string& trace) {
                if (cfg.writeMode == ProfilingConfig::ProfileWriteMode::WriteLive && hook.outputLogger)
                    hook.outputLogger->info("{} 1", trace);
                else if (cfg.writeMode == ProfilingConfig::ProfileWriteMode::WriteAtEnd)
                    ++frames.counts[trace];
            };
        if (full) {
            ++frames.pushed;
            if (response==Result::Record) frames.store(id,*full,false,cfg,emit);
        } else frames.push(id,depth,type,fn,response==Result::Record,cfg,emit);
        if (cfg.maxNumCalls && hook.numFuncCallsCollected >= cfg.maxNumCalls) {
            if (selected.mode==Mode::nativeAPI) hook.hitLimits=true;
            else hook.StopCurrentConfig();
        }
    } catch (...) { ++frames.failures; }
}

template<bool Push>
void onFrame(Policy* policy, ID id, ID depth, Var self, Str type, Str state, Str fn) {
    (Push ? originalPush : originalPop)(policy, id, depth, self, type, state, fn);
    if constexpr (Push) {
        if (!first.load() && !first.exchange(true)) logger::info("First StackFramePushed, stack={} depth={}", id, depth);
    }
    collect<Push>(id, depth, type.c_str(), fn.c_str());
}
#include "FullEntry.inl"
#include "Cpu.inl"
#include "ApiStream.inl"
#include "Backend.inl"

void ProfilingHook::RunConfig(const std::string& configFile) {
    std::lock_guard lock(callCountsMapMutex);
    // Preserve the ABI 1 subscription only across a direct Start -> Start.
    Carry transfer;
    stream.rotate=activeConfig && stream.token && !entryAPI;
    StopCurrentConfig();

#ifndef PROFILER_OFFLINE_TEST
    if (selected.mode==Mode::unavailable) { logger::error("Cannot start: no VM backend"); return; }
#endif

    std::shared_ptr<ProfilingConfig> config;

    if (configFile.empty()) {
        logger::info("Starting default config.");
        config = std::make_shared<ProfilingConfig>();
    } else {
        logger::info("Loading config: {}", configFile);
        config = std::make_shared<ProfilingConfig>(configFile);
    }

    std::filesystem::path cpuPrefix;
    if (config->cpu && (selected.mode!=Mode::nativeAPI || !cpu::supported())) {
        logger::error("CPU profile unavailable. Requires OP_CAP2_CPU_SLICE and OP_PROFILE_ENTRY. Ordinary profiling remains available.");
        return;
    }
    if (config->failedLoadFromFile) {
        logger::error("Not running config because it failed to load: {}", configFile);
        config.reset();
    } else {
        if (config->writeMode == ProfilingConfig::ProfileWriteMode::WriteAtEnd ||
            config->writeMode == ProfilingConfig::ProfileWriteMode::WriteLive) {
            // Create new output logger
#ifdef PROFILER_OFFLINE_TEST
            std::optional<std::filesystem::path> basePath = "test-output";
#else
            auto basePath = SKSE::log::log_directory();
            if (!basePath) { logger::error("Missing log directory"); return; }
            *basePath /= SKSE::PluginDeclaration::GetSingleton()->GetName();
#endif
            auto path = *basePath / std::format("{}_{}.log", config->outFilename, 0);

            if (std::filesystem::exists(path)) {
                // File already exists. We'll see if we can find a suffix that doesn't exist, or
                // otherwise reuse the oldest file.
                int idxToUse = 0;
                auto oldestWriteTime = std::filesystem::last_write_time(path);

                for (int i = 1; i <= config->maxFilepathSuffix; ++i) {
                    path = *basePath / std::format("{}_{}.log", config->outFilename, i);
                    if (!std::filesystem::exists(path)) {
                        // File with this suffix doesn't exist yet, just use this.
                        idxToUse = i;
                        break;
                    } else {
                        const auto writeTime = std::filesystem::last_write_time(path);
                        if (writeTime < oldestWriteTime) {
                            // This index has an older last-write-time, so use this
                            idxToUse = i;
                            oldestWriteTime = writeTime;
                        }
                    }
                }

                path = *basePath / std::format("{}_{}.log", config->outFilename, idxToUse);
            }

            if (config->cpu) {
                std::filesystem::create_directories(*basePath);
                cpuPrefix=path.replace_extension();
            } else {
            outputLogger = std::make_unique<spdlog::logger>(
                config->outFilename, std::make_unique<spdlog::sinks::basic_file_sink_mt>(path.string(), true));

            outputLogger->set_level(spdlog::level::info);
            outputLogger->flush_on(spdlog::level::info);
            outputLogger->set_pattern("%v");
            }
        }
    }

    if (config) {
        activeConfigStartTime = std::chrono::steady_clock::now();

        // Do this assignment at the end for thread-safety, want everything fully
        // initialised/processed first.
        activeConfig = config;
        if (!config->cpu) transfer.restore();
        ++epoch;
        const bool cpuTest=config->cpu && !_stricmp(configFile.c_str(),"PPCPUTest.json");
        if (config->cpu) {
            if (!cpu::start(*this,std::move(cpuPrefix),cpuTest)) {
                ++epoch;
                activeConfig.reset();
                ResetData();
                return;
            }
        } else if (selected.mode==Mode::nativeAPI && !stream.start(epoch.load())) {
            StopCurrentConfig();
            return;
        }
        logger::info("Session={} backend={} output={}",epoch.load(),backend(),config->outFilename);
        if (cpuTest || (!config->cpu && !_stricmp(configFile.c_str(),"PPUnifiedTest.json"))) {
            probe.running=true;
#ifndef PROFILER_OFFLINE_TEST
            if (auto* tasks=SKSE::GetTaskInterface())
                tasks->AddTask([session=epoch.load()] { dispatchProbe(session); });
            else logger::error("Missing SKSE task interface");
#endif
        }
    }
}

void ProfilingHook::StopCurrentConfig() {
    std::lock_guard lock(callCountsMapMutex);
    if (activeConfig.get()) {
        if (activeConfig->cpu) {
            cpu::stop();
            if (epoch.load() & 1) ++epoch;
            activeConfig.reset();
            ResetData();
            return;
        }
        if (selected.mode==Mode::nativeAPI) stream.stop(*this);
        if (epoch.load() & 1) ++epoch;
        logger::info("backend={} pushes={} skipped={} recorded={} unique={} duplicates={} partial={} partialUnique={} failures={}",
            backend(), frames.pushed, numSkippedCalls, numFuncCallsCollected, frames.accepted, frames.duplicates, frames.partial, frames.partialUnique, frames.failures);
        if (!frames.pushed) logger::warn("Empty session backend={} firstEventSeen={}. Check selected provider and event delivery.",backend(),first.load());
        if (probe.running) {
            logger::info("PPUnifiedTest {} backend={} queued={} completed={} correct={} stacks={} unique={} duplicates={} failures={}",
                probe.pass(frames) && !stream.broken && !stream.truncated && !stream.resets ? "PASS" : "FAIL", backend(), probe.queued, probe.completed, probe.correct,
                frames.seen.size(), frames.accepted, frames.duplicates, frames.failures);
        }
        // First stop already-active config
        hitLimits = true;  // Set this to true so we stop interacting with hooked calls for now.
        if (outputLogger) {
            // Let already-active config finish any writing if it wants to
            if (activeConfig->writeMode == ProfilingConfig::ProfileWriteMode::WriteAtEnd) {
                for (const auto& [trace, count] : frames.counts)
                    outputLogger->info("{} {}", trace, count);
            }
            outputLogger->flush();
            outputLogger.reset();
        }

        activeConfig.reset();
        if (printedStartProfileMessage) showProfileDialog(false);
        logger::info("Papyrus profiling finished.");
    }

    ResetData();
}

void ProfilingHook::ResetData() {
    std::lock_guard lock(callCountsMapMutex);
    if (stream.rotate && stream.token && Carry::target) Carry::target->save();
    stream = {};
    probe = {};
    frames = {};
    numFuncCallsCollected = 0;
    numSkippedCalls = 0;


    hitLimits = false;
    printedStartProfileMessage = false;
}

ProfilingHook::ProfilerCallResponse ProfilingHook::GetNextCallResponse() {
    std::lock_guard lock(callCountsMapMutex);
    Profiling::ProfilingConfig* const config = activeConfig.get();
    if (!config) {
        return ProfilerCallResponse::Skip;
    }

    // All the following we want to synchronize, for reading/writing of
    // numSkippedCalls and numFuncCallsCollected, and return appropriate
    // responses.


    {


        if (hitLimits) {
            return ProfilerCallResponse::LimitExceeded;
        }

        if (config->numSkipCalls > 0 && numSkippedCalls < config->numSkipCalls) {
            ++numSkippedCalls;
            return ProfilerCallResponse::Skip;
        }

        if (config->numSkipSeconds > 0) {
            const auto currentTime = selected.mode==Mode::nativeAPI ? eventTime : Clock::now();
            const auto elapsedTime =
                std::chrono::duration_cast<std::chrono::seconds>(currentTime - activeConfigStartTime).count();

            if (elapsedTime < config->numSkipSeconds) {
                ++numSkippedCalls;
                return ProfilerCallResponse::Skip;
            }
        }

        if (config->maxNumCalls > 0 && numFuncCallsCollected >= config->maxNumCalls) {
            hitLimits = true;
            return ProfilerCallResponse::LimitHit;
        }

        if (config->maxNumSeconds > 0) {
            const auto currentTime = selected.mode==Mode::nativeAPI ? eventTime : Clock::now();
            const auto elapsedTime =
                std::chrono::duration_cast<std::chrono::seconds>(currentTime - activeConfigStartTime).count();

            if (elapsedTime >= config->maxNumSeconds) {
                hitLimits = true;
                return ProfilerCallResponse::LimitHit;
            }
        }

        ++numFuncCallsCollected;
    }

    return ProfilerCallResponse::Record;
}
