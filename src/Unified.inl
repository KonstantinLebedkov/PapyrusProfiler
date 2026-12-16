using VM = RE::BSScript::IVirtualMachine;
enum class Mode { unavailable, legacy, policy, nativeAPI };
constexpr Mode choose(bool gameVM, bool openVM) {
    return gameVM ? Mode::legacy : openVM ? Mode::policy : Mode::unavailable;
}
using Clock=std::chrono::steady_clock;
Clock::time_point eventTime{};
const OP_API* api{};
const OP_API_V2* entryAPI{};
const OP_API_V2* negotiateEntry(OP_GetAPI get,const void* vm) {
    auto p=get ? get(OP_ABI_V3) : nullptr;
    if (!p || p->abi!=OP_ABI_V3 || p->size<offsetof(OP_API_V2,retire)+sizeof(void*) ||
        !(p->capabilities & OP_CAP_PROFILE_ENTRY) || !p->owns_vm || !p->owns_vm(vm)) return nullptr;
    auto table=reinterpret_cast<const OP_API_V2*>(p);
    return table->listen && table->retire ? table : nullptr;
}
const OP_API* negotiate(OP_GetAPI get, const void* vm) {
    auto* p=get ? get(OP_ABI_V1) : nullptr;
    if (!p || p->abi!=OP_ABI_V1 || p->size<sizeof(OP_API) || !(p->capabilities & OP_CAP_PROFILE)
        || !p->subscribe || !p->read || !p->unsubscribe || !p->owns_vm || !p->owns_vm(vm)) return nullptr;
    return p;
}
struct Selection {
    std::once_flag once;
    Mode mode = Mode::unavailable;
    template<class F> void init(F install) {
        std::call_once(once, [&] {
            try { mode = install(); }
            catch (...) { logger::error("VM selection failed. Profiling disabled."); }
        });
    }
};
Selection selected;
VM* boundVM{};
const char* backend() {
    return selected.mode == Mode::nativeAPI ? (entryAPI ? "OpenPapyrusFullEntry" : "OpenPapyrusAPI") : selected.mode == Mode::legacy ? "AttemptFunctionCall" :
        selected.mode == Mode::policy ? "IProfilePolicy" : "disabled";
}
struct Probe {
    unsigned queued{}, completed{}, correct{};
    bool running{};
    bool pass(const FrameCollector& f) const {
        if (queued != 2 || completed != 2 || correct != 2 || f.failures ||
            f.accepted != 8 || f.seen.size() != 2 || f.counts.size() != 4) return false;
        for (auto expected : {"PPUnifiedProbe.Run", "PPUnifiedProbe.Run;PPUnifiedProbe.Branch",
            "PPUnifiedProbe.Run;PPUnifiedProbe.Branch;PPUnifiedProbe.Leaf",
            "PPUnifiedProbe.Run;PPUnifiedProbe.Leaf"}) {
            if (std::none_of(f.counts.begin(), f.counts.end(), [&](const auto& item) {
                return item.second == 2 && !_stricmp(expected, item.first.c_str());
            })) return false;
        }
        return f.duplicates >= 8;
    }
};
Probe probe;
struct ResultCallback final : RE::BSScript::IStackCallbackFunctor {
    uint64_t session;
    explicit ResultCallback(uint64_t s) : session(s) {}
    void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
    void operator()(RE::BSScript::Variable result) override {
        std::lock_guard lock(ProfilingHook::GetSingleton().callCountsMapMutex);
        if (epoch.load() != session || !probe.running) return;
        auto value = result.IsInt() ? result.GetSInt() : -1;
        ++probe.completed;
        probe.correct += value == 42;
        logger::info("Probe result={} expected=42 completed={}/2", value, probe.completed);
    }
};
void dispatchProbe(uint64_t session) {
    if (session != epoch.load() || !boundVM) return;
    RE::BSFixedString script("PPUnifiedProbe"), entry("Run");
    RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo> type;
    if (!boundVM->GetScriptObjectType(script, type) || !type) {
        logger::error("Cannot load Scripts/PPUnifiedProbe.pex"); return;
    }
    bool found = false;
    for (unsigned i=0; i < type->GetNumGlobalFuncs(); ++i) {
        auto* fn = type->GetGlobalFuncIter()[i].func.get();
        if (fn && fn->GetName() == entry && !fn->GetIsEmpty() && !fn->GetParamCount()) found = true;
    }
    if (!found) { logger::error("Probe Run() not found"); return; }
    for (int i=0; i<2 && epoch.load()==session; ++i) {
        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback(new ResultCallback(session));
        RE::BSScript::ZeroFunctionArguments args;
        bool queued = boundVM->DispatchStaticCall(script, entry, &args, callback);
        std::lock_guard lock(ProfilingHook::GetSingleton().callCountsMapMutex);
        if (epoch.load()!=session) return;
        probe.queued += queued;
        logger::info("Probe dispatch {} queued={}", i+1, queued);
    }
}
