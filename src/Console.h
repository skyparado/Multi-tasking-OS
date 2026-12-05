#pragma once
// Console output - Khyle
#include <string>
#include <iosfwd>

class Scheduler;

std::string timestamp();

class Console {
public:
    explicit Console(std::ostream& out);

    void setScheduler(const Scheduler* scheduler);
    void printMainMenu();
    void enterProcessScreen(const std::string& name);
    void printProcessSmi(const std::string& name);
    void printScreenLs();
    void saveReport();
    void leaveProcessScreen();
    bool isInProcessScreen() const;
    std::string prompt() const;

    void printMemorySmi();
    void printVmstat();

private:
    std::ostream& out;
    const Scheduler* scheduler = nullptr;
    std::string currentProcess;
    bool processScreen = false;

    std::string screenLsText() const;
};
