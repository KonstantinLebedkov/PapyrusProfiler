// Execution intervals are per OS thread. Never subtract clocks across yields.
namespace cpu {
using U = std::uint64_t;
struct Cost {
    U ticks{}, cycles{}; // Windows kernel + user in 100 ns units, cycles are independent.
    Cost& operator+=(Cost rhs) { ticks+=rhs.ticks; cycles+=rhs.cycles; return *this; }
};
#ifdef PROFILER_OFFLINE_TEST
thread_local Cost* synthetic{};
#endif
bool read(Cost& out,bool ending=false) noexcept {
#ifdef PROFILER_OFFLINE_TEST
    if (synthetic) { out=*synthetic; return true; }
#endif
    FILETIME created,exited,kernel,user;
    auto value=[](FILETIME t){ return (U(t.dwHighDateTime)<<32)|t.dwLowDateTime; };
    const auto t=GetCurrentThread();
    // Keep both GetThreadTimes calls outside the cycle interval.
    if (ending && !QueryThreadCycleTime(t,&out.cycles)) return false;
    if (!GetThreadTimes(t,&created,&exited,&kernel,&user)) return false;
    if (!ending && !QueryThreadCycleTime(t,&out.cycles)) return false;
    out.ticks=value(kernel)+value(user);
    return true;
}
bool supported() noexcept {
    if (!entryAPI) return false;
    auto& b=entryAPI->base;
    if (b.size<offsetof(OP_API_V3,capabilities2)+sizeof(U)) return false;
    return (reinterpret_cast<const OP_API_V3*>(entryAPI)->capabilities2 & OP_CAP2_CPU_SLICE)!=0;
}
struct Row {
    Cost self{}, total{};
    U calls{}, script{}, native{};
    void merge(const Row& r) {
        self+=r.self; total+=r.total;
        calls+=r.calls; script+=r.script; native+=r.native;
    }
};
using Rows=std::unordered_map<std::string,Row>;
struct Span {
    Row* row{};
    Cost from{},own{};
    U work{};
    bool running{};
};
struct Worker {
    Rows rows;
    std::vector<Span> spans;
    std::string path;
    U errors{}, clockFailures{},exceptions{},generation{},generationChanges{};
    void pause() noexcept {
        if (spans.empty() || !spans.back().running) return;
        auto& s=spans.back();
        Cost now;
        if (read(now,true) && now.ticks>=s.from.ticks && now.cycles>=s.from.cycles)
            s.own+=Cost{now.ticks-s.from.ticks,now.cycles-s.from.cycles};
        else ++clockFailures;
        s.running=false;
    }
    void resume() noexcept {
        if (spans.empty() || !spans.back().row) return;
        auto& s=spans.back();
        if (!(s.running=read(s.from))) ++clockFailures;
    }
};
struct Capture {
    std::mutex gate;
    std::vector<std::unique_ptr<Worker>> workers;
    std::atomic<U> failed{}, bytes{};
    U serial{}, token{};
    Clock::time_point from{},until{};
    std::shared_ptr<ProfilingConfig> config;
    std::filesystem::path prefix;
    PTP_TIMER timer{};
    bool closing{}, test{};
    Probe results{};
    Worker* local() {
        // Cached only for this session. Never dereference a stale worker.
        static thread_local U key{};
        static thread_local Worker* worker{};
        if (key!=serial) {
            auto next=std::make_unique<Worker>();
            std::lock_guard lock(gate);
            worker=workers.emplace_back(std::move(next)).get();
            key=serial;
        }
        return worker;
    }
    static U begin(void* context,const OP_Begin* b) noexcept {
        auto& cap=*static_cast<Capture*>(context);
        Worker* w=nullptr;
        bool pushed=false;
        try {
            w=cap.local();
            w->pause(); // a native call can synchronously re-enter Papyrus
            const auto now=Clock::now();
            if (now<cap.from || now>=cap.until) { w->resume(); return 0; }
            if (!b || b->boundary.vm!=boundVM || b->boundary.thread_id!=GetCurrentThreadId()) {
                ++w->errors; w->resume(); return 0;
            }
            const bool point=b->boundary.operation==OP_PROFILE_ENTRY;
            if (!point) {
                w->spans.emplace_back();
                pushed=true;
                w->spans.back().work=b->boundary.work_id;
            }
            auto g=b->boundary.ticket.generation;
            if (w->generation && w->generation!=g) ++w->generationChanges;
            w->generation=g;
            w->path.clear();
            if (!copyPath(*b,w->path) || w->path.find_first_of("\t\n\r")!=std::string::npos) ++w->errors;
            else {
                auto it=w->rows.find(w->path);
                if (it==w->rows.end() && cap.bytes.fetch_add(w->path.size()+192)<128ull*1024*1024)
                    it=w->rows.try_emplace(w->path).first;
                if (it==w->rows.end()) ++w->errors;
                else if (point) ++it->second.calls; // actual invocations, including repeats
                else {
                    if (b->boundary.flags & OP_CPU_NATIVE) ++it->second.native;
                    else ++it->second.script;
                    w->spans.back().row=&it->second;
                }
            }
            w->resume();
            return pushed ? reinterpret_cast<U>(w) : 0;
        } catch (...) {
            ++cap.failed;
            if (w) {
                if (pushed) w->spans.pop_back();
                w->resume();
            }
            return 0;
        }
    }
    static void end(void* context,const OP_End* e,U cookie) noexcept {
        if (!cookie) return;
        if (!e || e->boundary.thread_id!=GetCurrentThreadId()) { ++static_cast<Capture*>(context)->failed; return; }
        auto& w=*reinterpret_cast<Worker*>(cookie);
        w.pause();
        if (w.spans.empty() || w.spans.back().work!=e->boundary.work_id) { ++w.errors; return; }
        if (e->status==OP_EXCEPTION) ++w.exceptions;
        if (auto* row=w.spans.back().row) row->self+=w.spans.back().own;
        w.spans.pop_back();
        w.resume();
    }
    void report();
};
#include "CpuReport.inl"
#include "CpuSession.inl"
}
