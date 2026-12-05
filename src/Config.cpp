// config.txt loading - Sky
#include "Config.h"

#include <fstream>
#include <sstream>
#include <ostream>
#include <map>
#include <string>
#include <cctype>
#include <utility>

namespace {

std::string unquote(std::string s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    size_t b = s.find_last_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    s = s.substr(a, b - a + 1);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
        s = s.substr(1, s.size() - 2);
    return s;
}

bool parseU64(const std::string& tok, uint64_t& out) {
    if (tok.empty()) return false;
    for (char c : tok)
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    try {
        out = std::stoull(tok);
    } catch (...) {
        return false;
    }
    return true;
}

void takeU64(const std::string& key, const std::string& tok,
             uint64_t lo, uint64_t hi, uint64_t& field, std::ostream& log) {
    uint64_t v = 0;
    if (!parseU64(tok, v)) {
        log << "[config] '" << key << "' value '" << tok
            << "' is not a valid number; using default " << field << ".\n";
        return;
    }
    if (v < lo || v > hi) {
        log << "[config] '" << key << "' value " << v << " is out of range ["
            << lo << ", " << hi << "]; using default " << field << ".\n";
        return;
    }
    field = v;
}

void takeMem(const std::string& key, const std::string& tok, uint64_t& field, std::ostream& log,
             uint64_t lo = 64) {
    uint64_t v = 0;
    if (!parseU64(tok, v) || v < lo || v > 65536 || (v & (v - 1)) != 0) {
        log << "[config] '" << key << "' value '" << tok
            << "' is not a power of 2 in [" << lo << ", 65536]; using default " << field << ".\n";
        return;
    }
    field = v;
}

} // namespace

Config Config::loadFromFile(const std::string& path, std::ostream& log) {
    Config cfg;

    std::ifstream in(path);
    if (!in) {
        log << "[config] could not open '" << path
            << "'; using all default parameters.\n";
        return cfg;
    }

    std::map<std::string, std::string> kv;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        std::string key;
        if (!(ls >> key)) continue;
        if (key.empty() || key[0] == '#') continue;
        std::string rest;
        std::getline(ls, rest);
        kv[key] = unquote(rest);
    }

    auto has = [&](const std::string& k) { return kv.find(k) != kv.end(); };

    if (has("num-cpu")) {
        uint64_t v = 0;
        if (parseU64(kv["num-cpu"], v) && v >= 1 && v <= 128) {
            cfg.numCpu = static_cast<int>(v);
        } else {
            log << "[config] 'num-cpu' value '" << kv["num-cpu"]
                << "' invalid (expected 1..128); using default " << cfg.numCpu << ".\n";
        }
    } else {
        log << "[config] 'num-cpu' missing; using default " << cfg.numCpu << ".\n";
    }

    if (has("scheduler")) {
        std::string s = kv["scheduler"];
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (s == "fcfs" || s == "rr") {
            cfg.scheduler = s;
        } else {
            log << "[config] 'scheduler' value '" << kv["scheduler"]
                << "' invalid (expected fcfs or rr); using default " << cfg.scheduler << ".\n";
        }
    } else {
        log << "[config] 'scheduler' missing; using default " << cfg.scheduler << ".\n";
    }

    if (has("quantum-cycles"))
        takeU64("quantum-cycles", kv["quantum-cycles"], 1, U32_CEIL, cfg.quantumCycles, log);
    else
        log << "[config] 'quantum-cycles' missing; using default " << cfg.quantumCycles << ".\n";

    if (has("batch-process-freq"))
        takeU64("batch-process-freq", kv["batch-process-freq"], 1, U32_CEIL, cfg.batchProcessFreq, log);
    else
        log << "[config] 'batch-process-freq' missing; using default " << cfg.batchProcessFreq << ".\n";

    if (has("min-ins"))
        takeU64("min-ins", kv["min-ins"], 1, U32_CEIL, cfg.minIns, log);
    else
        log << "[config] 'min-ins' missing; using default " << cfg.minIns << ".\n";

    if (has("max-ins"))
        takeU64("max-ins", kv["max-ins"], 1, U32_CEIL, cfg.maxIns, log);
    else
        log << "[config] 'max-ins' missing; using default " << cfg.maxIns << ".\n";

    // the sample config spells it delay-per-exec
    std::string delayKey = has("delays-per-exec") ? "delays-per-exec"
                         : (has("delay-per-exec") ? "delay-per-exec" : "");
    if (!delayKey.empty())
        takeU64(delayKey, kv[delayKey], 0, U32_CEIL, cfg.delaysPerExec, log);
    else
        log << "[config] 'delays-per-exec' missing; using default " << cfg.delaysPerExec << ".\n";

    if (has("alternating-print-add"))
        takeU64("alternating-print-add", kv["alternating-print-add"], 0, 1, cfg.alternatingPrintAdd, log);
    if (has("batch-unit-ticks"))
        takeU64("batch-unit-ticks", kv["batch-unit-ticks"], 1, 1000000, cfg.batchUnitTicks, log);

    // frames can be any power of 2 (the quiz uses 8 and 32); a process still
    // needs 64+ bytes for its symbol table, so the other keys keep that floor
    const struct { const char* key; uint64_t& field; uint64_t lo; } memKeys[] = {
        {"max-overall-mem",  cfg.maxOverallMem, 64},
        {"mem-per-frame",    cfg.memPerFrame,   1},
        {"min-mem-per-proc", cfg.minMemPerProc, 64},
        {"max-mem-per-proc", cfg.maxMemPerProc, 64},
    };
    for (const auto& m : memKeys) {
        if (has(m.key)) takeMem(m.key, kv[m.key], m.field, log, m.lo);
        else log << "[config] '" << m.key << "' missing; using default " << m.field << ".\n";
    }
    if (cfg.memPerFrame > cfg.maxOverallMem) {
        log << "[config] 'mem-per-frame' " << cfg.memPerFrame << " exceeds 'max-overall-mem' "
            << cfg.maxOverallMem << "; using " << cfg.maxOverallMem << ".\n";
        cfg.memPerFrame = cfg.maxOverallMem;
    }
    if (cfg.minMemPerProc > cfg.maxMemPerProc) {
        log << "[config] 'min-mem-per-proc' exceeds 'max-mem-per-proc'; swapping them.\n";
        std::swap(cfg.minMemPerProc, cfg.maxMemPerProc);
    }

    return cfg;
}
