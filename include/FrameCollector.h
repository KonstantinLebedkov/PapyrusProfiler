#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <regex>
#include <algorithm>

namespace Profiling {
struct FrameCollector {
    using ID = std::uint32_t;
    std::unordered_map<ID, std::vector<std::string>> paths;
    std::unordered_map<ID, std::unordered_set<std::string>> seen;
    std::unordered_map<std::string, std::uint64_t> counts;
    std::uint64_t pushed{}, partial{}, partialUnique{}, accepted{}, duplicates{}, failures{};

    void pop(ID id, ID depth) {
        auto it = paths.find(id);
        if (it == paths.end()) return;
        if (!depth) paths.erase(it);
        else if (it->second.size() > depth) it->second.resize(depth);
    }
    template<class Config, class Emit>
    void push(ID id, ID depth, const char* type, const char* fn, bool record,
              const Config& cfg, Emit emit) {
        ++pushed;
        if (depth >= 4096 || !type || !fn || !*type || !*fn) {
            pop(id, depth);
            ++failures;
            return;
        }
        auto& path = paths[id];
        path.resize(depth);
        path.emplace_back(std::string(type) + "." + fn);
        if (!record) return;
        std::string trace;
        bool incomplete = false;
        for (const auto& part : path) {
            if (!trace.empty()) trace += ';';
            if (part.empty()) { incomplete = true; trace += "[unknown]"; }
            else trace += part;
        }
        store(id,trace,incomplete,cfg,emit);
    }
    template<class Config,class Emit>
    void store(ID id,const std::string& trace,bool incomplete,const Config& cfg,Emit emit) {
        partial += incomplete;
        auto matches = [&](const auto& re) { return std::regex_match(trace, re); };
        if ((!cfg.includeFilters.empty() && !std::any_of(cfg.includeFilters.begin(), cfg.includeFilters.end(), matches))
            || std::any_of(cfg.excludeFilters.begin(), cfg.excludeFilters.end(), matches)) return;
        if (!seen[id].insert(trace).second) { ++duplicates; return; }
        partialUnique+=incomplete;
        ++accepted;
        emit(trace);
    }
};
}
