// ============================================================================
// test_main.cpp  -  unit tests for the Command Interpreter, Config, Process, and
//                   Scheduler modules
//
// Tiny assertion harness (no external framework). Builds as its own executable
// and drives the real modules through injected string streams.
// ============================================================================
#include "../src/Config.h"
#include "../src/Console.h"
#include "../src/Scheduler.h"
#include "../src/CommandInterpreter.h"
#include "../src/Process.h"
#include "../src/MemoryManager.h"

#include <iostream>
#include <sstream>
#include <fstream>
#include <string>
#include <cstdio>
#include <regex>
#include <set>
#include <vector>
#include <chrono>
#include <thread>

static int g_failures = 0;
static int g_checks   = 0;

static void check(bool cond, const std::string& what) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::cout << "  FAIL: " << what << "\n";
    }
}

static bool contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

// Write a temp config file, return its path.
static std::string writeTemp(const std::string& name, const std::string& body) {
    std::ofstream f(name);
    f << body;
    f.close();
    return name;
}

// ---------------------------------------------------------------------------
static void test_parse() {
    std::cout << "[parse]\n";
    using CI = CommandInterpreter;

    auto a = CI::parse("screen -s p01");
    check(a.command == "screen" && a.flag == "-s" && a.argument == "p01",
          "'screen -s p01' splits into command/flag/argument");

    auto b = CI::parse("scheduler-start");
    check(b.command == "scheduler-start" && b.flag.empty() && b.argument.empty(),
          "'scheduler-start' is command only");

    auto c = CI::parse("");
    check(c.command.empty() && c.flag.empty() && c.argument.empty(),
          "blank line yields empty parse");

    auto d = CI::parse("   screen    -r    my proc  ");
    check(d.command == "screen" && d.flag == "-r" && d.argument == "my proc",
          "extra whitespace trimmed; multi-word argument preserved");

    auto e = CI::parse("process-smi");
    check(e.command == "process-smi" && e.flag.empty(),
          "'process-smi' recognized as a bare command");

    auto f = CI::parse("initialize\r");
    auto g = CI::parse("screen -s p 256\r");
    check(f.command == "initialize" && g.argument == "p 256",
          "a trailing \\r from Windows line endings is ignored");
}

// ---------------------------------------------------------------------------
static void test_gate_and_dispatch() {
    std::cout << "[gate + dispatch]\n";

    // ---- before initialize ----
    {
        std::ostringstream out;
        Config cfg;
        Console console(out);
        Scheduler sched(cfg, out);
        CommandInterpreter interp(cfg, console, sched, out);

        bool cont = interp.handle("screen -ls");
        check(cont, "non-exit command keeps the loop alive");
        check(contains(out.str(), "Please run 'initialize' first."),
              "commands blocked before initialize");
        check(!interp.isInitialized(), "not initialized yet");

        // exit works even before initialize
        check(interp.handle("exit") == false, "'exit' returns false before init");
    }

    // ---- unknown / errors after initialize ----
    {
        std::ostringstream out;
        Config cfg;
        Console console(out);
        Scheduler sched(cfg, out);
        CommandInterpreter interp(cfg, console, sched, out);

        interp.handle("initialize");
        check(interp.isInitialized(), "initialize sets the initialized flag");

        out.str("");
        interp.handle("foobar");
        check(contains(out.str(), "Unknown command: 'foobar'."),
              "unknown command reported");

        out.str("");
        interp.handle("screen -s");
        check(contains(out.str(), "requires a process name"),
              "missing argument for 'screen -s' reported");

        out.str("");
        interp.handle("screen -r ghost");
        check(contains(out.str(), "Process ghost not found."),
              "'screen -r' on missing process reports not found");

        // create then re-attach: no 'not found'
        out.str("");
        interp.handle("screen -s p01 256");
        check(contains(out.str(), "Process name: p01") && contains(out.str(), "Lines of code:"),
              "'screen -s' shows the process-smi view");
        out.str("");
        interp.handle("scheduler-start");
        check(!sched.isRunning() && contains(out.str(), "Unknown command"),
              "main-menu commands are rejected inside a process screen");
        out.str("");
        interp.handle("process-smi");
        check(contains(out.str(), "ID: "), "'process-smi' works inside a screen");
        interp.handle("exit");
        check(!console.isInProcessScreen(), "'exit' leaves the process screen");
        out.str("");
        interp.handle("process-smi");
        check(contains(out.str(), "PROCESS-SMI") && contains(out.str(), "Memory Usage:") &&
              contains(out.str(), "p01") && !contains(out.str(), "Unknown command"),
              "main-menu 'process-smi' prints the memory summary");
        out.str("");
        interp.handle("screen -r p01");
        check(!contains(out.str(), "not found"),
              "'screen -r' finds a process created by 'screen -s'");
        check(sched.hasProcess("p01"), "scheduler registered the created process");
        interp.handle("exit");

        // scheduler-start / stop dispatch
        out.str("");
        interp.handle("scheduler-start");
        check(sched.isRunning(), "scheduler-start starts the scheduler");
        interp.handle("scheduler-stop");
        check(!sched.isRunning(), "scheduler-stop stops the scheduler");
        interp.handle("scheduler-test");
        check(sched.isRunning(), "scheduler-test also starts the scheduler");
        interp.handle("scheduler-stop");

        // report-util dispatch
        out.str("");
        interp.handle("report-util");
        check(contains(out.str(), "Report generated at") && contains(out.str(), "csopesy-log.txt"),
              "report-util dispatched");
    }

    // ---- finished processes: listed by screen -ls, no longer re-attachable ----
    {
        std::ostringstream out;
        Config cfg;
        Console console(out);
        Scheduler sched(cfg, out);
        CommandInterpreter interp(cfg, console, sched, out);

        interp.handle("initialize");
        cfg.minIns = cfg.maxIns = 1;
        interp.handle("screen -s done 64");
        interp.handle("exit");

        Process p;
        for (int i = 0; i < 100 && !(sched.getProcessSnapshot("done", p) && p.finished); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        check(p.finished, "a 1-line process finishes on the scheduler");

        out.str("");
        interp.handle("screen -ls");
        std::regex row("done +\\(\\d\\d/\\d\\d/\\d{4} \\d\\d:\\d\\d:\\d\\d[AP]M\\) +Finished +1 / 1\n");
        check(contains(out.str(), "Finished processes:") && std::regex_search(out.str(), row),
              "screen -ls lists the finished process with its creation time");

        out.str("");
        interp.handle("screen -r done");
        check(contains(out.str(), "Process done not found."),
              "'screen -r' on a finished process reports not found");
    }
}

// ---------------------------------------------------------------------------
static void test_config() {
    std::cout << "[config]\n";

    // valid config
    {
        std::ostringstream log;
        std::string path = writeTemp("test_cfg_valid.txt",
            "num-cpu 8\nscheduler \"fcfs\"\nquantum-cycles 10\n"
            "batch-process-freq 2\nmin-ins 500\nmax-ins 1500\ndelays-per-exec 3\n");
        Config c = Config::loadFromFile(path, log);
        check(c.numCpu == 8, "num-cpu read");
        check(c.scheduler == "fcfs", "scheduler read (quotes stripped)");
        check(c.quantumCycles == 10, "quantum-cycles read");
        check(c.batchProcessFreq == 2, "batch-process-freq read");
        check(c.minIns == 500 && c.maxIns == 1500, "min/max-ins read");
        check(c.delaysPerExec == 3, "delays-per-exec read");
        std::remove(path.c_str());
    }

    // out-of-range -> defaults
    {
        std::ostringstream log;
        std::string path = writeTemp("test_cfg_bad.txt",
            "num-cpu 999\nscheduler banana\nquantum-cycles 0\ndelays-per-exec abc\n");
        Config c = Config::loadFromFile(path, log);
        check(c.numCpu == 4, "num-cpu out of range falls back to default 4");
        check(c.scheduler == "rr", "invalid scheduler falls back to default rr");
        check(c.quantumCycles == 5, "quantum-cycles=0 (below range) falls back to 5");
        check(c.delaysPerExec == 0, "non-numeric delays-per-exec falls back to 0");
        check(contains(log.str(), "out of range") || contains(log.str(), "invalid"),
              "validation warnings logged");
        std::remove(path.c_str());
    }

    // missing file -> all defaults
    {
        std::ostringstream log;
        Config c = Config::loadFromFile("this_file_does_not_exist.txt", log);
        check(c.numCpu == 4 && c.scheduler == "rr" && c.minIns == 1000,
              "missing file uses all defaults");
        check(contains(log.str(), "could not open"), "missing file reported");
    }

    // accepts the sample spelling "delay-per-exec"
    {
        std::ostringstream log;
        std::string path = writeTemp("test_cfg_altkey.txt", "delay-per-exec 7\n");
        Config c = Config::loadFromFile(path, log);
        check(c.delaysPerExec == 7, "accepts 'delay-per-exec' spelling");
        check(c.alternatingPrintAdd == 0, "alternating-print-add is off when missing");
        check(!contains(log.str(), "alternating-print-add"), "missing optional key is not warned about");
        std::remove(path.c_str());
    }

    // batch-unit-ticks: defaults to the spec's 1, 0 is out of range
    {
        std::ostringstream log;
        std::string path = writeTemp("test_cfg_unit.txt", "batch-unit-ticks 30\n");
        check(Config::loadFromFile(path, log).batchUnitTicks == 30, "batch-unit-ticks read");
        std::remove(path.c_str());

        path = writeTemp("test_cfg_unit.txt", "batch-unit-ticks 0\n");
        check(Config::loadFromFile(path, log).batchUnitTicks == 1,
              "batch-unit-ticks out of range falls back to 1");
        std::remove(path.c_str());
    }

    // alternating-print-add: 1 turns it on, anything but 0/1 keeps it off
    {
        std::ostringstream log;
        std::string path = writeTemp("test_cfg_alt.txt", "alternating-print-add 1\n");
        check(Config::loadFromFile(path, log).alternatingPrintAdd == 1, "alternating-print-add read");
        std::remove(path.c_str());

        path = writeTemp("test_cfg_alt.txt", "alternating-print-add 2\n");
        check(Config::loadFromFile(path, log).alternatingPrintAdd == 0,
              "alternating-print-add out of range falls back to off");
        std::remove(path.c_str());
    }
}

// ---------------------------------------------------------------------------
// Run a process the way the Scheduler will: one line or one sleep tick at a time.
static void runToEnd(Process& p) {
    for (int guard = 0; guard < 1000000 && !p.finished; ++guard) {
        if (p.sleepTicks > 0) p.tickSleep();
        else p.executeNext(0);
    }
}

// Record the instruction types, deepest FOR nesting, and stored size of a block.
static void scan(const std::vector<Instruction>& block, int depth,
                 std::set<InstructionType>& seen, int& deepest, std::size_t& stored) {
    for (const Instruction& ins : block) {
        seen.insert(ins.type);
        ++stored;
        if (ins.type == InstructionType::FOR) {
            if (depth + 1 > deepest) deepest = depth + 1;
            scan(ins.body, depth + 1, seen, deepest, stored);
        }
    }
}

// Quiz Q5: every second line prints x, and x rises by 1-10 between prints.
static void test_alternating() {
    std::cout << "[alternating]\n";

    // 10001 is above MAX_STORED_LINES, so this also covers the repeated block and
    // the leftover line, which must still be a PRINT.
    for (uint64_t lines : {uint64_t{10}, uint64_t{10001}}) {
        Process p;
        p.name = "proc-01";
        p.generateAlternating(lines, lines);
        uint16_t xVal = 999;
        check(p.hasSymbol("x") && p.readSymbol("x", xVal) && xVal == 0,
              "x starts at 0 in the symbol table");
        check(p.totalLines == lines, "program has the requested number of lines");

        runToEnd(p);
        check(p.finished && p.currentLine == lines, "program runs every line");
        check(p.logs.size() == (lines + 1) / 2, "every second line is a PRINT");

        bool stepsOk = !p.logs.empty();
        int previous = 0;
        for (std::size_t i = 0; i < p.logs.size() && stepsOk; ++i) {
            const std::string marker = "\"Value from: ";
            const std::size_t at = p.logs[i].find(marker);
            if (at == std::string::npos) { stepsOk = false; break; }
            const int value = std::stoi(p.logs[i].substr(at + marker.size()));
            const int step = value - previous;
            stepsOk = i == 0 ? value == 0 : (step >= 1 && step <= 10);
            previous = value;
        }
        check(stepsOk, "PRINT shows x starting at 0 and rising by 1-10 each time");
    }
}

static void test_process() {
    std::cout << "[process]\n";
    using I = Instruction;

    // PRINT: default message, spec log format, custom message with one variable
    {
        Process p;
        p.name = "p01";
        p.setInstructions({I::Print(), I::Declare("x", 7), I::Print("Value from: ", "x")});
        p.executeNext(2);
        const std::regex format(
            R"(^\(\d{2}/\d{2}/\d{4} \d{2}:\d{2}:\d{2}[AP]M\) Core:2 "Hello world from p01!"$)");
        check(p.logs.size() == 1 && std::regex_match(p.logs[0], format),
              "PRINT logs the default message in the spec's format");
        runToEnd(p);
        check(p.logs.size() == 2 && contains(p.logs[1], "\"Value from: 7\""),
              "PRINT appends one variable to a custom message");
    }

    // DECLARE / ADD / SUBTRACT, auto-declare, clamp. The trailing PRINT keeps the
    // process unfinished so its variables can still be read.
    {
        Process p;
        p.setInstructions({
            I::Declare("a", 10),
            I::Add("b", "a", 5),
            I::Subtract("c", "b", "a"),
            I::Add("d", "ghost", 1),
            I::Add("high", 65535, 1),
            I::Subtract("low", 3, 5),
            I::Declare("big", 70000),
            I::Add("a", "a", "a"),
            I::Print()});
        for (int i = 0; i < 8; ++i) p.executeNext(0);
        auto getVar = [&](const std::string& name) {
            uint16_t v = 0;
            p.readSymbol(name, v);
            return v;
        };
        check(getVar("a") == 20, "ADD can overwrite its own source");
        check(getVar("b") == 15, "ADD adds a variable and a literal");
        check(getVar("c") == 5, "SUBTRACT subtracts two variables");
        check(getVar("d") == 1 && p.hasSymbol("ghost")
                  && getVar("ghost") == 0, "undeclared variable auto-declared as 0");
        check(getVar("high") == 65535, "ADD clamps at 65535");
        check(getVar("low") == 0, "SUBTRACT clamps at 0");
        check(getVar("big") == 65535, "DECLARE clamps at 65535");
    }

    // SLEEP: no execution until woken; a process cannot finish while asleep
    {
        Process p;
        p.setInstructions({I::Sleep(2), I::Print()});
        p.executeNext(0);
        check(p.sleepTicks == 2 && p.currentLine == 1, "SLEEP puts the process to sleep");
        p.executeNext(0);
        check(p.currentLine == 1 && p.logs.empty(), "a sleeping process executes nothing");
        p.tickSleep();
        p.tickSleep();
        check(p.sleepTicks == 0, "sleep ends after X ticks");
        p.executeNext(0);
        check(p.finished && p.logs.size() == 1, "process resumes after waking");

        Process q;
        q.setInstructions({I::Sleep(1)});
        q.executeNext(0);
        check(!q.finished, "process ending in SLEEP is not finished while asleep");
        q.tickSleep();
        check(q.finished, "process ending in SLEEP finishes when it wakes");
    }

    // FOR: 3 nested levels run and count correctly; a 4th level is refused
    {
        Process p;
        p.setInstructions({
            I::For({I::For({I::For({I::Add("n", "n", 1)}, 2)}, 3)}, 2),
            I::Print("n=", "n")});
        check(p.totalLines == 13, "total lines count FOR body * repeats");
        runToEnd(p);
        check(p.finished && p.currentLine == 13, "current line ends at total lines");
        check(p.logs.size() == 1 && contains(p.logs[0], "\"n=12\""),
              "3-level nested FOR runs its body 2*3*2 times");

        Process skip;
        skip.setInstructions({I::For({I::Print()}, 0), I::For({}, 5), I::Print()});
        runToEnd(skip);
        check(skip.finished && skip.logs.size() == 1, "empty and 0-repeat FORs are skipped");

        Process deep;
        const auto four = I::For({I::For({I::For({I::For({I::Print()}, 1)}, 1)}, 1)}, 1);
        check(!deep.setInstructions({four}) && deep.totalLines == 0,
              "FOR nested 4 levels is refused");
    }

    // A copy made in the middle of a FOR must not depend on the original
    {
        Process original;
        original.setInstructions({I::For({I::Print(), I::Print()}, 3)});
        for (int i = 0; i < 3; ++i) original.executeNext(0);
        Process copy = original;
        original = Process();
        runToEnd(copy);
        check(copy.finished && copy.logs.size() == 6, "copied process continues correctly");
    }

    // Finishing frees instructions and symbol table but keeps what process-smi shows
    {
        Process p;
        p.setInstructions({I::Declare("x", 1), I::Print()});
        runToEnd(p);
        check(p.instructions.empty() && p.symbolCount() == 0,
              "instructions and symbol table released on finish");
        check(p.logs.size() == 1 && p.totalLines == 2, "logs and line counts kept on finish");
    }

    // Symbol table limit: up to 32 variables (bytes 0..63), DECLARE past 32 is skipped
    {
        std::vector<Instruction> prog;
        for (int i = 0; i < 32; ++i)
            prog.push_back(I::Declare("v" + std::to_string(i), i + 1));
        prog.push_back(I::Declare("v32", 99));
        prog.push_back(I::Print());   // keep unfinished before last line

        Process p;
        p.setInstructions(std::move(prog));
        for (int i = 0; i < 33; ++i) p.executeNext(0);
        uint16_t first = 0, last = 0;
        check(p.symbolCount() == 32 && !p.hasSymbol("v32"),
              "DECLARE past 32 variables is skipped");
        check(p.readSymbol("v0", first) && first == 1 &&
              p.readSymbol("v31", last) && last == 32,
              "first 32 variables remain intact");
    }

    // MemoryManager integration: symbol table in bytes 0..63, READ/WRITE, page-fault retry,
    // and access violation crash recording
    {
        const std::string store = "test_proc_mem_store.txt";
        MemoryManager mm(4096, 64, store);

        // Spec sample: DECLARE varA 10; DECLARE varB 5; ADD varA varA varB;
        //              WRITE 0x500 varA; READ varC 0x500; PRINT("Result: " + varC)
        Process p;
        p.name = "proc_mem";
        p.pid = 1;
        p.memSize = 2048;
        mm.allocate(p.pid, p.memSize);
        p.setInstructions({
            I::Declare("varA", 10),
            I::Declare("varB", 5),
            I::Add("varA", "varA", "varB"),
            I::Write(0x500, "varA"),
            I::Read("varC", 0x500),
            I::Print("Result: ", "varC")
        });

        // First DECLARE touches page 0 (symbol table) -> page fault, PC must not advance
        p.executeNext(0, &mm);
        check(p.currentLine == 0 && !p.hasSymbol("varA"),
              "page fault on symbol table does not advance PC");

        // Retry DECLARE -> page 0 is now loaded, executes line 0
        p.executeNext(0, &mm);
        check(p.currentLine == 1 && p.hasSymbol("varA"),
              "DECLARE succeeds after page fault retry");

        // Finish the rest (WRITE 0x500 will also page-fault once on page 0x500/64)
        std::size_t ticks = 0;
        for (int guard = 0; guard < 100 && !p.finished; ++guard) {
            p.executeNext(0, &mm);
            ++ticks;
        }
        check(p.finished && !p.crashed && ticks > 5,
              "program with page faults completes without crashing");
        check(p.logs.size() == 1 && contains(p.logs[0], "\"Result: 15\""),
              "WRITE then READ round-trips uint16 through MemoryManager");
        mm.release(p.pid);

        // Access violation: READ/WRITE out of bounds crashes process and records time + addr
        Process bad;
        bad.name = "bad_proc";
        bad.pid = 2;
        bad.memSize = 256;
        mm.allocate(bad.pid, bad.memSize);
        bad.setInstructions({I::Write(0x500, 42), I::Print()});
        bad.executeNext(0, &mm);
        const std::regex hhmmss(R"(^\d{2}:\d{2}:\d{2}$)");
        check(bad.crashed && bad.finished && bad.crashAddress == 0x500 &&
              std::regex_match(bad.crashTime, hhmmss),
              "access violation marks crashed/finished with HH:MM:SS and address");
        check(bad.logs.empty(), "crashed process does not execute later instructions");
        mm.release(bad.pid);
        std::remove(store.c_str());
    }

    // Random programs: right length, valid nesting, all types, run to completion
    {
        bool inRange = true, completes = true;
        std::set<InstructionType> seen;
        int deepest = 0;
        for (int i = 0; i < 30; ++i) {
            Process p;
            p.name = "gen";
            p.memSize = 256;
            p.generateInstructions(1000, 2000);
            inRange = inRange && p.totalLines >= 1000 && p.totalLines <= 2000;
            std::size_t stored = 0;
            scan(p.instructions, 0, seen, deepest, stored);
            runToEnd(p);
            completes = completes && p.finished && p.currentLine == p.totalLines;
        }
        check(inRange, "generated length is between min-ins and max-ins");
        check(completes, "generated programs run to completion");
        check(seen.size() == 8, "generated programs use all 8 instruction types");
        check(deepest == 3, "generated FORs nest up to 3 levels");

        Process one;
        one.generateInstructions(1, 1);
        check(one.totalLines == 1, "min-ins = max-ins = 1 gives exactly one line");

        Process swapped;
        swapped.generateInstructions(200, 100);
        check(swapped.totalLines >= 100 && swapped.totalLines <= 200,
              "min-ins above max-ins is still handled");

        Process huge;
        huge.generateInstructions(Config::U32_CEIL, Config::U32_CEIL);
        std::size_t stored = 0;
        scan(huge.instructions, 0, seen, deepest, stored);
        check(huge.totalLines == Config::U32_CEIL && stored < 10000,
              "2^32 lines fit in a small stored program");
    }

    // The Scheduler gives each process a real program sized from config
    {
    std::ostringstream out;

        Config cfg;
        cfg.minIns = 30;
        cfg.maxIns = 40;

        Scheduler sched(cfg, out);

    // initialize scheduler before creating process
    sched.initialize();
    bool created = sched.createProcess("p01");
    Process p;
    bool found = sched.getProcessSnapshot("p01", p);

    check(created && found && p.totalLines >= 30 && p.totalLines <= 40,
          "createProcess generates instructions from min-ins and max-ins");
    sched.shutdown();
    }
}

// ---------------------------------------------------------------------------
// Runs the real CPU thread, so these wait on real ticks.
static void test_spec_output() {
    std::cout << "[spec output]\n";

    // process-smi swaps the line counts for Finished! once the process is done
    {
        std::ostringstream out;
        Config cfg;
        Console console(out);
        Scheduler sched(cfg, out);
        CommandInterpreter interp(cfg, console, sched, out);
        interp.handle("initialize");
        cfg.minIns = cfg.maxIns = 1;
        interp.handle("screen -s short 64");

        Process p;
        for (int i = 0; i < 60 && !(sched.getProcessSnapshot("short", p) && p.finished); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));

        out.str("");
        interp.handle("process-smi");
        check(contains(out.str(), "\nFinished!\n") && !contains(out.str(), "Current instruction line"),
              "process-smi prints Finished! in place of the line counts");

        interp.handle("exit");
        out.str("");
        interp.handle("screen-ls");
        check(contains(out.str(), "CPU utilization:"), "screen-ls works like screen -ls");
    }

    // A full queue on RR with quantum 1, where every core is released every tick
    {
        std::ostringstream out;
        Config cfg;
        cfg.quantumCycles = 1;
        cfg.minIns = cfg.maxIns = 2000;
        Console console(out);
        Scheduler sched(cfg, out);
        console.setScheduler(&sched);
        sched.initialize();
        for (int i = 0; i < 40; ++i) sched.createProcess("w" + std::to_string(i));
        sched.start();

        out.str("");
        std::this_thread::sleep_for(std::chrono::milliseconds(350));

        bool alwaysFull = true;
        for (int i = 0; i < 5; ++i) {
            int onCore = 0;
            for (const Scheduler::ProcessInfo& row : sched.listProcesses())
                if (row.core >= 0) ++onCore;
            alwaysFull = alwaysFull && onCore == cfg.numCpu;
            std::this_thread::sleep_for(std::chrono::milliseconds(130));
        }
        check(alwaysFull, "all cores read as busy between ticks while the queue is full");
        check(sched.listProcesses().size() > 1 && out.str().empty(),
              "scheduler-start generates processes without printing to the console");

        console.printScreenLs();
        check(contains(out.str(), "CPU utilization: 100%") && contains(out.str(), "Core: 0"),
              "screen -ls shows full utilization and running processes under a full queue");
    }
}

// ---------------------------------------------------------------------------
// MO2: memory config keys, screen -s/-c, the instruction parser, process-smi,
// vmstat, and the screen -r crash message.
static void test_mo2_interpreter() {
    std::cout << "[mo2 interpreter]\n";
    using CI = CommandInterpreter;
    using T = InstructionType;

    // memory keys: power of 2 in [64, 65536], else default
    {
        std::ostringstream log;
        std::string path = writeTemp("test_cfg_mem.txt",
            "max-overall-mem 1024\nmem-per-frame 128\nmin-mem-per-proc 256\nmax-mem-per-proc 512\n");
        Config c = Config::loadFromFile(path, log);
        check(c.maxOverallMem == 1024 && c.memPerFrame == 128 &&
              c.minMemPerProc == 256 && c.maxMemPerProc == 512, "memory keys read");

        path = writeTemp("test_cfg_mem.txt",
            "max-overall-mem 1000\nmem-per-frame 48\nmin-mem-per-proc 131072\nmax-mem-per-proc abc\n");
        c = Config::loadFromFile(path, log);
        check(c.maxOverallMem == 16384 && c.memPerFrame == 64 &&
              c.minMemPerProc == 4096 && c.maxMemPerProc == 4096,
              "non-power-of-2 or out-of-range memory keys fall back to defaults");
        check(contains(log.str(), "power of 2"), "bad memory key is logged");

        path = writeTemp("test_cfg_mem.txt",
            "max-overall-mem 16384\nmem-per-frame 8\nmin-mem-per-proc 8\nmax-mem-per-proc 32768\n");
        c = Config::loadFromFile(path, log);
        check(c.memPerFrame == 8, "mem-per-frame below 64 is accepted (quiz uses 8 and 32)");
        check(c.minMemPerProc == 4096, "min-mem-per-proc below 64 still falls back");

        path = writeTemp("test_cfg_mem.txt",
            "max-overall-mem 128\nmem-per-frame 1024\nmin-mem-per-proc 4096\nmax-mem-per-proc 64\n");
        c = Config::loadFromFile(path, log);
        check(c.memPerFrame == 128, "mem-per-frame larger than max-overall-mem is capped to it");
        check(c.minMemPerProc == 64 && c.maxMemPerProc == 4096, "min > max mem-per-proc is swapped");
        std::remove(path.c_str());
    }

    // parse keeps the raw text for screen -c
    {
        auto pc = CI::parse("screen -c p 256 \"PRINT(\\\"a  b\\\")\"");
        check(pc.flag == "-c" && pc.rawArgument == "p 256 \"PRINT(\\\"a  b\\\")\"",
              "rawArgument keeps spacing and quotes");
    }

    // the spec's sample program
    {
        std::vector<Instruction> prog;
        std::string err;
        bool ok = CI::parseProgram("DECLARE varA 10; DECLARE varB 5; ADD varA varA varB; "
                                   "WRITE 0x500 varA; READ varC 0x500; PRINT(\"Result: \" + varC)",
                                   prog, err);
        check(ok && prog.size() == 6, "spec sample parses into 6 instructions");
        if (ok && prog.size() == 6) {
            check(prog[0].type == T::DECLARE && prog[0].var == "varA" && prog[0].a.value == 10,
                  "DECLARE varA 10");
            check(prog[2].type == T::ADD && prog[2].a.var == "varA" && prog[2].b.var == "varB",
                  "ADD varA varA varB");
            check(prog[3].type == T::WRITE && prog[3].a.value == 0x500 && prog[3].b.var == "varA",
                  "WRITE 0x500 varA reads the address as hex");
            check(prog[4].type == T::READ && prog[4].var == "varC" && prog[4].a.value == 0x500,
                  "READ varC 0x500");
            check(prog[5].type == T::PRINT && prog[5].msg == "Result: " && prog[5].var == "varC",
                  "PRINT(\"Result: \" + varC)");
        }
    }

    // more syntax
    {
        std::vector<Instruction> prog;
        std::string err;
        check(CI::parseProgram("PRINT(\"a;b\")", prog, err) && prog.size() == 1 && prog[0].msg == "a;b",
              "';' inside quotes does not split");
        check(CI::parseProgram("ADD(x, x, 1); SUBTRACT y 0x10 x; SLEEP 3; PRINT(x); PRINT()", prog, err) &&
              prog.size() == 5 && prog[1].a.value == 16 && prog[3].var == "x" && prog[3].msg.empty(),
              "paren and space forms, hex literals, PRINT(var), PRINT()");
        check(CI::parseProgram("FOR([PRINT(\"hi\"); ADD x x 1], 3)", prog, err) &&
              prog.size() == 1 && prog[0].type == T::FOR && prog[0].body.size() == 2 &&
              prog[0].repeats == 3, "FOR([a; b], 3) parses its body");
        check(CI::parseProgram("FOR([FOR([FOR([PRINT()], 2)], 2)], 2)", prog, err),
              "FOR nested 3 deep is allowed");
        check(!CI::parseProgram("FOR([FOR([FOR([FOR([PRINT()], 2)], 2)], 2)], 2)", prog, err),
              "FOR nested 4 deep is rejected");
        check(!CI::parseProgram("DECLARE 5 x", prog, err), "bad DECLARE rejected");
        check(!CI::parseProgram("SLEEP 300", prog, err), "SLEEP above uint8 rejected");
        check(!CI::parseProgram("JUMP 4", prog, err) && contains(err, "unknown instruction"),
              "unknown instruction rejected");
        check(!CI::parseProgram("", prog, err), "0 instructions rejected");
        std::string fifty;
        for (int i = 0; i < 50; ++i) fifty += "PRINT();";
        check(CI::parseProgram(fifty, prog, err) && prog.size() == 50, "50 instructions allowed");
        check(!CI::parseProgram(fifty + "PRINT()", prog, err), "51 instructions rejected");
    }

    // a parsed program runs on a Process
    {
        std::vector<Instruction> prog;
        std::string err;
        CI::parseProgram("DECLARE varA 10; DECLARE varB 5; ADD varA varA varB; PRINT(\"Result: \" + varA)",
                         prog, err);
        Process p;
        p.name = "calc";
        p.setInstructions(prog);
        runToEnd(p);
        check(!p.logs.empty() && contains(p.logs.back(), "\"Result: 15\""),
              "parsed program prints Result: 15");
    }

    // crash message
    {
        Process p;
        p.name = "faulty";
        p.crashed = p.finished = true;
        p.crashTime = "13:05:09";
        p.crashAddress = 0x500;
        check(CI::crashMessage(p) == "Process faulty shut down due to memory access violation "
                                     "error that occurred at 13:05:09. 0x500 invalid.",
              "crash message matches the spec");
    }

    // commands end to end
    {
        std::ostringstream out;
        Config cfg;
        Console console(out);
        Scheduler sched(cfg, out);
        CommandInterpreter interp(cfg, console, sched, out);
        interp.handle("initialize");

        out.str("");
        interp.handle("screen -s m1");
        check(contains(out.str(), "requires a memory size"), "screen -s without memory is a clear error");
        out.str("");
        interp.handle("screen -s m1 100");
        check(contains(out.str(), "invalid memory allocation"), "screen -s non-power-of-2 rejected");
        out.str("");
        interp.handle("screen -s m1 32");
        check(contains(out.str(), "invalid memory allocation"), "screen -s below 64 rejected");
        out.str("");
        interp.handle("screen -s m1 131072");
        check(contains(out.str(), "invalid memory allocation"), "screen -s above 65536 rejected");
        check(!sched.hasProcess("m1"), "no process made on a bad size");

        out.str("");
        interp.handle("screen -s m1 128");
        check(console.isInProcessScreen() && contains(out.str(), "Process name: m1"),
              "screen -s <name> <mem> enters the screen");
        interp.handle("exit");

        out.str("");
        interp.handle("screen -c q1 256 \"DECLARE varA 10; DECLARE varB 5; ADD varA varA varB; "
                      "WRITE 0x500 varA; READ varC 0x500; PRINT(\\\"Result: \\\" + varC)\"");
        check(contains(out.str(), "Process q1 created") && sched.hasProcess("q1"),
              "screen -c with the spec sample creates the process");
        check(!console.isInProcessScreen(), "screen -c stays on the main menu");
        out.str("");
        interp.handle("screen -c q2 256 \"\"");
        check(contains(out.str(), "invalid command"), "screen -c with 0 instructions: invalid command");
        out.str("");
        interp.handle("screen -c q3 100 \"PRINT()\"");
        check(contains(out.str(), "invalid memory allocation"), "screen -c checks the memory size");
        out.str("");
        interp.handle("screen -c q4");
        check(contains(out.str(), "requires a memory size"), "screen -c without memory is a clear error");
        out.str("");
        interp.handle("screen -c q5 \"PRINT()\"");
        check(contains(out.str(), "q5 created with " + std::to_string(cfg.minMemPerProc) + " bytes"),
              "screen -c without a size (the spec's sample) uses min-mem-per-proc");

        bool sized = false;
        for (const auto& row : sched.listProcesses())
            if (row.name == "m1") sized = row.memSize == 128;
        check(sized, "the process gets the memory size it asked for");

        out.str("");
        interp.handle("process-smi");
        check(contains(out.str(), "PROCESS-SMI") && contains(out.str(), "CPU-Util:") &&
              contains(out.str(), "Memory Util:"),
              "process-smi prints the memory summary");

        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        out.str("");
        interp.handle("vmstat");
        const std::string v = out.str();
        check(contains(v, "B total memory") && contains(v, "B used memory") &&
              contains(v, "B free memory") && contains(v, "idle cpu ticks") &&
              contains(v, "active cpu ticks") && contains(v, "total cpu ticks") &&
              contains(v, "pages paged in") && contains(v, "pages paged out"),
              "vmstat prints every field the spec lists");
        Scheduler::CpuTicks t = sched.cpuTickStats();
        check(t.total > 0 && t.total == t.idle + t.active, "cpu ticks add up");

        out.str("");
        interp.handle("screen -s m1 128");
        check(contains(out.str(), "already exists"), "duplicate name rejected");
    }
}

// ---------------------------------------------------------------------------
static std::string readFile(const std::string& path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void test_memory() {
    std::cout << "[memory manager]\n";
    const std::string store = "test-backing-store.txt";

    check(!MemoryManager::isValidMemSize(32) && MemoryManager::isValidMemSize(64) &&
          !MemoryManager::isValidMemSize(100) && MemoryManager::isValidMemSize(65536) &&
          !MemoryManager::isValidMemSize(131072),
          "memory size must be a power of 2 in [64, 65536]");

    {
        // 2 frames of 64 bytes; pid 1 has 4 pages (256 bytes).
        MemoryManager mm(128, 64, store);
        check(!mm.allocate(1, 100), "allocate rejects a non-power-of-2 size");
        check(mm.allocate(1, 256), "allocate accepts 256 bytes");
        check(!mm.allocate(1, 256), "allocate rejects a pid that already has memory");
        check(mm.stats().usedBytes == 0, "allocate takes no frames (demand paging)");

        uint16_t v = 99;
        check(!mm.readU16(1, 0x10, v), "first touch of a page is a page fault (not ready)");
        check(mm.readU16(1, 0x10, v) && v == 0, "never-written memory reads 0 after the retry");
        check(mm.writeU16(1, 0x10, 42), "write to a loaded page succeeds at once");
        check(mm.readU16(1, 0x10, v) && v == 42, "read returns the written value");
        check(mm.writeU16(1, 0x12, 70000 % 65536) && mm.readU16(1, 0x12, v) && v == 4464,
              "uint16 stores both bytes");

        bool threw = false;
        try { mm.writeU16(1, 0x100, 1); } catch (const AccessViolation& e) { threw = e.address == 0x100; }
        check(threw, "write past the process's memory throws AccessViolation with its address");
        threw = false;
        try { mm.readU16(1, 0xFF, v); } catch (const AccessViolation&) { threw = true; }
        check(threw, "a uint16 hanging off the last byte is a violation");
        threw = false;
        try { mm.access(2, 0); } catch (const AccessViolation&) { threw = true; }
        check(threw, "access by a pid with no memory is a violation");

        // Fill the second frame, then force a FIFO eviction of page 0.
        check(!mm.access(1, 0x40) && mm.access(1, 0x40), "page 1 faults once, then is loaded");
        check(mm.stats().usedBytes == 128 && mm.stats().freeBytes == 0, "both frames used");
        check(!mm.access(1, 0x80), "page 2 faults with no free frame");
        MemoryManager::Stats s = mm.stats();
        check(s.pagedIn == 3 && s.pagedOut == 1, "3 pages paged in, 1 paged out");
        mm.flush();
        const std::string file = readFile(store);
        check(contains(file, "[pid 1, page 0") && contains(file, "2A 00"),
              "evicted page 0 (oldest, FIFO) is in the backing store file with its data");

        check(!mm.readU16(1, 0x10, v), "evicted page faults again");
        check(mm.readU16(1, 0x10, v) && v == 42, "page restored from the backing store keeps 42");
        check(mm.stats().pagedOut == 2, "bringing page 0 back evicted page 1 (next oldest)");

        mm.release(1);
        mm.flush();
        s = mm.stats();
        check(s.usedBytes == 0 && s.freeBytes == 128, "release frees every frame");
        check(contains(readFile(store), "0 page(s)"), "release clears the process's backing-store pages");
        check(mm.allocate(1, 64), "a released pid can allocate again");
    }

    {
        // admit/suspend: only what fits gets a core, running pages never get evicted
        MemoryManager mm(256, 64, store);   // 4 frames
        check(mm.allocate(1, 128) && mm.allocate(2, 128) && mm.allocate(3, 512) && mm.allocate(4, 64),
              "allocate 4 pids");
        check(!mm.admit(3), "a process bigger than physical memory is never admitted");
        check(mm.admit(1) && mm.admit(2) && !mm.admit(4), "admission stops at the frame count");
        check(mm.stats().usedBytes == 0, "admit loads nothing (demand paging)");
        check(!mm.access(1, 0) && !mm.access(1, 64) && !mm.access(2, 0) && !mm.access(2, 64),
              "running processes fault their pages in");
        mm.suspend(1);
        check(mm.admit(4) && !mm.access(4, 0) && mm.residentBytes(2) == 128 && mm.residentBytes(1) == 64,
              "a fault evicts the off-core process's oldest page, never a running one");
        mm.flush();
        check(contains(readFile(store), "[pid 1, page 0"), "the evicted page is in the backing store");
    }

    {
        // 4 cores hammering one manager with fewer frames than pages.
        MemoryManager mm(256, 64, store);
        std::vector<std::thread> cores;
        bool ok[4] = {false, false, false, false};
        for (int pid = 0; pid < 4; ++pid) mm.allocate(pid, 256);
        for (int pid = 0; pid < 4; ++pid) {
            cores.emplace_back([&mm, &ok, pid] {
                bool good = true;
                for (uint16_t i = 0; i < 50; ++i) {
                    const uint32_t addr = (i * 2u) % 256u;
                    while (!mm.writeU16(pid, addr, static_cast<uint16_t>(pid * 1000 + i))) {}
                    uint16_t got = 0;
                    while (!mm.readU16(pid, addr, got)) {}
                    good = good && got == pid * 1000 + i;
                }
                ok[pid] = good;
            });
        }
        for (std::thread& t : cores) t.join();
        check(ok[0] && ok[1] && ok[2] && ok[3], "concurrent cores read back their own writes");
    }
    std::remove(store.c_str());
}

// ---------------------------------------------------------------------------
int main() {
    std::cout << "Running CSOPESY interpreter + config + process tests...\n";
    test_parse();
    test_gate_and_dispatch();
    test_config();
    test_process();
    test_alternating();
    test_spec_output();
    test_memory();
    test_mo2_interpreter();

    std::cout << "----------------------------------------\n";
    std::cout << g_checks - g_failures << "/" << g_checks << " checks passed.\n";
    if (g_failures == 0) {
        std::cout << "ALL TESTS PASSED\n";
        return 0;
    }
    std::cout << g_failures << " CHECK(S) FAILED\n";
    return 1;
}
