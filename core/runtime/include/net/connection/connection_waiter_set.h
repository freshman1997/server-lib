#ifndef __YUAN_NET_CONNECTION_WAITER_SET_H__
#define __YUAN_NET_CONNECTION_WAITER_SET_H__

#include "base/sync/spinlock.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

namespace yuan::net
{
    class Connection;

    enum class ConnectionEvent
    {
        connected,
        readable,
        writable,
        closed,
        error,
        input_shutdown,
    };

    class ConnectionWaiterSet
    {
    public:
        using EventWaiter = std::function<void(Connection &)>;

        struct Registration
        {
            ConnectionEvent event;
            EventWaiter waiter;
        };

        uint64_t add(ConnectionEvent event, EventWaiter waiter)
        {
            if (!waiter) {
                return 0;
            }

            std::lock_guard<yuan::base::Spinlock> lock(mutex_);
            const auto id = next_id_++;
            count_.fetch_add(1, std::memory_order_release);
            waiters_.push_back(Entry{ id, event, std::move(waiter) });
            return id;
        }

        void add_batch(Registration *registrations, std::size_t count, std::vector<uint64_t> &ids)
        {
            if (!registrations || count == 0) {
                return;
            }

            std::lock_guard<yuan::base::Spinlock> lock(mutex_);
            ids.reserve(ids.size() + count);
            std::size_t added = 0;
            for (std::size_t i = 0; i < count; ++i) {
                auto &reg = registrations[i];
                if (!reg.waiter) {
                    ids.push_back(0);
                    continue;
                }
                const auto id = next_id_++;
                waiters_.push_back(Entry{ id, reg.event, std::move(reg.waiter) });
                ids.push_back(id);
                ++added;
            }
            if (added != 0) {
                count_.fetch_add(static_cast<uint32_t>(added), std::memory_order_release);
            }
        }

        std::size_t add_batch(Registration *registrations,
                              std::size_t count,
                              uint64_t *ids,
                              std::size_t ids_capacity)
        {
            if (!registrations || count == 0 || !ids || ids_capacity == 0) {
                return 0;
            }

            const std::size_t limit = std::min(count, ids_capacity);
            std::lock_guard<yuan::base::Spinlock> lock(mutex_);
            std::size_t added = 0;
            for (std::size_t i = 0; i < limit; ++i) {
                auto &reg = registrations[i];
                if (!reg.waiter) {
                    ids[i] = 0;
                    continue;
                }
                const auto id = next_id_++;
                waiters_.push_back(Entry{ id, reg.event, std::move(reg.waiter) });
                ids[i] = id;
                ++added;
            }
            if (added != 0) {
                count_.fetch_add(static_cast<uint32_t>(added), std::memory_order_release);
            }
            return limit;
        }

        void remove(uint64_t id)
        {
            if (id == 0) {
                return;
            }

            std::lock_guard<yuan::base::Spinlock> lock(mutex_);
            const auto old_size = waiters_.size();
            waiters_.erase(std::remove_if(waiters_.begin(), waiters_.end(), [id](const Entry &entry) {
                return entry.id == id;
            }), waiters_.end());
            if (waiters_.size() != old_size) {
                count_.fetch_sub(1, std::memory_order_release);
            }
        }

        void remove_batch(const std::vector<uint64_t> &ids)
        {
            remove_batch(ids.data(), ids.size());
        }

        void remove_batch(const uint64_t *ids, std::size_t count)
        {
            if (!ids || count == 0) {
                return;
            }

            std::lock_guard<yuan::base::Spinlock> lock(mutex_);
            const auto old_size = waiters_.size();
            waiters_.erase(std::remove_if(waiters_.begin(), waiters_.end(), [ids, count](const Entry &entry) {
                for (std::size_t i = 0; i < count; ++i) {
                    if (ids[i] != 0 && ids[i] == entry.id) {
                        return true;
                    }
                }
                return false;
            }), waiters_.end());
            const auto removed = old_size - waiters_.size();
            if (removed != 0) {
                count_.fetch_sub(static_cast<uint32_t>(removed), std::memory_order_release);
            }
        }

        bool has(ConnectionEvent event) const
        {
            if (count_.load(std::memory_order_acquire) == 0) {
                return false;
            }
            std::lock_guard<yuan::base::Spinlock> lock(mutex_);
            return std::any_of(waiters_.begin(), waiters_.end(), [event](const Entry &entry) {
                return entry.event == event;
            });
        }

        void notify(ConnectionEvent event, Connection &conn)
        {
            if (count_.load(std::memory_order_acquire) == 0) {
                return;
            }

            std::vector<EventWaiter> callbacks;
            {
                std::lock_guard<yuan::base::Spinlock> lock(mutex_);
                std::size_t removed = 0;
                for (auto it = waiters_.begin(); it != waiters_.end();) {
                    if (it->event == event) {
                        callbacks.push_back(std::move(it->callback));
                        it = waiters_.erase(it);
                        ++removed;
                    } else {
                        ++it;
                    }
                }
                if (removed != 0) {
                    count_.fetch_sub(static_cast<uint32_t>(removed), std::memory_order_release);
                }
            }

            for (auto &callback : callbacks) {
                if (callback) {
                    callback(conn);
                }
            }
        }

        void clear()
        {
            std::lock_guard<yuan::base::Spinlock> lock(mutex_);
            waiters_.clear();
            count_.store(0, std::memory_order_release);
        }

    private:
        struct Entry
        {
            uint64_t id = 0;
            ConnectionEvent event = ConnectionEvent::connected;
            EventWaiter callback;
        };

        mutable yuan::base::Spinlock mutex_;
        std::atomic_uint32_t count_{0};
        uint64_t next_id_ = 1;
        std::vector<Entry> waiters_;
    };
} // namespace yuan::net

#endif
