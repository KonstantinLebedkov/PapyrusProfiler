// The stop command can itself be a measured native call. Retire without
// waiting on that call. A timer owns the final drain and disk writes.
std::unique_ptr<Capture> current;
bool writing{};
void CALLBACK tick(PTP_CALLBACK_INSTANCE,void* context,PTP_TIMER) noexcept {
    auto& h=ProfilingHook::GetSingleton();
    std::unique_lock lock(h.callCountsMapMutex,std::try_to_lock);
    if (!lock || !current || current->serial!=reinterpret_cast<uintptr_t>(context)) return;
    if (!current->closing) {
        if (Clock::now()>=current->until) h.StopCurrentConfig();
        else return;
    }
    if (!current || !current->closing) return;
    if (current->token) {
        auto r=entryAPI->retire(current->token);
        if (r==OP_BUSY) return;
        if (r!=OP_DRAINED) {
            SetThreadpoolTimer(current->timer,nullptr,0,0);
            logger::error("CPU retire failed. Capture retained, no report written.");
            return;
        }
    }
    auto done=std::move(current);
    SetThreadpoolTimer(done->timer,nullptr,0,0);
    CloseThreadpoolTimer(done->timer);
    writing=true;
    lock.unlock();
    try {
        done->report();
        logger::info("CPU report saved {}",done->prefix.string());
    } catch (const std::exception& e) {
        logger::error("CPU report incomplete: {}",e.what());
    } catch (...) { logger::error("CPU report incomplete"); }
    lock.lock();
    writing=false;
    showProfileDialog(false);
}
void stop() {
    if (!current || current->closing) return;
    current->closing=true;
    current->results=probe;
    if (entryAPI->retire(current->token)==OP_DRAINED) current->token=0;
}
bool start(ProfilingHook& h,std::filesystem::path prefix,bool test) {
    if (current || writing) { logger::error("Previous CPU session still draining"); return false; }
    Cost check;
    if (!read(check)) { logger::error("Cannot read thread CPU counters"); return false; }
    auto c=std::make_unique<Capture>();
    c->serial=epoch.load();
    c->prefix=std::move(prefix);
    c->config=h.activeConfig;
    c->test=test;
    c->from=h.activeConfigStartTime+std::chrono::seconds(c->config->numSkipSeconds);
    c->until=c->config->maxNumSeconds ? h.activeConfigStartTime+std::chrono::seconds(c->config->maxNumSeconds) : (Clock::time_point::max)();
    c->timer=CreateThreadpoolTimer(tick,reinterpret_cast<void*>(c->serial),nullptr);
    if (!c->timer) { logger::error("CPU timer unavailable"); return false; }
    OP_Listener listener{sizeof(OP_Listener),OP_PROFILE_ENTRY|OP_CPU_SLICE,c.get(),Capture::begin,Capture::end};
    c->token=entryAPI->listen(&listener);
    if (!c->token) { CloseThreadpoolTimer(c->timer); logger::error("CPU listener refused"); return false; }
    current=std::move(c);
    FILETIME due{static_cast<DWORD>(-100000),0xffffffffu};
    SetThreadpoolTimer(current->timer,&due,10,0);
    showProfileDialog(true);
    logger::info("CPU session={} OP_CPU_SLICE + OP_PROFILE_ENTRY skipSeconds={} maxSeconds={} output={}",
        current->serial,current->config->numSkipSeconds,current->config->maxNumSeconds,current->prefix.string());
    return true;
}
