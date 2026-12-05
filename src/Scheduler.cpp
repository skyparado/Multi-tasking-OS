
#include "Scheduler.h"
#include "Console.h"

#include <iostream>
#include <sstream>
#include <iomanip>
#include <chrono>
#include <algorithm>
#include <random>

static const int TICK_INTERVAL_MS = 50;

Scheduler::Scheduler(const Config& cfg, std::ostream& out)
    : cfg(cfg), out(out) {
}

Scheduler::~Scheduler() {
    shutdown();
}

void Scheduler::initialize() {
    {
        std::lock_guard<std::mutex> lock(schedulerMutex);
        if (initialized) {return;}

        shutdownRequested = false;
        generatorEnabled = false;

        cpuTicks = 0;
        ticksSinceGeneration = 0;
        activeCoreTicks = 0;
        idleCoreTicks = 0;

        memory = std::make_unique<MemoryManager>(
            static_cast<uint32_t>(cfg.maxOverallMem), static_cast<uint32_t>(cfg.memPerFrame));

        cores.clear();

        for (int i = 0; i < cfg.numCpu; i++) {
            Core core;
            core.id = i;
            core.processName = "";
            core.quantumUsed = 0;

            cores.push_back(core);
        }
        initialized = true;
    }

    cpuThread = std::thread(&Scheduler::cpuLoop, this);
    logMessage("Scheduler initialized.");
}

void Scheduler::start() {
    {
        std::lock_guard<std::mutex> lock(schedulerMutex);

        if (!initialized || shutdownRequested) {return;}
        if (generatorEnabled) {return;}

        generatorEnabled = true;
        ticksSinceGeneration = 0;
    }
    logMessage("Scheduler started.");
}

void Scheduler::stop() {
    bool wasRunning = false;

    {
        std::lock_guard<std::mutex> lock(schedulerMutex);

        if (generatorEnabled) {
            generatorEnabled = false;
            wasRunning = true;
        }
    }

    if (wasRunning) {
        logMessage("Scheduler stopped. Existing processes will continue running.");
    }
}

void Scheduler::shutdown() {
    {
        std::lock_guard<std::mutex> lock(schedulerMutex);

        if (!initialized) {return;}

        shutdownRequested = true;
        generatorEnabled = false;
    }

    if (cpuThread.joinable()) {cpuThread.join();}

    {
        std::lock_guard<std::mutex> lock(schedulerMutex);
        initialized = false;
    }
}

bool Scheduler::isRunning() const {
    std::lock_guard<std::mutex> lock(schedulerMutex);
    return generatorEnabled;
}

bool Scheduler::isInitialized() const {
    std::lock_guard<std::mutex> lock(schedulerMutex);
    return initialized;
}

bool Scheduler::createProcess(const std::string& name, uint32_t memSize,
                              std::vector<Instruction> program) {
    {
        std::lock_guard<std::mutex> lock(schedulerMutex);

        if (!initialized || shutdownRequested) {return false;}
        if (processes.find(name) != processes.end()) {return false;}

        if (!addProcess(name, memSize, std::move(program))) {return false;}
    }

    logMessage("Process created: " + name);
    return true;
}

bool Scheduler::hasProcess(const std::string& name) const {
    std::lock_guard<std::mutex> lock(schedulerMutex);
    return processes.find(name) != processes.end();
}

bool Scheduler::getProcessSnapshot(const std::string& name,Process& result) const {

    std::lock_guard<std::mutex> lock(schedulerMutex);

    auto it = processes.find(name);
    if (it == processes.end()) {
        return false;
    }

    result = it->second.process;
    return true;
}

std::size_t Scheduler::processCount() const {
    std::lock_guard<std::mutex> lock(schedulerMutex);
    return processes.size();
}

std::size_t Scheduler::finishedProcessCount() const {
    std::lock_guard<std::mutex> lock(schedulerMutex);
    std::size_t count = 0;

    for (const auto& entry : processes) {
        if (entry.second.state == ProcessState::FINISHED) {
            count++;
        }
    }
    return count;
}

std::size_t Scheduler::runningProcessCount() const {
    std::lock_guard<std::mutex> lock(schedulerMutex);
    std::size_t count = 0;

    for (const auto& entry : processes) {
        if (entry.second.state != ProcessState::FINISHED) {
            count++;
        }
    }
    return count;
}

std::size_t Scheduler::coreCount() const {
    std::lock_guard<std::mutex> lock(schedulerMutex);
    return cores.size();
}

std::size_t Scheduler::activeCoreCount() const {
    std::lock_guard<std::mutex> lock(schedulerMutex);
    std::size_t count = 0;

    for (const Core& core : cores) {
        if (!core.processName.empty()) {
            count++;
        }
    }
    return count;
}

void Scheduler::cpuLoop() {
    //fixed tick rate, the cycle's own work doesn't add to it
    auto nextTick = std::chrono::steady_clock::now();
    while (true) {
        {
            std::lock_guard<std::mutex> lock(schedulerMutex);
            if (shutdownRequested) {break;}
        }
        runOneCpuCycle();
        nextTick += std::chrono::milliseconds(TICK_INTERVAL_MS);
        auto now = std::chrono::steady_clock::now();
        if (nextTick < now) {nextTick = now;}
        std::this_thread::sleep_until(nextTick);
    }
}

void Scheduler::runOneCpuCycle() {
    std::lock_guard<std::mutex> lock(schedulerMutex);

    if (shutdownRequested) {
        return;
    }
    cpuTicks++;

    std::vector<std::string> sleepingAtStart;
    for (const auto& entry : processes) {
        if (entry.second.state == ProcessState::SLEEPING) {
            sleepingAtStart.push_back(entry.first);
        }
    }

    assignReadyProcesses();

    for (Core& core : cores) {
        if (!core.processName.empty()) {
            activeCoreTicks++;
            executeCore(core);
        } else {
            idleCoreTicks++;
        }
    }

    for (const std::string& name : sleepingAtStart) {
        auto it = processes.find(name);
        if (it == processes.end()) {
            continue;
        }

        ManagedProcess& managed = it->second;
        if (managed.state != ProcessState::SLEEPING) {
            continue;
        }

        managed.process.tickSleep();

        if (managed.process.sleepTicks == 0 && !managed.process.finished) {
            managed.state = ProcessState::READY;
            readyQueue.push_back(name);
        }

        if (managed.process.finished) {
            managed.state = ProcessState::FINISHED;
            memory->release(managed.process.pid);
            managed.memoryAllocated = false;
        }
    }

    if (generatorEnabled) {
    ticksSinceGeneration++;

    const uint64_t generationInterval = cfg.batchProcessFreq * cfg.batchUnitTicks;

    if (ticksSinceGeneration >= generationInterval) {
        ticksSinceGeneration = 0;
        generateAutomaticProcess();
    }
}

    //refill cores freed this cycle, or screen -ls reads them as idle between cycles
    assignReadyProcesses();

    memory->flush();
}

void Scheduler::assignReadyProcesses() {
    std::deque<std::string> waiting;

    for (Core& core : cores) {
        if (!core.processName.empty()) {
            continue;
        }

        while (!readyQueue.empty()) {
            std::string name = readyQueue.front();
            readyQueue.pop_front();

            auto it = processes.find(name);
            if (it == processes.end()) {
                continue;
            }

            ManagedProcess& managed = it->second;
            if (managed.state != ProcessState::READY) {
                continue;
            }

            if (!managed.memoryAllocated) {
                if (!memory->allocate(managed.process.pid,managed.process.memSize)) {
                    managed.state = ProcessState::FINISHED;
                    managed.process.finished = true;
                    logMessage("Memory allocation failed for process: " + name);
                    continue;
                }

                managed.memoryAllocated = true;
            }

            //no room in memory, try again next cycle
            if (!memory->admit(managed.process.pid)) {
                waiting.push_back(name);
                continue;
            }

            managed.state = ProcessState::RUNNING;

            core.processName = name;
            core.quantumUsed = 0;
            break;
        }
    }
    readyQueue.insert(readyQueue.begin(), waiting.begin(), waiting.end());
}

void Scheduler::executeCore(Core& core) {
    auto it = processes.find(core.processName);

    if (it == processes.end()) {
        releaseCore(core);
        return;
    }

    ManagedProcess& managed = it->second;
    Process& process = managed.process;

    if (managed.state != ProcessState::RUNNING) {
        releaseCore(core);
        return;
    }

    core.quantumUsed++;

    if (managed.delayRemaining > 0) {
        managed.delayRemaining--;
    }
    else {
        std::size_t previousLine = process.currentLine;

        //page fault: the page gets loaded and the instruction restarts (max 3 pages per instruction)
        for (int tries = 0; tries < 4; tries++) {
            process.executeNext(core.id, memory.get());
            if (process.currentLine > previousLine || process.finished || process.sleepTicks > 0) {break;}
        }

        bool instructionCompleted = process.currentLine > previousLine;
        bool pageFaulted = !instructionCompleted && !process.finished && process.sleepTicks == 0;

        if (instructionCompleted) {
            managed.delayRemaining = cfg.delaysPerExec;
        }

        //still faulting, keep the core and retry next tick
        if (pageFaulted) {
            return;
        }
    }

    if (process.finished) {
        managed.state = ProcessState::FINISHED;
        memory->release(process.pid);
        managed.memoryAllocated = false;
        releaseCore(core);
        return;
    }

    if (process.sleepTicks > 0) {
        managed.state = ProcessState::SLEEPING;
        releaseCore(core);
        return;
    }

    if (cfg.scheduler == "rr" &&
        core.quantumUsed >= cfg.quantumCycles) {

        managed.state = ProcessState::READY;
        readyQueue.push_back(process.name);

        releaseCore(core);
    }
}

void Scheduler::releaseCore(Core& core) {
    auto it = processes.find(core.processName);
    if (it != processes.end()) memory->suspend(it->second.process.pid);
    core.processName.clear();
    core.quantumUsed = 0;
}

void Scheduler::generateAutomaticProcess() {
    std::ostringstream nameStream;

    nameStream << "p"
        << std::setw(2)
        << std::setfill('0')
        << nextGeneratedProcess++;

    std::string name = nameStream.str();

    if (processes.find(name) != processes.end()) {
        return;
    }

    //no log here, it would spam the prompt
    addProcess(name);
}

uint32_t Scheduler::rollMemSize() const {
    int lo = 6, hi = 6;
    while ((1ULL << lo) < cfg.minMemPerProc) {lo++;}
    while ((1ULL << hi) < cfg.maxMemPerProc) {hi++;}
    static thread_local std::mt19937 rng{std::random_device{}()};
    return 1u << std::uniform_int_distribution<int>(lo, hi)(rng);
}

bool Scheduler::addProcess(const std::string& name, uint32_t memSize,
                           std::vector<Instruction> program) {
    ManagedProcess managed;

    managed.process.name = name;
    managed.process.pid = nextPid;
    managed.process.memSize = memSize != 0 ? memSize : rollMemSize();

    if (!MemoryManager::isValidMemSize(managed.process.memSize)) {
        return false;
    }

    if (!program.empty()) {
        if (!managed.process.setInstructions(std::move(program))) {return false;}
    } else if (cfg.alternatingPrintAdd) {
        managed.process.generateAlternating(cfg.minIns, cfg.maxIns);
    } else {
        managed.process.generateInstructions(cfg.minIns, cfg.maxIns);
    }

    managed.state = ProcessState::READY;
    managed.delayRemaining = 0;
    managed.created = timestamp();

    nextPid++;
    processes.emplace(name, std::move(managed));
    readyQueue.push_back(name);
    return true;
}

Scheduler::CpuTicks Scheduler::cpuTickStats() const {
    std::lock_guard<std::mutex> lock(schedulerMutex);
    return CpuTicks{idleCoreTicks, activeCoreTicks, idleCoreTicks + activeCoreTicks};
}

MemoryManager::Stats Scheduler::memoryStats() const {
    std::lock_guard<std::mutex> lock(schedulerMutex);
    return memory ? memory->stats() : MemoryManager::Stats{};
}

std::vector<Scheduler::ProcessInfo> Scheduler::listProcesses() const {
    std::lock_guard<std::mutex> lock(schedulerMutex);

    std::vector<std::pair<int, ProcessInfo>> rows;
    for (const auto& entry : processes) {
        const Process& p = entry.second.process;
        ProcessInfo info;
        info.name = p.name;
        info.created = entry.second.created;
        info.currentLine = p.currentLine;
        info.totalLines = p.totalLines;
        info.finished = entry.second.state == ProcessState::FINISHED;
        info.crashed = p.crashed;
        info.memSize = p.memSize;
        info.residentBytes = memory ? memory->residentBytes(p.pid) : 0;
        for (const Core& core : cores) {
            if (core.processName == p.name) {info.core = core.id;}
        }
        rows.emplace_back(p.pid, std::move(info));
    }

    // map order would put p100 before p11
    std::sort(rows.begin(), rows.end(),
              [](const auto& a, const auto& b) {return a.first < b.first;});

    std::vector<ProcessInfo> result;
    for (auto& row : rows) {result.push_back(std::move(row.second));}
    return result;
}

void Scheduler::logMessage(const std::string& message) {
    std::lock_guard<std::mutex> lock(outputMutex);

    out << message << std::endl;
}
