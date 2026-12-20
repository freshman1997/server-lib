#include "app/application.h"
#include "app/bootstrap.h"
#include "dns/dns_service.h"
#include "logger.h"

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <thread>

namespace
{

} // namespace

int main()
{
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif

    yuan::app::RuntimeContext context;
    context.config.app_name = "webserver-example";
    context.config.run_mode = yuan::app::RunMode::single_thread;
    context.config.worker_count = 1;

    yuan::app::Application application(context);
    if (!application.add_service("dns", std::make_shared<yuan::server::DnsService>(22002))) {
        std::cerr << "failed to register dns service\n";
        return 1;
    }

    yuan::app::Bootstrap bootstrap(application);
    if (!bootstrap.run()) {
        std::cerr << "application bootstrap failed\n";
        return 1;
    }

    const auto snapshot = bootstrap.supervisor_snapshot();

    LOG_INFO("application '{}' started with {} service(s), role={}, supervisor_state={}, worker_index={}, is_worker_process={}",
             application.context().config.app_name,
             application.services().size(),
             yuan::app::to_string(bootstrap.process_role()),
             yuan::app::to_string(snapshot.state),
             application.context().worker.worker_index,
              application.context().worker.is_worker_process);
    LOG_INFO("runtime identity: worker_index={}, is_worker_process={}",
              application.context().worker.worker_index,
              application.context().worker.is_worker_process);
    LOG_INFO("supervisor snapshot: reason={}, running_workers={}, recovering_workers={}, suppressed_workers={}, failed_workers={}, total_restarts={}",
             yuan::app::to_string(snapshot.reason),
             snapshot.running_workers,
             snapshot.recovering_workers,
             snapshot.suppressed_workers,
             snapshot.failed_workers,
              snapshot.total_restarts);

    bootstrap.wait();

    bootstrap.shutdown();

    return 0;
}
