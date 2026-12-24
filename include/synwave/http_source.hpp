// =============================================================================
// SYNWAVE - include/synwave/http_source.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "synwave/resampler_config.hpp"
#include "synwave/tcp.hpp"

namespace synwave::media::http {

// A listener of an Icecast or plain HTTP stream: it asks for the stream, removes the ICY metadata (keeping the title),
// and connects again when the stream ends or stalls. Nothing here waits. The address is a number; TLS is not implemented.
// The caller calls poll() every 10 ms, which is also the clock of the retries.

using Bytes = std::vector<std::uint8_t>;

struct Url {
    tcp::Endpoint server;
    std::string path = "/";
};

// "http://a.b.c.d:port/path"
inline bool parse_url(std::string_view text, Url& out) {
    if (text.rfind("http://", 0) != 0) {
        return false;
    }
    text.remove_prefix(7);
    const std::size_t slash = text.find('/');
    Url url;
    if (slash != std::string_view::npos) {
        url.path = std::string(text.substr(slash));
    }
    for (const char c : url.path) {
        if (static_cast<unsigned char>(c) <= 0x20 || static_cast<unsigned char>(c) >= 0x7F) {
            return false;
        }
    }
    if (!tcp::parse_endpoint(text.substr(0, slash), url.server)) {
        return false;
    }
    out = url;
    return true;
}

inline std::string base64(std::string_view text) {
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < text.size(); i += 3) {
        std::uint32_t group = 0;
        for (std::size_t j = 0; j < 3; ++j) {
            group = (group << 8) | (i + j < text.size() ? static_cast<std::uint8_t>(text[i + j]) : 0U);
        }
        const std::size_t have = std::min<std::size_t>(3, text.size() - i);
        for (std::size_t j = 0; j < 4; ++j) {
            out.push_back(j <= have ? table[(group >> (18 - 6 * j)) & 63U] : '=');
        }
    }
    return out;
}

// Separates the audio from the ICY metadata that follows every `interval` bytes of audio (0: none).
class IcyFilter {
public:
    void reset(std::size_t interval) {
        interval_ = interval;
        left_ = interval;
        metadata_ = 0;
        length_next_ = false;
        block_.clear();
    }

    void push(const std::uint8_t* data, std::size_t size, Bytes& audio) {
        std::size_t at = 0;
        while (at < size) {
            if (interval_ == 0) {
                audio.insert(audio.end(), data + at, data + size);
                return;
            }
            if (left_ != 0) {
                const std::size_t take = std::min(left_, size - at);
                audio.insert(audio.end(), data + at, data + at + take);
                at += take;
                left_ -= take;
                length_next_ = left_ == 0;
            } else if (length_next_) {
                metadata_ = 16U * data[at++];
                length_next_ = false;
                block_.clear();
                if (metadata_ == 0) {
                    left_ = interval_;
                }
            } else {
                const std::size_t take = std::min(metadata_ - block_.size(), size - at);
                block_.append(reinterpret_cast<const char*>(data + at), take);
                at += take;
                if (block_.size() == metadata_) {
                    read_title();
                    left_ = interval_;
                }
            }
        }
    }

    const std::string& title() const { return title_; }

private:
    void read_title() {
        const std::size_t start = block_.find("StreamTitle='");
        if (start == std::string::npos) {
            return;
        }
        const std::size_t end = block_.find("';", start + 13);
        if (end != std::string::npos) {
            title_ = block_.substr(start + 13, std::min<std::size_t>(end - start - 13, 256));
        }
    }

    std::size_t interval_ = 0;
    std::size_t left_ = 0;
    std::size_t metadata_ = 0;
    bool length_next_ = false;
    std::string block_;
    std::string title_;
};

class Source {
public:
    static constexpr std::uint32_t kRetryPolls = 200;   // 2 s
    static constexpr std::uint32_t kStallPolls = 1000;  // 10 s without a byte

    Source() = default;
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;
    ~Source() { tcp::detail::shut(socket_); }

    // `credentials` is "user:password", or empty.
    bool open(const Url& url, const std::string& credentials) {
        url_ = url;
        authorization_ = credentials.empty() ? std::string() : "Authorization: Basic " + base64(credentials) + "\r\n";
        return tcp::detail::startup() && tcp::to_address(url_.server, to_);
    }

    // Appends the audio bytes that have arrived, about `limit` at most. A new connection empties `out` first.
    void poll(Bytes& out, std::size_t limit) {
        if (socket_ == tcp::kNone) {
            if (wait_ != 0) {
                --wait_;
                return;
            }
            connect_now();
            return;
        }
        if (++quiet_ > kStallPolls) {
            drop();
            return;
        }
        if (!request_.empty()) {
            send_request();
            return;
        }
        char buffer[4096];
        std::size_t taken = 0;
        while (socket_ != tcp::kNone && taken < limit) {
            const long got = static_cast<long>(recv(socket_, buffer, sizeof(buffer), 0));
            if (got <= 0) {
                if (got == 0 || !tcp::detail::would_block()) {
                    drop();
                }
                return;
            }
            quiet_ = 0;
            taken += static_cast<std::size_t>(got);
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(buffer);
            if (streaming_) {
                filter_.push(bytes, static_cast<std::size_t>(got), out);
            } else {
                headers_.append(buffer, static_cast<std::size_t>(got));
                read_headers(out);
            }
        }
    }

    std::size_t connections() const { return connections_; }
    const std::string& title() const { return filter_.title(); }
    const std::string& content_type() const { return content_type_; }

private:
    void connect_now() {
        socket_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (socket_ == tcp::kNone) {
            wait_ = kRetryPolls;
            return;
        }
        tcp::detail::non_blocking(socket_);
        // the result is learnt from the writability of the socket
        connect(socket_, reinterpret_cast<const sockaddr*>(&to_), sizeof(to_));
        request_ = "GET " + url_.path + " HTTP/1.0\r\nHost: " + url_.server.address + ":" + std::to_string(url_.server.port) +
                   "\r\nUser-Agent: synwave-mediad\r\nIcy-MetaData: 1\r\n" + authorization_ + "\r\n";
        headers_.clear();
        streaming_ = false;
        quiet_ = 0;
    }

    void send_request() {
        fd_set writable;
        FD_ZERO(&writable);
        FD_SET(socket_, &writable);
        timeval now{};
        if (select(static_cast<int>(socket_) + 1, nullptr, &writable, nullptr, &now) != 1) {
            return;
        }
#ifdef _WIN32
        const long sent = ::send(socket_, request_.data(), static_cast<int>(request_.size()), 0);
#else
        const long sent = static_cast<long>(::send(socket_, request_.data(), request_.size(), MSG_NOSIGNAL));
#endif
        if (sent > 0) {
            request_.erase(0, static_cast<std::size_t>(sent));
        } else if (!tcp::detail::would_block()) {
            drop();
        }
    }

    void read_headers(Bytes& out) {
        const std::size_t end = headers_.find("\r\n\r\n");
        if (end == std::string::npos) {
            if (headers_.size() > 16384) {
                drop();
            }
            return;
        }
        std::string lower = headers_.substr(0, end + 2);
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
        const std::size_t line = lower.find("\r\n");
        if (lower.substr(0, line).find(" 200") == std::string::npos) {
            drop();
            return;
        }
        const auto value = [&](const std::string& name) {
            const std::size_t at = lower.find("\r\n" + name + ":");
            if (at == std::string::npos) {
                return std::string();
            }
            const std::size_t from = at + name.size() + 3;
            return std::string(text::trim(std::string_view(lower).substr(from, lower.find("\r\n", from) - from)));
        };
        unsigned long interval = 0;
        const std::string metaint = value("icy-metaint");
        if (!metaint.empty() && !text::to_unsigned(metaint, 1UL << 20, interval)) {
            drop();
            return;
        }
        content_type_ = value("content-type");
        filter_.reset(interval);
        streaming_ = true;
        out.clear();
        ++connections_;
        filter_.push(reinterpret_cast<const std::uint8_t*>(headers_.data()) + end + 4, headers_.size() - end - 4, out);
        headers_.clear();
    }

    void drop() {
        tcp::detail::shut(socket_);
        wait_ = kRetryPolls;
        streaming_ = false;
    }

    Url url_;
    sockaddr_in to_{};
    tcp::Handle socket_ = tcp::kNone;
    std::string authorization_;
    std::string request_;
    std::string headers_;
    std::string content_type_;
    IcyFilter filter_;
    std::uint32_t wait_ = 0;
    std::uint32_t quiet_ = 0;
    std::size_t connections_ = 0;
    bool streaming_ = false;
};

}  // namespace synwave::media::http
