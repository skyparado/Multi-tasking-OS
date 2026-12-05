#pragma once
// Command parsing and dispatch - Theo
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
    CommandInterpreter(Config& cfg, Console& console, Scheduler& scheduler,
                       std::ostream& out);

    struct ParsedCommand {
        std::string command;
        std::string flag;
        std::string argument;
        std::string rawArgument;
    };

    static ParsedCommand parse(const std::string& line);

    static bool parseProgram(const std::string& text, std::vector<Instruction>& program,
                             std::string& error);

    static std::string crashMessage(const Process& process);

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
    void createWithInstructions(const std::string& rawArgument);
    void printMemorySummary();
    void printVmstat();
};
