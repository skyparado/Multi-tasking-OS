#pragma once
// Process and instructions - Theo
#include <array>
#include <string>
#include <cstdint>
#include <cstddef>
#include <map>
#include <vector>

class MemoryManager;

enum class InstructionType { PRINT, DECLARE, ADD, SUBTRACT, SLEEP, FOR, READ, WRITE };

struct Operand {
    std::string var;
    long long   value = 0;

    Operand() = default;
    Operand(const char* name) : var(name) {}
    Operand(int literal) : value(literal) {}
};

struct Instruction {
    InstructionType type = InstructionType::PRINT;
    std::string var;
    std::string msg;
    Operand     a, b;
    uint32_t    address = 0;
    uint8_t     ticks = 0;
    uint64_t    repeats = 0;
    std::vector<Instruction> body;

    static Instruction Print(const std::string& msg = "", const std::string& var = "");
    static Instruction Declare(const std::string& var, int value);
    static Instruction Add(const std::string& var, Operand a, Operand b);
    static Instruction Subtract(const std::string& var, Operand a, Operand b);
    static Instruction Sleep(uint8_t ticks);
    static Instruction For(std::vector<Instruction> body, uint64_t repeats);
    static Instruction Read(const std::string& var, uint32_t address);
    static Instruction Write(uint32_t address, Operand value);
};

struct Process {
    static constexpr std::size_t MAX_SYMBOLS = 32;
    static constexpr uint32_t SYMBOL_TABLE_BYTES = 64;

    std::string name;
    int         pid      = 0;
    bool        finished = false;
    std::size_t currentLine = 0;
    std::size_t totalLines = 0;
    std::vector<std::string> logs;
    std::vector<Instruction> instructions;
    std::map<std::string, uint32_t> symbolOffsets;
    uint8_t     sleepTicks = 0;

    uint32_t    memSize = 0;
    bool        crashed = false;
    std::string crashTime;
    uint32_t    crashAddress = 0;

    bool setInstructions(std::vector<Instruction> program);

    void generateInstructions(uint64_t minIns, uint64_t maxIns);

    void generateAlternating(uint64_t minIns, uint64_t maxIns);

    // runs one line, on a page fault the pc stays so the line runs again
    void executeNext(int core, MemoryManager* memory = nullptr);

    void tickSleep();

    bool hasSymbol(const std::string& var) const { return symbolOffsets.count(var) > 0; }
    std::size_t symbolCount() const { return symbolOffsets.size(); }
    bool readSymbol(const std::string& var, uint16_t& value,
                    MemoryManager* memory = nullptr) const;

    static uint16_t clampU16(long long value) {
        if (value < 0) return 0;
        if (value > 65535) return 65535;
        return static_cast<uint16_t>(value);
    }

private:
    struct Frame {
        std::size_t pc;
        uint64_t    repeatsLeft;
    };
    std::vector<Frame> frames;
    std::array<uint16_t, MAX_SYMBOLS> localSymbols{};

    const std::vector<Instruction>& currentBlock() const;
    bool readVar(const std::string& var, uint16_t& value, MemoryManager* memory);
    bool writeVar(const std::string& var, uint16_t value, MemoryManager* memory);
    bool readOperand(const Operand& operand, long long& value, MemoryManager* memory);
    bool run(const Instruction& ins, int core, MemoryManager* memory);
    void finishIfDone();
};
