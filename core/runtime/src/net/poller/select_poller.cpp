#include "net/poller/select_poller.h"

#include "base/platform.h"
#include "base/time.h"
#include "logger.h"

#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <sys/select.h>
#endif

namespace yuan::net
{
    class SelectPoller::HelperData
    {
    public:
        struct EntryMeta
        {
            IoEvent events = IoEvent::none;
            uint64_t generation = 0;
        };

        fd_set reads_{};
        fd_set writes_{};
        fd_set excepts_{};
        std::unordered_map<int, EntryMeta> sockets_;
    };

#ifdef _WIN32
    namespace
    {
        bool is_valid_socket_fd(const int fd)
        {
            if (fd < 0) {
                return false;
            }
            int socket_type = 0;
            int len = static_cast<int>(sizeof(socket_type));
            return ::getsockopt(fd, SOL_SOCKET, SO_TYPE, reinterpret_cast<char *>(&socket_type), &len) == 0;
        }
    } // namespace
#endif

    SelectPoller::SelectPoller()
        : data_(std::make_unique<HelperData>())
    {
    }

    SelectPoller::~SelectPoller() = default;

    bool SelectPoller::init()
    {
        return true;
    }

    uint64_t SelectPoller::poll(uint32_t timeout_ms, std::vector<PollEvent> &events)
    {
        auto queue_close_event = [&events](int fd, const HelperData::EntryMeta &meta) {
            IoEvent revents = meta.events & (IoEvent::read | IoEvent::write);
            if (!any_event(revents)) {
                revents = meta.events & IoEvent::except;
            }
            if (!any_event(revents)) {
                return;
            }
            events.push_back(PollEvent{ fd, revents, meta.generation });
        };

        FD_ZERO(&data_->reads_);
        FD_ZERO(&data_->writes_);
        FD_ZERO(&data_->excepts_);

        int max_fd = 0;
        bool has_fd = false;
        for (auto it = data_->sockets_.begin(); it != data_->sockets_.end();) {
            const int fd = it->first;
            const auto &meta = it->second;
            if (fd < 0) {
                LOG_WARN("select poll skip invalid fd: {}", fd);
                queue_close_event(fd, meta);
                it = data_->sockets_.erase(it);
                continue;
            }

            if (has_event(meta.events, IoEvent::read)) {
#ifdef _WIN32
                if (data_->reads_.fd_count >= FD_SETSIZE) {
                    LOG_WARN("select poll read set full, FD_SETSIZE: {}, sockets: {}", FD_SETSIZE, data_->sockets_.size());
                    break;
                }
#endif
                FD_SET(fd, &data_->reads_);
                has_fd = true;
                if (fd > max_fd) {
                    max_fd = fd;
                }
            }

            if (has_event(meta.events, IoEvent::write)) {
#ifdef _WIN32
                if (data_->writes_.fd_count >= FD_SETSIZE || data_->excepts_.fd_count >= FD_SETSIZE) {
                    LOG_WARN("select poll write/except set full, FD_SETSIZE: {}, sockets: {}", FD_SETSIZE, data_->sockets_.size());
                    break;
                }
#endif
                FD_SET(fd, &data_->writes_);
                FD_SET(fd, &data_->excepts_);
                has_fd = true;
                if (fd > max_fd) {
                    max_fd = fd;
                }
            }

            if (has_event(meta.events, IoEvent::except)) {
#ifdef _WIN32
                if (data_->excepts_.fd_count >= FD_SETSIZE) {
                    LOG_WARN("select poll except set full, FD_SETSIZE: {}, sockets: {}", FD_SETSIZE, data_->sockets_.size());
                    break;
                }
#endif
                FD_SET(fd, &data_->excepts_);
                has_fd = true;
                if (fd > max_fd) {
                    max_fd = fd;
                }
            }

            ++it;
        }

        if (!has_fd) {
            return base::time::steady_now_ms();
        }

        timeval tv{};
        tv.tv_sec = static_cast<long>(timeout_ms / 1000);
        tv.tv_usec = static_cast<long>((timeout_ms % 1000) * 1000);

        const int ret = ::select(max_fd + 1, &data_->reads_, &data_->writes_, &data_->excepts_, &tv);
        const uint64_t tm = base::time::steady_now_ms();
        if (ret <= 0) {
            if (ret < 0) {
#ifdef _WIN32
                bool removed_invalid = false;
                for (auto it = data_->sockets_.begin(); it != data_->sockets_.end();) {
                    if (!is_valid_socket_fd(it->first)) {
                        const int fd = it->first;
                        const int err = platform::GetLastNativeError();
                        LOG_WARN("select poll remove invalid socket, fd: {}, wsa_error: {}", fd, err);
                        queue_close_event(fd, it->second);
                        it = data_->sockets_.erase(it);
                        removed_invalid = true;
                    } else {
                        ++it;
                    }
                }
                if (removed_invalid) {
                    return tm;
                }
                LOG_WARN("select poll failed, ret: {}, wsa_error: {}, sockets: {}", ret, platform::GetLastNativeError(), data_->sockets_.size());
#else
                LOG_WARN("select poll failed, ret: {}", ret);
#endif
            }
            return tm;
        }

        for (const auto &[fd, meta] : data_->sockets_) {
            IoEvent ev = IoEvent::none;
            if (FD_ISSET(fd, &data_->reads_)) {
                ev |= IoEvent::read;
            }
            if (FD_ISSET(fd, &data_->writes_)) {
                ev |= IoEvent::write;
            }
            if (FD_ISSET(fd, &data_->excepts_)) {
                const IoEvent requested = meta.events & (IoEvent::read | IoEvent::write);
                ev |= any_event(requested) ? requested : IoEvent::except;
            }
            if (any_event(ev)) {
                events.push_back(PollEvent{ fd, ev, meta.generation });
            }
        }

        return tm;
    }

    void SelectPoller::update(int fd, IoEvent events, uint64_t generation)
    {
        if (fd < 0) {
            return;
        }
        if (!any_event(events)) {
            remove(fd);
        } else {
            data_->sockets_[fd] = HelperData::EntryMeta{ events, generation };
        }
    }

    void SelectPoller::remove(int fd)
    {
        data_->sockets_.erase(fd);
    }
} // namespace yuan::net
