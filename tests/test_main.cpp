#include <iostream>

int runRunAuditTests();
int runBattleSimulatorTests();
int runCombatPlannerTests();
int runCombatRecorderTests();

int main() {
    const int r1 = runRunAuditTests();
    const int r2 = runBattleSimulatorTests();
    const int r3 = runCombatPlannerTests();
    const int r4 = runCombatRecorderTests();
    if (r1 == 0 && r2 == 0 && r3 == 0 && r4 == 0) {
        std::cout << "[PASS] tgbot_tests: todas as suites passaram!\n";
        return 0;
    }
    return 1;
}
