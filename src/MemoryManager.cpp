// Demand paging memory manager - Sky
#include "MemoryManager.h"

#include <algorithm>
#include <cstdio>
#include <fstream>

namespace {
std::string hex(uint32_t value) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%X", static_cast<unsigned>(value));
    return buf;
}
} // namespace

AccessViolation::AccessViolation(uint32_t address)
    : std::runtime_error("Memory access violation at " + hex(address)), address(address) {}

MemoryManager::MemoryManager(uint32_t maxOverallMem, uint32_t memPerFrame,
                             std::string backingStorePath)
    : frameSize(memPerFrame), backingStorePath(std::move(backingStorePath)) {
    if (memPerFrame == 0 || maxOverallMem < memPerFrame)
        throw std::invalid_argument("max-overall-mem must hold at least one mem-per-frame frame");
    frames.resize(maxOverallMem / memPerFrame);
    physical.resize(frames.size() * frameSize);
    saveBackingStore();
}

bool MemoryManager::isValidMemSize(uint64_t bytes) {
    return bytes >= 64 && bytes <= 65536 && (bytes & (bytes - 1)) == 0;
}

bool MemoryManager::allocate(int pid, uint32_t memSize) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!isValidMemSize(memSize) || spaces.count(pid)) return false;
    Space& space = spaces[pid];
    space.size = memSize;
    space.pageTable.assign((memSize + frameSize - 1) / frameSize, NOT_LOADED);
    return true;
}

void MemoryManager::release(int pid) {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = spaces.find(pid);
    if (it == spaces.end()) return;

    for (int f : it->second.pageTable)
        if (f != NOT_LOADED) frames[f].pid = -1;
    loadOrder.erase(std::remove_if(loadOrder.begin(), loadOrder.end(),
                                   [&](int f) { return frames[f].pid == -1; }),
                    loadOrder.end());
    const auto first = backingStore.lower_bound({pid, 0});
    const auto last = backingStore.lower_bound({pid + 1, 0});
    const bool hadStored = first != last;
    backingStore.erase(first, last);
    spaces.erase(it);
    running.erase(pid);
    if (hadStored) dirty = true;
}

bool MemoryManager::access(int pid, uint32_t addr) {
    std::lock_guard<std::mutex> lock(mutex);
    spaceFor(pid, addr, 1);
    return load(pid, addr / frameSize);
}

bool MemoryManager::readU16(int pid, uint32_t addr, uint16_t& value) {
    std::lock_guard<std::mutex> lock(mutex);
    Space& space = spaceFor(pid, addr, 2);
    // a uint16 across two pages needs at least 2 frames
    const bool hit0 = load(pid, addr / frameSize);
    const bool hit1 = load(pid, (addr + 1) / frameSize);
    if (!hit0 || !hit1 || space.pageTable[addr / frameSize] == NOT_LOADED) return false;
    value = static_cast<uint16_t>(*byteAt(space, addr) | (*byteAt(space, addr + 1) << 8));
    return true;
}

bool MemoryManager::writeU16(int pid, uint32_t addr, uint16_t value) {
    std::lock_guard<std::mutex> lock(mutex);
    Space& space = spaceFor(pid, addr, 2);
    const bool hit0 = load(pid, addr / frameSize);
    const bool hit1 = load(pid, (addr + 1) / frameSize);
    if (!hit0 || !hit1 || space.pageTable[addr / frameSize] == NOT_LOADED) return false;
    *byteAt(space, addr)     = static_cast<uint8_t>(value & 0xFF);
    *byteAt(space, addr + 1) = static_cast<uint8_t>(value >> 8);
    return true;
}

MemoryManager::Stats MemoryManager::stats() const {
    std::lock_guard<std::mutex> lock(mutex);
    Stats s;
    s.totalBytes = physical.size();
    s.usedBytes  = static_cast<uint64_t>(loadOrder.size()) * frameSize;
    s.freeBytes  = s.totalBytes - s.usedBytes;
    s.pagedIn    = pagedIn;
    s.pagedOut   = pagedOut;
    return s;
}

uint32_t MemoryManager::residentBytes(int pid) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = spaces.find(pid);
    if (it == spaces.end()) return 0;
    uint32_t loaded = 0;
    for (int f : it->second.pageTable)
        if (f != NOT_LOADED) loaded++;
    return loaded * frameSize;
}

MemoryManager::Space& MemoryManager::spaceFor(int pid, uint32_t addr, uint32_t bytes) {
    auto it = spaces.find(pid);
    if (it == spaces.end() || uint64_t(addr) + bytes > it->second.size)
        throw AccessViolation(addr);
    return it->second;
}

bool MemoryManager::admit(int pid) {
    std::lock_guard<std::mutex> lock(mutex);
    size_t pages = spaces.at(pid).pageTable.size();
    for (int other : running)
        if (other != pid) pages += spaces.at(other).pageTable.size();
    if (pages > frames.size()) return false;
    running.insert(pid);
    return true;
}

void MemoryManager::suspend(int pid) {
    std::lock_guard<std::mutex> lock(mutex);
    running.erase(pid);
}

bool MemoryManager::load(int pid, uint32_t page) {
    Space& space = spaces.at(pid);
    if (space.pageTable[page] != NOT_LOADED) return true;

    const int f = takeFrame();
    uint8_t* dst = &physical[static_cast<size_t>(f) * frameSize];
    auto stored = backingStore.find({pid, page});
    if (stored != backingStore.end()) {
        std::copy(stored->second.begin(), stored->second.end(), dst);
        backingStore.erase(stored);
        dirty = true;
    } else {
        std::fill(dst, dst + frameSize, 0);
    }
    frames[f] = Frame{pid, page};
    space.pageTable[page] = f;
    loadOrder.push_back(f);
    ++pagedIn;
    return false;
}

int MemoryManager::takeFrame() {
    for (size_t i = 0; i < frames.size(); ++i)
        if (frames[i].pid == -1) return static_cast<int>(i);

    // FIFO, but don't steal pages from processes that are running
    auto it = std::find_if(loadOrder.begin(), loadOrder.end(),
                           [&](int f) { return !running.count(frames[f].pid); });
    if (it == loadOrder.end()) it = loadOrder.begin();
    const int victim = *it;
    loadOrder.erase(it);
    Frame& frame = frames[victim];
    const uint8_t* src = &physical[static_cast<size_t>(victim) * frameSize];
    backingStore[{frame.pid, frame.page}].assign(src, src + frameSize);
    spaces.at(frame.pid).pageTable[frame.page] = NOT_LOADED;
    frame.pid = -1;
    ++pagedOut;
    dirty = true;
    return victim;
}

uint8_t* MemoryManager::byteAt(const Space& space, uint32_t addr) {
    return &physical[static_cast<size_t>(space.pageTable[addr / frameSize]) * frameSize
                     + addr % frameSize];
}

void MemoryManager::flush() {
    std::lock_guard<std::mutex> lock(mutex);
    if (!dirty) return;
    saveBackingStore();
    dirty = false;
}

void MemoryManager::saveBackingStore() const {
    std::ofstream file(backingStorePath, std::ios::trunc);
    file << "CSOPESY backing store: " << backingStore.size() << " page(s), "
         << frameSize << " bytes each\n";
    char buf[8];
    for (const auto& entry : backingStore) {
        file << "\n[pid " << entry.first.first << ", page " << entry.first.second
             << ", addresses " << hex(entry.first.second * frameSize) << "-"
             << hex((entry.first.second + 1) * frameSize - 1) << "]\n";
        const std::vector<uint8_t>& bytes = entry.second;
        for (size_t i = 0; i < bytes.size(); ++i) {
            std::snprintf(buf, sizeof buf, "%02X", bytes[i]);
            file << buf << ((i % 16 == 15) ? "\n" : " ");
        }
    }
}
