#include "ssh_server_handler.h"

#include "net/acceptor/acceptor_factory.h"
#include "net/socket/socket.h"
#include "ssh_server.h"

#include <utility>
namespace yuan::release_ssh
{

    StaticCredentialSshHandler::StaticCredentialSshHandler(std::string username,
                                                           std::string password,
                                                           bool enable_password_auth,
                                                           bool enable_port_forwarding)
        : username_(std::move(username)),
          password_(std::move(password)),
          enable_password_auth_(enable_password_auth),
          enable_port_forwarding_(enable_port_forwarding)
    {
    }

    yuan::net::ssh::SshAuthResult StaticCredentialSshHandler::on_authenticate(
        yuan::net::ssh::SshSession *,
        const std::string &username,
        const std::string &method,
        const yuan::net::ssh::SshAuthCredentials &credentials)
    {
        if (username != username_) {
            return yuan::net::ssh::SshAuthResult::FAILURE;
        }
        if (method != "password" || !enable_password_auth_) {
            return yuan::net::ssh::SshAuthResult::FAILURE;
        }
        return credentials.password == password_
                   ? yuan::net::ssh::SshAuthResult::SUCCESS
                   : yuan::net::ssh::SshAuthResult::FAILURE;
    }

    bool StaticCredentialSshHandler::allow_builtin_auth_fallback(
        yuan::net::ssh::SshSession *,
        const std::string &username,
        const std::string &method,
        const yuan::net::ssh::SshAuthCredentials &) const
    {
        // Public keys are checked by the protocol layer against
        // authorized_keys, but the SSH login name still has to match the
        // release account.  Without this guard a valid key could log in as
        // an arbitrary SSH username because the generic key verifier does
        // not own application account policy.
        if (method == "publickey") {
            return username == username_;
        }
        return true;
    }

    bool StaticCredentialSshHandler::on_channel_open(yuan::net::ssh::SshSession *,
                                                     const std::string &channel_type,
                                                     yuan::net::ssh::SshChannel *)
    {
        if (channel_type == yuan::net::ssh::SSH_CHANNEL_SESSION) {
            return true;
        }
        if (channel_type == yuan::net::ssh::SSH_CHANNEL_DIRECT_TCPIP) {
            return enable_port_forwarding_;
        }
        return false;
    }

    bool StaticCredentialSshHandler::on_direct_tcpip(yuan::net::ssh::SshSession *,
                                                     yuan::net::ssh::SshChannel *,
                                                     const std::string &,
                                                     uint16_t)
    {
        return enable_port_forwarding_;
    }

    bool StaticCredentialSshHandler::on_pty_request(yuan::net::ssh::SshSession *,
                                                    yuan::net::ssh::SshChannel *,
                                                    const std::string &,
                                                    uint32_t,
                                                    uint32_t,
                                                    uint32_t,
                                                    uint32_t,
                                                    const std::vector<uint8_t> &)
    {
        return true;
    }

    bool StaticCredentialSshHandler::on_shell_request(yuan::net::ssh::SshSession *,
                                                      yuan::net::ssh::SshChannel *)
    {
        return true;
    }

    bool StaticCredentialSshHandler::on_exec_request(yuan::net::ssh::SshSession *session,
                                                     yuan::net::ssh::SshChannel *channel,
                                                     const std::string &)
    {
        // Execution is launched by SshTerminalBridge after this callback.
        // Blocking here with popen() would stop the event loop while a VS
        // Code Server process is running.
        return session != nullptr && channel != nullptr;
    }

    bool StaticCredentialSshHandler::on_env_request(yuan::net::ssh::SshSession *,
                                                    yuan::net::ssh::SshChannel *,
                                                    const std::string &,
                                                    const std::string &)
    {
        return true;
    }

    bool StaticCredentialSshHandler::enable_builtin_exec_bridge() const
    {
        return true;
    }

    bool StaticCredentialSshHandler::on_global_request(yuan::net::ssh::SshSession *,
                                                       const std::string &request_name,
                                                       const std::vector<uint8_t> &)
    {
        return request_name == "keepalive@openssh.com" || request_name == "no-more-sessions@openssh.com";
    }

    uint16_t StaticCredentialSshHandler::on_tcpip_forward(yuan::net::ssh::SshSession *session,
                                                          const std::string &bind_addr,
                                                          uint16_t bind_port)
    {
        if (!enable_port_forwarding_ || !session || !session->server()) {
            return 0;
        }

        auto runtime = session->server()->runtime();
        if (!runtime) {
            return 0;
        }

        yuan::net::Socket socket(bind_addr, bind_port);
        if (!socket.valid()) {
            return 0;
        }
#ifdef _WIN32
        socket.set_reuse(true, true);
#else
        socket.set_reuse(true);
#endif
        socket.set_non_blocking(true);
        if (!socket.bind()) {
            return 0;
        }

        const uint16_t allocated_port = static_cast<uint16_t>(socket.local_address().get_port());
        auto acceptor = yuan::net::create_stream_acceptor(std::move(socket));
        if (!acceptor || !acceptor->listen()) {
            return 0;
        }

        runtime->register_acceptor(*acceptor, {});

        std::lock_guard<std::mutex> lock(remote_listener_mutex_);
        std::shared_ptr<yuan::net::StreamAcceptor> shared_acceptor = std::move(acceptor);
        pending_remote_listeners_[forward_key(bind_addr, allocated_port)] = std::move(shared_acceptor);
        return allocated_port;
    }

    void StaticCredentialSshHandler::on_cancel_tcpip_forward(yuan::net::ssh::SshSession *,
                                                             const std::string &bind_addr,
                                                             uint16_t bind_port)
    {
        std::shared_ptr<yuan::net::StreamAcceptor> acceptor;
        {
            std::lock_guard<std::mutex> lock(remote_listener_mutex_);
            auto it = pending_remote_listeners_.find(forward_key(bind_addr, bind_port));
            if (it != pending_remote_listeners_.end()) {
                acceptor = std::move(it->second);
                pending_remote_listeners_.erase(it);
            }
        }
        if (acceptor) {
            acceptor->close();
        }
    }

    std::shared_ptr<yuan::net::StreamAcceptor> StaticCredentialSshHandler::on_forwarded_tcpip_listener(
        yuan::net::ssh::SshSession *,
        const std::string &bind_addr,
        uint16_t bind_port)
    {
        std::lock_guard<std::mutex> lock(remote_listener_mutex_);
        auto it = pending_remote_listeners_.find(forward_key(bind_addr, bind_port));
        if (it == pending_remote_listeners_.end()) {
            return {};
        }
        auto acceptor = std::move(it->second);
        pending_remote_listeners_.erase(it);
        return acceptor;
    }

    std::string StaticCredentialSshHandler::forward_key(const std::string &bind_addr, uint16_t bind_port)
    {
        return bind_addr + ":" + std::to_string(bind_port);
    }
}
