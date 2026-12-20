#include "logger.h"
#include "coroutine/runtime_view.h"
#include "coroutine/io_awaitable.h"
#include "event/event_loop.h"
#include "net/runtime/network_runtime.h"
#include "context.h"
#include "http_client.h"
#include "ops/option.h"
#include "response.h"
#include "session.h"
#include "net/security/openssl.h"

#include <charconv>

namespace yuan::net::http
{
    HttpClient::HttpClient()
        : port_(80), ssl_module_(nullptr)
    {
    }

    HttpClient::~HttpClient()
    {
        session_.close();
    }

    bool HttpClient::query(const std::string & url)
    {
        size_t pos = url.find("://");
        if (pos == std::string::npos) {
            return false;
        }
        std::string protocol = url.substr(0, pos);
        const bool is_https = (protocol == "https");
        if (protocol != "http" && protocol != "https") {
            return false;
        }

        std::string rest = url.substr(pos + 3);
        if (rest.empty()) {
            return false;
        }

        size_t path_pos = rest.find('/');
        const std::string authority = path_pos == std::string::npos ? rest : rest.substr(0, path_pos);
        if (authority.empty()) {
            return false;
        }

        std::string host;
        size_t port_pos = std::string::npos;
        if (authority.front() == '[') {
            const size_t bracket = authority.find(']');
            if (bracket == std::string::npos || bracket == 1) {
                return false;
            }
            host = authority.substr(0, bracket + 1);
            if (bracket + 1 < authority.size()) {
                if (authority[bracket + 1] != ':') {
                    return false;
                }
                port_pos = bracket + 1;
            }
        } else {
            port_pos = authority.rfind(':');
            if (port_pos != std::string::npos && authority.find(':') != port_pos) {
                return false;
            }
            host = port_pos == std::string::npos ? authority : authority.substr(0, port_pos);
        }

        if (host.empty()) {
            return false;
        }

        if (port_pos != std::string::npos) {
            const std::string_view port_text(authority.data() + port_pos + 1,
                                             authority.size() - port_pos - 1);
            int parsed_port = 0;
            const auto [ptr, ec] = std::from_chars(port_text.data(), port_text.data() + port_text.size(), parsed_port);
            if (port_text.empty() || ec != std::errc{} || ptr != port_text.data() + port_text.size() ||
                parsed_port <= 0 || parsed_port > 65535) {
                return false;
            }
            port_ = parsed_port;
        } else {
            port_ = is_https ? 443 : 80;
        }

        use_ssl_ = is_https;
        host_name_ = std::move(host);

        return true;
    }

    bool HttpClient::connect(connected_callback ccb, request_function rcb)
    {
        if (!ccb || !rcb) {
            LOG_ERROR("must set callback!");
            return false;
        }

        owned_runtime_ = std::make_unique<net::NetworkRuntime>();
        auto rv = owned_runtime_->runtime_view();

        yuan::coroutine::TaskResult<HttpResponse *> response_result;
        auto task = do_connect_async(rv, std::move(ccb), config::connection_idle_timeout);
        auto driver = [&]() -> yuan::coroutine::Task<void> {
            co_await rv.schedule();
            try {
                response_result.value = co_await task;
            } catch (...) {
                response_result.error = std::current_exception();
            }
            response_result.completed = true;
            rv.event_loop()->quit();
        };
        auto driver_task = driver();
        driver_task.resume();
        rv.event_loop()->loop();
        auto *response = response_result && response_result.value
            ? *response_result.value
            : nullptr;

        if (response && rcb) {
            auto *context = response->get_context();
            rcb(context->get_request(), response);
        }

        return response != nullptr;
    }

    yuan::coroutine::Task<HttpResponse *> HttpClient::do_connect_async(
        yuan::coroutine::RuntimeView runtime,
        connected_callback ccb,
        uint32_t timeout_ms)
    {
        if (!ccb) {
            LOG_ERROR("must set connected callback!");
            co_return nullptr;
        }

        auto loop = runtime.event_loop();
        if (!loop) {
            LOG_ERROR("runtime must provide event loop");
            co_return nullptr;
        }

        bool ok = co_await session_.connect_async(runtime, host_name_, port_, timeout_ms);
        if (!ok) {
            co_return nullptr;
        }

        auto conn = session_.context().connection();
        if (!conn) {
            co_return nullptr;
        }

        if (use_ssl_) {
            if (!ssl_module_) {
                ssl_module_ = std::make_shared<OpenSSLModule>();
                if (!ssl_module_->init("")) {
                    ssl_module_.reset();
                    co_return nullptr;
                }
            }

            const int fd = conn->native_fd();
            if (fd < 0) {
                co_return nullptr;
            }

            auto sslHandler = ssl_module_->create_handler(fd, SSLHandler::SSLMode::connector_);
            if (!sslHandler) {
                co_return nullptr;
            }

            if (!sslHandler->set_hostname(host_name_)) {
                co_return nullptr;
            }

            conn->set_ssl_handler(sslHandler);

            auto handshake_result = co_await coroutine::async_ssl_handshake(runtime, conn, timeout_ms);
            if (handshake_result != coroutine::SslHandshakeResult::success) {
                co_return nullptr;
            }
        }

        auto httpCtx = std::make_unique<HttpSessionContext>(conn);
        httpCtx->set_mode(Mode::client);

        last_session_.reset();
        auto httpSession = std::make_unique<HttpSession>(reinterpret_cast<uintptr_t>((conn).get()), std::move(httpCtx), runtime);

        ccb(httpSession->get_context()->get_request());

        const uint32_t read_timeout = timeout_ms > 0 ? timeout_ms : config::connection_idle_timeout;

        while (true) {
            auto read_result = co_await session_.read_awaiter(read_timeout);
            if (read_result.status != coroutine::IoStatus::success) {
                break;
            }

            auto *context = httpSession->get_context();

            if (!context->parse_from(read_result.data)) {
                if (context->has_error()) {
                    break;
                }
                continue;
            }

            if (context->has_error()) {
                break;
            }

            if (context->is_downloading()) {
                continue;
            }

            if (context->is_completed()) {
                (void)context->try_parse_request_content();

                if (context->is_completed()) {
                    last_session_ = std::move(httpSession);
                    co_return last_session_->get_context()->get_response();
                }
            }

            httpSession->reset_timer();
        }
        co_return nullptr;
    }

    yuan::coroutine::Task<HttpResponse *> HttpClient::connect_async(
        yuan::coroutine::RuntimeView runtime,
        connected_callback ccb,
        uint32_t timeout_ms)
    {
        co_return co_await do_connect_async(runtime, std::move(ccb), timeout_ms);
    }

    yuan::coroutine::Task<HttpResponse *> HttpClient::connect_async(
        connected_callback ccb,
        uint32_t timeout_ms)
    {
        if (!ccb) {
            LOG_ERROR("must set connected callback!");
            co_return nullptr;
        }

        net::NetworkRuntime runtime;
        auto rv = runtime.runtime_view();

        yuan::coroutine::TaskResult<HttpResponse *> result;
        auto task = do_connect_async(rv, std::move(ccb), timeout_ms);
        auto driver = [&]() -> yuan::coroutine::Task<void> {
            co_await rv.schedule();
            try {
                result.value = co_await task;
            } catch (...) {
                result.error = std::current_exception();
            }
            result.completed = true;
            rv.event_loop()->quit();
        };
        auto driver_task = driver();
        driver_task.resume();
        rv.event_loop()->loop();
        co_return result && result.value ? *result.value : nullptr;
    }

    HttpResponseSnapshot HttpClient::snapshot_response(HttpResponse * response)
    {
        HttpResponseSnapshot snapshot;
        if (!response) {
            return snapshot;
        }

        snapshot.good = response->good();
        snapshot.response_code = response->get_response_code();
        snapshot.content_type = response->get_content_type();
        snapshot.downloading = response->is_downloading();
        snapshot.original_file_name = response->get_original_file_name();
        snapshot.headers.clear();
        for (const auto &item : response->headers()) {
            snapshot.headers[item.first] = item.second;
        }
        if (const char *begin = response->body_begin()) {
            snapshot.body.assign(begin, response->get_body_length());
        }

        return snapshot;
    }

    yuan::coroutine::Task<HttpResponseSnapshot> HttpClient::connect_snapshot_async(
        yuan::coroutine::RuntimeView runtime,
        connected_callback ccb,
        uint32_t timeout_ms)
    {
        co_return snapshot_response(co_await connect_async(runtime, std::move(ccb), timeout_ms));
    }

    yuan::coroutine::Task<HttpResponseSnapshot> HttpClient::connect_snapshot_async(
        connected_callback ccb,
        uint32_t timeout_ms)
    {
        co_return snapshot_response(co_await connect_async(std::move(ccb), timeout_ms));
    }
}
