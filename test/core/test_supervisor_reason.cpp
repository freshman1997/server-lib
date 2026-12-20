#include "app/worker_supervisor.h"

#include <cstring>
#include <iostream>

int main()
{
    if (std::strcmp(yuan::app::to_string(yuan::app::SupervisorReason::none), "none") != 0 ||
        std::strcmp(yuan::app::to_string(yuan::app::SupervisorReason::supervisor_circuit_opened), "supervisor_circuit_opened") != 0 ||
        std::strcmp(yuan::app::to_string(yuan::app::SupervisorReason::shutdown_complete), "shutdown_complete") != 0) {
        std::cerr << "SupervisorReason to_string mismatch\n";
        return 1;
    }
    if (std::strcmp(yuan::app::to_string(yuan::app::SupervisorState::recovering), "recovering") != 0 ||
        std::strcmp(yuan::app::to_string(yuan::app::SupervisorState::degraded), "degraded") != 0) {
        std::cerr << "SupervisorState to_string mismatch\n";
        return 1;
    }
    std::cout << "supervisor_reason test passed\n";
    return 0;
}
