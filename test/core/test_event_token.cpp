#include "event/event_loop.h"
#include "net/poller/poll_poller.h"
#include "net/poller/poller.h"
#include "timer/wheel_timer_manager.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#else
#include <winsock2.h>
#endif

namespace
{
    int g_passed = 0;
    int g_failed = 0;

    void check(bool condition, const std::string &message)
    {
        if (condition) {
            ++g_passed;
        } else {
            std::cerr << "  FAIL: " << message << "\n";
            ++g_failed;
        }
    }

    class NoopPoller final : public yuan::net::Poller
    {
    public:
        bool init() override { return true; }
        uint64_t poll(uint32_t, std::vector<yuan::net::PollEvent> &) override { return 0; }

        void update(int fd, yuan::net::IoEvent, uint64_t) override
        {
            updated_fd = fd;
            ++update_count;
        }

        void remove(int fd) override
        {
            removed_fd = fd;
            ++remove_count;
        }

        int updated_fd = -1;
        int removed_fd = -1;
        int update_count = 0;
        int remove_count = 0;
    };

    class ScriptedPoller final : public yuan::net::Poller
    {
    public:
        bool init() override { return true; }

        uint64_t poll(uint32_t, std::vector<yuan::net::PollEvent> &events) override
        {
            ++poll_count;
            std::vector<yuan::net::PollEvent> next_events;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                next_events.swap(scripted_events_);
            }
            events.insert(events.end(), next_events.begin(), next_events.end());
            return events.size();
        }

        void update(int fd, yuan::net::IoEvent, uint64_t) override
        {
            updated_fd = fd;
            ++update_count;
        }

        void remove(int fd) override
        {
            removed_fd = fd;
            ++remove_count;
        }

        void push_event(const yuan::net::PollEvent &event)
        {
            std::lock_guard<std::mutex> lock(mutex_);
            scripted_events_.push_back(event);
        }

        int updated_fd = -1;
        int removed_fd = -1;
        int update_count = 0;
        int remove_count = 0;
        int poll_count = 0;

    private:
        std::mutex mutex_;
        std::vector<yuan::net::PollEvent> scripted_events_;
    };

#ifndef _WIN32
    class FdGuard
    {
    public:
        explicit FdGuard(int fd = -1) : fd_(fd) {}
        ~FdGuard()
        {
            if (fd_ >= 0) {
                ::close(fd_);
            }
        }
        FdGuard(const FdGuard &) = delete;
        FdGuard &operator=(const FdGuard &) = delete;
        int get() const { return fd_; }

    private:
        int fd_;
    };

    bool make_pipe(int fds[2])
    {
        if (::pipe(fds) != 0) {
            return false;
        }
        (void)::fcntl(fds[0], F_SETFL, ::fcntl(fds[0], F_GETFL, 0) | O_NONBLOCK);
        (void)::fcntl(fds[1], F_SETFL, ::fcntl(fds[1], F_GETFL, 0) | O_NONBLOCK);
        return true;
    }
#endif

    class UdpSelfSocket
    {
    public:
        UdpSelfSocket() = default;
        ~UdpSelfSocket() { close(); }
        UdpSelfSocket(const UdpSelfSocket &) = delete;
        UdpSelfSocket &operator=(const UdpSelfSocket &) = delete;

        bool init()
        {
#ifdef _WIN32
            const SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (s == INVALID_SOCKET) {
                return false;
            }
            fd_ = static_cast<int>(s);
            u_long non_blocking = 1;
            (void)::ioctlsocket(s, FIONBIO, &non_blocking);
#else
            const int s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (s < 0) {
                return false;
            }
            fd_ = s;
            const int flags = ::fcntl(s, F_GETFL, 0);
            (void)::fcntl(s, F_SETFL, flags | O_NONBLOCK);
#endif
            addr_.sin_family = AF_INET;
            addr_.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr_.sin_port = 0;
            if (::bind(native(), reinterpret_cast<sockaddr *>(&addr_), sizeof(addr_)) != 0) {
                close();
                return false;
            }
#ifdef _WIN32
            int addr_len = static_cast<int>(sizeof(addr_));
#else
            socklen_t addr_len = sizeof(addr_);
#endif
            if (::getsockname(native(), reinterpret_cast<sockaddr *>(&addr_), &addr_len) != 0) {
                close();
                return false;
            }
            return true;
        }

        int fd() const { return fd_; }

        void notify()
        {
            if (fd_ < 0) {
                return;
            }
            const char byte = 'u';
            (void)::sendto(native(), &byte, 1, 0, reinterpret_cast<sockaddr *>(&addr_), sizeof(addr_));
        }

        void drain()
        {
            if (fd_ < 0) {
                return;
            }
            char buf[64];
            while (::recv(native(), buf, sizeof(buf), 0) > 0) {
            }
        }

        void close()
        {
            if (fd_ < 0) {
                return;
            }
#ifdef _WIN32
            ::closesocket(native());
#else
            ::close(fd_);
#endif
            fd_ = -1;
        }

    private:
#ifdef _WIN32
        SOCKET native() const { return static_cast<SOCKET>(fd_); }
#else
        int native() const { return fd_; }
#endif

        int fd_ = -1;
        sockaddr_in addr_{};
    };

    void test_generation_validation()
    {
        std::cout << "  [EventToken] generation validation\n";

        NoopPoller poller;
        yuan::timer::WheelTimerManager timer_manager;
        yuan::net::EventLoop loop(&poller, &timer_manager);
        auto watch = (&loop)->watch_fd(42, yuan::net::IoEvent::read, [](yuan::net::IoEvent) {});
        const auto generation = watch.generation();

        yuan::net::PollEvent valid{42, yuan::net::IoEvent::read, generation};
        yuan::net::PollEvent zero_generation{42, yuan::net::IoEvent::read, 0};
        yuan::net::PollEvent stale{42, yuan::net::IoEvent::read, generation + 1};

        check(loop.accepts_poll_event_for_test(valid), "matching generation should be accepted");
        check(!loop.accepts_poll_event_for_test(zero_generation), "zero generation must not bypass validation");
        check(!loop.accepts_poll_event_for_test(stale), "stale generation should be rejected");

        watch.reset();
        check(!watch.active(), "reset should mark watch inactive");
        check(!loop.accepts_poll_event_for_test(valid), "old event should be rejected after watch reset");
    }

    void test_reused_fd_stale_watch_is_ignored()
    {
        std::cout << "  [EventToken] reused fd ignores stale watch cleanup\n";

        NoopPoller poller;
        yuan::timer::WheelTimerManager timer_manager;
        yuan::net::EventLoop loop(&poller, &timer_manager);

        auto old_watch = loop.watch_fd(77, yuan::net::IoEvent::read, [](yuan::net::IoEvent) {});
        const auto old_generation = old_watch.generation();

        auto new_watch = (&loop)->watch_fd(77, yuan::net::IoEvent::read, [](yuan::net::IoEvent) {});
        const auto new_generation = new_watch.generation();

        check(new_generation != old_generation, "reused fd should get a new generation");

        yuan::net::PollEvent old_event{77, yuan::net::IoEvent::read, old_generation};
        yuan::net::PollEvent new_event{77, yuan::net::IoEvent::read, new_generation};
        check(!loop.accepts_poll_event_for_test(old_event), "old event should not match reused fd");
        check(loop.accepts_poll_event_for_test(new_event), "new event should match reused fd");

        const int remove_count_before_stale_close = poller.remove_count;
        old_watch.reset();
        check(poller.remove_count == remove_count_before_stale_close,
              "stale watch reset should not remove the active reused fd watch");
        check(loop.accepts_poll_event_for_test(new_event), "stale reset should leave new watch registered");

        new_watch.reset();
        check(!loop.accepts_poll_event_for_test(new_event), "active reused fd watch should close normally");
    }

    void test_callback_close_invalidates_later_events()
    {
        std::cout << "  [EventToken] callback close invalidates later events\n";

        ScriptedPoller poller;
        yuan::timer::WheelTimerManager timer_manager;
        yuan::net::EventLoop loop(&poller, &timer_manager);

        int read_count = 0;
        yuan::net::FdWatch watch;
        watch = (&loop)->watch_fd(88, yuan::net::IoEvent::read, [&](yuan::net::IoEvent ev) {
            if (yuan::net::has_event(ev, yuan::net::IoEvent::read)) {
                ++read_count;
                watch.reset();
            }
        });
        const auto generation = watch.generation();

        poller.push_event({88, yuan::net::IoEvent::read, generation});
        poller.push_event({88, yuan::net::IoEvent::read, generation});
        loop.queue_in_loop([&loop]() { loop.quit(); });
        loop.loop();

        check(read_count == 1, "reset during callback should prevent later same-generation event dispatch");
        check(poller.remove_count == 1, "callback reset should unregister exactly once");
        check(!loop.accepts_poll_event_for_test({88, yuan::net::IoEvent::read, generation}),
              "callback reset should invalidate old poll events");
    }

    void test_cross_thread_queue_wakes_idle_loop()
    {
        std::cout << "  [EventToken] cross-thread queue wakes idle loop\n";

        NoopPoller poller;
        yuan::timer::WheelTimerManager timer_manager;
        yuan::net::EventLoop loop(&poller, &timer_manager);

        std::mutex mutex;
        std::condition_variable cv;
        bool callback_ran = false;

        std::thread loop_thread([&loop]() { loop.loop(); });

        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        loop.queue_in_loop([&]() {
            {
                std::lock_guard<std::mutex> lock(mutex);
                callback_ran = true;
            }
            cv.notify_one();
            loop.quit();
        });

        {
            std::unique_lock<std::mutex> lock(mutex);
            check(cv.wait_for(lock, std::chrono::seconds(1), [&]() { return callback_ran; }),
                  "queued callback should run without registered watches");
        }

        loop_thread.join();
    }

    void test_quit_before_loop_is_preserved()
    {
        std::cout << "  [EventToken] quit before loop is preserved\n";

        NoopPoller poller;
        yuan::timer::WheelTimerManager timer_manager;
        yuan::net::EventLoop loop(&poller, &timer_manager);
        loop.quit();

        const auto started = std::chrono::steady_clock::now();
        loop.loop();
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - started).count();
        check(elapsed_ms < 100, "pre-start quit should return without polling");
    }

    void test_cross_thread_sync_operation_and_close()
    {
        std::cout << "  [EventToken] cross-thread synchronous watch operation\n";

        yuan::net::PollPoller poller;
        yuan::timer::WheelTimerManager timer_manager;
        yuan::net::EventLoop loop(&poller, &timer_manager);
        UdpSelfSocket sock;
        check(sock.init(), "udp self socket should initialize for sync operation test");

        std::thread loop_thread([&loop]() { loop.loop(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        auto watch = (&loop)->watch_fd(sock.fd(), yuan::net::IoEvent::read, [](yuan::net::IoEvent) {});
        const auto generation = watch.generation();
        watch.reset();
        loop.quit();
        loop_thread.join();

        check(generation != 0, "synchronous cross-thread watch should assign generation");
        check(!watch.active(), "synchronous cross-thread reset should complete before returning");
    }

    void test_real_fd_read_close_lifecycle()
    {
        std::cout << "  [EventToken] real fd read close lifecycle\n";
#ifdef _WIN32
        check(true, "real fd lifecycle test skipped on Windows");
#else
        int fds[2] = {-1, -1};
        if (!make_pipe(fds)) {
            check(false, "pipe should be available for real fd lifecycle test");
            return;
        }
        FdGuard read_fd(fds[0]);
        FdGuard write_fd(fds[1]);

        yuan::net::PollPoller poller;
        check(poller.init(), "poll poller should initialize");
        yuan::timer::WheelTimerManager timer_manager;
        yuan::net::EventLoop loop(&poller, &timer_manager);

        int read_count = 0;
        yuan::net::FdWatch watch;
        watch = (&loop)->watch_fd(read_fd.get(), yuan::net::IoEvent::read, [&](yuan::net::IoEvent) {
            ++read_count;
            char buf[32];
            (void)::read(read_fd.get(), buf, sizeof(buf));
            watch.reset();
            loop.quit();
        });
        const auto generation = watch.generation();

        const char byte = 'x';
        check(::write(write_fd.get(), &byte, 1) == 1, "pipe write should arm read event");
        loop.loop();

        check(read_count == 1, "real fd read event should dispatch once");
        check(!loop.accepts_poll_event_for_test({read_fd.get(), yuan::net::IoEvent::read, generation}),
              "real fd close should invalidate registered event token");
#endif
    }

    void test_real_fd_cross_thread_watch_wakes_poller()
    {
        std::cout << "  [EventToken] queued watch registration on loop thread\n";

        yuan::net::PollPoller poller;
        check(poller.init(), "poll poller should initialize for queued registration test");
        yuan::timer::WheelTimerManager timer_manager;
        yuan::net::EventLoop loop(&poller, &timer_manager);

        UdpSelfSocket sock;
        check(sock.init(), "udp self socket should initialize for queued registration test");
        sock.notify();

        int read_count = 0;
        yuan::net::FdWatch watch;

        std::thread loop_thread([&loop]() { loop.loop(); });

        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        const auto started = std::chrono::steady_clock::now();
        loop.queue_in_loop([&]() {
            watch = (&loop)->watch_fd(sock.fd(), yuan::net::IoEvent::read, [&](yuan::net::IoEvent) {
                ++read_count;
                sock.drain();
                loop.quit();
            });
        });
        loop_thread.join();
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - started).count();
        watch.reset();

        check(read_count == 1, "queued registration should deliver new fd event");
        check(elapsed_ms < 1000, "loop should observe queued registration promptly");
    }

    void test_real_fd_cross_thread_unwatch_while_polling()
    {
        std::cout << "  [EventToken] queued unwatch keeps loop quiet after deregistration\n";

        yuan::net::PollPoller poller;
        check(poller.init(), "poll poller should initialize for queued close test");
        yuan::timer::WheelTimerManager timer_manager;
        yuan::net::EventLoop loop(&poller, &timer_manager);

        UdpSelfSocket sock;
        check(sock.init(), "udp self socket should initialize for queued close test");

        int read_count = 0;
        auto watch = (&loop)->watch_fd(sock.fd(), yuan::net::IoEvent::read, [&](yuan::net::IoEvent) {
            ++read_count;
            sock.drain();
        });

        std::thread loop_thread([&loop]() { loop.loop(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(60));

        std::promise<void> closed;
        auto closed_future = closed.get_future();
        loop.queue_in_loop([&]() {
            watch.reset();
            closed.set_value();
        });
        closed_future.wait();

        sock.notify();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        check(read_count == 0, "queued unwatched fd must not receive events");

        loop.quit();
        loop_thread.join();
        check(read_count == 0, "loop should stay quiet for closed watch until quit");
    }

    void test_fd_watch_raii_unregisters_without_closing_fd()
    {
        std::cout << "  [EventToken] FdWatch RAII unregisters without closing fd\n";
        NoopPoller poller;
        yuan::timer::WheelTimerManager timer_manager;
        yuan::net::EventLoop loop(&poller, &timer_manager);

        UdpSelfSocket sock;
        check(sock.init(), "udp self socket should initialize for RAII test");

        uint64_t generation = 0;
        {
            auto watch = (&loop)->watch_fd(sock.fd(), yuan::net::IoEvent::read, [](yuan::net::IoEvent) {});
            check(watch.active(), "FdWatch should be active");
            generation = watch.generation();
            check(loop.accepts_poll_event_for_test({sock.fd(), yuan::net::IoEvent::read, generation}),
                  "FdWatch should register generation");
        }

        check(!loop.accepts_poll_event_for_test({sock.fd(), yuan::net::IoEvent::read, generation}),
              "FdWatch destructor should unregister watch");
        check(sock.fd() >= 0, "FdWatch destructor should not close caller-owned fd");
    }
}

int main()
{
    std::cout << "Running event token tests...\n\n";
    test_generation_validation();
    test_reused_fd_stale_watch_is_ignored();
    test_callback_close_invalidates_later_events();
    test_cross_thread_queue_wakes_idle_loop();
    test_quit_before_loop_is_preserved();
    test_cross_thread_sync_operation_and_close();
    test_real_fd_read_close_lifecycle();
    test_real_fd_cross_thread_watch_wakes_poller();
    test_real_fd_cross_thread_unwatch_while_polling();
    test_fd_watch_raii_unregisters_without_closing_fd();

    std::cout << "\nEvent token tests finished: " << g_passed << " passed, " << g_failed << " failed\n";
    return g_failed == 0 ? 0 : 1;
}
