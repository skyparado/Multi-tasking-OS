// ============================================================================
// CommandInterpreter.cpp  -  Owner: Theo (MO2)
// ============================================================================
#include "CommandInterpreter.h"
#include "Config.h"
#include "Console.h"
#include "Scheduler.h"
#include "MemoryManager.h"

#include <cctype>
#include <cstdio>
#include <iomanip>
#include <ostream>
#include <sstream>
#include <vector>
#include <string>

namespace {

const std::size_t MAX_SCREEN_C_INSTRUCTIONS = 50;   // spec: 1-50 instructions
const int         MAX_FOR_DEPTH = 3;

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

std::string upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

bool isIdentifier(const std::string& s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    for (char c : s)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

// Decimal, or hex with a 0x prefix (memory addresses are written as 0x500).
bool parseNumber(const std::string& s, uint64_t& out) {
    const bool hex = s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    const std::string digits = hex ? s.substr(2) : s;
    if (digits.empty() || digits.size() > 16) return false;
    for (char c : digits) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (hex ? !std::isxdigit(u) : !std::isdigit(u)) return false;
    }
    try { out = std::stoull(digits, nullptr, hex ? 16 : 10); } catch (...) { return false; }
    return true;
}

// Split on any char in `seps`, but not inside "quotes", (parens) or [brackets].
// Empty pieces are dropped.
std::vector<std::string> splitTop(const std::string& s, const std::string& seps) {
    std::vector<std::string> parts;
    std::string cur;
    bool quoted = false;
    int depth = 0;
    for (char c : s) {
        if (c == '"') quoted = !quoted;
        else if (!quoted && (c == '(' || c == '[')) ++depth;
        else if (!quoted && (c == ')' || c == ']')) --depth;
        if (!quoted && depth == 0 && seps.find(c) != std::string::npos) {
            if (!trim(cur).empty()) parts.push_back(trim(cur));
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!trim(cur).empty()) parts.push_back(trim(cur));
    return parts;
}

// "(inner)" -> inner when the parens wrap the whole text, else the text as is.
std::string stripParens(const std::string& s) {
    if (s.size() >= 2 && s.front() == '(' && s.back() == ')') return trim(s.substr(1, s.size() - 2));
    return s;
}

// A variable name, or a literal clamped to uint16.
bool parseOperand(const std::string& tok, Operand& op) {
    if (isIdentifier(tok)) { op = Operand(tok.c_str()); return true; }
    uint64_t v = 0;
    if (!parseNumber(tok, v)) return false;
    op = Operand(static_cast<int>(v > 65535 ? 65535 : v));
    return true;
}

bool parseAddress(const std::string& tok, uint32_t& addr) {
    uint64_t v = 0;
    if (!parseNumber(tok, v) || v > 0xFFFFFFFFULL) return false;
    addr = static_cast<uint32_t>(v);
    return true;
}

bool parseBlock(const std::string& text, int depth, std::vector<Instruction>& block,
                std::string& error);

// PRINT("msg"), PRINT(var), PRINT("msg" + var), PRINT() -- parens optional.
bool parsePrint(const std::string& rest, Instruction& ins, std::string& error) {
    const std::vector<std::string> parts = splitTop(stripParens(rest), "+");
    std::string msg, var;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const std::string& p = parts[i];
        if (i == 0 && p.size() >= 2 && p.front() == '"' && p.back() == '"') {
            msg = p.substr(1, p.size() - 2);
        } else if (i == parts.size() - 1 && var.empty() && isIdentifier(p)) {
            var = p;
        } else {
            error = "PRINT expects \"text\", a variable, or \"text\" + variable";
            return false;
        }
    }
    ins = Instruction::Print(msg, var);
    return true;
}

// FOR([body; body], n) or FOR [body; body] n
bool parseFor(const std::string& rest, int depth, Instruction& ins, std::string& error) {
    if (depth >= MAX_FOR_DEPTH) { error = "FOR loops nest at most 3 deep"; return false; }
    const std::string s = stripParens(rest);
    if (s.empty() || s.front() != '[') { error = "FOR expects [instructions], repeats"; return false; }

    std::size_t close = std::string::npos;
    bool quoted = false;
    int level = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '"') quoted = !quoted;
        else if (!quoted && s[i] == '[') ++level;
        else if (!quoted && s[i] == ']' && --level == 0) { close = i; break; }
    }
    if (close == std::string::npos) { error = "FOR is missing its closing ']'"; return false; }

    std::string count = trim(s.substr(close + 1));
    if (!count.empty() && count.front() == ',') count = trim(count.substr(1));
    uint64_t repeats = 0;
    if (!parseNumber(count, repeats) || repeats > Config::U32_CEIL) {
        error = "FOR repeats must be a number"; return false;
    }

    std::vector<Instruction> body;
    if (!parseBlock(s.substr(1, close - 1), depth + 1, body, error)) return false;
    ins = Instruction::For(std::move(body), repeats);
    return true;
}

bool parseInstruction(const std::string& text, int depth, Instruction& ins, std::string& error) {
    std::size_t n = 0;
    while (n < text.size() && std::isalpha(static_cast<unsigned char>(text[n]))) ++n;
    const std::string op = upper(text.substr(0, n));
    const std::string rest = trim(text.substr(n));

    if (op == "PRINT") return parsePrint(rest, ins, error);
    if (op == "FOR")   return parseFor(rest, depth, ins, error);

    // The rest take plain arguments: "ADD a b c" or "ADD(a, b, c)".
    const std::vector<std::string> args =
        (!rest.empty() && rest.front() == '(') ? splitTop(stripParens(rest), ",")
                                               : splitTop(rest, " \t,");
    auto arity = [&](std::size_t want) {
        if (args.size() == want) return true;
        error = op + " expects " + std::to_string(want) + " argument(s)";
        return false;
    };
    auto badArg = [&](const std::string& tok) {
        error = op + ": invalid argument '" + tok + "'";
        return false;
    };

    if (op == "DECLARE") {
        Operand value;
        if (!arity(2)) return false;
        if (!isIdentifier(args[0])) return badArg(args[0]);
        if (!parseOperand(args[1], value) || !value.var.empty()) return badArg(args[1]);
        ins = Instruction::Declare(args[0], static_cast<int>(value.value));
        return true;
    }
    if (op == "ADD" || op == "SUBTRACT") {
        Operand a, b;
        if (!arity(3)) return false;
        if (!isIdentifier(args[0])) return badArg(args[0]);
        if (!parseOperand(args[1], a)) return badArg(args[1]);
        if (!parseOperand(args[2], b)) return badArg(args[2]);
        ins = op == "ADD" ? Instruction::Add(args[0], a, b) : Instruction::Subtract(args[0], a, b);
        return true;
    }
    if (op == "SLEEP") {
        uint64_t ticks = 0;
        if (!arity(1)) return false;
        if (!parseNumber(args[0], ticks) || ticks > 255) return badArg(args[0]);   // uint8
        ins = Instruction::Sleep(static_cast<uint8_t>(ticks));
        return true;
    }
    if (op == "READ") {
        uint32_t addr = 0;
        if (!arity(2)) return false;
        if (!isIdentifier(args[0])) return badArg(args[0]);
        if (!parseAddress(args[1], addr)) return badArg(args[1]);
        ins = Instruction::Read(args[0], addr);
        return true;
    }
    if (op == "WRITE") {
        uint32_t addr = 0;
        Operand value;
        if (!arity(2)) return false;
        if (!parseAddress(args[0], addr)) return badArg(args[0]);
        if (!parseOperand(args[1], value)) return badArg(args[1]);
        ins = Instruction::Write(addr, value);
        return true;
    }
    error = "unknown instruction '" + trim(text) + "'";
    return false;
}

bool parseBlock(const std::string& text, int depth, std::vector<Instruction>& block,
                std::string& error) {
    for (const std::string& piece : splitTop(text, ";")) {
        Instruction ins;
        if (!parseInstruction(piece, depth, ins, error)) return false;
        block.push_back(std::move(ins));
    }
    return true;
}

// screen -c's quoted text: drop the outer quotes and unescape \" and \\.
std::string unquoteInstructions(std::string s) {
    s = trim(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    std::string result;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size() && (s[i + 1] == '"' || s[i + 1] == '\\')) ++i;
        result += s[i];
    }
    return result;
}

// Next whitespace-separated token of `s` from `pos`; advances pos past it.
std::string nextToken(const std::string& s, std::size_t& pos) {
    // \r too: input piped with Windows line endings leaves one on the last word.
    const std::size_t a = s.find_first_not_of(" \t\r\n", pos);
    if (a == std::string::npos) { pos = s.size(); return ""; }
    std::size_t b = s.find_first_of(" \t\r\n", a);
    if (b == std::string::npos) b = s.size();
    pos = b;
    return s.substr(a, b - a);
}

bool parseMemSize(const std::string& tok, uint32_t& bytes) {
    uint64_t v = 0;
    if (!parseNumber(tok, v) || !MemoryManager::isValidMemSize(v)) return false;
    bytes = static_cast<uint32_t>(v);
    return true;
}

std::string bytesText(uint64_t bytes) { return std::to_string(bytes) + "B"; }

} // namespace

CommandInterpreter::CommandInterpreter(Config& cfg, Console& console,
                                       Scheduler& scheduler, std::ostream& out)
    : cfg(cfg), console(console), scheduler(scheduler), out(out) {
    console.setScheduler(&scheduler);
}

// ----------------------------------------------------------------------------
// parse: command + flag + argument
// ----------------------------------------------------------------------------
CommandInterpreter::ParsedCommand
CommandInterpreter::parse(const std::string& line) {
    ParsedCommand pc;
    std::size_t pos = 0;

    pc.command = nextToken(line, pos);
    if (pc.command.empty()) return pc;      // all fields empty

    std::size_t afterCommand = pos;
    const std::string second = nextToken(line, pos);
    if (!second.empty() && second[0] == '-') pc.flag = second;
    else pos = afterCommand;

    pc.rawArgument = trim(line.substr(pos));

    // Join the remaining tokens (the argument) with single spaces.
    for (std::string tok = nextToken(line, pos); !tok.empty(); tok = nextToken(line, pos)) {
        if (!pc.argument.empty()) pc.argument += ' ';
        pc.argument += tok;
    }
    return pc;
}

// ----------------------------------------------------------------------------
bool CommandInterpreter::parseProgram(const std::string& text, std::vector<Instruction>& program,
                                      std::string& error) {
    program.clear();
    if (!parseBlock(text, 0, program, error)) return false;
    if (program.empty() || program.size() > MAX_SCREEN_C_INSTRUCTIONS) {
        error = "expected 1 to 50 instructions, got " + std::to_string(program.size());
        return false;
    }
    return true;
}

std::string CommandInterpreter::crashMessage(const Process& process) {
    char addr[16];
    std::snprintf(addr, sizeof addr, "0x%X", static_cast<unsigned>(process.crashAddress));
    return "Process " + process.name + " shut down due to memory access violation error "
           "that occurred at " + process.crashTime + ". " + addr + " invalid.";
}

// ----------------------------------------------------------------------------
void CommandInterpreter::doInitialize() {
    cfg = Config::loadFromFile("config.txt", out);
    scheduler.initialize();
    initialized = true;
    out << "Initialized. (num-cpu=" << cfg.numCpu
        << ", scheduler=" << cfg.scheduler
        << ", quantum-cycles=" << cfg.quantumCycles
        << ", batch-process-freq=" << cfg.batchProcessFreq
        << ", min-ins=" << cfg.minIns
        << ", max-ins=" << cfg.maxIns
        << ", delays-per-exec=" << cfg.delaysPerExec << ")\n"
        << "Memory: max-overall-mem=" << cfg.maxOverallMem
        << ", mem-per-frame=" << cfg.memPerFrame
        << " (" << cfg.maxOverallMem / cfg.memPerFrame << " frames)"
        << ", min-mem-per-proc=" << cfg.minMemPerProc
        << ", max-mem-per-proc=" << cfg.maxMemPerProc << "\n";
    if (cfg.alternatingPrintAdd)
        out << "Alternating PRINT/ADD programs are on (alternating-print-add 1).\n";
    if (cfg.batchUnitTicks != 1)
        out << "Process generation is scaled: one batch-process-freq unit = "
            << cfg.batchUnitTicks << " ticks (batch-unit-ticks).\n";
}

// ----------------------------------------------------------------------------
void CommandInterpreter::handleScreen(const ParsedCommand& pc) {
    if (pc.flag == "-s") {
        std::size_t pos = 0;
        const std::string name = nextToken(pc.argument, pos);
        const std::string mem = nextToken(pc.argument, pos);
        if (name.empty()) {
            out << "Error: 'screen -s' requires a process name.\n";
            return;
        }
        if (mem.empty()) {
            out << "Error: 'screen -s' requires a memory size: "
                   "screen -s <process_name> <process_memory_size>\n";
            return;
        }
        if (!nextToken(pc.argument, pos).empty()) {
            out << "Error: usage is 'screen -s <process_name> <process_memory_size>'.\n";
            return;
        }
        uint32_t bytes = 0;
        if (!parseMemSize(mem, bytes)) {
            out << "invalid memory allocation\n";
            return;
        }
        if (!scheduler.createProcess(name, bytes)) {
            out << "Process " << name << " already exists.\n";
            return;
        }
        console.enterProcessScreen(name);
    } else if (pc.flag == "-c") {
        createWithInstructions(pc.rawArgument);
    } else if (pc.flag == "-r") {
        if (pc.argument.empty()) {
            out << "Error: 'screen -r' requires a process name.\n";
            return;
        }
        Process snapshot;
        if (!scheduler.getProcessSnapshot(pc.argument, snapshot)) {
            out << "Process " << pc.argument << " not found.\n";
            return;
        }
        if (snapshot.crashed) {   // checked first: a crashed process is also finished
            out << crashMessage(snapshot) << "\n";
            return;
        }
        // Spec: a finished process's screen can no longer be re-attached.
        if (snapshot.finished) {
            out << "Process " << pc.argument << " not found.\n";
            return;
        }
        console.enterProcessScreen(pc.argument);
    } else if (pc.flag == "-ls") {
        console.printScreenLs();
    } else {
        out << "Error: invalid 'screen' usage. Expected 'screen -s <name> <memory>', "
               "'screen -c <name> <memory> \"<instructions>\"', 'screen -r <name>', "
               "or 'screen -ls'.\n";
    }
}

// screen -c <name> <memory> "<instructions>"
void CommandInterpreter::createWithInstructions(const std::string& rawArgument) {
    std::size_t pos = 0;
    const std::string name = nextToken(rawArgument, pos);
    const std::string mem = nextToken(rawArgument, pos);
    const std::string text = unquoteInstructions(rawArgument.substr(pos));

    if (name.empty()) {
        out << "Error: 'screen -c' requires a process name.\n";
        return;
    }
    if (mem.empty()) {
        out << "Error: 'screen -c' requires a memory size: "
               "screen -c <process_name> <process_memory_size> \"<instructions>\"\n";
        return;
    }
    uint32_t bytes = 0;
    if (!parseMemSize(mem, bytes)) {
        out << "invalid memory allocation\n";
        return;
    }
    std::vector<Instruction> program;
    std::string error;
    if (!parseProgram(text, program, error)) {
        out << "invalid command (" << error << ")\n";
        return;
    }
    const std::size_t count = program.size();
    if (!scheduler.createProcess(name, bytes, std::move(program))) {
        out << "Process " << name << " already exists.\n";
        return;
    }
    out << "Process " << name << " created with " << bytes << " bytes and "
        << count << " instruction(s).\n";
}

// ----------------------------------------------------------------------------
// Layout follows the spec's nvidia-smi style mockup.
void CommandInterpreter::printMemorySummary() {
    const std::size_t cores = scheduler.coreCount();
    const std::size_t busy = scheduler.activeCoreCount();
    const MemoryManager::Stats mem = scheduler.memoryStats();
    const char* line = "--------------------------------------------------\n";

    out << line
        << "| PROCESS-SMI V01.00   Driver Version: 01.00 |\n"
        << line
        << "CPU-Util: " << (cores == 0 ? 0 : busy * 100 / cores) << "%\n"
        << "Memory Usage: " << bytesText(mem.usedBytes) << " / " << bytesText(mem.totalBytes) << "\n"
        << "Memory Util: " << (mem.totalBytes == 0 ? 0 : mem.usedBytes * 100 / mem.totalBytes) << "%\n"
        << "==================================================\n"
        << "Running processes and memory usage:\n"
        << line;
    // Resident = pages in frames now; allocated = the process's whole address space.
    for (const Scheduler::ProcessInfo& p : scheduler.listProcesses()) {
        if (p.finished) continue;
        out << std::left << std::setw(16) << p.name
            << bytesText(p.residentBytes) << " / " << bytesText(p.memSize) << "\n";
    }
    out << line;
}

void CommandInterpreter::printVmstat() {
    const MemoryManager::Stats mem = scheduler.memoryStats();
    const Scheduler::CpuTicks ticks = scheduler.cpuTickStats();
    const std::size_t active = scheduler.runningProcessCount();
    const std::size_t inactive = scheduler.processCount() - active;

    auto row = [&](uint64_t value, const char* label) {
        out << std::right << std::setw(12) << value << " " << label << "\n";
    };
    row(mem.totalBytes, "B total memory");
    row(mem.usedBytes,  "B used memory");
    row(mem.freeBytes,  "B free memory");
    row(active,         "active processes");
    row(inactive,       "inactive processes");
    row(ticks.idle,     "idle cpu ticks");
    row(ticks.active,   "active cpu ticks");
    row(ticks.total,    "total cpu ticks");
    row(mem.pagedIn,    "pages paged in");
    row(mem.pagedOut,   "pages paged out");
}

// ----------------------------------------------------------------------------
bool CommandInterpreter::handle(const std::string& line) {
    ParsedCommand pc = parse(line);

    if (pc.command.empty()) return true;   // blank line -> ignore

    // --- Gate: before initialize, only 'initialize' and 'exit' are allowed ---
    if (!initialized) {
        if (pc.command == "initialize") { doInitialize(); return true; }
        if (pc.command == "exit")       { return false; }
        out << "Please run 'initialize' first.\n";
        return true;
    }

    // --- Initialized: full command set ---
    if (pc.command == "initialize") {
        out << "Already initialized.\n";
        return true;
    }
    // Inside a process screen only 'process-smi' (MO1 view) and 'exit' exist.
    if (console.isInProcessScreen()) {
        if (pc.command == "exit") {
            console.leaveProcessScreen();
        } else if (pc.command == "process-smi") {
            console.printProcessSmi("");
        } else {
            out << "Unknown command: '" << pc.command << "'.\n";
        }
        return true;
    }
    if (pc.command == "exit") {
        return false;
    }
    if (pc.command == "screen") {
        handleScreen(pc);
        return true;
    }
    if (pc.command == "screen-ls") {   // the spec and quiz also spell it this way
        console.printScreenLs();
        return true;
    }
    if (pc.command == "process-smi") {
        printMemorySummary();
        return true;
    }
    if (pc.command == "vmstat") {
        printVmstat();
        return true;
    }
    if (pc.command == "scheduler-start" || pc.command == "scheduler-test") {   // spec's former name
        scheduler.start();
        return true;
    }
    if (pc.command == "scheduler-stop") {
        scheduler.stop();
        return true;
    }
    if (pc.command == "report-util") {
        console.saveReport();
        return true;
    }
    out << "Unknown command: '" << pc.command << "'.\n";
    return true;
}
