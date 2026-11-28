#ifndef __SERVER_BIT_TORRENT_HTTP_ADMIN_H__
#define __SERVER_BIT_TORRENT_HTTP_ADMIN_H__

#include <functional>
#include <cstdint>
#include <nlohmann/json_fwd.hpp>
#include <string>

namespace yuan::app
{
    class ServiceRegistry;
}

namespace yuan::net::http
{
    class HttpRequest;
    class HttpResponse;
    class HttpServer;
}

namespace yuan::server
{
    using AdminAuthorizeFn = std::function<bool(yuan::net::http::HttpRequest *, yuan::net::http::HttpResponse *)>;
    using DashboardSpeedSampleFn = std::function<void(double)>;
    using ClearDashboardTorrentFn = std::function<void()>;

    void load_bit_torrent_admin_state();

    nlohmann::json build_bit_torrent_overview(yuan::app::ServiceRegistry *service_registry,
                                              const nlohmann::json &counters,
                                              const DashboardSpeedSampleFn &record_speed_sample = {});

    void publish_bit_torrent_overview(const nlohmann::json &snapshot);
    void heartbeat_bit_torrent_admin_events();

    void install_bit_torrent_admin_routes(yuan::net::http::HttpServer &server,
                                          yuan::app::ServiceRegistry *service_registry,
                                          AdminAuthorizeFn authorize_admin,
                                          ClearDashboardTorrentFn clear_last_torrent);
}

#endif
