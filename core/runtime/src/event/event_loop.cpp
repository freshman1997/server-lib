#include "event/event_loop.h"

#include "base/platform.h"
#include "base/sync/spinlock.h"
#include "logger.h"
#include "net/connection/connection.h"
#include "net/poller/poller.h"
#include "net/socket/inet_address.h"
#include "timer/timer_manager.h"

#include <atomic>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <fcntl.h>
#include <future>
#include <mutex>
#include <queue>
#include <ranges>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <io.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <unistd.h>
#endif

namespace yuan::net
{
    namespace
    {
        constexpr uint32_t kInitialIdlePollTimeoutMs = 1;
        constexpr uint32_t kMaxIdlePollTimeoutMs = 50;
        constexpr uint32_t kActiveTimerPollTimeoutCapMs = kMaxIdlePollTimeoutMs;
        constexpr uint32_t kEventDispatchBudgetMs = 8;
        constexpr uint32_t kIdleBackoffShiftSaturation = 6;
    } // namespace

    class EventLoop::HelperData
    {
    public:
        enum class State : uint8_t
        {
            created,
            running,
            stopping,
            stopped,
        };

        struct WatchEntry
        {
            int fd = -1;
            IoEvent events = IoEvent::none;
            uint64_t generation = 0;
            IoCallback callback;
        };

        HelperData() = default;
        HelperData(const HelperData &) = delete;
        HelperData &operator=(const HelperData &) = delete;

        std::shared_ptr<int> alive_token_ = std::make_shared<int>(1);
        std::atomic_bool quit_{false};
        std::atomic_bool loop_running_{false};
        std::atomic<State> state_{State::created};
        mutable std::mutex lifecycle_mutex_;
        mutable std::condition_variable lifecycle_cv_;
        mutable std::recursive_mutex setup_mutex_;
        std::atomic_size_t watch_count_{0};
        std::atomic_bool has_pending_callbacks_{false};
        std::atomic_bool has_pending_coroutines_{false};
        Poller *poller_ = nullptr;
        timer::TimerManager *timer_manager_ = nullptr;
        yuan::base::Spinlock spinlock_;
        std::unordered_map<int, WatchEntry> watches_;
        std::queue<std::function<void()>> pending_callbacks_;
        std::queue<std::coroutine_handle<>> pending_coroutines_;
        std::vector<PollEvent> deferred_events_;
        std::unordered_map<int, std::shared_ptr<Connection>> connections_;
        uint64_t next_generation_ = 1;
        uint32_t idle_streak_ = 0;
        std::atomic<std::thread::id> loop_thread_id_{};
        std::atomic_bool wakeup_pending_{false};
        uint64_t wakeup_generation_ = 0;
#ifdef _WIN32
        int wakeup_fd_ = -1;
        sockaddr_in wakeup_addr_{};
        bool wakeup_wsa_started_ = false;
#else
        int wakeup_read_fd_ = -1;
        int wakeup_write_fd_ = -1;
#endif

        uint64_t next_generation() noexcept
        {
            const uint64_t generation = next_generation_++;
            if (next_generation_ == 0) {
                next_generation_ = 1;
            }
            return generation == 0 ? 1 : generation;
        }

        uint64_t register_watch_locked(int fd, IoEvent events, IoCallback callback)
        {
            const uint64_t generation = next_generation();
            const bool is_new = watches_.find(fd) == watches_.end();
            watches_[fd] = WatchEntry{ fd, events, generation, std::move(callback) };
            if (is_new) {
                watch_count_.fetch_add(1, std::memory_order_release);
            }
            if (poller_) {
                if (any_event(events)) {
                    poller_->update(fd, events, generation);
                } else {
                    poller_->remove(fd);
                }
            }
            return generation;
        }

        void update_watch_locked(int fd, uint64_t generation, IoEvent events)
        {
            auto it = watches_.find(fd);
            if (it == watches_.end() || it->second.generation != generation) {
                return;
            }
            it->second.events = events;
            if (poller_) {
                if (any_event(events)) {
                    poller_->update(fd, events, generation);
                } else {
                    poller_->remove(fd);
                }
            }
        }

        bool remove_watch_locked(int fd, uint64_t generation, bool erase_connection)
        {
            auto it = watches_.find(fd);
            if (it == watches_.end() || (generation != 0 && it->second.generation != generation)) {
                return false;
            }
            if (poller_) {
                poller_->remove(fd);
            }
            watches_.erase(it);
            watch_count_.fetch_sub(1, std::memory_order_release);
            if (erase_connection) {
                connections_.erase(fd);
            }
            return true;
        }

        int wakeup_fd() const noexcept
        {
#ifdef _WIN32
            return wakeup_fd_;
#else
            return wakeup_read_fd_;
#endif
        }

        bool init_wakeup_fd()
        {
#ifdef _WIN32
            if (!wakeup_wsa_started_) {
                WSADATA wsa{};
                if (::WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
                    return false;
                }
                wakeup_wsa_started_ = true;
            }

            const SOCKET fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (fd == INVALID_SOCKET) {
                return false;
            }

            u_long non_blocking = 1;
            if (::ioctlsocket(fd, FIONBIO, &non_blocking) != 0) {
                ::closesocket(fd);
                return false;
            }

            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = 0;
            if (::bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
                ::closesocket(fd);
                return false;
            }

            int addr_len = static_cast<int>(sizeof(wakeup_addr_));
            if (::getsockname(fd, reinterpret_cast<sockaddr *>(&wakeup_addr_), &addr_len) != 0) {
                ::closesocket(fd);
                return false;
            }

            wakeup_fd_ = static_cast<int>(fd);
            return true;
#else
            int fds[2] = { -1, -1 };
            if (::pipe(fds) != 0) {
                return false;
            }
            wakeup_read_fd_ = fds[0];
            wakeup_write_fd_ = fds[1];
            ::fcntl(wakeup_read_fd_, F_SETFL, ::fcntl(wakeup_read_fd_, F_GETFL, 0) | O_NONBLOCK);
            ::fcntl(wakeup_write_fd_, F_SETFL, ::fcntl(wakeup_write_fd_, F_GETFL, 0) | O_NONBLOCK);
            return true;
#endif
        }

        void close_wakeup_fd()
        {
#ifdef _WIN32
            if (wakeup_fd_ != -1) {
                ::closesocket(static_cast<SOCKET>(wakeup_fd_));
                wakeup_fd_ = -1;
            }
            if (wakeup_wsa_started_) {
                ::WSACleanup();
                wakeup_wsa_started_ = false;
            }
#else
            if (wakeup_read_fd_ != -1) {
                ::close(wakeup_read_fd_);
                wakeup_read_fd_ = -1;
            }
            if (wakeup_write_fd_ != -1) {
                ::close(wakeup_write_fd_);
                wakeup_write_fd_ = -1;
            }
#endif
        }

        bool is_wakeup_fd(int fd) const noexcept
        {
            const int wfd = wakeup_fd();
            return wfd != -1 && fd == wfd;
        }

        void drain_wakeup_fd() noexcept
        {
#ifdef _WIN32
            if (wakeup_fd_ == -1) {
                wakeup_pending_.store(false, std::memory_order_seq_cst);
                return;
            }
            char buf[128];
            for (;;) {
                const auto n = ::recvfrom(static_cast<SOCKET>(wakeup_fd_), buf, sizeof(buf), 0, nullptr, nullptr);
                if (n > 0) {
                    continue;
                }
                if (n < 0 && platform::GetLastNativeError() == WSAEINTR) {
                    continue;
                }
                break;
            }
#else
            if (wakeup_read_fd_ == -1) {
                wakeup_pending_.store(false, std::memory_order_seq_cst);
                return;
            }
            char buf[128];
            for (;;) {
                const auto n = ::read(wakeup_read_fd_, buf, sizeof(buf));
                if (n > 0) {
                    continue;
                }
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                break;
            }
#endif
            wakeup_pending_.store(false, std::memory_order_seq_cst);
        }

        void notify_wakeup_fd() noexcept
        {
            if (wakeup_pending_.exchange(true, std::memory_order_seq_cst)) {
                return;
            }
#ifdef _WIN32
            if (wakeup_fd_ == -1) {
                wakeup_pending_.store(false, std::memory_order_release);
                return;
            }
            const char byte = 1;
            for (;;) {
                const auto n = ::sendto(static_cast<SOCKET>(wakeup_fd_), &byte, sizeof(byte), 0,
                                        reinterpret_cast<sockaddr *>(&wakeup_addr_), sizeof(wakeup_addr_));
                if (n == 1) {
                    return;
                }
                if (platform::GetLastNativeError() == WSAEINTR) {
                    continue;
                }
                return;
            }
#else
            if (wakeup_write_fd_ == -1) {
                wakeup_pending_.store(false, std::memory_order_release);
                return;
            }
            const char byte = 1;
            for (;;) {
                const auto n = ::write(wakeup_write_fd_, &byte, sizeof(byte));
                if (n == 1 || (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))) {
                    return;
                }
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                return;
            }
#endif
        }
    };

    // ---- FdWatch ----

    FdWatch::FdWatch(EventLoop *loop,
                     std::weak_ptr<void> loop_token,
                     int fd,
                     IoEvent events,
                     uint64_t generation) noexcept
        : loop_(loop),
          loop_token_(std::move(loop_token)),
          fd_(fd),
          events_(events),
          generation_(generation)
    {
    }

    FdWatch::~FdWatch()
    {
        reset();
    }

    FdWatch::FdWatch(FdWatch &&other) noexcept
        : loop_(std::exchange(other.loop_, nullptr)),
          loop_token_(std::move(other.loop_token_)),
          fd_(std::exchange(other.fd_, -1)),
          events_(std::exchange(other.events_, IoEvent::none)),
          generation_(std::exchange(other.generation_, 0))
    {
    }

    FdWatch &FdWatch::operator=(FdWatch &&other) noexcept
    {
        if (this != &other) {
            reset();
            loop_ = std::exchange(other.loop_, nullptr);
            loop_token_ = std::move(other.loop_token_);
            fd_ = std::exchange(other.fd_, -1);
            events_ = std::exchange(other.events_, IoEvent::none);
            generation_ = std::exchange(other.generation_, 0);
        }
        return *this;
    }

    void FdWatch::set_events(IoEvent events)
    {
        if (!active()) {
            return;
        }
        events_ = events;
        if (auto token = loop_token_.lock()) {
            loop_->update_watch(fd_, generation_, events_);
        }
    }

    void FdWatch::enable(IoEvent events)
    {
        set_events(events_ | events);
    }

    void FdWatch::disable(IoEvent events)
    {
        const IoEvent next = events_ & ~events;
        if (next != events_) {
            set_events(next);
        }
    }

    void FdWatch::reset()
    {
        if (loop_ != nullptr && fd_ >= 0 && generation_ != 0) {
            if (auto token = loop_token_.lock()) {
                loop_->unwatch_fd(fd_, generation_);
            }
        }
        loop_ = nullptr;
        loop_token_.reset();
        fd_ = -1;
        events_ = IoEvent::none;
        generation_ = 0;
    }

    // ---- EventLoop ----

    EventLoop::EventLoop(Poller *poller, timer::TimerManager *timer_manager)
        : data_(std::make_unique<HelperData>())
    {
        data_->poller_ = poller;
        data_->timer_manager_ = timer_manager;
        data_->quit_ = false;
        if (data_->poller_ && data_->init_wakeup_fd()) {
            std::lock_guard<yuan::base::Spinlock> lock(data_->spinlock_);
            data_->wakeup_generation_ = data_->next_generation();
            data_->poller_->update(data_->wakeup_fd(), IoEvent::read, data_->wakeup_generation_);
            data_->watch_count_.fetch_add(1, std::memory_order_release);
        }
    }

    EventLoop::~EventLoop()
    {
        if (data_->loop_running_.load(std::memory_order_acquire)) {
            LOG_ERROR("EventLoop destroyed while its loop thread is still running");
            std::terminate();
        }

        data_->alive_token_.reset();

        std::unordered_map<int, std::shared_ptr<Connection>> connections;
        {
            std::lock_guard<yuan::base::Spinlock> lock(data_->spinlock_);
            connections.swap(data_->connections_);
            if (data_->poller_ && data_->wakeup_fd() != -1) {
                data_->poller_->remove(data_->wakeup_fd());
            }
            for (const auto &[fd, entry] : data_->watches_) {
                if (data_->poller_) {
                    data_->poller_->remove(fd);
                }
            }
            data_->watches_.clear();
            data_->watch_count_.store(0, std::memory_order_release);
            data_->pending_callbacks_ = {};
            data_->pending_coroutines_ = {};
            data_->deferred_events_.clear();
            data_->has_pending_callbacks_.store(false, std::memory_order_release);
            data_->has_pending_coroutines_.store(false, std::memory_order_release);
        }

        for (auto &conn : connections | std::views::values) {
            if (conn) {
                conn->detach_owner_event_loop();
            }
        }

        data_->close_wakeup_fd();
    }

    void EventLoop::loop()
    {
        assert(data_->poller_);

        std::unique_lock<std::recursive_mutex> setup_lock(data_->setup_mutex_);
        {
            std::lock_guard<std::mutex> lifecycle_lock(data_->lifecycle_mutex_);
            const auto state = data_->state_.load(std::memory_order_relaxed);
            if (state == HelperData::State::running || state == HelperData::State::stopping) {
                LOG_ERROR("EventLoop::loop called concurrently");
                return;
            }

            data_->state_.store(HelperData::State::running, std::memory_order_release);
            data_->loop_running_.store(true, std::memory_order_release);
        }

        setup_lock.unlock();
        data_->loop_thread_id_.store(std::this_thread::get_id(), std::memory_order_relaxed);

        auto drain_callbacks = [this]() {
            if (!data_->has_pending_callbacks_.load(std::memory_order_acquire)) {
                return false;
            }

            std::queue<std::function<void()>> callbacks;
            {
                std::lock_guard<yuan::base::Spinlock> lock(data_->spinlock_);
                callbacks.swap(data_->pending_callbacks_);
                data_->has_pending_callbacks_.store(false, std::memory_order_release);
            }

            bool processed = false;
            while (!callbacks.empty()) {
                auto cb = std::move(callbacks.front());
                callbacks.pop();
                if (cb) {
                    processed = true;
                    try {
                        cb();
                    } catch (const std::exception &e) {
                        LOG_ERROR("Exception in pending callback: {}", e.what());
                    } catch (...) {
                        LOG_ERROR("Unknown exception in pending callback");
                    }
                }
            }
            return processed;
        };

        auto drain_coroutines = [this]() {
            if (!data_->has_pending_coroutines_.load(std::memory_order_acquire)) {
                return false;
            }

            std::queue<std::coroutine_handle<>> coroutines;
            {
                std::lock_guard<yuan::base::Spinlock> lock(data_->spinlock_);
                coroutines.swap(data_->pending_coroutines_);
                data_->has_pending_coroutines_.store(false, std::memory_order_release);
            }

            bool processed = false;
            while (!coroutines.empty()) {
                auto handle = coroutines.front();
                coroutines.pop();
                if (handle && !handle.done()) {
                    processed = true;
                    try {
                        handle.resume();
                    } catch (const std::exception &e) {
                        LOG_ERROR("Exception in pending coroutine: {}", e.what());
                    } catch (...) {
                        LOG_ERROR("Unknown exception in pending coroutine");
                    }
                }
            }
            return processed;
        };

        std::vector<PollEvent> events;
        events.reserve(4096);

        std::vector<PollEvent> active_events;
        active_events.reserve(256);

        auto has_watches = [this]() {
            return data_->watch_count_.load(std::memory_order_acquire) > 0;
        };

        auto idle_timeout = [this]() {
            const auto shift = data_->idle_streak_ < kIdleBackoffShiftSaturation
                                   ? data_->idle_streak_
                                   : kIdleBackoffShiftSaturation;
            const auto timeout = kInitialIdlePollTimeoutMs << shift;
            return timeout > kMaxIdlePollTimeoutMs ? kMaxIdlePollTimeoutMs : timeout;
        };

        auto poll_timeout = [this, &idle_timeout](const bool processed_work) {
            if (processed_work) {
                return 0U;
            }
            if (!data_->timer_manager_) {
                return idle_timeout();
            }
            return data_->timer_manager_->poll_timeout(idle_timeout(), kActiveTimerPollTimeoutCapMs);
        };

        while (!data_->quit_.load(std::memory_order_acquire)) {
            if (data_->timer_manager_) {
                data_->timer_manager_->run_due_timers();
            }

            bool processed_work = drain_callbacks();
            processed_work = drain_coroutines() || processed_work;

            events.clear();
            active_events.clear();
            if (!data_->deferred_events_.empty()) {
                active_events.swap(data_->deferred_events_);
            }

            if (active_events.empty()) {
                const bool has_registered_watches = has_watches();
                const uint32_t timeout_ms = poll_timeout(processed_work);
                if (!has_registered_watches) {
                    if (timeout_ms > 0) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
                    }
                    if (!processed_work && data_->idle_streak_ < kIdleBackoffShiftSaturation) {
                        ++data_->idle_streak_;
                    }
                    continue;
                }

                data_->poller_->poll(timeout_ms, events);
                if (!events.empty()) {
                    for (const auto &event : events) {
                        if (data_->is_wakeup_fd(event.fd)) {
                            active_events.push_back(event);
                            continue;
                        }

                        auto it = data_->watches_.find(event.fd);
                        if (it == data_->watches_.end()) {
                            continue;
                        }
                        if (event.generation == 0 || it->second.generation != event.generation) {
                            continue;
                        }
                        if (!any_event(it->second.events & event.revents)) {
                            continue;
                        }
                        active_events.push_back(event);
                    }
                }
            }

            if (!active_events.empty()) {
                const auto event_dispatch_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kEventDispatchBudgetMs);
                std::size_t dispatched_events = 0;
                for (std::size_t event_index = 0; event_index < active_events.size(); ++event_index) {
                    if (dispatched_events > 0 && std::chrono::steady_clock::now() >= event_dispatch_deadline) {
                        data_->deferred_events_.insert(data_->deferred_events_.end(),
                                                       active_events.begin() + static_cast<std::ptrdiff_t>(event_index),
                                                       active_events.end());
                        processed_work = true;
                        break;
                    }

                    const auto &active_event = active_events[event_index];
                    if (data_->is_wakeup_fd(active_event.fd)) {
                        data_->drain_wakeup_fd();
                        processed_work = true;
                        ++dispatched_events;
                        continue;
                    }

                    IoCallback callback;
                    IoEvent matched_events = IoEvent::none;
                    std::shared_ptr<Connection> pinned_connection;
                    {
                        auto it = data_->watches_.find(active_event.fd);
                        if (it == data_->watches_.end()) {
                            continue;
                        }
                        if (active_event.generation == 0 || it->second.generation != active_event.generation) {
                            continue;
                        }
                        matched_events = it->second.events & active_event.revents;
                        if (!any_event(matched_events) || !it->second.callback) {
                            continue;
                        }
                        callback = it->second.callback;

                        auto conn_it = data_->connections_.find(active_event.fd);
                        if (conn_it != data_->connections_.end()) {
                            pinned_connection = conn_it->second;
                        }
                    }

                    processed_work = true;
                    ++dispatched_events;
                    try {
                        callback(matched_events);
                    } catch (const std::exception &e) {
                        LOG_ERROR("Exception in event loop (fd={}): {}", active_event.fd, e.what());
                    } catch (...) {
                        LOG_ERROR("Unknown exception in event loop (fd={})", active_event.fd);
                    }
                }
            }

            processed_work = drain_callbacks() || processed_work;
            processed_work = drain_coroutines() || processed_work;

            if (data_->timer_manager_) {
                data_->timer_manager_->run_due_timers();
            }

            if (processed_work) {
                data_->idle_streak_ = 0;
            } else if (data_->idle_streak_ < kIdleBackoffShiftSaturation) {
                ++data_->idle_streak_;
            }
        }

        for (;;) {
            const bool callbacks_processed = drain_callbacks();
            const bool coroutines_processed = drain_coroutines();
            if (!callbacks_processed && !coroutines_processed) {
                std::lock_guard<std::mutex> lifecycle_lock(data_->lifecycle_mutex_);
                std::lock_guard<yuan::base::Spinlock> queue_lock(data_->spinlock_);
                if (!data_->pending_callbacks_.empty() || !data_->pending_coroutines_.empty()) {
                    continue;
                }
                data_->loop_running_.store(false, std::memory_order_release);
                data_->quit_.store(false, std::memory_order_release);
                data_->state_.store(HelperData::State::stopped, std::memory_order_release);
                data_->loop_thread_id_.store(std::thread::id{}, std::memory_order_release);
                break;
            }
        }

        data_->lifecycle_cv_.notify_all();
    }

    void EventLoop::on_new_connection(const std::shared_ptr<Connection> &conn)
    {
        if (!conn) {
            return;
        }

        if (!is_in_loop_thread() && data_->loop_running_.load(std::memory_order_acquire)) {
            const auto keepalive = conn;
            run_in_loop_sync([this, keepalive]() {
                on_new_connection(keepalive);
            });
            return;
        }

        const int fd = conn->native_fd();
        const InetAddress &addr = conn->get_remote_address();
        if (fd >= 0) {
            LOG_INFO("new connection, ip: {}, port: {}, fd: {}", addr.get_ip(), addr.get_port(), fd);
            std::lock_guard<yuan::base::Spinlock> lock(data_->spinlock_);
            data_->connections_[fd] = conn;
        } else {
            LOG_INFO("new connection, ip: {}, port: {}", addr.get_ip(), addr.get_port());
        }
    }

    FdWatch EventLoop::watch_fd(int fd, IoEvent events, IoCallback callback)
    {
        if (fd < 0 || !callback) {
            return {};
        }

        uint64_t generation = 0;
        if (is_in_loop_thread()) {
            std::lock_guard<yuan::base::Spinlock> lock(data_->spinlock_);
            generation = data_->register_watch_locked(fd, events, std::move(callback));
        } else {
            if (!run_in_loop_sync([this, fd, events, callback = std::move(callback), &generation]() mutable {
                    std::lock_guard<yuan::base::Spinlock> lock(data_->spinlock_);
                    generation = data_->register_watch_locked(fd, events, std::move(callback));
                })) {
                return {};
            }
        }

        return FdWatch(this, data_->alive_token_, fd, events, generation);
    }

    void EventLoop::update_watch(int fd, uint64_t generation, IoEvent events)
    {
        if (fd < 0 || generation == 0) {
            return;
        }

        if (is_in_loop_thread()) {
            std::lock_guard<yuan::base::Spinlock> lock(data_->spinlock_);
            data_->update_watch_locked(fd, generation, events);
            return;
        }

        run_in_loop_sync([this, fd, generation, events]() {
            std::lock_guard<yuan::base::Spinlock> lock(data_->spinlock_);
            data_->update_watch_locked(fd, generation, events);
        });
    }

    void EventLoop::unwatch_fd(int fd, uint64_t generation)
    {
        if (fd < 0) {
            return;
        }

        if (is_in_loop_thread()) {
            bool removed = false;
            {
                std::lock_guard<yuan::base::Spinlock> lock(data_->spinlock_);
                removed = data_->remove_watch_locked(fd, generation, true);
            }
            if (removed) {
                LOG_INFO("fd watch closed, fd: {}", fd);
            }
            return;
        }

        run_in_loop_sync([this, fd, generation]() {
            bool removed = false;
            {
                std::lock_guard<yuan::base::Spinlock> lock(data_->spinlock_);
                removed = data_->remove_watch_locked(fd, generation, true);
            }
            if (removed) {
                LOG_INFO("fd watch closed, fd: {}", fd);
            }
        });
    }

    void EventLoop::quit()
    {
        data_->quit_.store(true, std::memory_order_release);
        wakeup();
    }

    void EventLoop::wakeup()
    {
        data_->notify_wakeup_fd();
    }

    void EventLoop::queue_in_loop(std::function<void()> cb)
    {
        if (!cb) {
            return;
        }

        {
            std::lock_guard<std::mutex> lifecycle_lock(data_->lifecycle_mutex_);
            std::lock_guard<yuan::base::Spinlock> queue_lock(data_->spinlock_);
            data_->pending_callbacks_.push(std::move(cb));
            data_->has_pending_callbacks_.store(true, std::memory_order_release);
        }

        if (!is_in_loop_thread()) {
            wakeup();
        }
    }

    void EventLoop::post_coroutine(std::coroutine_handle<> handle) noexcept
    {
        if (!handle) {
            return;
        }

        {
            std::lock_guard<std::mutex> lifecycle_lock(data_->lifecycle_mutex_);
            std::lock_guard<yuan::base::Spinlock> queue_lock(data_->spinlock_);
            data_->pending_coroutines_.push(handle);
            data_->has_pending_coroutines_.store(true, std::memory_order_release);
        }

        if (!is_in_loop_thread()) {
            wakeup();
        }
    }

    bool EventLoop::run_in_loop_sync(std::function<void()> operation)
    {
        if (!operation) {
            return false;
        }

        if (is_in_loop_thread()) {
            operation();
            return true;
        }

        std::unique_lock<std::recursive_mutex> setup_lock(data_->setup_mutex_);
        bool run_without_loop = false;
        {
            std::lock_guard<std::mutex> lifecycle_lock(data_->lifecycle_mutex_);
            const auto state = data_->state_.load(std::memory_order_relaxed);
            if (state == HelperData::State::created || state == HelperData::State::stopped) {
                run_without_loop = true;
            }
        }

        if (run_without_loop) {
            operation();
            return true;
        }

        if (is_in_loop_thread()) {
            operation();
            return true;
        }

        auto completion = std::make_shared<std::promise<void>>();
        auto future = completion->get_future();
        {
            std::lock_guard<std::mutex> lifecycle_lock(data_->lifecycle_mutex_);
            const auto state = data_->state_.load(std::memory_order_relaxed);
            if (state != HelperData::State::running && state != HelperData::State::stopping) {
                return false;
            }

            std::lock_guard<yuan::base::Spinlock> queue_lock(data_->spinlock_);
            data_->pending_callbacks_.push([operation = std::move(operation), completion]() mutable {
                try {
                    operation();
                } catch (...) {
                    completion->set_exception(std::current_exception());
                    return;
                }
                completion->set_value();
            });
            data_->has_pending_callbacks_.store(true, std::memory_order_release);
        }

        wakeup();
        try {
            future.get();
        } catch (...) {
            return false;
        }
        return true;
    }

    bool EventLoop::is_in_loop_thread() const noexcept
    {
        return data_->loop_thread_id_.load(std::memory_order_acquire) == std::this_thread::get_id();
    }

    bool EventLoop::is_running() const noexcept
    {
        return data_->loop_running_.load(std::memory_order_acquire);
    }

    bool EventLoop::wait_until_stopped(uint32_t timeout_ms) const
    {
        if (is_in_loop_thread()) {
            return false;
        }

        std::unique_lock<std::mutex> lock(data_->lifecycle_mutex_);
        auto stopped = [this]() {
            const auto state = data_->state_.load(std::memory_order_acquire);
            return state == HelperData::State::created || state == HelperData::State::stopped;
        };

        if (timeout_ms == 0) {
            data_->lifecycle_cv_.wait(lock, stopped);
            return true;
        }

        return data_->lifecycle_cv_.wait_for(lock, std::chrono::milliseconds(timeout_ms), stopped);
    }

    bool EventLoop::accepts_poll_event_for_test(const PollEvent &event) const
    {
        if (data_->loop_running_.load(std::memory_order_acquire) && !is_in_loop_thread()) {
            LOG_ERROR("accepts_poll_event_for_test called from a foreign thread while the loop is running");
            return false;
        }

        std::lock_guard<yuan::base::Spinlock> lock(data_->spinlock_);
        auto it = data_->watches_.find(event.fd);
        return it != data_->watches_.end() && event.generation != 0 &&
               it->second.generation == event.generation &&
               any_event(it->second.events & event.revents);
    }
} // namespace yuan::net
