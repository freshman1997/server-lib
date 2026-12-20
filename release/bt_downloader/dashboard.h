#ifndef YUAN_BT_DOWNLOADER_DASHBOARD_H
#define YUAN_BT_DOWNLOADER_DASHBOARD_H

#include "http_server.h"
#include "app/runtime_context.h"
#include "base/eventbus/event_bus.h"
#include "timer/timer_handle.h"

#include <memory>
#include <mutex>
#include <string>
#include <functional>
#include <deque>
#include <unordered_map>
#include <vector>

#include <nlohmann/json_fwd.hpp>

namespace yuan::server
{

    class DownloaderDashboard
    {
    public:
        DownloaderDashboard(yuan::net::http::HttpServer &server, const yuan::app::RuntimeContext &context);
        ~DownloaderDashboard();
        DownloaderDashboard(const DownloaderDashboard &) = delete;
        DownloaderDashboard &operator=(const DownloaderDashboard &) = delete;
        bool init();
        void stop();

    private:
        void install_admin_dashboard_routes();
        void subscribe_dashboard_events();
        void unsubscribe_dashboard_events();
        void start_dashboard_push_timer();
        void stop_dashboard_push_timer();
        void publish_dashboard_snapshot();
        nlohmann::json build_dashboard_base_snapshot() const;
        nlohmann::json bit_torrent_dashboard_counters() const;
        void record_bit_torrent_download_speed(double speed);
        void clear_bit_torrent_last_torrent();
        bool authorize_admin(yuan::net::http::HttpRequest *req, yuan::net::http::HttpResponse *resp) const;

    private:
        struct DashboardSnapshot
        {
            uint64_t last_event_ms = 0;
            uint64_t bt_peer_connected_total = 0;
            uint64_t bt_piece_completed_total = 0;
            uint64_t bt_piece_completed_bytes = 0;
            uint64_t bt_torrent_completed_total = 0;
            std::string bt_last_info_hash;
            std::string bt_last_torrent_name;
            uint64_t bt_speed_samples = 0;
            double bt_speed_download_sum = 0.0;
        };

        struct DashboardEvent
        {
            uint64_t timestamp_ms = 0;
            std::string name;
            std::string detail;
        };

        yuan::net::http::HttpServer *server_;
        yuan::app::RuntimeContext runtime_context_{};
        yuan::NonOwningPtr<yuan::net::NetworkRuntime> shared_runtime_ = nullptr;

        mutable std::mutex dashboard_mutex_;
        DashboardSnapshot dashboard_snapshot_{};
        std::unordered_map<std::string, uint64_t> event_counters_;
        std::unordered_map<std::string, bool> service_states_;
        std::deque<DashboardEvent> recent_events_;
        std::vector<yuan::eventbus::SubscriptionToken> event_tokens_;
        yuan::timer::TimerHandle dashboard_push_timer_;
    };

} // namespace yuan::server

#endif
