#include "yuan/redis/client_pool.h"

#include <cassert>
#include <chrono>
#include <iostream>

int main()
{
    auto pool = std::make_shared<yuan::redis::RedisClientPool>();
    assert(pool->closing());
    const auto lease = pool->acquire(std::chrono::milliseconds(1));
    assert(!lease.has_value());
    pool->close();
    assert(pool->closing());
    std::cout << "Redis pool lifecycle test passed\n";
    return 0;
}
