#ifndef __INET_ADDRESS_H__
#define __INET_ADDRESS_H__
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <netinet/in.h>
#endif

namespace yuan::net
{
    enum class AddressFamily {
        ipv4,
        ipv6
    };

    class InetAddress
    {
    public:
        InetAddress();

        InetAddress(std::string ip, int port);

        InetAddress(const ::sockaddr_in &addr);

        InetAddress(const ::sockaddr_in6 &addr);

        InetAddress(const ::sockaddr_storage &addr);

        InetAddress(const InetAddress &addr);

        InetAddress(InetAddress &&addr) noexcept;

        ~InetAddress() = default;

    public:
        InetAddress &operator=(const InetAddress &other);

        InetAddress &operator=(InetAddress &&other) noexcept;

        bool operator==(const InetAddress &other) const;

        bool operator!=(const InetAddress &other) const;

        bool operator<(const InetAddress &other) const;

        void set_addr(const std::string &ip, int port)
        {
            ip_ = ip;
            port_ = port;
            init_address();
        }

        int get_port() const
        {
            return port_;
        }

        const std::string &get_ip() const
        {
            return ip_;
        }

        AddressFamily family() const
        {
            return family_;
        }

        bool is_ipv6() const
        {
            return family_ == AddressFamily::ipv6;
        }

        void init_address();

        uint32_t get_net_ip() const;

        ::sockaddr_in to_ipv4_address() const;

        ::sockaddr_in6 to_ipv6_address() const;

        ::sockaddr_storage to_sockaddr() const;

        std::string to_address_key() const
        {
            if (is_ipv6()) {
                return "[" + ip_ + "]:" + std::to_string(port_);
            }
            return ip_ + ":" + std::to_string(port_);
        }

    public:
        static std::string normalize_host(const std::string &host);

        static std::string get_address_by_host(const std::string &host);

        static std::string get_ipv4_address_by_host(const std::string &host);

        static std::string get_ipv6_address_by_host(const std::string &host);

        static std::vector<InetAddress> resolve_all(const std::string &host, int port = 0);

        static bool is_valid_ipv4(const std::string &ip);

        static bool is_valid_ipv6(const std::string &ip);

        // Returns the number of network-order bytes written, or zero for an invalid address.
        static std::size_t parse_ip_bytes(const std::string &ip, std::array<uint8_t, 16> &bytes);

        static std::string from_ipv4_net(uint32_t net_ip);

        static std::string from_ipv4_bytes(const uint8_t *bytes);

        static std::string from_ipv6_bytes(const uint8_t *bytes);

    private:
        int port_;
        ::sockaddr_storage addr_;
        AddressFamily family_;
        std::string ip_;
    };
}

namespace std
{
#ifndef __APPLE__
    template <>
    struct hash<yuan::net::InetAddress>
    {
        size_t operator()(const yuan::net::InetAddress &address) const noexcept
        {
            std::size_t h1 = std::hash<std::string>
            {
            }
            (address.to_address_key());
            return h1;
        }
    };
#else
    template <>
    struct hash<yuan::net::InetAddress>
    {
        size_t operator()(const yuan::net::InetAddress &address) const noexcept
        {
            std::size_t h1 = std::hash<std::string>
            {
            }
            (address.to_address_key());
            return h1;
        }
    };
#endif
}

#endif
