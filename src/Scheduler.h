#pragma once
// ============================================================================
// Scheduler  -  CSOPESY Emulator
// Owner: Ethan  (Scheduler + Main/Controller module)
//
// Runs the CPU tick loop on a background thread: num-cpu cores, a ready queue,
// FCFS or RR, delays-per-exec, and SLEEP giving up the core. scheduler-start
// generates a process every batch-process-freq ticks. All state is guarded by
// schedulerMutex, so the input thread can read it while processes run.
// ============================================================================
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

    void initialize(); //initialize cpu cores
    void start();
    void stop();

    void shutdown();
    bool isRunning() const;
    bool isInitialized() const;

    //process checking
    // memSize 0 rolls a power of 2 in [min-mem-per-proc, max-mem-per-proc];
    // an empty program generates a random one (min-ins..max-ins).
    // False if the name exists, FORs nest too deeply, or not initialized.
    bool createProcess(const std::string& name, uint32_t memSize = 0,
                       std::vector<Instruction> program = {});
    bool hasProcess(const std::string& name) const;

    //copy of process state
    bool getProcessSnapshot(const std::string& name,Process& result) const;

    //process counts
    std::size_t processCount() const;
    std::size_t finishedProcessCount() const;
    std::size_t runningProcessCount() const;

    //cpu counts
    std::size_t coreCount() const;
    std::size_t activeCoreCount() const;

    //one row of screen -ls / report-util
    struct ProcessInfo {
        std::string name;
        std::string created;
        int core = -1;              // -1: not on a core right now
        std::size_t currentLine = 0;
        std::size_t totalLines = 0;
        bool finished = false;
        bool crashed = false;
        uint32_t memSize = 0;       // bytes allocated
        uint32_t residentBytes = 0; // bytes of its pages in physical frames now
    };
    std::vector<ProcessInfo> listProcesses() const; // in creation order

    // vmstat: core-ticks, i.e. every core counts once per CPU tick.
    struct CpuTicks {
        uint64_t idle = 0;
        uint64_t active = 0;
        uint64_t total = 0;
    };
    CpuTicks cpuTickStats() const;
    MemoryManager::Stats memoryStats() const;   // zeros before initialize


private:

    enum class ProcessState {READY, RUNNING, SLEEPING, FINISHED};

    struct Core {
        int id = 0;
        std::string processName;
        uint64_t quantumUsed = 0; //num of cpu cylces
    };

    struct ManagedProcess {
        Process process;
        ProcessState state = ProcessState::READY;
        uint64_t delayRemaining = 0; // busy-wait cycles
        std::string created;         // timestamp() at creation
        bool memoryAllocated = false; //for allocating memory only when process gets a core
    };

    //config and output
    const Config& cfg;
    std::ostream& out;

    //Process Management
    std::map<std::string, ManagedProcess> processes;
    std::deque<std::string> readyQueue; //FIFO queue
    std::vector<Core> cores; //available cores

    //Thread Management
    std::thread cpuThread;
    mutable std::mutex schedulerMutex;
    std::mutex outputMutex;

    bool initialized = false;
    bool shutdownRequested = false;
    bool generatorEnabled = false;

    //cycle tracking
    uint64_t cpuTicks = 0;
    uint64_t ticksSinceGeneration = 0;
    uint64_t activeCoreTicks = 0;
    uint64_t idleCoreTicks = 0;

    std::unique_ptr<MemoryManager> memory;   // built by initialize() from cfg

    int nextPid = 1;
    int nextGeneratedProcess = 1;

    void cpuLoop();
    void runOneCpuCycle();
    void assignReadyProcesses();
    void executeCore(Core& core);
    void handleSleepingProcesses();
    void releaseCore(Core& core);
    void generateAutomaticProcess();
    // caller holds schedulerMutex; false (nothing added) if the program is invalid
    bool addProcess(const std::string& name, uint32_t memSize = 0,
                    std::vector<Instruction> program = {});
    uint32_t rollMemSize() const;
    void logMessage(const std::string& message);
};
