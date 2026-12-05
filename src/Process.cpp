// Process and instructions - Theo
#include "Process.h"
#include "Console.h"
#include "MemoryManager.h"

#include <algorithm>
#include <ctime>
#include <iomanip>
#include <random>
#include <sstream>
#include <utility>

namespace {

const int MAX_FOR_DEPTH = 3;

// keep random sleeps short so processes actually finish
const uint64_t MAX_RANDOM_SLEEP = 10;

// longer programs are stored as a FOR, max-ins can be 2^32
const uint64_t MAX_STORED_LINES = 4096;

uint64_t pick(uint64_t lo, uint64_t hi) {
    static thread_local std::mt19937_64 rng{std::random_device{}()};
    return std::uniform_int_distribution<uint64_t>(lo, hi)(rng);
}

const char* randomVar() {
    static const char* const names[] = {"x", "y", "z", "a", "b", "c"};
    return names[pick(0, 5)];
}

int randomValue() {
    return static_cast<int>(pick(0, 65535));
}

Operand randomOperand() {
    return pick(0, 1) ? Operand(randomVar()) : Operand(randomValue());
}

uint32_t randomAddress(uint32_t memSize) {
    if (memSize > Process::SYMBOL_TABLE_BYTES) {
        const uint64_t slots = (memSize - Process::SYMBOL_TABLE_BYTES) / 2;
        return static_cast<uint32_t>(Process::SYMBOL_TABLE_BYTES + 2 * pick(0, slots - 1));
    }
    return static_cast<uint32_t>(2 * pick(0, Process::MAX_SYMBOLS - 1));
}

Instruction randomInstruction(uint32_t memSize) {
    switch (pick(0, 6)) {
        case 0:  return Instruction::Declare(randomVar(), randomValue());
        case 1:  return Instruction::Add(randomVar(), randomOperand(), randomOperand());
        case 2:  return Instruction::Subtract(randomVar(), randomOperand(), randomOperand());
        case 3:  return Instruction::Sleep(static_cast<uint8_t>(pick(1, MAX_RANDOM_SLEEP)));
        case 4:  return Instruction::Read(randomVar(), randomAddress(memSize));
        case 5:  return Instruction::Write(randomAddress(memSize), randomOperand());
        default: return Instruction::Print();
    }
}

std::string crashTimestamp() {
    const std::time_t now = std::time(nullptr);
    std::tm localTime{};
#ifdef _WIN32
    localtime_s(&localTime, &now);
#else
    localtime_r(&now, &localTime);
#endif
    std::ostringstream result;
    result << std::put_time(&localTime, "%H:%M:%S");
    return result.str();
}

void generateBlock(std::vector<Instruction>& block, uint64_t lines, int depth, uint32_t memSize) {
    while (lines > 0) {
        const bool huge = lines > MAX_STORED_LINES;
        if (depth < MAX_FOR_DEPTH && lines >= 2 && (huge || pick(0, 5) == 0)) {
            const uint64_t bodyLines = huge ? MAX_STORED_LINES
                                            : pick(1, std::min<uint64_t>(lines / 2, 10));
            const uint64_t repeats = huge ? lines / bodyLines
                                          : pick(2, std::min<uint64_t>(lines / bodyLines, 5));
            std::vector<Instruction> body;
            generateBlock(body, bodyLines, depth + 1, memSize);
            block.push_back(Instruction::For(std::move(body), repeats));
            lines -= bodyLines * repeats;
        } else {
            block.push_back(randomInstruction(memSize));
            --lines;
        }
    }
}

std::vector<Instruction> alternatingLines(uint64_t lines) {
    std::vector<Instruction> block;
    for (uint64_t i = 0; i < lines; ++i) {
        if (i % 2 == 0) block.push_back(Instruction::Print("Value from: ", "x"));
        else block.push_back(Instruction::Add("x", "x", static_cast<int>(pick(1, 10))));
    }
    return block;
}

int forDepth(const std::vector<Instruction>& block) {
    int deepest = 0;
    for (const Instruction& ins : block)
        if (ins.type == InstructionType::FOR)
            deepest = std::max(deepest, 1 + forDepth(ins.body));
    return deepest;
}

uint64_t countLines(const std::vector<Instruction>& block) {
    uint64_t lines = 0;
    for (const Instruction& ins : block)
        lines += ins.type == InstructionType::FOR ? ins.repeats * countLines(ins.body) : 1;
    return lines;
}

} // namespace

Instruction Instruction::Print(const std::string& msg, const std::string& var) {
    Instruction ins;
    ins.type = InstructionType::PRINT;
    ins.msg = msg;
    ins.var = var;
    return ins;
}

Instruction Instruction::Declare(const std::string& var, int value) {
    Instruction ins;
    ins.type = InstructionType::DECLARE;
    ins.var = var;
    ins.a = value;
    return ins;
}

Instruction Instruction::Add(const std::string& var, Operand a, Operand b) {
    Instruction ins;
    ins.type = InstructionType::ADD;
    ins.var = var;
    ins.a = std::move(a);
    ins.b = std::move(b);
    return ins;
}

Instruction Instruction::Subtract(const std::string& var, Operand a, Operand b) {
    Instruction ins = Add(var, std::move(a), std::move(b));
    ins.type = InstructionType::SUBTRACT;
    return ins;
}

Instruction Instruction::Sleep(uint8_t ticks) {
    Instruction ins;
    ins.type = InstructionType::SLEEP;
    ins.ticks = ticks;
    return ins;
}

Instruction Instruction::For(std::vector<Instruction> body, uint64_t repeats) {
    Instruction ins;
    ins.type = InstructionType::FOR;
    ins.body = std::move(body);
    ins.repeats = repeats;
    return ins;
}

Instruction Instruction::Read(const std::string& var, uint32_t address) {
    Instruction ins;
    ins.type = InstructionType::READ;
    ins.var = var;
    ins.address = address;
    ins.a.value = address;
    return ins;
}

Instruction Instruction::Write(uint32_t address, Operand value) {
    Instruction ins;
    ins.type = InstructionType::WRITE;
    ins.address = address;
    ins.a.value = address;
    ins.b = std::move(value);
    return ins;
}

bool Process::setInstructions(std::vector<Instruction> program) {
    if (forDepth(program) > MAX_FOR_DEPTH) return false;
    instructions = std::move(program);
    frames = {Frame{0, 1}};
    symbolOffsets.clear();
    localSymbols.fill(0);
    currentLine = 0;
    totalLines = static_cast<std::size_t>(countLines(instructions));
    finished = false;
    crashed = false;
    crashTime.clear();
    crashAddress = 0;
    sleepTicks = 0;
    finishIfDone();
    return true;
}

void Process::generateInstructions(uint64_t minIns, uint64_t maxIns) {
    const auto range = std::minmax(minIns, maxIns);
    std::vector<Instruction> program;
    generateBlock(program, pick(range.first, range.second), 0, memSize);
    setInstructions(std::move(program));
}

void Process::generateAlternating(uint64_t minIns, uint64_t maxIns) {
    const auto range = std::minmax(minIns, maxIns);
    const uint64_t lines = pick(range.first, range.second);

    // MAX_STORED_LINES is even so PRINT/ADD stays in order across repeats
    std::vector<Instruction> program;
    if (lines >= MAX_STORED_LINES)
        program.push_back(Instruction::For(alternatingLines(MAX_STORED_LINES),
                                           lines / MAX_STORED_LINES));
    for (Instruction& ins : alternatingLines(lines % MAX_STORED_LINES))
        program.push_back(std::move(ins));

    setInstructions(std::move(program));
    symbolOffsets["x"] = 0;
    localSymbols[0] = 0;
}

// indices instead of pointers so copying a Process is safe
const std::vector<Instruction>& Process::currentBlock() const {
    const std::vector<Instruction>* block = &instructions;
    for (std::size_t i = 0; i + 1 < frames.size(); ++i)
        block = &(*block)[frames[i].pc - 1].body;
    return *block;
}

void Process::executeNext(int core, MemoryManager* memory) {
    if (finished || sleepTicks > 0) return;

    while (!frames.empty()) {
        Frame& top = frames.back();
        const std::vector<Instruction>& block = currentBlock();

        if (top.pc == block.size()) {
            top.pc = 0;
            if (--top.repeatsLeft == 0) frames.pop_back();
            continue;
        }

        const Instruction& ins = block[top.pc++];
        if (ins.type == InstructionType::FOR) {
            if (ins.repeats > 0 && !ins.body.empty())
                frames.push_back(Frame{0, ins.repeats});
            continue;
        }

        try {
            if (!run(ins, core, memory)) {
                --top.pc;
                return;
            }
        } catch (const AccessViolation& e) {
            crashed = true;
            finished = true;
            crashTime = crashTimestamp();
            crashAddress = e.address;
            std::vector<Instruction>().swap(instructions);
            frames.clear();
            symbolOffsets.clear();
            localSymbols.fill(0);
            return;
        }

        ++currentLine;
        finishIfDone();
        return;
    }
    finished = true;
}

void Process::tickSleep() {
    if (sleepTicks > 0 && --sleepTicks == 0) finishIfDone();
}

bool Process::readSymbol(const std::string& var, uint16_t& value, MemoryManager* memory) const {
    auto it = symbolOffsets.find(var);
    if (it == symbolOffsets.end()) return false;
    if (memory != nullptr) return memory->readU16(pid, it->second, value);
    value = localSymbols[it->second / 2];
    return true;
}

bool Process::readVar(const std::string& var, uint16_t& value, MemoryManager* memory) {
    auto it = symbolOffsets.find(var);
    if (it != symbolOffsets.end()) {
        if (memory != nullptr) return memory->readU16(pid, it->second, value);
        value = localSymbols[it->second / 2];
        return true;
    }

    if (symbolOffsets.size() >= MAX_SYMBOLS) {
        value = 0;
        return true;
    }
    const uint32_t offset = static_cast<uint32_t>(symbolOffsets.size() * 2);
    if (memory != nullptr) {
        if (!memory->writeU16(pid, offset, 0)) return false;
    } else {
        localSymbols[offset / 2] = 0;
    }
    symbolOffsets[var] = offset;
    value = 0;
    return true;
}

bool Process::writeVar(const std::string& var, uint16_t value, MemoryManager* memory) {
    auto it = symbolOffsets.find(var);
    if (it != symbolOffsets.end()) {
        if (memory != nullptr) return memory->writeU16(pid, it->second, value);
        localSymbols[it->second / 2] = value;
        return true;
    }

    if (symbolOffsets.size() >= MAX_SYMBOLS) return true;

    const uint32_t offset = static_cast<uint32_t>(symbolOffsets.size() * 2);
    if (memory != nullptr) {
        if (!memory->writeU16(pid, offset, value)) return false;
    } else {
        localSymbols[offset / 2] = value;
    }
    symbolOffsets[var] = offset;
    return true;
}

bool Process::readOperand(const Operand& operand, long long& value, MemoryManager* memory) {
    if (operand.var.empty()) {
        value = operand.value;
        return true;
    }
    uint16_t v = 0;
    if (!readVar(operand.var, v, memory)) return false;
    value = v;
    return true;
}

bool Process::run(const Instruction& ins, int core, MemoryManager* memory) {
    switch (ins.type) {
        case InstructionType::PRINT: {
            // only an empty PRINT() gets the hello world text
            std::string text = ins.msg.empty() && ins.var.empty()
                             ? "Hello world from " + name + "!" : ins.msg;
            if (!ins.var.empty()) {
                uint16_t v = 0;
                if (!readVar(ins.var, v, memory)) return false;
                text += std::to_string(v);
            }
            logs.push_back("(" + timestamp() + ") Core:" + std::to_string(core)
                           + " \"" + text + "\"");
            return true;
        }
        case InstructionType::DECLARE: {
            long long a = 0;
            if (!readOperand(ins.a, a, memory)) return false;
            return writeVar(ins.var, clampU16(a), memory);
        }
        case InstructionType::ADD: {
            long long a = 0, b = 0;
            if (!readOperand(ins.a, a, memory)) return false;
            if (!readOperand(ins.b, b, memory)) return false;
            return writeVar(ins.var, clampU16(a + b), memory);
        }
        case InstructionType::SUBTRACT: {
            long long a = 0, b = 0;
            if (!readOperand(ins.a, a, memory)) return false;
            if (!readOperand(ins.b, b, memory)) return false;
            return writeVar(ins.var, clampU16(a - b), memory);
        }
        case InstructionType::SLEEP:
            sleepTicks = ins.ticks;
            return true;
        case InstructionType::FOR:
            return true;
        case InstructionType::READ: {
            uint16_t val = 0;
            if (memory != nullptr && !memory->readU16(pid, ins.address, val)) return false;
            return writeVar(ins.var, val, memory);
        }
        case InstructionType::WRITE: {
            long long val = 0;
            if (!readOperand(ins.b, val, memory)) return false;
            if (memory != nullptr && !memory->writeU16(pid, ins.address, clampU16(val)))
                return false;
            return true;
        }
    }
    return true;
}

void Process::finishIfDone() {
    if (sleepTicks > 0 || currentLine < totalLines) return;
    finished = true;
    std::vector<Instruction>().swap(instructions);
    frames.clear();
    symbolOffsets.clear();
    localSymbols.fill(0);
}
