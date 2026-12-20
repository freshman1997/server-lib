#include "dashboard.h"
#include "base/time.h"
#include "request.h"
#include "response.h"
#include "app/app_events.h"
#include "app/service_registry.h"
#include "bit_torrent/bit_torrent_http_admin.h"
#include "server_service_custom_events.h"
#include "server/common/include/server_service_events.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

namespace yuan::server
{
    namespace
    {
        constexpr size_t kDashboardRecentEventLimit = 120;
        std::string service_state_key(const ServiceRuntimeEvent &event)
        {
            if (event.service_instance_count <= 1) {
                return event.service_name;
            }

            return event.service_name + "[" +
                   std::to_string(event.service_instance_index) + "/" +
                   std::to_string(event.service_instance_count) + "]@worker" +
                   std::to_string(event.worker_index);
        }

        std::string request_header(yuan::net::http::HttpRequest *req, const char *name)
        {
            if (!req) {
                return {};
            }
            const auto *value = req->get_header(name);
            return value ? *value : std::string();
        }

        uint64_t now_ms()
        {
            return base::time::steady_now_ms();
        }

        bool read_text_file(const std::filesystem::path &path, std::string &out)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in.good()) {
                return false;
            }

            out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());

            return !out.empty();
        }

        bool load_admin_asset(std::string_view file_name, std::string &out)
        {
            const std::vector<std::filesystem::path> candidates = {
                std::filesystem::path("web/admin") / std::string(file_name),
                std::filesystem::path("../web/admin") / std::string(file_name),
                std::filesystem::path("../../web/admin") / std::string(file_name),
                std::filesystem::path("release/bt_downloader/web/admin") / std::string(file_name),
                std::filesystem::path("../release/bt_downloader/web/admin") / std::string(file_name),
                std::filesystem::path("../../release/bt_downloader/web/admin") / std::string(file_name),
                std::filesystem::path("../../../release/bt_downloader/web/admin") / std::string(file_name),
            };

            for (const auto &path : candidates) {
                if (read_text_file(path, out)) {
                    return true;
                }
            }

            return false;
        }

        void reply_asset(yuan::net::http::HttpResponse *resp, const std::string &content, const char *content_type)
        {
            resp->set_response_code(yuan::net::http::ResponseCode::ok_);
            resp->add_header("Content-Type", content_type);
            resp->append_body(content);
            resp->add_header("Content-Length", std::to_string(resp->body_buffer_size()));
            resp->send();
        }

    }

    DownloaderDashboard::DownloaderDashboard(yuan::net::http::HttpServer &server, const yuan::app::RuntimeContext &context)
        : server_(&server), runtime_context_(context), shared_runtime_(server.runtime())
    {
    }

    DownloaderDashboard::~DownloaderDashboard()
    {
        stop();
    }

    bool DownloaderDashboard::init()
    {
        if (!server_) {
            return false;
        }

        load_bit_torrent_admin_state();
        install_admin_dashboard_routes();
        subscribe_dashboard_events();
        start_dashboard_push_timer();
        return true;
    }

    void DownloaderDashboard::stop()
    {
        stop_dashboard_push_timer();
        unsubscribe_dashboard_events();

    }

    void DownloaderDashboard::start_dashboard_push_timer()
    {
        if (!shared_runtime_ || dashboard_push_timer_) {
            return;
        }
        auto heartbeat_counter = std::make_shared<int>(0);
        dashboard_push_timer_ = shared_runtime_->schedule_periodic(1000, 1000, [this, heartbeat_counter]() {
            ++(*heartbeat_counter);
            if (*heartbeat_counter % 15 == 0) {
                heartbeat_bit_torrent_admin_events();
            }
            publish_dashboard_snapshot();
        }, -1);
    }

    void DownloaderDashboard::stop_dashboard_push_timer()
    {
        if (dashboard_push_timer_) {
            dashboard_push_timer_.cancel();
            dashboard_push_timer_.reset();
        }
    }

    nlohmann::json DownloaderDashboard::build_dashboard_base_snapshot() const
    {
        nlohmann::json out;
        out["app_name"] = runtime_context_.config.app_name;
        out["worker_index"] = runtime_context_.worker.worker_index;
        out["service_count"] = runtime_context_.services.service_registry ? runtime_context_.services.service_registry->list_services().size() : 0;

        std::lock_guard<std::mutex> lock(dashboard_mutex_);
        out["last_event_ms"] = dashboard_snapshot_.last_event_ms;
        out["event_counters"] = event_counters_;
        out["service_states"] = service_states_;

        nlohmann::json recent = nlohmann::json::array();
        for (const auto &evt : recent_events_) {
            nlohmann::json item;
            item["ts"] = evt.timestamp_ms;
            item["name"] = evt.name;
            item["detail"] = evt.detail;
            recent.push_back(std::move(item));
        }
        out["recent_events"] = std::move(recent);
        return out;
    }

    nlohmann::json DownloaderDashboard::bit_torrent_dashboard_counters() const
    {
        std::lock_guard<std::mutex> lock(dashboard_mutex_);
        nlohmann::json counters;
        counters["peer_connected_total"] = dashboard_snapshot_.bt_peer_connected_total;
        counters["piece_completed_total"] = dashboard_snapshot_.bt_piece_completed_total;
        counters["piece_completed_bytes"] = dashboard_snapshot_.bt_piece_completed_bytes;
        counters["torrent_completed_total"] = dashboard_snapshot_.bt_torrent_completed_total;
        counters["last_info_hash"] = dashboard_snapshot_.bt_last_info_hash;
        counters["last_torrent_name"] = dashboard_snapshot_.bt_last_torrent_name;
        counters["speed_samples"] = dashboard_snapshot_.bt_speed_samples;
        counters["speed_download_sum"] = dashboard_snapshot_.bt_speed_download_sum;
        return counters;
    }

    void DownloaderDashboard::record_bit_torrent_download_speed(double speed)
    {
        std::lock_guard<std::mutex> lock(dashboard_mutex_);
        ++dashboard_snapshot_.bt_speed_samples;
        dashboard_snapshot_.bt_speed_download_sum += speed;
    }

    void DownloaderDashboard::clear_bit_torrent_last_torrent()
    {
        std::lock_guard<std::mutex> lock(dashboard_mutex_);
        dashboard_snapshot_.bt_last_info_hash.clear();
        dashboard_snapshot_.bt_last_torrent_name.clear();
    }

    void DownloaderDashboard::publish_dashboard_snapshot()
    {
        auto out = build_dashboard_base_snapshot();
        out["bt"] = build_bit_torrent_overview(runtime_context_.services.service_registry.get(),
                                                bit_torrent_dashboard_counters());
        out["bt_task_history"] = out["bt"]["task_history"];
        out["bt"].erase("task_history");
        publish_bit_torrent_overview(out);
    }
    
    void DownloaderDashboard::install_admin_dashboard_routes()
    {
        if (!server_) {
            return;
        }

        server_->on("/admin", [this](yuan::net::http::HttpRequest *req, yuan::net::http::HttpResponse *resp) {
            if (!req || req->get_method() != yuan::net::http::HttpMethod::get_) {
                resp->json("{\"error\":\"method_not_allowed\"}", yuan::net::http::ResponseCode::method_not_allowed);
                resp->send();
                return;
            }

            if (!authorize_admin(req, resp)) {
                return;
            }

            std::string html;
            if (!load_admin_asset("dashboard.html", html)) {
                resp->json("{\"error\":\"admin_dashboard_asset_not_found\"}", yuan::net::http::ResponseCode::not_found);
                resp->send();
                return;
            }
            (void)this;
            reply_asset(resp, html, "text/html; charset=utf-8");
        });

        server_->on("/admin/assets/dashboard.css", [](yuan::net::http::HttpRequest *req, yuan::net::http::HttpResponse *resp) {
            if (!req || req->get_method() != yuan::net::http::HttpMethod::get_) {
                resp->json("{\"error\":\"method_not_allowed\"}", yuan::net::http::ResponseCode::method_not_allowed);
                resp->send();
                return;
            }

            std::string css;
            if (!load_admin_asset("dashboard.css", css)) {
                resp->json("{\"error\":\"admin_dashboard_css_not_found\"}", yuan::net::http::ResponseCode::not_found);
                resp->send();
                return;
            }

            reply_asset(resp, css, "text/css; charset=utf-8");
        });

        server_->on("/admin/assets/dashboard.js", [](yuan::net::http::HttpRequest *req, yuan::net::http::HttpResponse *resp) {
            if (!req || req->get_method() != yuan::net::http::HttpMethod::get_) {
                resp->json("{\"error\":\"method_not_allowed\"}", yuan::net::http::ResponseCode::method_not_allowed);
                resp->send();
                return;
            }

            std::string js;
            if (!load_admin_asset("dashboard.js", js)) {
                resp->json("{\"error\":\"admin_dashboard_js_not_found\"}", yuan::net::http::ResponseCode::not_found);
                resp->send();
                return;
            }

            reply_asset(resp, js, "application/javascript; charset=utf-8");
        });

        server_->on("/admin/api/overview", [this](yuan::net::http::HttpRequest *req, yuan::net::http::HttpResponse *resp) {
            if (!req || req->get_method() != yuan::net::http::HttpMethod::get_) {
                resp->json("{\"error\":\"method_not_allowed\"}", yuan::net::http::ResponseCode::method_not_allowed);
                resp->send();
                return;
            }

            if (!authorize_admin(req, resp)) {
                return;
            }

            auto out = build_dashboard_base_snapshot();
            out["bt"] = build_bit_torrent_overview(runtime_context_.services.service_registry.get(),
                                                    bit_torrent_dashboard_counters(),
                                                    [this](double speed) { record_bit_torrent_download_speed(speed); });
            out["bt_task_history"] = out["bt"]["task_history"];
            out["bt"].erase("task_history");
            resp->json(out.dump(), yuan::net::http::ResponseCode::ok_);
            resp->send();
        });

        install_bit_torrent_admin_routes(*server_,
            runtime_context_.services.service_registry.get(),
            [this](yuan::net::http::HttpRequest *req, yuan::net::http::HttpResponse *resp) {
                return authorize_admin(req, resp);
            },
            [this]() { clear_bit_torrent_last_torrent(); });
    }
    void DownloaderDashboard::subscribe_dashboard_events()
    {
        unsubscribe_dashboard_events();
        if (!runtime_context_.services.event_bus) {
            return;
        }

        auto add_counter_subscription = [this](const std::string &event_name) {
            auto token = runtime_context_.services.event_bus->subscribe(event_name, [this, event_name](const yuan::eventbus::Event &) {
                const auto ts = now_ms();
                std::lock_guard<std::mutex> lock(dashboard_mutex_);
                ++event_counters_[event_name];
                dashboard_snapshot_.last_event_ms = ts;
                recent_events_.push_back(DashboardEvent{ts, event_name, {}});
                while (recent_events_.size() > kDashboardRecentEventLimit) {
                    recent_events_.pop_front();
                }
            });
            if (token != 0) {
                event_tokens_.push_back(token);
            }
        };

        const std::vector<std::string> subscribed = {
            yuan::app::events::application_started,
            yuan::app::events::application_stopping,
            yuan::app::events::service_initialized,
            yuan::app::events::service_started,
            yuan::app::events::service_stopped,
            yuan::server::events::service_activating,
            yuan::server::events::service_activated,
            yuan::server::events::service_stopping,
            yuan::server::events::service_stopped,
            yuan::server::events::bittorrent_peer_connected,
            yuan::server::events::bittorrent_piece_completed,
            yuan::server::events::bittorrent_torrent_completed,
            yuan::server::events::bittorrent_metadata_received,
        };

        for (const auto &event_name : subscribed) {
            add_counter_subscription(event_name);
        }

        auto service_lifecycle_handler = [this](bool started, const yuan::eventbus::Event &event) {
            if (const auto *payload = std::any_cast<yuan::server::ServiceRuntimeEvent>(&event.payload)) {
                std::lock_guard<std::mutex> lock(dashboard_mutex_);
                service_states_[service_state_key(*payload)] = started;
            }
        };

        auto token_activated = runtime_context_.services.event_bus->subscribe(yuan::server::events::service_activated,
            [service_lifecycle_handler](const yuan::eventbus::Event &event) {
                service_lifecycle_handler(true, event);
            });
        
        if (token_activated != 0) {
            event_tokens_.push_back(token_activated);
        }

        auto token_stopped = runtime_context_.services.event_bus->subscribe(yuan::server::events::service_stopped,
            [service_lifecycle_handler](const yuan::eventbus::Event &event) {
                service_lifecycle_handler(false, event);
            });
        
        if (token_stopped != 0) {
            event_tokens_.push_back(token_stopped);
        }

        auto token_bt_peer = runtime_context_.services.event_bus->subscribe(yuan::server::events::bittorrent_peer_connected,
            [this](const yuan::eventbus::Event &event) {
                if (const auto *payload = std::any_cast<yuan::server::BitTorrentPeerEvent>(&event.payload)) {
                    std::lock_guard<std::mutex> lock(dashboard_mutex_);
                    ++dashboard_snapshot_.bt_peer_connected_total;
                    dashboard_snapshot_.bt_last_info_hash = payload->info_hash;
                    recent_events_.push_back(DashboardEvent{now_ms(), event.name, payload->peer_ip + ":" + std::to_string(payload->peer_port)});
                    while (recent_events_.size() > kDashboardRecentEventLimit) {
                        recent_events_.pop_front();
                    }
                }
            });
        
        if (token_bt_peer != 0) {
            event_tokens_.push_back(token_bt_peer);
        }

        auto token_bt_piece = runtime_context_.services.event_bus->subscribe(yuan::server::events::bittorrent_piece_completed,
            [this](const yuan::eventbus::Event &event) {
                if (const auto *payload = std::any_cast<yuan::server::BitTorrentPieceEvent>(&event.payload)) {
                    std::lock_guard<std::mutex> lock(dashboard_mutex_);
                    ++dashboard_snapshot_.bt_piece_completed_total;
                    dashboard_snapshot_.bt_piece_completed_bytes += payload->piece_size;
                    dashboard_snapshot_.bt_last_info_hash = payload->info_hash;
                    recent_events_.push_back(DashboardEvent{now_ms(), event.name, "piece=" + std::to_string(payload->piece_index)});
                    while (recent_events_.size() > kDashboardRecentEventLimit) {
                        recent_events_.pop_front();
                    }
                }
            });
        
        if (token_bt_piece != 0) {
            event_tokens_.push_back(token_bt_piece);
        }

        auto token_bt_done = runtime_context_.services.event_bus->subscribe(yuan::server::events::bittorrent_torrent_completed,
            [this](const yuan::eventbus::Event &event) {
                if (const auto *payload = std::any_cast<yuan::server::BitTorrentTorrentEvent>(&event.payload)) {
                    std::lock_guard<std::mutex> lock(dashboard_mutex_);
                    ++dashboard_snapshot_.bt_torrent_completed_total;
                    dashboard_snapshot_.bt_last_info_hash = payload->info_hash;
                    dashboard_snapshot_.bt_last_torrent_name = payload->name;
                    recent_events_.push_back(DashboardEvent{now_ms(), event.name, payload->name});
                    while (recent_events_.size() > kDashboardRecentEventLimit) {
                        recent_events_.pop_front();
                    }
                }
            });
        
        if (token_bt_done != 0) {
            event_tokens_.push_back(token_bt_done);
        }

    }

    void DownloaderDashboard::unsubscribe_dashboard_events()
    {
        if (!runtime_context_.services.event_bus) {
            event_tokens_.clear();
            return;
        }

        for (auto token : event_tokens_) {
            if (token != 0) {
                runtime_context_.services.event_bus->unsubscribe(token);
            }
        }
        event_tokens_.clear();
    }

    bool DownloaderDashboard::authorize_admin(yuan::net::http::HttpRequest *req, yuan::net::http::HttpResponse *resp) const
    {
        (void)req;
        const char *token_env = std::getenv("YUAN_ADMIN_TOKEN");
        if (!token_env || std::string(token_env).empty()) {
            return true;
        }

        const std::string expected = token_env;
        const std::string auth = request_header(req, "authorization");
        const std::string expected_header = "Bearer " + expected;
        if (auth == expected_header) {
            return true;
        }

        nlohmann::json out;
        out["error"] = "unauthorized";
        out["hint"] = "use Authorization: Bearer <YUAN_ADMIN_TOKEN>";
        resp->json(out.dump(), yuan::net::http::ResponseCode::unauthorized);
        resp->send();
        return false;
    }

} // namespace yuan::server
