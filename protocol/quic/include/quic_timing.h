#pragma once

#include "base/time.h"

#include <cstddef>
#include <type_traits>

namespace yuan::net::quic
{
    enum class TimingStage { udp_recv, udp_send, read_packet, write_packet, encrypt, decrypt, header_mask, empty_recv, count };
    using TimingSink = void (*)(TimingStage, uint64_t elapsed_us, std::size_t bytes) noexcept;

    // Optional observer for the calling thread. No clocks are read without a sink.
    inline thread_local TimingSink timing_sink = nullptr;

    template<TimingStage Stage, class Operation>
    auto measure(Operation operation, std::size_t bytes = 0)
    {
        const auto sink = timing_sink;
        if (!sink)
            return operation();
        const auto start = base::time::steady_now_us();
        const auto result = operation();
        const auto end = base::time::steady_now_us();
        if constexpr (Stage == TimingStage::udp_recv || Stage == TimingStage::udp_send || Stage == TimingStage::write_packet)
            bytes = result > 0 ? static_cast<std::size_t>(result) : 0;
        sink(Stage, end >= start ? end - start : 0, bytes);
        if constexpr (Stage == TimingStage::udp_recv) {
            if (result <= 0)
                sink(TimingStage::empty_recv, 0, 0);
        }
        return result;
    }
}
