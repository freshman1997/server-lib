#include "quic_stream_inbox.h"
#include "quic_stream_queue.h"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace yuan::net::quic;

namespace {
    void require(bool ok, const std::string &message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }

    void queues()
    {
        StreamQueue out;
        const auto limit = out.write_capacity(0);
        require(limit > 0, "empty stream has no capacity");
        std::vector<uint8_t> data(limit, 42);
        require(out.enqueue(0, data, false, nullptr), "write at limit");
        require(!out.enqueue(0, {1}, false, nullptr), "accepted over limit");
        require(out.enqueue(0, {}, true, nullptr), "FIN blocked at limit");
        require(!out.enqueue(0, {}, true, nullptr), "duplicate FIN");
        for (int id : {4, 8, 12})
            require(out.enqueue(id, data, false, nullptr), "independent stream blocked");
        require(out.write_capacity(16) == 0, "connection budget exceeded");
        out.release(0);
        out.release(0);
        require(out.write_capacity(16) == limit, "capacity not restored");

        StreamInbox in(StreamInbox::Mode::events_only);
        in.push(4, 10, data.data(), 2, false);
        in.push(4, 12, nullptr, 0, true);
        in.reset(8, 17);
        const auto events = in.take_all();
        require(events.size() == 3 && events[0].offset == 10 && events[0].data.size() == 2 &&
                events[1].fin && events[2].reset && events[2].app_error_code == 17, "event order");
        require(in.take_all().empty(), "events delivered twice");
    }

    void connections()
    {
        using namespace std::chrono_literals;
        auto endpoint = make_server_endpoint();
        ServerOptions server;
        server.port = 0;
        server.p2p_mode = true;
        server.alpn = "p2pdev/2";
        std::string error;
        require(endpoint && endpoint->configure(server, &error) && endpoint->listen(&error), error);
        Options options;
        options.server_name = "127.0.0.1";
        options.port = endpoint->local_port();
        options.p2p_mode = true;
        options.verify_peer = false;
        options.alpn = server.alpn;
        auto first = make_transport();
        auto second = make_transport();
        std::vector<std::shared_ptr<ServerConnection>> peers;
        std::vector<uint8_t> packet;
        auto until = [&](auto done) {
            const auto deadline = std::chrono::steady_clock::now() + 5s;
            do {
                require(endpoint->poll(peers, &error) != PollResult::failed, error);
                for (auto &peer : peers)
                    require(peer->poll(packet, &error) != PollResult::failed, error);
                for (auto *client : {first.get(), second.get()})
                    if (client && client->state() != State::disabled)
                        require(client->poll(packet, &error) != PollResult::failed, error);
                if (done())
                    return;
                std::this_thread::sleep_for(1ms);
            } while (std::chrono::steady_clock::now() < deadline);
            throw std::runtime_error("connection lifecycle timeout: " + error);
        };
        require(first->configure(options, &error) && first->connect(&error), error);
        until([&] { return peers.size() == 1 && peers.front()->handshake_completed() && first->handshake_completed(); });
        auto retired = peers.front();
        require(second->configure(options, &error) && second->connect(&error), error);
        until([&] { return peers.size() == 2 && peers[0]->handshake_completed() &&
                           peers[1]->handshake_completed() && second->handshake_completed(); });
        first.reset();
        retired->close();
        until([&] { return peers.size() == 1 && peers.front() != retired; });
        uint64_t id = 0;
        require(second->open_stream(id, &error) && second->write(id, {42}, &error), error);
        until([&] {
            require(peers.size() == 1, "wrong live connection count");
            for (const auto &event : peers.front()->take_received_streams())
                if (event.data == std::vector<uint8_t>{42})
                    return true;
            return false;
        });
        endpoint->close();
        require(peers.front()->poll(packet) == PollResult::closed, "connection survived endpoint");
    }
}

int main() try {
    queues();
    connections();
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
