CSOPESY Major Output 2: Multitasking OS
=======================================

GitHub: https://github.com/skyparado/Multi-tasking-OS

Developers
----------
Garcia, Theodore Rodolfo
Magbatoc, Ethan Daniel
Parado, Sky Hannah
Villorente, Khyle Raeka

Entry point
-----------
The main() function is in:  src/main.cpp  (entry file: main.cpp)

HOW TO BUILD AND RUN
--------------------

Option A — MSVC (Visual Studio Build Tools), Windows
    build.bat            : builds build\csopesy.exe and build\csopesy_tests.exe
    build.bat test       : builds, then runs the unit tests
    build\csopesy.exe    : run the emulator

    (If build.bat cannot find vcvars64.bat, edit the VCVARS path near the top.)

Option B — CMake (any platform / compiler)
    cmake -S . -B build
    cmake --build build
    ctest --test-dir build        : run the unit tests
    build/csopesy (or build/Debug/csopesy.exe on MSVC) : run the emulator

Option C — g++ / MinGW
    g++ -std=c++17 -Isrc src/main.cpp src/Config.cpp src/CommandInterpreter.cpp ^
        src/Console.cpp src/Scheduler.cpp src/Process.cpp src/MemoryManager.cpp -o csopesy
    (tests: swap src/main.cpp for tests/test_main.cpp, add -o csopesy_tests)

USAGE
-----
On start, type `initialize` first — every other command except `exit` is
blocked until the config.txt parameters are loaded. Supported commands:

    initialize            load config.txt (num-cpu, scheduler, quantum-cycles,
                          batch-process-freq, min-ins, max-ins, delays-per-exec,
                          max-overall-mem, mem-per-frame, min/max-mem-per-proc)
    screen -s <name> <mem>
                          create a process with <mem> bytes and open its screen.
                          <mem> must be a power of 2 in [64, 65536], otherwise
                          "invalid memory allocation"
    screen -c <name> <mem> "<instructions>"
                          create a process that runs 1-50 instructions separated
                          by ';' (see below); stays on the main menu. A bad
                          count or bad syntax prints "invalid command (...)"
    screen -r <name>      re-attach to an existing process ("not found" if gone).
                          A process shut down by a memory access violation prints
                          "Process <name> shut down due to memory access violation
                          error that occurred at HH:MM:SS. 0x<addr> invalid."
    screen -ls            list CPU utilization + running/finished processes
                          (screen-ls also works)
    scheduler-start       begin generating dummy processes (p01, p02, ...);
                          its former name, scheduler-test, also works
    scheduler-stop        stop generating dummy processes
    report-util           save the screen -ls report to csopesy-log.txt
    process-smi           main menu: CPU and memory summary plus each running
                          process's memory (resident / allocated bytes).
                          Inside a screen: this process's info (as in MO1)
    vmstat                total/used/free memory, active/inactive processes,
                          idle/active/total CPU ticks, pages paged in/out
    exit                  quit the console

Console display
---------------
The console prints the CSOPESY header, developer names, and a timestamped
main menu. `screen -s` and `screen -r` clear the display and enter a
process-specific prompt. From that prompt, `process-smi` displays the process
ID, logs, current instruction line, total lines of code, and `Finished!` when
the process is complete. `exit` from a process screen returns to the main
menu; `exit` from the main menu quits the program.

`screen -ls` displays CPU utilization, cores used and available, then lists
each running process (creation time, core, line / total) and each finished
process. `screen -r` on a finished process prints "Process <name> not found.". `report-util` writes the same report to
`csopesy-log.txt`. All display timestamps use `MM/DD/YYYY HH:MM:SSAM/PM`.

Process instructions
--------------------
Each process gets a random program of min-ins to max-ins lines. A line is one
executed instruction, so a FOR counts as its body times its repeats, and
`Current instruction line` ends exactly at `Lines of code`.

    PRINT(msg, var)            log msg (default "Hello world from <name>!") + var
    DECLARE(var, value)        create a uint16 variable
    ADD(var1, var2/v, var3/v)  var1 = var2/v + var3/v
    SUBTRACT(var1, ...)        var1 = var2/v - var3/v
    SLEEP(X)                   sleep for X (uint8) CPU ticks
    FOR([instructions], n)     repeat n times, nested up to 3 levels

    READ var addr              var = uint16 at memory address addr
    WRITE addr value           uint16 at addr = value (variable or literal)

Variables are clamped to 0..65535, and undeclared ones read as 0. They are kept
until the process finishes. PRINT only writes to the process's logs, which
`process-smi` displays.

screen -c instructions
----------------------
Instructions are separated by ';' (a ';' inside "quotes" or [FOR brackets] does
not split). Each one may use spaces or parentheses for its arguments:

    DECLARE varA 10             DECLARE(varA, 10)
    ADD varA varA varB          SUBTRACT(x, x, 1)
    PRINT("Result: " + varC)    PRINT("text"), PRINT(var), PRINT()
    SLEEP 3
    FOR([PRINT("hi"); ADD x x 1], 3)
    WRITE 0x500 varA            READ varC 0x500

Addresses and numbers starting with 0x are hex; others are decimal. Inside the
quoted list, write a quote as \". Example:

    screen -c process2 256 "DECLARE varA 10; DECLARE varB 5; ADD varA varA varB; WRITE 0x500 varA; READ varC 0x500; PRINT(\"Result: \" + varC)"

config.txt
----------
Space-separated key/value file read by `initialize`. Out-of-range or missing
values fall back to the spec defaults (num-cpu 4, scheduler rr, quantum-cycles 5,
batch-process-freq 1, min-ins 1000, max-ins 2000, delays-per-exec 0).

MO2 memory keys, each a power of 2 in [64, 65536] (otherwise the default is
used and a note is printed):

    max-overall-mem   16384   physical memory in bytes
    mem-per-frame     64      frame size = page size; frames = max / per-frame
    min-mem-per-proc  4096    memory of each scheduler-start process is a power
    max-mem-per-proc  4096    of 2 rolled between these two

mem-per-frame is capped at max-overall-mem, and min/max-mem-per-proc are
swapped if given in the wrong order.

Older spellings still work: delay-per-exec (for delays-per-exec),
scheduler-test (for scheduler-start), screen-ls (for screen -ls).

Add `alternating-print-add 1` for the quiz's alternating test (off by default).
Every new process then starts with x = 0 and runs PRINT("Value from: " + x),
ADD(x, x, [1-10]), PRINT, ADD, ... instead of a random program.

Add `batch-unit-ticks N` to make one batch-process-freq unit last N ticks. It
defaults to 1, which follows the spec exactly. This line departs from the spec:
at 1, a process arrives faster than a core can run it, so the quiz's idle-CPU
tests can never go idle. Use `batch-unit-ticks 30` for those tests only.

MODULE OWNERSHIP
----------------
Sky   : Command Interpreter (src/CommandInterpreter.*) + Config (src/Config.*),
        plus tests/test_main.cpp.
        MO2: Memory Manager (src/MemoryManager.*): demand paging, FIFO
        replacement, backing store csopesy-backing-store.txt, vmstat stats.
Theo  : Process + Instructions (src/Process.*).
        MO2: Config memory keys + Command Interpreter (screen -s <mem>,
        screen -c parser, process-smi memory summary, vmstat, crash message).
Khyle : Console UI / Display (src/Console.*).
Ethan : Scheduler + Main/Controller (src/Scheduler.*, src/main.cpp: tick loop,
        cores, FCFS/RR).
