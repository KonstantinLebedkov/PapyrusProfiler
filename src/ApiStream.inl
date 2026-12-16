// All stream state is protected by ProfilingHook::callCountsMapMutex.
// The consumer only touches copied records, never engine objects.
struct ApiStream {
    static constexpr uint32_t capacity=65536;
    PTP_TIMER timer{};
    uint64_t token{}, generation{}, lastSequence{}, lost{}, truncated{}, returns{}, orphan{}, resets{};
    bool broken{}, rotate{};
    uint64_t missingParent{}, lateStart{}, mismatch{}, maxGapUs{}, maxLagUs{}, largestDrain{};
    Clock::time_point lastRead{};
    std::unordered_map<ID,std::vector<uint64_t>> ids;
    std::array<OP_Event,128> batch{};

    void fail(const char* why) {
        if (!broken) logger::error("Open Papyrus API: {}. Session incomplete.",why);
        broken=true;
    }
    void process(const OP_Event& e) {
        if (!e.depth || e.depth>4096 || !e.call_id || e.sequence<=lastSequence ||
            (e.kind!=OP_ENTER && e.kind!=OP_RETURN)) {
            fail("invalid event"); return;
        }
        lastSequence=e.sequence; // Other clients and event kinds can cause gaps.
        if (generation!=e.generation) {
            if (generation) {
                ++resets;
                frames.paths.clear();
                frames.seen.clear();
                ids.clear();
            }
            generation=e.generation;
        }
        const auto id=e.stack_id, index=e.depth-1;
        if (e.kind==OP_RETURN) {
            ++returns;
            auto it=ids.find(id);
            if (it==ids.end() || it->second.size()<=index || it->second[index]!=e.call_id) {
                ++orphan; return; // May predate our subscription.
            }
            frames.pop(id,index);
            if (!index) ids.erase(it);
            else it->second.resize(index);
            return;
        }
        if (!first.exchange(true)) logger::info("First OP_ENTER stack={} depth={} generation={}",id,e.depth,generation);
        auto& chain=ids[id];
        if (index && (!e.parent_id || chain.size()<index || chain[index-1]!=e.parent_id)) {
            if (!e.parent_id) ++missingParent;
            else if (chain.size()<index) ++lateStart;
            else ++mismatch;
            chain.clear();
            frames.paths.erase(id);
        }
        chain.resize(index);
        chain.push_back(e.call_id);
        if (e.flags & OP_TRUNCATED) {
            ++truncated; // Never merge names that share their first 127 bytes.
            frames.pop(id,index);
            return;
        }
        if (!std::memchr(e.script,0,sizeof e.script) || !std::memchr(e.function,0,sizeof e.function)) {
            fail("invalid name"); return;
        }
        eventTime=Clock::time_point(std::chrono::duration_cast<Clock::duration>(
            std::chrono::nanoseconds(e.timestamp_ns)));
        collect<true>(id,index,e.script,e.function);
    }
    void drain(ProfilingHook& h, bool finishing) {
        if (entryAPI) {
            inbox.take();
            for (const auto& e:inbox.reading) {
                if (h.hitLimits) break;
                if (generation!=e.generation) {
                    if (generation) { ++resets; frames.seen.clear(); }
                    generation=e.generation;
                }
                if (!first.load() && !first.exchange(true)) logger::info("First OP_PROFILE_ENTRY stack={}",e.stack);
                eventTime=Clock::time_point(std::chrono::duration_cast<Clock::duration>(std::chrono::nanoseconds(e.time)));
                collect<true>(e.stack,0,nullptr,nullptr,&e.trace);
            }
            inbox.reading.clear();
            if (h.activeConfig && h.activeConfig->maxNumSeconds &&
                Clock::now()-h.activeConfigStartTime>=std::chrono::seconds(h.activeConfig->maxNumSeconds)) h.hitLimits=true;
            return;
        }
        const auto cutoff=std::chrono::duration_cast<std::chrono::nanoseconds>(
            Clock::now().time_since_epoch()).count();
        // A full ring at stop is the maximum backlog at the cutoff.
        uint32_t budget=finishing ? capacity : 16384;
        uint64_t drained=0;
        while (token && !broken && !h.hitLimits && budget) {
            auto now=Clock::now();
            maxGapUs=(std::max)(maxGapUs,uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now-lastRead).count()));
            lastRead=now;
            auto n=api->read(token,batch.data(),static_cast<uint32_t>(batch.size()),&lost);
            if (n>batch.size()) { fail("read failed or token expired"); return; }
            drained+=n;
            largestDrain=(std::max)(largestDrain,drained);
            auto nowNs=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count());
            if (n && nowNs>batch[0].timestamp_ns) maxLagUs=(std::max)(maxLagUs,uint64_t((nowNs-batch[0].timestamp_ns)/1000));
            if (lost) { fail("provider reported dropped events"); return; }
            for (uint32_t i=0;i<n && !h.hitLimits && !broken;++i) {
                if (finishing && !rotate && batch[i].timestamp_ns>static_cast<uint64_t>(cutoff)) return;
                process(batch[i]);
            }
            budget-=n;
            if (n<batch.size()) {
                if (h.activeConfig && h.activeConfig->maxNumSeconds &&
                    Clock::now()-h.activeConfigStartTime>=std::chrono::seconds(h.activeConfig->maxNumSeconds))
                    h.hitLimits=true;
                return;
            }
        }
    }
    static void CALLBACK tick(PTP_CALLBACK_INSTANCE,void* context,PTP_TIMER) noexcept;
    bool start(uint64_t session) {
        if (entryAPI) {
            if (!inbox.start(session)) { fail("entry listener refused"); return false; }
        } else if (!token) {
            OP_Filter filter{OP_ENTER|OP_RETURN,capacity,nullptr,nullptr};
            token=api->subscribe(&filter);
            if (!token) { fail("subscription refused"); return false; }
        }
        lastRead=Clock::now();
        timer=CreateThreadpoolTimer(tick,reinterpret_cast<void*>(session),nullptr);
        if (!timer) { fail("timer creation failed"); return false; }
        FILETIME due{static_cast<DWORD>(-40000),0xffffffffu};
        SetThreadpoolTimer(timer,&due,4,0);
        if (entryAPI) logger::info("Full stack listener active. No ABI 1 ring.");
        else logger::info("Queue active capacity={} retainedStacks={}",capacity,ids.size());
        return true;
    }
    void stop(ProfilingHook& h) {
        if (timer) {
            SetThreadpoolTimer(timer,nullptr,0,0);
            CloseThreadpoolTimer(timer); timer=nullptr;
        }
        if (entryAPI) {
            if (!inbox.retire()) { fail("listener not drained, pending batch unavailable"); return; }
            try { drain(h,true); } catch (...) { fail("entry drain exception"); }
            lost=inbox.rejected+inbox.exceptions.load();
            if (lost || inbox.invalid) fail("incomplete full-frame capture");
            logger::info("Full entry peakPending={} invalidChains={} lost={} resets={} incomplete={}",
                inbox.peak,inbox.invalid,lost,resets,broken || frames.failures || frames.partial);
            return;
        }
        if (token) {
            try { drain(h,true); } catch (...) { fail("drain exception"); }
            if (!rotate || broken || h.hitLimits || truncated || frames.failures) {
                if (!api->unsubscribe(token)) fail("unsubscribe failed");
                token=0;
            }
        }
        logger::info("Queue maxReadGapUs={} maxLagUs={} largestDrain={} noParentId={} unobservedParent={} parentMismatch={}",
            maxGapUs,maxLagUs,largestDrain,missingParent,lateStart,mismatch);
        logger::info("API returns={} lost={} truncated={} orphanReturns={} resets={} incomplete={}",
            returns,lost,truncated,orphan,resets,broken || truncated || frames.partial || frames.failures);
    }
};
ApiStream stream;
// Only used under the session mutex, for a synchronous configuration rollover.
struct Carry {
    uint64_t token{},generation{},sequence{};
    decltype(stream.ids) ids;
    decltype(frames.paths) paths;
    static inline Carry* target{};
    Carry(){ target=this; }
    void save() {
        token=std::exchange(stream.token,0ull);
        generation=stream.generation;
        sequence=stream.lastSequence;
        ids.swap(stream.ids);
        paths.swap(frames.paths);
    }
    void restore() {
        if (!token) return;
        stream.token=std::exchange(token,0ull);
        stream.generation=generation;
        stream.lastSequence=sequence;
        stream.ids.swap(ids);
        frames.paths.swap(paths);
    }
    ~Carry(){ target=nullptr; if(token) api->unsubscribe(token); }
};
void CALLBACK ApiStream::tick(PTP_CALLBACK_INSTANCE,void* context,PTP_TIMER) noexcept {
    const auto session=reinterpret_cast<uintptr_t>(context);
    if (session!=epoch.load()) return;
    auto& h=ProfilingHook::GetSingleton();
    std::unique_lock lock(h.callCountsMapMutex,std::try_to_lock);
    if (!lock || session!=epoch.load() || (!stream.token && !inbox.token)) return;
    try {
        try { stream.drain(h,false); } catch (...) { stream.fail("reader exception"); }
        if (stream.broken || h.hitLimits) h.StopCurrentConfig();
    } catch (...) { ++frames.failures; }
}
