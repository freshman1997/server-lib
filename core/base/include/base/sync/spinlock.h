#ifndef __YUAN_BASE_SYNC_SPINLOCK_H__
#define __YUAN_BASE_SYNC_SPINLOCK_H__

#include <atomic>
#include <thread>

#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
#include <immintrin.h>
#endif

namespace yuan::base
{
    namespace detail
    {
        inline void cpu_relax() noexcept
        {
#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
            _mm_pause();
#elif defined(__i386__) || defined(__x86_64__)
            __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
            __asm__ __volatile__("yield");
#else
            std::this_thread::yield();
#endif
        }
    } // namespace detail

    class Spinlock
    {
    public:
        Spinlock() = default;
        Spinlock(const Spinlock &) = delete;
        Spinlock &operator=(const Spinlock &) = delete;

        void lock() noexcept
        {
            for (unsigned int spins = 0;;) {
                if (!flag_.test_and_set(std::memory_order_acquire)) {
                    return;
                }
                while (flag_.test(std::memory_order_relaxed)) {
                    if (spins < 64) {
                        detail::cpu_relax();
                        ++spins;
                    } else {
                        std::this_thread::yield();
                    }
                }
            }
        }

        bool try_lock() noexcept
        {
            return !flag_.test_and_set(std::memory_order_acquire);
        }

        void unlock() noexcept
        {
            flag_.clear(std::memory_order_release);
        }

    private:
        std::atomic_flag flag_{};
    };
} // namespace yuan::base

#endif
