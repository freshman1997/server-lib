#include "yuan/redis/client_pool.h"
#include "yuan/redis/commands.h"
#include "yuan/redis/subscriber.h"
#include "yuan/redis/sync_client.h"

#include "net/socket/socket.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <atomic>
#include <cassert>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace yuan::redis;

struct RecordedCall {
    std::string command;
    std::vector<std::string> args;
};

class MockCommandClient : public RedisCommandsMixin<MockCommandClient, RedisResult<RedisValue>> {
public:
    using CommandsBase = RedisCommandsMixin<MockCommandClient, RedisResult<RedisValue>>;
    using CommandsBase::pipeline;

    RedisResult<RedisValue> execute(std::string command, std::vector<std::string> arguments = {})
    {
        last_ = RecordedCall{std::move(command), std::move(arguments)};
        return RedisResult<RedisValue>(RedisValue{"OK"});
    }

    RedisResult<RedisValue> pipeline(std::vector<RedisCommand> commands)
    {
        last_pipeline_ = std::move(commands);
        return RedisResult<RedisValue>(RedisValue(RedisArray{}));
    }

    const RecordedCall &last() const { return last_; }
    const std::vector<RedisCommand> &last_pipeline() const { return last_pipeline_; }

private:
    RecordedCall last_;
    std::vector<RedisCommand> last_pipeline_;
};

void test_command_builders()
{
    MockCommandClient c;

    // String
    c.set("k1", "v1", 60, true);
    assert(c.last().command == "SET");
    assert((c.last().args == std::vector<std::string>{"k1", "v1", "EX", "60", "NX"}));
    c.incrby("cnt", 5);
    assert(c.last().command == "INCRBY");
    assert((c.last().args == std::vector<std::string>{"cnt", "5"}));
    c.mget({"a", "b"});
    assert(c.last().command == "MGET");

    // Key
    c.exists(std::string{"k1"});
    assert(c.last().command == "EXISTS");
    assert((c.last().args == std::vector<std::string>{"k1"}));
    c.exists(std::vector<std::string>{"k1", "k2"});
    assert(c.last().command == "EXISTS");
    assert((c.last().args == std::vector<std::string>{"k1", "k2"}));
    c.scan(0, "user:*", 50);
    assert(c.last().command == "SCAN");
    assert((c.last().args == std::vector<std::string>{"0", "MATCH", "user:*", "COUNT", "50"}));
    c.key_type("k1");
    assert(c.last().command == "TYPE");

    // Hash
    c.hincrby("h", "f", 3);
    assert(c.last().command == "HINCRBY");
    c.hmget("h", {"f1", "f2"});
    assert((c.last().args == std::vector<std::string>{"h", "f1", "f2"}));
    c.hdel("h", {"f1"});
    assert(c.last().command == "HDEL");

    // List
    c.lpush("l", {"a", "b"});
    assert(c.last().command == "LPUSH");
    assert((c.last().args == std::vector<std::string>{"l", "a", "b"}));
    c.linsert("l", "pivot", "val", true);
    assert((c.last().args == std::vector<std::string>{"l", "BEFORE", "pivot", "val"}));

    // Set
    c.sinterstore("dst", {"s1", "s2"});
    assert(c.last().command == "SINTERSTORE");
    assert((c.last().args == std::vector<std::string>{"dst", "s1", "s2"}));

    // ZSet
    c.zadd("z", {{"m1", 1.5}}, true, false, true, false);
    assert(c.last().command == "ZADD");
    assert(c.last().args.size() == 5 && c.last().args[1] == "NX" && c.last().args[2] == "CH");
    c.zrangebyscore("z", 1.0, 5.0, true, true, false, 0, 10);
    assert(c.last().command == "ZRANGEBYSCORE");
    assert(c.last().args[1] == "(1" && c.last().args[3] == "WITHSCORES" && c.last().args[4] == "LIMIT");
    c.zrangebylex("z", "a", "z", true, false);
    assert(c.last().command == "ZRANGEBYLEX");
    assert(c.last().args[1] == "(a" && c.last().args[2] == "[z");

    // Server & Stream
    c.flushdb(true);
    assert(c.last().command == "FLUSHDB");
    assert((c.last().args == std::vector<std::string>{"ASYNC"}));
    c.xgroup_create("s", "g", "0", true);
    assert(c.last().command == "XGROUP");
    assert((c.last().args == std::vector<std::string>{"CREATE", "s", "g", "0", "MKSTREAM"}));
    c.xreadgroup("g", "c1", {"s", ">"}, 10, true, 5000);
    assert(c.last().command == "XREADGROUP");
    assert((c.last().args == std::vector<std::string>{"GROUP", "g", "c1", "COUNT", "10", "BLOCK", "5000", "STREAMS", "s", ">"}));

    // Bitmap & Geo
    c.setbit("bm", 7, 1);
    assert(c.last().command == "SETBIT");
    c.geoadd("geo", {{13.36, 38.11, "Palermo"}});
    assert(c.last().command == "GEOADD");
    c.georadius("geo", 15.0, 37.0, 200.0, "km", 5, true, true, false, "ASC");
    assert(c.last().command == "GEORADIUS");

    // Transaction & Script & Pipeline
    c.eval("return ARGV[1]", {"k1"}, {"arg1"});
    assert(c.last().command == "EVAL");
    assert((c.last().args == std::vector<std::string>{"return ARGV[1]", "1", "k1", "arg1"}));
    c.script_load("return 1");
    assert((c.last().args == std::vector<std::string>{"LOAD", "return 1"}));
    c.pipeline(std::vector<std::string>{"SET a 'hello world'", "GET a"});
    assert(c.last_pipeline().size() == 2);
    assert(c.last_pipeline()[0].name == "SET");
    assert((c.last_pipeline()[0].arguments == std::vector<std::string>{"a", "hello world"}));

    // Production Redis 6/7 commands
    MockCommandClient::SetOptions set_opts;
    set_opts.px_milliseconds = 1500;
    set_opts.nx = true;
    set_opts.get = true;
    c.set_with_options("lock:1", "tok", set_opts);
    assert(c.last().command == "SET");
    assert((c.last().args == std::vector<std::string>{"lock:1", "tok", "NX", "GET", "PX", "1500"}));
    c.getdel("k1");
    assert(c.last().command == "GETDEL");
    c.copy("src", "dst", 2, true);
    assert((c.last().args == std::vector<std::string>{"src", "dst", "DB", "2", "REPLACE"}));
    c.hsetnx("h", "f", "v");
    assert(c.last().command == "HSETNX");
    c.blpop({"q1", "q2"}, 5);
    assert((c.last().args == std::vector<std::string>{"q1", "q2", "5"}));
    c.lmove("src", "dst", "RIGHT", "LEFT");
    assert(c.last().command == "LMOVE");
    c.smismember("s", {"a", "b"});
    assert(c.last().command == "SMISMEMBER");
    c.zmscore("z", {"m1", "m2"});
    assert(c.last().command == "ZMSCORE");
    c.pfadd("hll", {"u1", "u2"});
    assert(c.last().command == "PFADD");
    c.geosearch("geo", 13.36, 38.11, 100.0, "km", 5, true, true, false, "ASC");
    assert(c.last().command == "GEOSEARCH");
    c.xautoclaim("s", "g", "c1", 1000, "0-0", 10, true);
    assert(c.last().command == "XAUTOCLAIM");
    c.hello(3, "admin", "secret", "app-1");
    assert((c.last().args == std::vector<std::string>{"3", "AUTH", "admin", "secret", "SETNAME", "app-1"}));
    c.acl_whoami();
    assert(c.last().command == "ACL");
    c.slowlog_get(10);
    assert((c.last().args == std::vector<std::string>{"GET", "10"}));
    c.memory_usage("k1", 5);
    assert((c.last().args == std::vector<std::string>{"USAGE", "k1", "SAMPLES", "5"}));
    c.cluster_slots();
    assert((c.last().args == std::vector<std::string>{"SLOTS"}));
    c.eval_ro("return 1", {}, {});
    assert(c.last().command == "EVAL_RO");
    c.fcall("myfunc", {"k1"}, {"a1"});
    assert(c.last().command == "FCALL");
    c.spublish("shard:ch", "msg");
    assert(c.last().command == "SPUBLISH");
    c.pubsub_channels("news*");
    assert((c.last().args == std::vector<std::string>{"CHANNELS", "news*"}));
}

#ifdef _WIN32
using RawSocket = SOCKET;
constexpr RawSocket kInvalidSock = INVALID_SOCKET;
inline void close_sock(RawSocket s) { closesocket(s); }
#else
using RawSocket = int;
constexpr RawSocket kInvalidSock = -1;
inline void close_sock(RawSocket s) { close(s); }
#endif

void send_all(RawSocket s, std::string_view data)
{
    std::size_t sent = 0;
    while (sent < data.size()) {
        const auto n = ::send(s, data.data() + sent, static_cast<int>(data.size() - sent), 0);
        if (n <= 0)
            break;
        sent += static_cast<std::size_t>(n);
    }
}

void test_loopback_tx_and_pubsub()
{
#ifdef _WIN32
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    RawSocket listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    assert(listen_fd != kInvalidSock);
    int opt = 1;
    ::setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&opt), sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    assert(::bind(listen_fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0);
    assert(::listen(listen_fd, 4) == 0);

    socklen_t len = sizeof(addr);
    assert(::getsockname(listen_fd, reinterpret_cast<sockaddr *>(&addr), &len) == 0);
    const std::uint16_t port = ntohs(addr.sin_port);

    std::thread server_thread([listen_fd]() {
        // Connection 1: transaction multi_exec
        RawSocket c1 = ::accept(listen_fd, nullptr, nullptr);
        if (c1 != kInvalidSock) {
            RespDecoder dec;
            char buf[2048];
            int cmd_idx = 0;
            while (cmd_idx < 4) {
                const auto n = ::recv(c1, buf, sizeof(buf), 0);
                if (n <= 0)
                    break;
                dec.append(std::string_view(buf, static_cast<std::size_t>(n)));
                while (true) {
                    auto frame = dec.next();
                    if (frame.status != RespDecodeStatus::complete)
                        break;
                    const auto *arr = frame.value.as_array();
                    assert(arr && !arr->empty());
                    const auto &cmd = (*arr)[0].as_string();
                    if (cmd == "WATCH" || cmd == "MULTI") {
                        send_all(c1, "+OK\r\n");
                    } else if (cmd == "SET") {
                        send_all(c1, "+QUEUED\r\n");
                    } else if (cmd == "EXEC") {
                        send_all(c1, "*1\r\n+OK\r\n");
                    }
                    ++cmd_idx;
                }
            }
            close_sock(c1);
        }

        // Connection 2: pubsub subscriber
        RawSocket c2 = ::accept(listen_fd, nullptr, nullptr);
        if (c2 != kInvalidSock) {
            RespDecoder dec;
            char buf[2048];
            bool done = false;
            while (!done) {
                const auto n = ::recv(c2, buf, sizeof(buf), 0);
                if (n <= 0)
                    break;
                dec.append(std::string_view(buf, static_cast<std::size_t>(n)));
                while (true) {
                    auto frame = dec.next();
                    if (frame.status != RespDecodeStatus::complete)
                        break;
                    const auto *arr = frame.value.as_array();
                    assert(arr && !arr->empty());
                    const auto &cmd = (*arr)[0].as_string();
                    if (cmd == "SUBSCRIBE") {
                        send_all(c2, "*3\r\n$9\r\nsubscribe\r\n$4\r\nnews\r\n:1\r\n");
                        send_all(c2, "*3\r\n$7\r\nmessage\r\n$4\r\nnews\r\n$5\r\nhello\r\n");
                    } else if (cmd == "PSUBSCRIBE") {
                        send_all(c2, "*3\r\n$10\r\npsubscribe\r\n$6\r\nevent*\r\n:2\r\n");
                        send_all(c2, "*4\r\n$8\r\npmessage\r\n$6\r\nevent*\r\n$7\r\nevent.1\r\n$7\r\npayload\r\n");
                    } else if (cmd == "UNSUBSCRIBE") {
                        send_all(c2, "*3\r\n$11\r\nunsubscribe\r\n$4\r\nnews\r\n:1\r\n");
                        done = true;
                    }
                }
            }
            close_sock(c2);
        }
        // Connection 3: stale-connection reconnect test (first conn drops after PING, second serves GET)
        RawSocket c3 = ::accept(listen_fd, nullptr, nullptr);
        if (c3 != kInvalidSock) {
            RespDecoder dec;
            char buf[512];
            const auto n = ::recv(c3, buf, sizeof(buf), 0);
            if (n > 0) {
                dec.append(std::string_view(buf, static_cast<std::size_t>(n)));
                auto frame = dec.next();
                if (frame.status == RespDecodeStatus::complete)
                    send_all(c3, "+PONG\r\n");
            }
            close_sock(c3);
        }
        RawSocket c4 = ::accept(listen_fd, nullptr, nullptr);
        if (c4 != kInvalidSock) {
            RespDecoder dec;
            char buf[512];
            const auto n = ::recv(c4, buf, sizeof(buf), 0);
            if (n > 0) {
                dec.append(std::string_view(buf, static_cast<std::size_t>(n)));
                auto frame = dec.next();
                if (frame.status == RespDecodeStatus::complete)
                    send_all(c4, "$9\r\nrecovered\r\n");
            }
            close_sock(c4);
        }

        // Connection 5: RedisClientPool init (PING) + GET
        RawSocket c5 = ::accept(listen_fd, nullptr, nullptr);
        if (c5 != kInvalidSock) {
            RespDecoder dec;
            char buf[1024];
            int served = 0;
            while (served < 2) {
                const auto n = ::recv(c5, buf, sizeof(buf), 0);
                if (n <= 0)
                    break;
                dec.append(std::string_view(buf, static_cast<std::size_t>(n)));
                while (true) {
                    auto frame = dec.next();
                    if (frame.status != RespDecodeStatus::complete)
                        break;
                    const auto *arr = frame.value.as_array();
                    assert(arr && !arr->empty());
                    const auto &cmd = (*arr)[0].as_string();
                    if (cmd == "PING")
                        send_all(c5, "+PONG\r\n");
                    else
                        send_all(c5, "$6\r\npooled\r\n");
                    ++served;
                }
            }
            close_sock(c5);
        }
        close_sock(listen_fd);
    });

    RedisOptions opts;
    opts.host = "127.0.0.1";
    opts.port = port;
    opts.command_timeout_ms = 2000;

    // Test multi_exec
    {
        SyncRedisClient client(opts);
        auto tx = client.multi_exec(std::vector<std::string>{"SET foo bar"}, {"foo"});
        assert(tx && tx.value().is_array() && tx.value().as_array()->size() == 1);
        assert((*tx.value().as_array())[0].as_string() == "OK");
        client.close();
    }

    // Test SyncRedisSubscriber
    {
        SyncRedisSubscriber sub(opts);
        auto s1 = sub.subscribe({"news"});
        assert(s1 && s1.value().is_array());
        auto m1 = sub.next_message(2000);
        assert(m1 && m1.value().kind == PubSubMessageKind::message);
        assert(m1.value().channel == "news" && m1.value().payload == "hello");

        auto s2 = sub.psubscribe({"event*"});
        assert(s2 && s2.value().is_array());
        auto m2 = sub.next_message(2000);
        assert(m2 && m2.value().kind == PubSubMessageKind::pmessage);
        assert(m2.value().pattern == "event*" && m2.value().channel == "event.1" && m2.value().payload == "payload");

        auto u1 = sub.unsubscribe({"news"});
        assert(u1 && u1.value().is_array());
        sub.close();
    }

    // Test transparent reconnect after peer closes idle connection
    {
        SyncRedisClient client(opts);
        auto p = client.ping();
        assert(p && p.value().as_string() == "PONG");
        auto g = client.get("reconn_key");
        assert(g && g.value().as_string() == "recovered");
        client.close();
    }

    // Test RedisClientPool + PooledRedisClient typed commands & metrics
    {
        auto pool = std::make_shared<RedisClientPool>();
        assert(pool->init(opts, 1));
        assert(pool->size() == 1 && pool->available() == 1 && pool->in_use() == 0);
        {
            auto lease = pool->acquire(std::chrono::milliseconds(1000));
            assert(lease.has_value());
            assert(pool->available() == 0 && pool->in_use() == 1);
            auto r = lease->get("pool_key");
            assert(r && r.value().as_string() == "pooled");
        }
        assert(pool->available() == 1 && pool->in_use() == 0);
        pool->close();
    }

    server_thread.join();
}

} // namespace

int main()
{
    test_command_builders();
    test_loopback_tx_and_pubsub();
    std::cout << "redis commands, tx, and pubsub tests passed\n";
    return 0;
}
