#include "kombo/KomboModel.h"
#include <chrono>
#include <iostream>
#include <stdexcept>

int main() {
    using namespace std::chrono;
    const auto local = sys_days{2026y/May/31}.time_since_epoch().count();
    for (bool rollback : {false, true}) {
        kombo::State state;
        kombo::Config config;
        config.dailyGoal = 10;
        config.assignments = {{.id="a", .name="A", .levels={{"table","1","Level 1"}}}};
        kombo::configure(state, config, local);
        if (rollback) kombo::advance(state, local + 1);
        kombo::advance(state, local);
        auto gain = kombo::record(state, {.day=local, .chart="x", .levels={{"table","1","Level 1"}}, .lamp=300}, 0);
        auto totals = kombo::summary(state);
        std::cout << "rollback=" << rollback << " earned=" << gain
                  << " local=" << kombo::dateLabel(local) << " points=" << state.days.at(local).points
                  << " displayed=" << kombo::dateLabel(totals.day) << " points=" << state.days.rbegin()->second.points
                  << " week=" << totals.weeklyPoints << " month=" << totals.monthlyPoints << "\n";
        try {
            kombo::adjustAssignment(state, config.assignments.front(), local);
            std::cout << "adjusted\n";
        } catch (const std::exception &e) { std::cout << "adjust failed: " << e.what() << "\n"; }
    }
}
