#pragma once
// ============================================================================
// Process  -  CSOPESY Emulator
// Owner: Theo  (Process + Instructions module)
//
// Stores a process's name, ID, instructions, current line, total lines,
// variables, and logs, and executes its instructions one line at a time:
// PRINT, DECLARE, ADD, SUBTRACT, SLEEP, and FOR (nestable up to 3 levels).
//
// The Scheduler decides when a process runs and on which core; this module only
// knows what running the next line does. It takes no locks: if the Scheduler
// runs on its own thread, it must guard these calls and the Console's reads.
// ============================================================================
#include <array>
#include <string>
#include <cstdint>
#include <cstddef>
#include <map>
#include <vector>

class MemoryManager;

enum class InstructionType { PRINT, DECLARE, ADD, SUBTRACT, SLEEP, FOR, READ, WRITE };

// An instruction's source value: a variable name, or a literal if `var` is empty.
struct Operand {
    std::string var;
    long long   value = 0;

    Operand() = default;
    Operand(const char* name) : var(name) {}
    Operand(int literal) : value(literal) {}
};

struct Instruction {
    InstructionType type = InstructionType::PRINT;
    std::string var;                // DECLARE/ADD/SUBTRACT/READ target; PRINT's variable
    std::string msg;                // PRINT text; empty means the default message
    Operand     a, b;               // sources (DECLARE only uses a)
    uint32_t    address = 0;        // READ/WRITE target memory address
    uint8_t     ticks = 0;          // SLEEP duration
    uint64_t    repeats = 0;        // FOR iterations
    std::vector<Instruction> body;  // FOR instructions

    static Instruction Print(const std::string& msg = "", const std::string& var = "");
    static Instruction Declare(const std::string& var, int value);
    static Instruction Add(const std::string& var, Operand a, Operand b);
    static Instruction Subtract(const std::string& var, Operand a, Operand b);
    static Instruction Sleep(uint8_t ticks);
    static Instruction For(std::vector<Instruction> body, uint64_t repeats);
    // MO2. READ: var <- uint16 at address. WRITE: uint16 at address <- value.
    static Instruction Read(const std::string& var, uint32_t address);
    static Instruction Write(uint32_t address, Operand value);
};

struct Process {
    // Symbol table lives in bytes 0..63 of the process's memory: 2 bytes per
    // variable, up to 32 variables.
    static constexpr std::size_t MAX_SYMBOLS = 32;
    static constexpr uint32_t SYMBOL_TABLE_BYTES = 64;

    std::string name;
    int         pid      = 0;
    bool        finished = false;
    std::size_t currentLine = 0;    // lines executed so far
    std::size_t totalLines = 0;     // lines to execute; a FOR counts body * repeats
    std::vector<std::string> logs;  // formatted PRINT output
    std::vector<Instruction> instructions;
    std::map<std::string, uint32_t> symbolOffsets;   // var -> byte offset in [0, 62]
    uint8_t     sleepTicks = 0;     // > 0: asleep, the Scheduler must free its core

    // MO2 memory. On an access violation, running READ/WRITE sets crashed,
    // finished, crashTime ("HH:MM:SS") and crashAddress; screen -r reports them.
    uint32_t    memSize = 0;        // bytes, a power of 2 in [64, 65536]
    bool        crashed = false;
    std::string crashTime;
    uint32_t    crashAddress = 0;

    // Load a program. Returns false and changes nothing if FORs nest too deeply.
    bool setInstructions(std::vector<Instruction> program);

    // Load a random program of minIns..maxIns lines (in either order).
    void generateInstructions(uint64_t minIns, uint64_t maxIns);

    // Quiz Q5: start with x = 0 and run PRINT("Value from: " + x), ADD(x, x, [1-10]),
    // PRINT, ADD, ... for minIns..maxIns lines.
    void generateAlternating(uint64_t minIns, uint64_t maxIns);

    // Execute the next line on `core`: call once per CPU tick the process runs.
    // Does nothing while the process is asleep or finished. If a memory access
    // page-faults, the PC is not advanced so the instruction retries next tick.
    void executeNext(int core, MemoryManager* memory = nullptr);

    // Count one CPU tick of sleep: call once per tick while sleepTicks > 0.
    void tickSleep();

    // Symbol-table inspection helpers (primarily for tests).
    bool hasSymbol(const std::string& var) const { return symbolOffsets.count(var) > 0; }
    std::size_t symbolCount() const { return symbolOffsets.size(); }
    bool readSymbol(const std::string& var, uint16_t& value,
                    MemoryManager* memory = nullptr) const;

    // uint16 variables are clamped between 0 and 65535 (see spec). Helper kept
    // here because clamping is the Process module's responsibility.
    static uint16_t clampU16(long long value) {
        if (value < 0) return 0;
        if (value > 65535) return 65535;
        return static_cast<uint16_t>(value);
    }

private:
    // One block being run: frames[0] is the program, each later frame a FOR body.
    struct Frame {
        std::size_t pc;             // next instruction in this block
        uint64_t    repeatsLeft;    // iterations left, counting the current one
    };
    std::vector<Frame> frames;
    std::array<uint16_t, MAX_SYMBOLS> localSymbols{};   // fallback when memory == nullptr

    const std::vector<Instruction>& currentBlock() const;
    bool readVar(const std::string& var, uint16_t& value, MemoryManager* memory);
    bool writeVar(const std::string& var, uint16_t value, MemoryManager* memory);
    bool readOperand(const Operand& operand, long long& value, MemoryManager* memory);
    bool run(const Instruction& ins, int core, MemoryManager* memory);
    void finishIfDone();
};
