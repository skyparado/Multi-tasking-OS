#pragma once
// ============================================================================
// MemoryManager  -  CSOPESY Emulator
// Owner: Sky  (Memory Manager module)
//
// Demand-paging allocator. Physical memory is max-overall-mem bytes split into
// frames of mem-per-frame bytes (frame size == page size). A process gets a page
// table on allocate() but no frames: a page is loaded only when an access
// touches it. When no frame is free, the oldest loaded page (FIFO) is written to
// the backing store, csopesy-backing-store.txt, and its frame is reused.
//
// Usage from a CPU core, once per tick:
//     uint16_t v;
//     if (!mm.readU16(pid, addr, v)) return;   // page fault: retry next tick
//     ...use v...
// readU16 / writeU16 / access throw AccessViolation for an address outside the
// process's memory; the Scheduler should then shut the process down.
//
// Every public call takes one mutex, so all cores may call it at the same time.
// ============================================================================
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Thrown for an address outside [0, process memory size). `address` is the
// offending address, for the "screen -r" message ("0x... invalid").
struct AccessViolation : std::runtime_error {
    uint32_t address;
    explicit AccessViolation(uint32_t address);
};

class MemoryManager {
public:
    // Each process's first 64 bytes hold its symbol table (up to 32 uint16 vars).
    static constexpr uint32_t SYMBOL_TABLE_SIZE = 64;

    // maxOverallMem and memPerFrame come from config.txt (powers of 2, 64..65536).
    MemoryManager(uint32_t maxOverallMem, uint32_t memPerFrame,
                  std::string backingStorePath = "csopesy-backing-store.txt");

    // A process memory size must be a power of 2 in [2^6, 2^16].
    static bool isValidMemSize(uint64_t bytes);

    // Give `pid` a page table for memSize bytes; no frames are taken yet.
    // Returns false if memSize is invalid or pid already has memory.
    bool allocate(int pid, uint32_t memSize);

    // Free pid's frames and backing-store pages (process finished or crashed).
    void release(int pid);

    // Make sure the page holding `addr` is in a frame. Returns true if it already
    // was; on a page fault, loads it (evicting FIFO if needed) and returns false
    // so the instruction is retried next tick. Throws AccessViolation.
    bool access(int pid, uint32_t addr);

    // uint16 at addr (little-endian, 2 bytes). Never-written memory reads 0.
    // Return false on a page fault (retry next tick). Throw AccessViolation.
    bool readU16(int pid, uint32_t addr, uint16_t& value);
    bool writeU16(int pid, uint32_t addr, uint16_t value);

    // Numbers for vmstat / process-smi.
    struct Stats {
        uint64_t totalBytes = 0;
        uint64_t usedBytes  = 0;   // bytes in occupied frames
        uint64_t freeBytes  = 0;
        uint64_t pagedIn    = 0;   // pages loaded into a frame, ever
        uint64_t pagedOut   = 0;   // pages evicted to the backing store, ever
    };
    Stats stats() const;

    // Bytes of pid's pages that sit in physical frames right now (process-smi).
    uint32_t residentBytes(int pid) const;

private:
    static constexpr int NOT_LOADED = -1;

    struct Frame {
        int      pid  = -1;        // -1: free
        uint32_t page = 0;
    };
    struct Space {
        uint32_t         size = 0;
        std::vector<int> pageTable;  // page -> frame, or NOT_LOADED
    };

    const uint32_t frameSize;
    const std::string backingStorePath;

    mutable std::mutex mutex;
    std::vector<uint8_t> physical;                // frames.size() * frameSize bytes
    std::vector<Frame> frames;
    std::deque<int> loadOrder;                    // loaded frames, oldest first (FIFO)
    std::map<int, Space> spaces;                  // pid -> address space
    std::map<std::pair<int, uint32_t>, std::vector<uint8_t>> backingStore;  // (pid, page)
    uint64_t pagedIn = 0;
    uint64_t pagedOut = 0;

    // Callers hold `mutex`.
    Space& spaceFor(int pid, uint32_t addr, uint32_t bytes);  // throws AccessViolation
    bool load(int pid, uint32_t page);                        // true if already loaded
    int  takeFrame();                                         // free frame, or FIFO victim
    uint8_t* byteAt(const Space& space, uint32_t addr);
    void saveBackingStore() const;
};
