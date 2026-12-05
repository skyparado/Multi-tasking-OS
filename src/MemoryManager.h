#pragma once
// Demand paging memory manager - Sky
// pages load on first touch, FIFO replacement, evicted pages go to csopesy-backing-store.txt
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

struct AccessViolation : std::runtime_error {
    uint32_t address;
    explicit AccessViolation(uint32_t address);
};

class MemoryManager {
public:
    static constexpr uint32_t SYMBOL_TABLE_SIZE = 64;

    MemoryManager(uint32_t maxOverallMem, uint32_t memPerFrame,
                  std::string backingStorePath = "csopesy-backing-store.txt");

    static bool isValidMemSize(uint64_t bytes);

    bool allocate(int pid, uint32_t memSize);

    void release(int pid);

    bool access(int pid, uint32_t addr);

    bool readU16(int pid, uint32_t addr, uint16_t& value);
    bool writeU16(int pid, uint32_t addr, uint16_t value);

    // pid can only take a core if its pages fit next to the ones already running
    bool admit(int pid);
    // pid left its core, so its pages can be swapped out now
    void suspend(int pid);

    void flush();

    struct Stats {
        uint64_t totalBytes = 0;
        uint64_t usedBytes  = 0;
        uint64_t freeBytes  = 0;
        uint64_t pagedIn    = 0;
        uint64_t pagedOut   = 0;
    };
    Stats stats() const;

    uint32_t residentBytes(int pid) const;

private:
    static constexpr int NOT_LOADED = -1;

    struct Frame {
        int      pid  = -1;
        uint32_t page = 0;
    };
    struct Space {
        uint32_t         size = 0;
        std::vector<int> pageTable;
    };

    const uint32_t frameSize;
    const std::string backingStorePath;

    mutable std::mutex mutex;
    std::vector<uint8_t> physical;
    std::vector<Frame> frames;
    std::deque<int> loadOrder;
    std::map<int, Space> spaces;
    std::map<std::pair<int, uint32_t>, std::vector<uint8_t>> backingStore;
    uint64_t pagedIn = 0;
    uint64_t pagedOut = 0;
    std::set<int> running;
    bool dirty = false;

    // caller holds mutex
    Space& spaceFor(int pid, uint32_t addr, uint32_t bytes);
    bool load(int pid, uint32_t page);
    int  takeFrame();
    uint8_t* byteAt(const Space& space, uint32_t addr);
    void saveBackingStore() const;
};
