#include "app/metrics/resource_usage_reporter.h"

#include "base/system/resource_usage.h"
#include "logger.h"
#include "timer/timer_manager.h"

#include <sstream>
#include <utility>

namespace yuan::app::metrics
{
    namespace
    {
        std::string summarize_network_interfaces(const yuan::base::system::NetworkUsage &network)
        {
            std::ostringstream stream;
            std::size_t written = 0;
            for (const auto &iface : network.interfaces) {
                if (iface.loopback) {
                    continue;
                }
                if (written > 0) {
                    stream << "; ";
                }
                stream << iface.name
                       << "(up=" << (iface.up ? 1 : 0)
                       << ",rx=" << iface.receive_bytes
                       << ",tx=" << iface.transmit_bytes
                       << ")";
                ++written;
                if (written >= 8) {
                    break;
                }
            }
            return written == 0 ? std::string("none") : stream.str();
        }
    } // namespace

    ResourceUsageReporter::~ResourceUsageReporter()
    {
        stop();
    }

    void ResourceUsageReporter::start(timer::TimerManager &timer_manager, ResourceUsageReportOptions options)
    {
        stop();
        if (!options.enabled || options.interval_ms == 0) {
            return;
        }

        auto previous_cpu = yuan::base::system::current_process_cpu_times();
        auto previous_network = yuan::base::system::current_network_usage();
        const auto name = std::move(options.name);

        timer_ = timer_manager.every(
            options.interval_ms,
            options.interval_ms,
            [previous_cpu, previous_network, name]() mutable {
                const auto usage = yuan::base::system::current_resource_usage();
                const auto cpu_percent = yuan::base::system::process_cpu_percent(previous_cpu, usage.cpu);
                const auto rx_bps = yuan::base::system::network_receive_bytes_per_second(previous_network, usage.network);
                const auto tx_bps = yuan::base::system::network_transmit_bytes_per_second(previous_network, usage.network);

                LOG_INFO(
                    "resource_usage name={} cpu={:.2f}% rss={:.2f}MB vmem={:.2f}MB mem_used={:.2f}% disk_used={:.2f}% net_rx={:.2f}B/s net_tx={:.2f}B/s net_ifaces={}",
                    name.empty() ? "app" : name,
                    cpu_percent,
                    usage.memory.resident_mb(),
                    usage.memory.virtual_mb(),
                    usage.memory.system_used_percent(),
                    usage.disk.used_percent(),
                    rx_bps,
                    tx_bps,
                    summarize_network_interfaces(usage.network));

                previous_cpu = usage.cpu;
                previous_network = usage.network;
            });
    }

    void ResourceUsageReporter::stop()
    {
        timer_.cancel();
        timer_.reset();
    }

    bool ResourceUsageReporter::running() const noexcept
    {
        return static_cast<bool>(timer_);
    }
} // namespace yuan::app::metrics
