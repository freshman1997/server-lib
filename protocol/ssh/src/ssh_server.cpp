#include "ssh_server.h"
#include "auth/ssh_auth_password.h"
#include "auth/ssh_auth_publickey.h"
#include "auth/ssh_auth_keyboard_interactive.h"
#include "connection/ssh_port_forwarding.h"
#include "crypto/ssh_crypto_openssl.h"

#if YUAN_ENABLE_SSH_SFTP
#include "sftp/ssh_sftp_subsystem.h"
#endif
#include "protocol/ssh_message_codec.h"
#include "transport/ssh_version_exchange.h"
#include "transport/ssh_packet_codec.h"

#include "base/scope_guard.h"
#include "coroutine/completion_event.h"
#include "event/event_loop.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string_view>

namespace yuan::net::ssh
{
    namespace
    {
        bool contains_token_ci(const std::string & text, std::string_view token)
        {
            if (token.empty() || text.size() < token.size()) {
                return false;
            }

            for (size_t i = 0; i + token.size() <= text.size(); ++i) {
                size_t j = 0;
                while (j < token.size()) {
                    const auto lhs = static_cast<unsigned char>(text[i + j]);
                    const auto rhs = static_cast<unsigned char>(token[j]);
                    if (std::tolower(lhs) != std::tolower(rhs)) {
                        break;
                    }
                    ++j;
                }
                if (j == token.size()) {
                    return true;
                }
            }
            return false;
        }

        SshHostKeyType infer_host_key_type(const std::string & path)
        {
            if (contains_token_ci(path, "ed25519")) {
                return SshHostKeyType::ED25519;
            }
            if (contains_token_ci(path, "ecdsa") && contains_token_ci(path, "521")) {
                return SshHostKeyType::ECDSA_P521;
            }
            if (contains_token_ci(path, "ecdsa") && contains_token_ci(path, "384")) {
                return SshHostKeyType::ECDSA_P384;
            }
            if (contains_token_ci(path, "ecdsa")) {
                return SshHostKeyType::ECDSA_P256;
            }
            return SshHostKeyType::RSA;
        }

        // The connection coroutine owns this object. Readiness callbacks can
        // borrow it for one invocation but cannot keep the connection alive
        // or access the coroutine frame after it exits.
        class SessionOutput : public std::enable_shared_from_this<SessionOutput>
        {
        public:
            SessionOutput(std::shared_ptr<SshSession> session, SshHandler &handler)
                : session_(std::move(session)), handler_(handler)
            {
            }

            void send(const ByteBuffer &buffer)
            {
                auto &transport = session_->transport();
                auto packet = transport.encode_packet(
                    reinterpret_cast<const uint8_t *>(buffer.read_ptr()), buffer.readable_bytes());
                transport.increment_send_seq();
                if (auto connection = session_->client_connection()) {
                    connection->write_and_flush(packet);
                }
            }

            void flush()
            {
                for (const auto &buffer : session_->drain_outgoing()) {
                    send(buffer);
                }
            }

            void refresh_pty_watch()
            {
                const auto loop = session_->runtime().event_loop();
                const int fd = loop && session_->has_any_client_pty_processes()
                                   ? session_->first_pty_master_fd() : -1;
                if (pty_watch_.active() && fd == pty_watch_.fd()) {
                    return;
                }
                pty_watch_.reset();
                if (fd < 0) {
                    return;
                }
                pty_watch_ = loop->watch_fd(fd, IoEvent::read, [weak = weak_from_this()](IoEvent) {
                    if (auto output = weak.lock()) {
                        output->on_pty_readable();
                    }
                });
            }

            bool terminal_readiness_registered() const
            {
                if (!pty_watch_.active()) {
                    return false;
                }
                const auto fds = session_->terminal_output_fds();
                return fds.size() == 1 && fds.front() == pty_watch_.fd();
            }

        private:
            void on_pty_readable()
            {
                const auto connection = session_->client_connection();
                if (!connection || !connection->is_connected() ||
                    session_->state() == SshSession::State::disconnected) {
                    return;
                }
                session_->pump_all_pty_once(&handler_);
                flush();
                refresh_pty_watch();
            }

            std::shared_ptr<SshSession> session_;
            SshHandler &handler_;
            FdWatch pty_watch_;
        };
    }

    SshServer::SshServer()
        : config_(), crypto_(std::make_unique<SshCryptoOpenSSL>())
    {
    }

    SshServer::SshServer(const SshServerConfig & config)
        : config_(config), crypto_(std::make_unique<SshCryptoOpenSSL>())
    {
    }

    SshServer::~SshServer()
    {
        stop();
    }

    bool SshServer::init(int port)
    {
        config_.port = static_cast<uint16_t>(port);
        auto runtime = std::make_unique<NetworkRuntime>();
        owned_runtime_ = std::move(runtime);
        return init(port, *owned_runtime_);
    }

    bool SshServer::init(int port, NetworkRuntime & runtime)
    {
        config_.port = static_cast<uint16_t>(port);

        if (config_.enable_openssh_compat_profile) {
            config_.enable_builtin_terminal_handler = true;
            // Prefer conservative, widely interoperable algorithms in compat mode.
            config_.cipher_algorithms = {
                "aes256-ctr",
                "aes192-ctr",
                "aes128-ctr"
            };
            config_.mac_algorithms = {
                "hmac-sha2-256",
                "hmac-sha2-512",
                "hmac-sha1"
            };
            config_.compression_algorithms = {
                "none"
            };
        }

        init_default_algorithms();

        bool loaded_host_key = false;
        for (const auto &path : config_.host_key_paths) {
            // SshHostKeyProvider validates the PEM key and selects the
            // algorithm from the parsed OpenSSL key type.  The filename is
            // only a legacy hint and may be an arbitrary deployment name.
            loaded_host_key = host_key_provider_.load_key(path, infer_host_key_type(path)) || loaded_host_key;
        }

        if (!loaded_host_key && !config_.host_key_paths.empty()) {
            return false;
        }

        if (!config_.host_key_paths.empty()) {
            const auto loaded_algorithms = host_key_provider_.supported_algorithm_names();
            std::vector<std::string> usable_algorithms;
            for (const auto &name : config_.host_key_algorithms) {
                if (std::find(loaded_algorithms.begin(), loaded_algorithms.end(), name) != loaded_algorithms.end()) {
                    usable_algorithms.push_back(name);
                    continue;
                }
                if ((name == "ssh-rsa" || name == "rsa-sha2-256" || name == "rsa-sha2-512") &&
                    std::find(loaded_algorithms.begin(), loaded_algorithms.end(), "rsa-sha2-512") != loaded_algorithms.end()) {
                    usable_algorithms.push_back(name);
                }
            }
            config_.host_key_algorithms = std::move(usable_algorithms);
            if (config_.host_key_algorithms.empty()) {
                return false;
            }
        }

        if (config_.enable_sftp) {
#if YUAN_ENABLE_SSH_SFTP
            if (!file_system_) {
#ifdef _WIN32
                const std::string sftp_root = config_.sftp_root_dir.empty()
                                                  ? std::filesystem::current_path().string()
                                                  : config_.sftp_root_dir;
#else
                const std::string sftp_root = config_.sftp_root_dir.empty() ? "/" : config_.sftp_root_dir;
#endif
                file_system_ = std::make_unique<SshLocalFileSystem>(
                    sftp_root);
            }
            auto *fs = (file_system_).get();
            register_subsystem("sftp", [fs]()->std::unique_ptr<SshChannelHandler> {
                return std::make_unique<SshSftpSubsystem>(fs);
            });
#endif
        }

        if (!listener_.bind(config_.bind_address, port, runtime)) {
            return false;
        }

        return true;
    }

    void SshServer::serve()
    {
        running_.store(true, std::memory_order_relaxed);

        listener_.set_connection_handler(
            [this](AsyncConnectionContext ctx) {
                return handle_connection(std::move(ctx));
            });

        auto task = listener_.run_async();
        task.resume();
        task.detach();

        if (owned_runtime_) {
            owned_runtime_->run();
        }
    }

    void SshServer::stop()
    {
        bool expected = true;
        if (!running_.compare_exchange_strong(expected, false)) {
            return;
        }

        auto close = [this]() {
            listener_.close();
            session_mgr_.request_close_all();
        };
        auto runtime = listener_.runtime();
        if (!runtime || !runtime->run_in_loop_sync(close)) {
            close();
        }
        if (runtime && runtime->event_loop().is_running() && !runtime->is_in_loop_thread()) {
            session_mgr_.wait_until_empty();
        }

        if (owned_runtime_) {
            owned_runtime_->stop();
        }
    }

    void SshServer::register_subsystem(const std::string & name, SshConnectionManager::SubsystemFactory factory)
    {
        subsystem_factories_[name] = std::move(factory);
    }

    coroutine::Task<void> SshServer::handle_connection(AsyncConnectionContext ctx)
    {
        if (!running_.load(std::memory_order_relaxed)) {
            ctx.close();
            co_return;
        }
        auto *effective_handler = handler_ ? handler_ : &SshHandler::default_handler();
        if (!handler_ && config_.enable_builtin_terminal_handler) {
            effective_handler = &builtin_terminal_handler_;
        }

        auto session_owner = session_mgr_.open_session(this, config_.max_sessions);
        if (!session_owner) {
            std::cerr << "[ssh] session limit reached: " << session_mgr_.session_count()
                      << "/" << config_.max_sessions << '\n';
            ctx.close();
            co_return;
        }
        auto *session = session_owner.get();
        auto close_session = yuan::base::make_scope_exit([&ctx, &session_owner, this]() {
            ctx.close();
            session_owner->set_state(SshSession::State::disconnected);
            const auto id = session_owner->session_id();
            session_owner.reset();
            session_mgr_.remove_session(id);
        });
        session->transport() = SshTransport(&algo_registry_, (crypto_).get(), true);

        session->set_client_connection(ctx.connection());
        session->set_runtime(ctx.runtime_view());

        for (const auto & [
                              name,
                              factory
                          ] : subsystem_factories_) {
            session->connection_manager().register_subsystem(name, factory);
        }

        init_auth_methods(session);

        ByteBuffer recv_buf;

        // 1. Send server version
        auto server_version = session->transport().build_version_string(config_.software_version);
        session->transport().set_server_version(server_version.substr(0, server_version.size() - 2));
        {
            ByteBuffer version_buf{std::string_view(server_version)};
            auto w = co_await ctx.write_async(version_buf, config_.idle_timeout_ms);
            if (w.status != coroutine::IoStatus::success) {
                std::cerr << "[ssh] write server version failed, session=" << session->session_id() << '\n';
                co_return;
            }
            auto f = co_await ctx.flush_async(config_.idle_timeout_ms);
            if (f.status != coroutine::IoStatus::success) {
                std::cerr << "[ssh] flush server version failed, session=" << session->session_id() << '\n';
                co_return;
            }
        }

        // 2. Read client version
        {
            auto read_result = co_await ctx.read_async(config_.idle_timeout_ms);
            if (read_result.status != coroutine::IoStatus::success) {
                std::cerr << "[ssh] read client version failed, session=" << session->session_id() << '\n';
                co_return;
            }

            auto &data = read_result.data;
            auto version_end = SshVersionExchange::find_version_line_end(
                reinterpret_cast<const uint8_t *>(data.read_ptr()), data.readable_bytes());
            if (!version_end) {
                std::cerr << "[ssh] client version line incomplete, session=" << session->session_id() << '\n';
                co_return;
            }

            std::string version_line(data.read_ptr(), *version_end - 2);
            auto version_info = SshVersionExchange::parse_version_line(version_line);
            if (!version_info || !SshVersionExchange::is_valid_protocol_version(version_info->protocol_version)) {
                std::cerr << "[ssh] invalid client version, session=" << session->session_id() << '\n';
                co_return;
            }

            session->transport().set_client_version(version_info->raw_line);
            data.consume(*version_end);
            if (data.readable_bytes() > 0) {
                recv_buf.append(data);
            }
            session->set_state(SshSession::State::version_exchanged);
        }

        const auto auth_started_at = std::chrono::steady_clock::now();
        auto output = std::make_shared<SessionOutput>(session_owner, *effective_handler);

        // 3. Send KEXINIT
        output->send(session->transport().build_kex_init(config_));

        // 4. Main packet processing loop
        auto read_timeout_for_session = [&]()->uint32_t
        {
            uint32_t timeout_ms = config_.idle_timeout_ms;
            const bool needs_responsive_pump =
                (session->has_any_pty_processes() && !output->terminal_readiness_registered()) ||
                session->connection_manager().channel_count() > 1 ||
                session->connection_manager().has_remote_forwards() ||
                session->has_pending_forwarded_tcpip_open();
            if (needs_responsive_pump && (timeout_ms == 0 || timeout_ms > 2)) {
                timeout_ms = 2;
            }
            return timeout_ms;
        };

        auto pump_async_and_flush = [&]()
        {
            session->connection_manager().poll_async_tasks();
            auto forwarded_opens = session->drain_pending_forwarded_tcpip_open();
            for (auto &open_packet : forwarded_opens) {
                output->send(open_packet);
            }
            session->flush_channel_pending_data();
            session->pump_all_pty_once(effective_handler);
            output->refresh_pty_watch();
            output->flush();
        };

        while (session->state() != SshSession::State::disconnected && running_.load(std::memory_order_relaxed)) {
            if (config_.auth_timeout_ms > 0 &&
                session->state() != SshSession::State::auth_success &&
                session->state() != SshSession::State::active) {
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - auth_started_at).count();
                if (elapsed >= static_cast<int64_t>(config_.auth_timeout_ms)) {
                    goto session_end;
                }
            }
            if (recv_buf.readable_bytes() == 0) {
                auto read_result = co_await ctx.read_async(read_timeout_for_session());
                if (read_result.status == coroutine::IoStatus::success) {
                    recv_buf.append(read_result.data);
                } else if (read_result.status == coroutine::IoStatus::timed_out) {
                    pump_async_and_flush();
                    continue;
                } else {
                    break;
                }
            }

            session->connection_manager().poll_async_tasks();
            auto forwarded_opens = session->drain_pending_forwarded_tcpip_open();
            for (auto &open_packet : forwarded_opens) {
                output->send(open_packet);
            }

            while (recv_buf.readable_bytes() > 0) {
                if (!running_.load(std::memory_order_relaxed)) {
                    goto session_end;
                }
                auto parse = session->transport().try_parse_packet(recv_buf);
                if (parse.invalid) {
                    auto disc = session->build_disconnect(
                        SshDisconnectReason::SSH_DISCONNECT_PROTOCOL_ERROR, "Invalid SSH packet");
                    output->send(disc);
                    goto session_end;
                }
                if (!parse.complete) {
                    auto read_result = co_await ctx.read_async(read_timeout_for_session());
                    if (read_result.status == coroutine::IoStatus::success) {
                        recv_buf.append(read_result.data);
                    } else if (read_result.status == coroutine::IoStatus::timed_out) {
                        pump_async_and_flush();
                    } else {
                        goto session_end;
                    }
                    continue;
                }

                auto payload = session->transport().decode_packet(
                    reinterpret_cast<const uint8_t *>(recv_buf.read_ptr()), parse.total_bytes);
                session->transport().increment_recv_seq();

                if (!payload) {
                    auto disc = session->build_disconnect(
                        SshDisconnectReason::SSH_DISCONNECT_MAC_ERROR, "Decryption failed");
                    output->send(disc);
                    goto session_end;
                }

                recv_buf.consume(parse.total_bytes);

                session->connection_manager().poll_async_tasks();
                auto forwarded_opens = session->drain_pending_forwarded_tcpip_open();
                for (auto &open_packet : forwarded_opens) {
                    output->send(open_packet);
                }

                if (payload->empty()) {
                    continue;
                }

                auto msg_type = static_cast<SshMessageType>((*payload)[0]);

                // Handle DISCONNECT from any state
                if (msg_type == SshMessageType::SSH_MSG_DISCONNECT) {
                    session->set_state(SshSession::State::disconnected);
                    goto session_end;
                }

                // Handle KEXINIT from any state
                if (msg_type == SshMessageType::SSH_MSG_KEXINIT) {
                    if (session->state() != SshSession::State::version_exchanged) {
                        session->set_pre_rekey_state(session->state());
                        session->transport().reset_for_rekey();
                    }

                    session->transport().set_peer_kex_init_raw(*payload);

                    auto kex_init = SshMessageCodec::decode_kex_init(payload->data(), payload->size());
                    if (kex_init) {
                        auto negotiated = session->transport().process_kex_init(*kex_init, config_);
                        if (!negotiated) {
                            goto session_end;
                        }

                        const auto &kex_list = kex_init->kex_algorithms;
                        const bool peer_supports_strict =
                            (kex_list.find("kex-strict-c-v00@openssh.com") != std::string::npos);
                        const bool server_supports_strict = std::find(
                            config_.kex_algorithms.begin(),
                            config_.kex_algorithms.end(),
                            "kex-strict-s-v00@openssh.com") != config_.kex_algorithms.end();
                        session->set_kex_strict_mode(peer_supports_strict && server_supports_strict);

                        auto *host_key_algorithm = host_key_provider_.find_algorithm(negotiated->host_key_name);
                        if (!host_key_algorithm) {
                            goto session_end;
                        }
                        session->transport().set_host_key_algorithm(host_key_algorithm);

                        // For rekey, send our KEXINIT in response
                        if (session->pre_rekey_state() != SshSession::State::connected) {
                            auto kex_init_buf = session->transport().build_kex_init(config_);
                            output->send(kex_init_buf);
                        }

                        session->set_state(SshSession::State::kex_init);
                    }
                    continue;
                }

                // Handle DH/ECDH init when in kex_init
                if (session->state() == SshSession::State::kex_init &&
                    (msg_type == SshMessageType::SSH_MSG_KEX_ECDH_INIT ||
                     msg_type == SshMessageType::SSH_MSG_KEXDH_INIT ||
                     static_cast<uint8_t>((*payload)[0]) == 30)) {
                    // libstdc++ treats enum values with duplicated underlying value
                    // as the first declared enumerator during comparisons.
                    // Here we must branch by raw packet type byte to correctly handle
                    // ECDH (30) vs DH (30 legacy alias) init payload formats.
                    const uint8_t msg_type_raw = (*payload)[0];
                    if (session->transport().consume_pending_kex_guess()) {
                        continue;
                    }

                    std::optional<std::vector<uint8_t>> client_public;
                    if (msg_type_raw == 30) {
                        auto ecdh_init = SshMessageCodec::decode_kex_ecdh_init(payload->data(), payload->size());
                        if (ecdh_init) {
                            client_public = std::move(ecdh_init->client_public_key);
                        }
                    } else {
                        size_t offset = 1;
                        client_public = SshMessageCodec::read_mpint(payload->data(), payload->size(), offset);
                    }

                    if (client_public) {
                        auto reply = session->transport().process_kex_init_message(
                            *client_public,
                            session->transport().client_version(),
                            session->transport().server_version());
                        if (reply) {
                            auto reply_buf = SshMessageCodec::encode_kex_ecdh_reply(*reply);
                            output->send(reply_buf);

                            auto newkeys_buf = SshMessageCodec::encode_newkeys();
                            output->send(newkeys_buf);

                            // Do NOT call process_newkeys() here.
                            // New keys are activated when client's NEWKEYS is received,
                            // ensuring old keys are used for receiving until then.
                            session->set_state(SshSession::State::newkeys);
                        } else {
                            goto session_end;
                        }
                    } else {
                        goto session_end;
                    }
                    continue;
                }

                // Handle NEWKEYS from client — activate new keys
                if (msg_type == SshMessageType::SSH_MSG_NEWKEYS) {
                    if (session->kex_strict_mode()) {
                        session->transport().reset_packet_sequences();
                    }
                    session->transport().process_newkeys();

                    // RFC 8308: advertise the signature algorithms accepted
                    // for user authentication.  Modern OpenSSH clients (in
                    // particular Windows OpenSSH 9.x) use this extension to
                    // decide whether rsa-sha2-256/512 can be used.  Without
                    // it they may reject an otherwise valid RSA key with
                    // "no mutual signature algorithm" before sending the
                    // actual USERAUTH request.
                    if (session->pre_rekey_state() == SshSession::State::connected ||
                        session->pre_rekey_state() == SshSession::State::version_exchanged) {
                        ByteBuffer ext_info;
                        ext_info.append_u8(7); // SSH_MSG_EXT_INFO
                        SshMessageCodec::write_uint32(ext_info, 1);
                        SshMessageCodec::write_string(ext_info, "server-sig-algs");
                        SshMessageCodec::write_string(
                            ext_info,
                            "rsa-sha2-512,rsa-sha2-256,ssh-rsa,ssh-ed25519,"
                            "ecdsa-sha2-nistp256,ecdsa-sha2-nistp384,ecdsa-sha2-nistp521");
                        output->send(ext_info);
                    }

                    if (session->pre_rekey_state() != SshSession::State::connected &&
                        session->pre_rekey_state() != SshSession::State::version_exchanged) {
                        // Rekey completed — restore pre-rekey state
                        session->set_state(session->pre_rekey_state());
                        session->set_pre_rekey_state(SshSession::State::connected);
                    } else {
                        // Initial KEX completed
                        session->set_state(SshSession::State::newkeys);
                    }
                    continue;
                }

                // Handle IGNORE and DEBUG silently
                if (msg_type == SshMessageType::SSH_MSG_IGNORE ||
                    msg_type == SshMessageType::SSH_MSG_DEBUG) {
                    continue;
                }

                // Dispatch non-KEX messages to session.  Keep the attempt
                // count so auth_failure_delay_ms only applies to an actual
                // failed authentication.  Public-key authentication has a
                // deliberate probe (NEED_MORE) followed by a signed request;
                // delaying that intermediate state adds needless latency to
                // every successful RSA/Ed25519 login.
                const uint32_t auth_attempts_before = session->authenticator().auth_attempts();
                session->dispatch(msg_type, *payload, effective_handler);

                // Send responses based on session state changes
                if (session->state() == SshSession::State::auth_start) {
                    auto accept = session->build_service_accept(SSH_SERVICE_USERAUTH);
                    output->send(accept);
                    if (!config_.banner.empty()) {
                        auto banner = session->build_userauth_banner(config_.banner);
                        output->send(banner);
                    }
                } else if (session->state() == SshSession::State::auth_success) {
                    auto success = session->build_userauth_success();
                    output->send(success);

                    effective_handler->on_session_opened(session);
                } else if (session->state() == SshSession::State::auth_need_more) {
                    auto pending = session->authenticator().pending_auth_response();
                    if (pending == SshAuthenticator::PendingAuthResponse::pk_ok) {
                        auto pk_ok = session->build_userauth_pk_ok(
                            session->authenticator().pending_pk_algo(),
                            session->authenticator().pending_pk_key_blob());
                        output->send(pk_ok);
                    } else if (pending == SshAuthenticator::PendingAuthResponse::info_request) {
                        auto *method = session->authenticator().active_method();
                        SshUserauthInfoRequestMessage info_req;
                        if (method) {
                            info_req = method->build_challenge(session, session->authenticator().username());
                        }
                        auto info_buf = session->build_userauth_info_request(info_req);
                        output->send(info_buf);
                    }
                } else if (session->state() == SshSession::State::authenticating &&
                           session->authenticator().auth_attempts() > auth_attempts_before) {
                    if (config_.auth_failure_delay_ms > 0 &&
                        session->authenticator().current_method() != "none") {
                        auto connection = ctx.connection();
                        if (!connection->is_connected()) {
                            goto session_end;
                        }
                        coroutine::CompletionEvent disconnected;
                        disconnected.bind_loop(ctx.runtime_view());
                        const auto waiter = connection->add_event_waiter(
                            ConnectionEvent::closed, [disconnected](Connection &) mutable { disconnected.notify(); });
                        const auto remove_waiter = yuan::base::make_scope_exit([connection, waiter]() {
                            connection->remove_event_waiter(waiter);
                        });
                        if (!(co_await disconnected.wait_for(ctx.runtime_view(), config_.auth_failure_delay_ms))) {
                            goto session_end;
                        }
                    }
                    auto failure = session->build_userauth_failure(false);
                    output->send(failure);
                }

                output->flush();
                output->refresh_pty_watch();
            }

            if (session->has_any_pty_processes()) {
                if (session->pump_all_pty_once(effective_handler)) {
                    output->flush();
                }
                output->refresh_pty_watch();
            }
        }

    session_end:
        output.reset();
        ctx.close();
        effective_handler->on_session_closed(session);
    }

    void SshServer::init_default_algorithms()
    {
        // Algorithm registrations are done in the algorithm registry implementation
        // The registry is populated with factory functions for each algorithm
        algo_registry_.register_defaults();
    }

    void SshServer::init_auth_methods(SshSession * session)
    {
        for (const auto &method_name : config_.auth_methods) {
            if (method_name == "password") {
                session->authenticator().register_method(std::make_unique<SshAuthPassword>());
            } else if (method_name == "publickey") {
                session->authenticator().register_method(std::make_unique<SshAuthPublickey>((crypto_).get()));
            } else if (method_name == "keyboard-interactive") {
                session->authenticator().register_method(std::make_unique<SshAuthKeyboardInteractive>());
            }
        }
    }
}
