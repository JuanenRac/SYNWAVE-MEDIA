// =============================================================================
// SYNWAVE - include/synwave/api.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

#include "synwave/tcp.hpp"

namespace synwave::media::api {

// The local interface of a service (docs/LOCAL_API.md): one connection, one line of JSON asked and one answered. It only
// listens on a loopback address. No thread: poll() is called from the loop of the service and never waits.

constexpr std::size_t kLineMax = 512;

inline bool loopback(const tcp::Endpoint& endpoint) { return endpoint.address.rfind("127.", 0) == 0; }

// The members of one flat JSON object; strings without their quotes, other values as written. Escapes, nesting, a name
// twice or anything after the object: false.
inline bool parse_request(std::string_view text, std::map<std::string, std::string>& out) {
    std::size_t at = 0;
    const auto blanks = [&] {
        while (at < text.size() && (text[at] == ' ' || text[at] == '\t' || text[at] == '\r')) {
            ++at;
        }
    };
    const auto take = [&](char wanted) {
        blanks();
        if (at < text.size() && text[at] == wanted) {
            ++at;
            return true;
        }
        return false;
    };
    const auto word = [&](std::string& value) {
        blanks();
        const bool quoted = take('"');
        const std::size_t begin = at;
        const std::string_view stop = quoted ? std::string_view("\"\\") : std::string_view(",}{[]\":\\ \t\r");
        while (at < text.size() && stop.find(text[at]) == std::string_view::npos &&
               static_cast<unsigned char>(text[at]) >= 0x20) {
            ++at;
        }
        value = std::string(text.substr(begin, at - begin));
        return quoted ? take('"') : !value.empty();
    };
    std::map<std::string, std::string> found;
    if (!take('{')) {
        return false;
    }
    do {
        std::string key;
        std::string value;
        blanks();
        if (at >= text.size() || text[at] != '"' || !word(key) || !take(':') || !word(value) ||
            !found.emplace(key, value).second) {
            return false;
        }
    } while (take(','));
    if (!take('}')) {
        return false;
    }
    blanks();
    if (at != text.size() || found["v"] != "1") {
        return false;
    }
    out = found;
    return true;
}

inline std::string answer(std::string_view status, std::string_view reason) {
    return "{\"v\":1,\"status\":\"" + std::string(status) + "\",\"reason\":\"" + std::string(reason) + "\"}\n";
}

class LineServer {
public:
    static constexpr int kPatiencePolls = 200;

    LineServer() = default;
    LineServer(const LineServer&) = delete;
    LineServer& operator=(const LineServer&) = delete;
    ~LineServer() {
        tcp::detail::shut(client_);
        tcp::detail::shut(server_);
    }

    bool open(const tcp::Endpoint& endpoint) {
        if (!loopback(endpoint)) {
            return false;
        }
        server_ = tcp::detail::listener(endpoint);
        return server_ != tcp::kNone;
    }

    // `handle` gets the members of a well formed request and returns the whole answer line.
    template <typename Handle>
    void poll(Handle&& handle) {
        if (server_ == tcp::kNone) {
            return;
        }
        if (client_ == tcp::kNone) {
            client_ = accept(server_, nullptr, nullptr);
            if (client_ == tcp::kNone) {
                return;
            }
            tcp::detail::non_blocking(client_);
            line_.clear();
            reply_.clear();
            waited_ = 0;
        }
        if (reply_.empty()) {
            char buffer[kLineMax];
            const long got = static_cast<long>(recv(client_, buffer, sizeof(buffer), 0));
            if (got > 0) {
                line_.append(buffer, static_cast<std::size_t>(got));
            } else if (got == 0 || !tcp::detail::would_block()) {
                tcp::detail::shut(client_);
                return;
            }
            const std::size_t end = line_.find('\n');
            if (end != std::string::npos && end < kLineMax) {
                std::map<std::string, std::string> request;
                reply_ = parse_request(std::string_view(line_).substr(0, end), request)
                             ? handle(request)
                             : answer("rejected", "not a version 1 request");
            } else if (line_.size() >= kLineMax) {
                reply_ = answer("rejected", "the line is too long");
            }
        }
        if (!reply_.empty()) {
#ifdef _WIN32
            const long sent = ::send(client_, reply_.data(), static_cast<int>(reply_.size()), 0);
#else
            const long sent = static_cast<long>(::send(client_, reply_.data(), reply_.size(), MSG_NOSIGNAL));
#endif
            if (sent > 0) {
                reply_.erase(0, static_cast<std::size_t>(sent));
            }
            if (reply_.empty() || (sent < 0 && !tcp::detail::would_block())) {
                tcp::detail::shut(client_);
                return;
            }
        }
        if (++waited_ > kPatiencePolls) {
            tcp::detail::shut(client_);
        }
    }

private:
    tcp::Handle server_ = tcp::kNone;
    tcp::Handle client_ = tcp::kNone;
    std::string line_;
    std::string reply_;
    int waited_ = 0;
};

}  // namespace synwave::media::api
