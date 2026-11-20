#pragma once
// ============================================================================
// CommandInterpreter  -  CSOPESY Emulator
// Owner: Theo  (MO2: Command Interpreter + Config module)
//
// Reads a line of input, splits it into command + flag + argument, enforces the
// "initialize first" gate, recognizes the supported commands, dispatches to the
// Console / Scheduler, and prints the error messages for unknown commands,
// missing arguments, bad memory sizes, and "Process <name> not found.".
// MO2 adds screen -s <name> <mem>, screen -c <name> <mem> "<instructions>",
// the main-menu process-smi memory summary, and vmstat.
// ============================================================================
#include <string>
#include <vector>
#include <iosfwd>

struct Config;
struct Instruction;
struct Process;
class Console;
class Scheduler;

class CommandInterpreter {
public:
    // All user-facing output (errors + acks) is written to `out`, which makes
    // the interpreter easy to unit-test with a std::ostringstream.
    CommandInterpreter(Config& cfg, Console& console, Scheduler& scheduler,
                       std::ostream& out);

    // A line split into its parts. `flag` is empty when none was given (a flag
    // is a token beginning with '-'); `argument` is everything after the command
    // (and after the flag, if present), joined by single spaces. `rawArgument`
    // is the same text with its spacing and quotes untouched (for screen -c).
    struct ParsedCommand {
        std::string command;
        std::string flag;
        std::string argument;
        std::string rawArgument;
    };

    // Split a raw input line. Pure function -> directly unit-testable.
    static ParsedCommand parse(const std::string& line);

    // Parse screen -c's instruction text (outer quotes already removed):
    // 1-50 ';'-separated DECLARE, ADD, SUBTRACT, PRINT, SLEEP, FOR, READ, WRITE.
    // Returns false and sets `error` on bad syntax or a bad instruction count.
    static bool parseProgram(const std::string& text, std::vector<Instruction>& program,
                             std::string& error);

    // "Process <name> shut down due to memory access violation error that
    // occurred at HH:MM:SS. 0x<addr> invalid."
    static std::string crashMessage(const Process& process);

    // Handle one input line. Returns false when the app should exit.
    bool handle(const std::string& line);

    bool isInitialized() const { return initialized; }

private:
    Config&       cfg;
    Console&      console;
    Scheduler&    scheduler;
    std::ostream& out;
    bool          initialized = false;

    void doInitialize();
    void handleScreen(const ParsedCommand& pc);
    void createWithInstructions(const std::string& rawArgument);   // screen -c
    void printMemorySummary();   // main-menu process-smi
    void printVmstat();
};
