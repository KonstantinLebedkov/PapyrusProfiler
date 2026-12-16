// Aggregate only after retire reports OP_DRAINED. Inclusive cost follows the
// logical Papyrus chain, not the thread on which a parent happened to start.
struct Report {
    Rows paths,functions;
    Row sum;
    U prefixBytes{};
    void add(const std::string& path,const Row& r) {
        sum.merge(r);
        std::unordered_set<std::string_view> ancestors;
        std::string_view view(path);
        size_t pos=0;
        for (;;) {
            auto sep=view.find(';',pos);
            bool leaf=sep==view.npos;
            std::string name(view.substr(pos,sep-pos));
            auto key=path.substr(0,sep);
            auto [it,inserted]=paths.try_emplace(key);
            if (inserted && (prefixBytes+=key.size()+192)>256ull*1024*1024)
                throw std::runtime_error("CPU report prefix memory budget exhausted");
            Row& p=it->second;
            Row& f=functions[name];
            p.total+=r.self;
            // A recursive function contains a given CPU sample only once.
            if (ancestors.insert(view.substr(pos,sep-pos)).second) f.total+=r.self;
            if (leaf) { p.merge(r); f.merge(r); break; }
            pos=sep+1;
        }
    }
    bool probeOK() const {
        if (sum.calls!=16 || sum.native || functions.size()!=3 || paths.size()!=4) return false;
        for (auto [expected,n] : {std::pair{"PPUnifiedProbe.Run",2}, {"PPUnifiedProbe.Run;PPUnifiedProbe.Branch",4},
            {"PPUnifiedProbe.Run;PPUnifiedProbe.Branch;PPUnifiedProbe.Leaf",8},{"PPUnifiedProbe.Run;PPUnifiedProbe.Leaf",2}}) {
            if (std::none_of(paths.begin(),paths.end(),[&](const auto& p) {
                return !_stricmp(expected,p.first.c_str()) && p.second.calls==n && p.second.script;
            })) return false;
        }
        return true;
    }
};
void Capture::report() {
    Report out;
    U invalid=failed.load(),clockErrors=0,unwind=0,changes=0,generation=0;
    for (auto& source:workers) {
        invalid+=source->errors+source->spans.size();
        clockErrors+=source->clockFailures;
        unwind+=source->exceptions;
        changes+=source->generationChanges;
        if (generation && source->generation && generation!=source->generation) ++changes;
        if (source->generation) generation=source->generation;
        for (auto& [path,row]:source->rows) {
            auto match=[&](const auto& re){ return std::regex_match(path,re); };
            auto& include=config->includeFilters;
            auto& exclude=config->excludeFilters;
            if ((!include.empty() && !std::any_of(include.begin(),include.end(),match)) ||
                std::any_of(exclude.begin(),exclude.end(),match)) continue;
            out.add(path,row);
        }
    }
    auto file=[&](const char* ext) {
        auto path=prefix;
        path+=ext;
        std::ofstream f;
        f.exceptions(std::ios::badbit|std::ios::failbit);
        f.open(path,std::ios::binary|std::ios::trunc);
        return f;
    };
    auto table=[&](const Rows& rows,const char* ext,const char* title) {
        auto f=file(ext);
        f<<title<<"\tcalls\tscript_slices\tnative_slices\tself_cpu_ms\tinclusive_cpu_ms\tself_cycles\tinclusive_cycles\n";
        std::vector<const Rows::value_type*> sorted;
        for (auto& p:rows) sorted.push_back(&p);
        std::sort(sorted.begin(),sorted.end(),[](auto* x,auto* y) {
            return x->second.self.cycles!=y->second.self.cycles ? x->second.self.cycles>y->second.self.cycles : x->first<y->first;
        });
        for (auto* item:sorted) {
            auto& [name,r]=*item;
            f<<std::format("{}\t{}\t{}\t{}\t{:.4f}\t{:.4f}\t{}\t{}\n",name,r.calls,r.script,r.native,
                r.self.ticks/10000.0,r.total.ticks/10000.0,r.self.cycles,r.total.cycles);
        }
        f.close();
    };
    table(out.paths,".paths.tsv","path");
    table(out.functions,".functions.tsv","function");
    auto folded=[&](const char* ext,auto weight) {
        auto f=file(ext);
        for (auto& [path,r]:out.paths) if (auto n=weight(r)) f<<path<<' '<<n<<'\n';
        f.close();
    };
    // FlameGraph rolls leaves up itself. Inclusive weights would double-count.
    folded(".cycles.folded",[](auto& r){return r.self.cycles;});
    folded(".cpu100ns.folded",[](auto& r){return r.self.ticks;});
    folded(".calls.folded",[](auto& r){return r.calls;});
    const auto& r=out.sum;
    bool incomplete=invalid || clockErrors || changes || unwind || !(r.script+r.native);
    auto line=std::format("CPU calls={} scriptSlices={} nativeSlices={} functions={} paths={} cpu_ms={:.4f} cycles={} threads={} invalidOrLost={} clockErrors={} exceptions={} generationChanges={} incomplete={}",
        r.calls,r.script,r.native,out.functions.size(),out.paths.size(),r.self.ticks/10000.0,r.self.cycles,workers.size(),invalid,clockErrors,unwind,changes,incomplete);
    auto summary=file(".log");
    summary<<line<<"\nCPU time uses thread kernel+user accounting. Short slices can register zero. Cycles are independent.\n";
    logger::info("{}",line);
    if (test) {
        const bool pass=!incomplete && results.queued==2 && results.completed==2 && results.correct==2 && out.probeOK();
        auto msg=std::format("PPCPUTest {} queued={} completed={} correct={} calls={} cycles={}",pass?"PASS":"FAIL",
            results.queued,results.completed,results.correct,r.calls,r.self.cycles);
        logger::info("{}",msg);
        summary<<msg<<'\n';
    }
    summary.close();
}
