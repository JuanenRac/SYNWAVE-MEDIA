// =============================================================================
// SYNWAVE - include/synwave/tcp.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <list>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace synwave::media::tcp {

// Non-blocking TCP listeners for the service: one takes audio from a source (a new connection replaces the old one), the
// other hands the output to whoever connects (one that does not read is dropped). Addresses are numbers only.

using Bytes = std::vector<std::uint8_t>;

#ifdef _WIN32
using Handle = SOCKET;
constexpr Handle kNone = INVALID_SOCKET;
#else
using Handle = int;
constexpr Handle kNone = -1;
#endif

struct Endpoint {
    std::string address;
    unsigned long port = 0;
};

inline bool to_address(const Endpoint& endpoint, sockaddr_in& out) {
    out = sockaddr_in{};
    out.sin_family = AF_INET;
    out.sin_port = htons(static_cast<std::uint16_t>(endpoint.port));
    return endpoint.port <= 65535 && inet_pton(AF_INET, endpoint.address.c_str(), &out.sin_addr) == 1;
}

// "a.b.c.d:port"
inline bool parse_endpoint(std::string_view text, Endpoint& out) {
    const std::size_t colon = text.rfind(':');
    if (colon == std::string_view::npos || colon + 1 == text.size() || text.size() - colon > 6) {
        return false;
    }
    unsigned long port = 0;
    for (const char c : text.substr(colon + 1)) {
        if (c < '0' || c > '9') {
            return false;
        }
        port = port * 10 + static_cast<unsigned long>(c - '0');
    }
    out = Endpoint{std::string(text.substr(0, colon)), port};
    sockaddr_in ignored{};
    return to_address(out, ignored);
}

namespace detail {

inline void shut(Handle& handle) {
    if (handle != kNone) {
#ifdef _WIN32
        closesocket(handle);
#else
        close(handle);
#endif
        handle = kNone;
    }
}

inline void non_blocking(Handle handle) {
#ifdef _WIN32
    u_long on = 1;
    ioctlsocket(handle, FIONBIO, &on);
#else
    fcntl(handle, F_SETFL, fcntl(handle, F_GETFL, 0) | O_NONBLOCK);
#endif
}

inline bool would_block() {
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

// The socket library of Windows has to be started once; elsewhere there is nothing to do.
inline bool startup() {
#ifdef _WIN32
    static const bool started = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return started;
#else
    return true;
#endif
}

inline Handle listener(const Endpoint& endpoint) {
    if (!startup()) {
        return kNone;
    }
    sockaddr_in local{};
    if (!to_address(endpoint, local)) {
        return kNone;
    }
    Handle handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (handle == kNone) {
        return kNone;
    }
    const int on = 1;
    setsockopt(handle, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof(on));
    if (bind(handle, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0 || listen(handle, 8) != 0) {
        shut(handle);
        return kNone;
    }
    non_blocking(handle);
    return handle;
}

}  // namespace detail

class Source {
public:
    Source() = default;
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;
    ~Source() {
        detail::shut(client_);
        detail::shut(server_);
    }

    bool open(const Endpoint& endpoint) {
        server_ = detail::listener(endpoint);
        return server_ != kNone;
    }

    // Appends what has arrived, at most `limit` bytes. A new connection empties `out` first: half a frame of the old source
    // would shift the channels of the new one.
    void poll(Bytes& out, std::size_t limit) {
        if (server_ == kNone) {
            return;
        }
        const Handle next = accept(server_, nullptr, nullptr);
        if (next != kNone) {
            detail::shut(client_);
            client_ = next;
            detail::non_blocking(client_);
            ++connections_;
            out.clear();
        }
        char buffer[4096];
        std::size_t taken = 0;
        while (client_ != kNone && taken < limit) {
            const long got = static_cast<long>(recv(client_, buffer, sizeof(buffer), 0));
            if (got > 0) {
                out.insert(out.end(), buffer, buffer + got);
                taken += static_cast<std::size_t>(got);
            } else {
                if (got == 0 || !detail::would_block()) {
                    detail::shut(client_);
                }
                break;
            }
        }
    }

    std::size_t connections() const { return connections_; }

private:
    Handle server_ = kNone;
    Handle client_ = kNone;
    std::size_t connections_ = 0;
};

class Fanout {
public:
    static constexpr std::size_t kMaxClients = 8;
    static constexpr std::size_t kMaxPending = 4U << 20;

    Fanout() = default;
    Fanout(const Fanout&) = delete;
    Fanout& operator=(const Fanout&) = delete;
    ~Fanout() {
        for (Client& client : clients_) {
            detail::shut(client.handle);
        }
        detail::shut(server_);
    }

    bool open(const Endpoint& endpoint) {
        server_ = detail::listener(endpoint);
        return server_ != kNone;
    }

    void send(const Bytes& data) {
        if (server_ == kNone) {
            return;
        }
        Handle next = accept(server_, nullptr, nullptr);
        if (next != kNone) {
            if (clients_.size() < kMaxClients) {
                detail::non_blocking(next);
                clients_.push_back({next, {}});
            } else {
                detail::shut(next);
            }
        }
        for (auto client = clients_.begin(); client != clients_.end();) {
            Bytes& pending = client->pending;
            bool alive = pending.size() + data.size() <= kMaxPending;
            if (alive) {
                pending.insert(pending.end(), data.begin(), data.end());
#ifdef _WIN32
                const long sent = ::send(client->handle, reinterpret_cast<const char*>(pending.data()), static_cast<int>(pending.size()), 0);
#else
                const long sent = static_cast<long>(::send(client->handle, pending.data(), pending.size(), MSG_NOSIGNAL));
#endif
                if (sent >= 0) {
                    pending.erase(pending.begin(), pending.begin() + sent);
                } else {
                    alive = detail::would_block();
                }
            }
            if (alive) {
                ++client;
            } else {
                detail::shut(client->handle);
                client = clients_.erase(client);
                ++dropped_;
            }
        }
    }

    std::size_t clients() const { return clients_.size(); }
    std::size_t dropped() const { return dropped_; }

private:
    struct Client {
        Handle handle;
        Bytes pending;
    };
    Handle server_ = kNone;
    std::list<Client> clients_;
    std::size_t dropped_ = 0;
};

}  // namespace synwave::media::tcp
