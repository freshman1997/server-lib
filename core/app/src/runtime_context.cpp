#include "app/runtime_context.h"

#include <thread>

namespace yuan::app
{
    void normalize_runtime_context(RuntimeContext &context)
    {
        switch (context.config.run_mode) {
        case RunMode::single_thread:
            context.config.worker_count = 1;
            context.worker.worker_count = 1;
            break;
        case RunMode::multi_thread:
            if (context.config.worker_count < 2) {
                const auto hw = std::thread::hardware_concurrency();
                context.config.worker_count = hw > 1 ? hw : 2;
            }
            context.worker.worker_count = context.config.worker_count;
            break;
        case RunMode::multi_process:
            context.config.worker_count = normalized_worker_count(context.config.worker_count);
            context.worker.worker_count = context.config.worker_count;
            break;
        default:
            context.config.worker_count = 1;
            context.worker.worker_count = 1;
            break;
        }
    }
} // namespace yuan::app
