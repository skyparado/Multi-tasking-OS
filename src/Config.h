#pragma once
// config.txt loading - Sky
#include <string>
#include <cstdint>
#include <iosfwd>

struct Config {
    int         numCpu           = 4;
    std::string scheduler        = "rr";
    uint64_t    quantumCycles    = 5;
    uint64_t    batchProcessFreq = 1;
    uint64_t    minIns           = 1000;
    uint64_t    maxIns           = 2000;
    uint64_t    delaysPerExec    = 0;
    uint64_t    alternatingPrintAdd = 0;
    uint64_t    batchUnitTicks   = 1;

    uint64_t    maxOverallMem    = 16384;
    uint64_t    memPerFrame      = 64;
    uint64_t    minMemPerProc    = 4096;
    uint64_t    maxMemPerProc    = 4096;

    static constexpr uint64_t U32_CEIL = 4294967296ULL;

    static Config loadFromFile(const std::string& path, std::ostream& log);
};
