#include "base/time.h"

#include <chrono>
#include <iostream>
#include <thread>

namespace
{
    bool check(bool cond, const char *msg)
    {
        if (!cond) {
            std::cerr << "[FAIL] " << msg << "\n";
            return false;
        }
        return true;
    }
}

int main()
{
    yuan::base::time::test::reset();
    const auto t1 = yuan::base::time::steady_now_ms();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto t2 = yuan::base::time::steady_now_ms();
    if (!check(t2 >= t1, "steady_now_ms should be monotonic")) {
        return 1;
    }

    yuan::base::time::test::set_steady_ms(1000);
    if (!check(yuan::base::time::steady_now_ms() == 1000, "test::set_steady_ms should override steady_now_ms")) {
        return 1;
    }
    yuan::base::time::test::advance_steady_ms(250);
    if (!check(yuan::base::time::steady_now_ms() == 1250, "test::advance_steady_ms should advance steady_now_ms")) {
        return 1;
    }

    yuan::base::time::test::set_system_ms(5000);
    if (!check(yuan::base::time::system_now_ms() == 5000, "test::set_system_ms should override system_now_ms")) {
        return 1;
    }
    yuan::base::time::test::advance_system_ms(1500);
    if (!check(yuan::base::time::system_now_ms() == 6500, "test::advance_system_ms should advance system_now_ms")) {
        return 1;
    }

    yuan::base::time::test::reset();
    yuan::base::time::set_system_time_offset_seconds(60);
    if (!check(yuan::base::time::system_time_offset_seconds() == 60, "system_time_offset_seconds should reflect offset")) {
        return 1;
    }
    yuan::base::time::test::reset();

    std::cout << "time_api test passed\n";
    return 0;
}
