#pragma once
// CPU scheduler - Ethan
#include "Config.h"
#include "Process.h"
#include "MemoryManager.h"

#include <memory>
#include <string>
#include <map>
#include <deque>
#include <vector>
#include <thread>
#include <mutex>
#include <cstdint>
#include <iosfwd>

class Scheduler {
public:

    Scheduler(const Config& cfg, std::ostream& out);
    ~Scheduler();

    void initialize();
    void start();
    void stop();

    void shutdown();
    bool isRunning() const;
    bool isInitialized() const;

    bool createProcess(const std::string& name, uint32_t memSize = 0,
                       std::vector<Instruction> program = {});
    bool hasProcess(const std::string& name) const;

    bool getProcessSnapshot(const std::string& name,Process& result) const;

    std::size_t processCount() const;
    std::size_t finishedProcessCount() const;
    std::size_t runningProcessCount() const;

    std::size_t coreCount() const;
    std::size_t activeCoreCount() const;

    struct ProcessInfo {
        std::string name;
        std::string created;
        int core = -1;
        std::size_t currentLine = 0;
        std::size_t totalLines = 0;
        bool finished = false;
        bool crashed = false;
        uint32_t memSize = 0;
        uint32_t residentBytes = 0;
    };
    std::vector<ProcessInfo> listProcesses() const;

    struct CpuTicks {
        uint64_t idle = 0;
        uint64_t active = 0;
        uint64_t total = 0;
    };
    CpuTicks cpuTickStats() const;
    MemoryManager::Stats memoryStats() const;

private:

    enum class ProcessState {READY, RUNNING, SLEEPING, FINISHED};

    struct Core {
        int id = 0;
        std::string processName;
        uint64_t quantumUsed = 0;
    };

    struct ManagedProcess {
        Process process;
        ProcessState state = ProcessState::READY;
        uint64_t delayRemaining = 0;
        std::string created;
        bool memoryAllocated = false;
    };

    const Config& cfg;
    std::ostream& out;

    std::map<std::string, ManagedProcess> processes;
    std::deque<std::string> readyQueue;
    std::vector<Core> cores;

    std::thread cpuThread;
    mutable std::mutex schedulerMutex;
    std::mutex outputMutex;

    bool initialized = false;
    bool shutdownRequested = false;
    bool generatorEnabled = false;

    uint64_t cpuTicks = 0;
    uint64_t ticksSinceGeneration = 0;
    uint64_t activeCoreTicks = 0;
    uint64_t idleCoreTicks = 0;

    std::unique_ptr<MemoryManager> memory;

    int nextPid = 1;
    int nextGeneratedProcess = 1;

    void cpuLoop();
    void runOneCpuCycle();
    void assignReadyProcesses();
    void executeCore(Core& core);
    void handleSleepingProcesses();
    void releaseCore(Core& core);
    void generateAutomaticProcess();
    //caller holds schedulerMutex
    bool addProcess(const std::string& name, uint32_t memSize = 0,
                    std::vector<Instruction> program = {});
    uint32_t rollMemSize() const;
    void logMessage(const std::string& message);
};
