using Query = RE::BSScript::Internal::IFuncCallQuery;
using Stack = RE::BSScript::Stack;
using QueryPtr = RE::BSTSmartPointer<Query>;
using Legacy = RE::BSFixedString* (*)(void*, Stack*, QueryPtr*);
Legacy originalLegacy{};

// At the 1.7.104 call site RDX and R8 still carry Stack* and &query.
// RCX holds TLS scratch, not the VM. Forward the call without interpreting it.
RE::BSFixedString* legacyCall(void* scratch, Stack* stack, QueryPtr* query) {
    auto session = epoch.load();
    if (stack && query && *query) {
        if (!first.load() && !first.exchange(true)) logger::info("First AttemptFunctionCall stack={}",stack->stackID);
        if (session & 1) {
            try {
                Query::CallType kind{};
                RE::BSTSmartPointer<RE::BSScript::ObjectTypeInfo> type;
                RE::BSScript::Variable self;
                RE::BSFixedString name;
                RE::BSScrapArray<RE::BSScript::Variable> args;
                if ((*query)->GetFunctionCallInfo(kind,type,name,self,args) && type) {
                    std::vector<std::string> parents;
                    for (auto* f=stack->top; f && parents.size()<4096; f=f->previousFrame) {
                        auto* fn=f->owningFunction.get();
                        if (fn) parents.emplace_back(std::format("{}.{}",fn->GetObjectTypeName().c_str(),fn->GetName().c_str()));
                        else parents.emplace_back();
                    }
                    std::reverse(parents.begin(),parents.end());
                    auto& h=ProfilingHook::GetSingleton();
                    std::lock_guard lock(h.callCountsMapMutex);
                    if (session==epoch.load()) {
                        auto depth=static_cast<ID>(parents.size());
                        frames.paths[stack->stackID]=std::move(parents);
                        collect<true>(stack->stackID,depth,type->GetName(),name.c_str());
                        frames.paths.erase(stack->stackID);
                    }
                }
            } catch (...) {
                std::lock_guard lock(ProfilingHook::GetSingleton().callCountsMapMutex);
                if (session==epoch.load()) ++frames.failures;
            }
        }
    }
    return originalLegacy(scratch,stack,query);
}

Mode install(VM* vm) {
    if (!vm) return Mode::unavailable;
    boundVM = vm;
    const auto tableAddress = *reinterpret_cast<std::uintptr_t*>(vm);
    MEMORY_BASIC_INFORMATION mem{};
    if (!VirtualQuery(reinterpret_cast<void*>(tableAddress),&mem,sizeof(mem))) return Mode::unavailable;
    auto owner = static_cast<HMODULE>(mem.AllocationBase);
    auto game = GetModuleHandleW(nullptr);
    auto open = GetModuleHandleW(L"OpenPapyrus.dll");
    char path[1024]{};
    GetModuleFileNameA(owner,path,sizeof(path)-1);
    auto* metadata = reinterpret_cast<const SKSE::PluginVersionData*>(GetProcAddress(owner,"SKSEPlugin_Version"));
    bool isOpen = owner != game && metadata && metadata->dataVersion == 1 &&
        !_strnicmp(metadata->pluginName,"OpenPapyrus",sizeof(metadata->pluginName));
    auto mode=choose(owner==game,isOpen);
    // Only query the owner of the active IVirtualMachine. A loaded DLL may be inactive.
    auto get=owner==game ? nullptr : reinterpret_cast<OP_GetAPI>(GetProcAddress(owner,"GetOpenPapyrusAPI"));
    logger::info("VM owner={} runtime={} OpenPapyrusLoaded={} activeVersion={}",path,
        REL::Module::get().version().string("."),open!=nullptr,
        isOpen ? REL::Version::unpack(metadata->pluginVersion).string(".") : std::string("n/a"));
    if (get) {
        entryAPI=negotiateEntry(get,vm);
        logger::info("CPU execution intervals available={}",cpu::supported());
        if (entryAPI) {
            logger::info("Open Papyrus ABI 3 OP_PROFILE_ENTRY owns_vm=true. Full frame capture, bEnableProfiling not required.");
            return Mode::nativeAPI;
        }
        api=negotiate(get,vm);
        if (!api) {
            logger::error("Open Papyrus API profile table or VM ownership invalid. No hooks installed.");
            return Mode::unavailable;
        }
        logger::info("Open Papyrus API ABI={} size={} capabilities={} owns_vm=true. bEnableProfiling not required.",api->abi,api->size,api->capabilities);
        return Mode::nativeAPI;
    }
    if (mode==Mode::legacy) {
        if (REL::Module::get().version()!=REL::Version{1,7,104,0}) {
            logger::error("Unverified legacy call layout for this Skyrim runtime"); return Mode::unavailable;
        }
        REL::Relocation<std::uintptr_t> routine{RELOCATION_ID(98130,104853)};
        auto site=routine.address()+0x7F;
        if (*reinterpret_cast<const uint8_t*>(site)!=0xE8) {
            logger::error("AttemptFunctionCall site is not a direct call"); return Mode::unavailable;
        }
        SKSE::AllocTrampoline(14);
        originalLegacy=reinterpret_cast<Legacy>(SKSE::GetTrampoline().write_call<5>(site,legacyCall));
        return mode;
    }
    if (mode!=Mode::policy) {
        logger::error("Unknown VM provider. No hooks installed."); return Mode::unavailable;
    }
    logger::warn("GetOpenPapyrusAPI absent. Using compatibility mode for Open Papyrus without API.");
    REL::Relocation<std::uintptr_t> table{RE::VTABLE_SkyrimScript__Profiler[0]};
    auto slots=reinterpret_cast<Callback*>(table.address());
    originalPush=slots[2];
    originalPop=slots[4];
    if (!originalPush || !originalPop || originalPush==originalPop) {
        logger::error("Invalid SkyrimScript::Profiler callbacks"); return Mode::unavailable;
    }
    table.write_vfunc(2,&onFrame<true>);
    table.write_vfunc(4,&onFrame<false>);
    logger::info("IProfilePolicy push/pop installed. Requires [Papyrus] bEnableProfiling=1");
    return mode;
}
}
void ProfilingHook::InstallHook(RE::BSScript::IVirtualMachine* vm) {
    selected.init([&] { return install(vm); });
    logger::info("VM selection locked: backend={}",backend());
}
void ProfilingHook::CheckEnvironment() {
    if (selected.mode==Mode::unavailable) {
        logger::error("No active profiler backend at DataLoaded"); return;
    }
    if (selected.mode==Mode::policy) {
        auto* ini=RE::INISettingCollection::GetSingleton();
        auto* setting=ini ? ini->GetSetting("bEnableProfiling:Papyrus") : nullptr;
        if (!setting || !setting->GetBool())
            logger::warn("Check [Papyrus] bEnableProfiling=1 in Skyrim.ini before startup.");
        else logger::info("bEnableProfiling enabled");
    }
    logger::info("DataLoaded backend={} firstEventSeen={}",backend(),first.load());
}
