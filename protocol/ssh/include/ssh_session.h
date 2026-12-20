#ifndef __NET_SSH_SSH_SESSION_H__
#define __NET_SSH_SSH_SESSION_H__

#include "auth/ssh_authenticator.h"
#include "connection/ssh_connection_manager.h"
#include "connection/ssh_pty_process.h"
#include "connection/ssh_terminal_bridge.h"
#include "protocol/ssh_constants.h"
#include "protocol/ssh_structures.h"
#include "transport/ssh_transport.h"
#include "base/buffer/byte_buffer.h"
#include "coroutine/runtime_view.h"
#include "net/connection/connection.h"
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace yuan::net::ssh
{
    using ::yuan::buffer::ByteBuffer;

    class SshHandler;
    class SshServer;

    class SshSession
    {
    public:
        enum class State {
            connected,
            version_exchanged,
            kex_init,
            kex_in_progress,
            newkeys,
            auth_start,
            authenticating,
            auth_need_more,
            auth_success,
            active,
            disconnected
        };

        SshSession(uint64_t session_id, SshServer *server);
        ~SshSession();

        SshSession(const SshSession &) = delete;
        SshSession &operator=(const SshSession &) = delete;

        uint64_t session_id() const
        {
            return session_id_;
        }
        State state() const
        {
            return state_;
        }
        void set_state(State s)
        {
            state_ = s;
        }

        State pre_rekey_state() const
        {
            return pre_rekey_state_;
        }
        void set_pre_rekey_state(State s)
        {
            pre_rekey_state_ = s;
        }

        bool kex_strict_mode() const
        {
            return kex_strict_mode_;
        }
        void set_kex_strict_mode(bool v)
        {
            kex_strict_mode_ = v;
        }

        const std::string &username() const
        {
            return authenticator_.username();
        }
        const std::vector<uint8_t> &session_id_proto() const
        {
            return transport_.session_id();
        }
        bool authenticated() const
        {
            return authenticator_.authenticated();
        }

        SshTransport &transport()
        {
            return transport_;
        }
        SshAuthenticator &authenticator()
        {
            return authenticator_;
        }
        SshConnectionManager &connection_manager()
        {
            return conn_mgr_;
        }

        NonOwningPtr<SshServer> server()
        {
            return server_;
        }

        NonOwningPtr<const SshServer> server() const
        {
            return server_;
        }

        void set_client_connection(const std::shared_ptr<net::Connection> &conn)
        {
            client_conn_owner_ = conn;
            client_conn_ = conn ? &*conn : nullptr;
        }
        void set_client_connection(net::Connection *conn)
        {
            client_conn_owner_.reset();
            client_conn_ = conn;
        }

        std::shared_ptr<net::Connection> client_connection() const
        {
            return client_conn_owner_.lock();
        }

        void set_runtime(coroutine::RuntimeView rv)
        {
            runtime_ = rv;
            conn_mgr_.set_runtime(rv);
        }

        coroutine::RuntimeView runtime() const
        {
            return runtime_;
        }

        void dispatch(SshMessageType msg_type, const std::vector<uint8_t> &payload, SshHandler *handler);

        void enqueue_outgoing(ByteBuffer buf);
        std::vector<ByteBuffer> drain_outgoing();
        void flush_channel_pending_data();
        void enqueue_pending_forwarded_tcpip_open(ByteBuffer buf);
        bool has_pending_forwarded_tcpip_open() const;
        std::vector<ByteBuffer> drain_pending_forwarded_tcpip_open();
        void register_pty_process(uint32_t channel_remote_id, std::unique_ptr<SshPtyProcess> process);
        bool has_pty_process(uint32_t channel_remote_id) const;
        bool has_any_pty_processes() const;
        bool has_any_client_pty_processes() const;
        int first_pty_master_fd() const;
        std::vector<int> terminal_output_fds() const;
        bool pump_pty_once(uint32_t channel_remote_id, SshHandler *handler);
        bool pump_all_pty_once(SshHandler *handler);
        void shutdown_pty_for_channel(uint32_t channel_remote_id);
        void shutdown_all_pty_processes();

        void set_authorized_key_restrictions(bool no_pty,
                                             std::string forced_command,
                                             bool no_port_forwarding = false,
                                             bool no_agent_forwarding = false,
                                             bool no_x11_forwarding = false,
                                             std::vector<std::string> permitopen = {},
                                             std::vector<std::string> permitlisten = {})
        {
            authorized_key_no_pty_ = no_pty;
            authorized_key_forced_command_ = std::move(forced_command);
            authorized_key_no_port_forwarding_ = no_port_forwarding;
            authorized_key_no_agent_forwarding_ = no_agent_forwarding;
            authorized_key_no_x11_forwarding_ = no_x11_forwarding;
            authorized_key_permitopen_ = std::move(permitopen);
            authorized_key_permitlisten_ = std::move(permitlisten);
        }

        void clear_authorized_key_restrictions()
        {
            authorized_key_no_pty_ = false;
            authorized_key_forced_command_.clear();
            authorized_key_no_port_forwarding_ = false;
            authorized_key_no_agent_forwarding_ = false;
            authorized_key_no_x11_forwarding_ = false;
            authorized_key_permitopen_.clear();
            authorized_key_permitlisten_.clear();
        }

        bool authorized_key_no_pty() const
        {
            return authorized_key_no_pty_;
        }

        bool has_authorized_key_forced_command() const
        {
            return !authorized_key_forced_command_.empty();
        }

        bool authorized_key_no_port_forwarding() const
        {
            return authorized_key_no_port_forwarding_;
        }

        bool authorized_key_no_agent_forwarding() const
        {
            return authorized_key_no_agent_forwarding_;
        }

        bool authorized_key_no_x11_forwarding() const
        {
            return authorized_key_no_x11_forwarding_;
        }

        const std::string &authorized_key_forced_command() const
        {
            return authorized_key_forced_command_;
        }

        const std::vector<std::string> &authorized_key_permitopen() const
        {
            return authorized_key_permitopen_;
        }

        const std::vector<std::string> &authorized_key_permitlisten() const
        {
            return authorized_key_permitlisten_;
        }

        ByteBuffer build_service_accept(const std::string &service_name) const;
        ByteBuffer build_userauth_banner(const std::string &message) const;
        ByteBuffer build_userauth_success() const;
        ByteBuffer build_userauth_failure(bool partial_success) const;
        ByteBuffer build_userauth_pk_ok(const std::string &algo, const std::vector<uint8_t> &key_blob) const;
        ByteBuffer build_userauth_info_request(const SshUserauthInfoRequestMessage &msg) const;
        ByteBuffer build_disconnect(SshDisconnectReason reason, const std::string &description) const;

    private:
        void handle_service_request(const std::vector<uint8_t> &payload, SshHandler *handler);
        void handle_userauth_request(const std::vector<uint8_t> &payload, SshHandler *handler);
        void handle_userauth_info_response(const std::vector<uint8_t> &payload, SshHandler *handler);
        void handle_connection_message(SshMessageType msg_type, const std::vector<uint8_t> &payload, SshHandler *handler);
        uint64_t session_id_;
        SshServer *server_;
        State state_ = State::connected;
        State pre_rekey_state_ = State::connected;

        SshTransport transport_;
        SshAuthenticator authenticator_;
        SshConnectionManager conn_mgr_;

        std::weak_ptr<net::Connection> client_conn_owner_;
        net::Connection *client_conn_ = nullptr;
        coroutine::RuntimeView runtime_;

        std::mutex outgoing_mutex_;
        std::deque<ByteBuffer> outgoing_;

        mutable std::mutex pending_forwarded_open_mutex_;
        std::deque<ByteBuffer> pending_forwarded_opens_;

        std::unique_ptr<SshTerminalBridge> terminal_bridge_;
        bool kex_strict_mode_ = false;
        bool authorized_key_no_pty_ = false;
        bool authorized_key_no_port_forwarding_ = false;
        bool authorized_key_no_agent_forwarding_ = false;
        bool authorized_key_no_x11_forwarding_ = false;
        std::string authorized_key_forced_command_;
        std::vector<std::string> authorized_key_permitopen_;
        std::vector<std::string> authorized_key_permitlisten_;
    };

    class SshSessionManager
    {
    public:
        SshSessionManager() = default;
        ~SshSessionManager() = default;

        SshSession *create_session(SshServer *server);
        SshSession *find_session(uint64_t session_id);
        void remove_session(uint64_t session_id);
        void close_all();

        uint32_t session_count() const;
        bool session_limit_reached(uint32_t max_sessions) const;

    private:
        friend class SshServer;

        static bool request_close(const std::shared_ptr<SshSession> &session);
        std::shared_ptr<SshSession> open_session(SshServer *server, uint32_t max_sessions);
        void request_close_all();
        void wait_until_empty();
        mutable std::mutex mutex_;
        std::condition_variable sessions_changed_;
        std::unordered_map<uint64_t, std::shared_ptr<SshSession>> sessions_;
        uint64_t next_session_id_ = 1;
    };
}

#endif
