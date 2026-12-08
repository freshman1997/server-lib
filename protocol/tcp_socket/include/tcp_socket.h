#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
namespace yuan::net::tcp {
using Socket = intptr_t;
constexpr Socket invalid_socket = static_cast<Socket>(-1);
bool initialize(std::string *error = nullptr);
void shutdown() noexcept;
void close(Socket socket) noexcept;
void shutdown_read(Socket socket) noexcept;
void shutdown_write(Socket socket) noexcept;
Socket connect(const std::string &host, uint16_t port, std::string *error = nullptr);
Socket listen(const std::string &host, uint16_t port, std::string *error = nullptr);
Socket accept(Socket listener);
uint16_t local_port(Socket socket);
bool read_exact(Socket socket, uint8_t *data, std::size_t size);
bool write_all(Socket socket, const uint8_t *data, std::size_t size);
}
