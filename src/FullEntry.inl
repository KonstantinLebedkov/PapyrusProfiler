// The producer owns frames only during begin. No Papyrus, logging, regex,
// output or consumer session lock while on a VM thread.
struct FullSample {
    uint64_t time, generation;
    ID stack;
    std::string trace;
};
#ifdef PROFILER_OFFLINE_TEST
struct TestFrame { const TestFrame* previousFrame; const char* script; const char* name; };
using BorrowedFrame=TestFrame;
#else
using BorrowedFrame=RE::BSScript::StackFrame;
#endif
static bool copyPath(const OP_Begin& b, std::string& result) {
    auto depth=b.boundary.depth;
    auto* top=static_cast<const BorrowedFrame*>(b.frame);
    if (!depth || depth>4096 || !top || !b.script || !*b.script || !b.function || !*b.function) return false;
    // Common stacks require no allocation for the frame list.
    const BorrowedFrame* local[32];
    std::vector<const BorrowedFrame*> extra;
    if (depth>32) extra.resize(depth);
    auto** path=depth>32 ? extra.data() : local;
    auto* f=top;
    for (auto i=depth;i;--i) {
        if (!f) return false;
        path[i-1]=f;
        f=f->previousFrame;
    }
    if (f) return false;
    result.reserve(48ull*depth);
    for (ID i=0;i<depth;++i) {
        const char* script=b.script;
        const char* name=b.function;
        if (i+1<depth) {
#ifdef PROFILER_OFFLINE_TEST
            script=path[i]->script;
            name=path[i]->name;
#else
            const auto* fn=path[i]->owningFunction.get();
            if (!fn) return false;
            script=fn->GetObjectTypeName().c_str();
            name=fn->GetName().c_str();
#endif
        }
        if (!script || !*script || !name || !*name) return false;
        if (i) result+=';';
        result+=script; result+='.'; result+=name;
    }
    return true;
}
struct EntryInbox {
    std::mutex gate;
    std::vector<FullSample> pending;
    std::vector<FullSample> reading;
    uint64_t peak{}, bytes{}, invalid{}, rejected{}, token{};
    std::atomic<uint64_t> exceptions{};
    static uint64_t begin(void*,const OP_Begin*) noexcept;
    static void end(void*,const OP_End*,uint64_t) noexcept {}
    uint64_t closing{};
    bool start(uint64_t session) {
        // A timed-out listener still owns its context until the final lease ends.
        if (!retire()) return false;
        pending.clear();
        reading.clear();
        peak=bytes=invalid=rejected=0;
        exceptions.store(0);
        OP_Listener listener{sizeof(OP_Listener),OP_PROFILE_ENTRY,reinterpret_cast<void*>(session),begin,end};
        token=entryAPI->listen(&listener);
        return token!=0;
    }
    void take() {
        reading.clear();
        std::lock_guard lock(gate);
        reading.swap(pending);
        bytes=0;
    }
    bool retire() {
        if (token) closing=std::exchange(token,0ull);
        if (!closing) return true;
        // No callback takes the session mutex. Never wait with gate held.
        const auto deadline=Clock::now()+std::chrono::milliseconds(50);
        do {
            auto r=entryAPI->retire(closing);
            if (r==OP_DRAINED) { closing=0; return true; }
            if (r!=OP_BUSY) return false;
            std::this_thread::yield();
        } while (Clock::now()<deadline);
        return false;
    }
};
EntryInbox inbox;
uint64_t EntryInbox::begin(void* context,const OP_Begin* b) noexcept {
    if (epoch.load()!=reinterpret_cast<uintptr_t>(context)) return 0;
    try {
        FullSample sample{};
        if (!b || b->boundary.operation!=OP_PROFILE_ENTRY || b->boundary.vm!=boundVM ||
            !copyPath(*b,sample.trace)) {
            std::lock_guard lock(inbox.gate);
            ++inbox.invalid;
            return 0;
        }
        sample.stack=b->boundary.ticket.stack_id;
        sample.generation=b->boundary.ticket.generation;
        sample.time=reinterpret_cast<const OP_ProfileEntryBegin*>(b)->timestamp_ns;
        std::lock_guard lock(inbox.gate);
        auto bytes=sizeof(sample)+sample.trace.capacity();
        // Bounded memory under a stalled consumer. Never silently present a partial session.
        if (inbox.bytes+bytes>128ull*1024*1024) { ++inbox.rejected; return 0; }
        inbox.pending.emplace_back(std::move(sample));
        inbox.bytes+=bytes;
        inbox.peak=(std::max)(inbox.peak,uint64_t(inbox.pending.size()));
    } catch (...) { ++inbox.exceptions; }
    return 0;
}
