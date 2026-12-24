// =============================================================================
// SYNWAVE - include/synwave/srt_source.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "synwave/tcp.hpp"

#ifdef SYNWAVE_WITH_SRT
#include <srt/srt.h>
#endif

namespace synwave::media::srt {

// A live SRT source (libsrt, a system library, MPL-2.0): it listens for a caller or calls a listener, with an optional
// passphrase (AES). Built only where libsrt is present; otherwise open() says so. Nothing here waits.

using Bytes = std::vector<std::uint8_t>;

#ifdef SYNWAVE_WITH_SRT

constexpr bool kAvailable = true;

class Source {
public:
    static constexpr std::uint32_t kRetryPolls = 100;  // 1 s at 10 ms a call

    Source() = default;
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;
    ~Source() {
        shut(link_);
        shut(server_);
        if (started_) {
            srt_cleanup();
        }
    }

    // `passphrase` is empty (no encryption) or 10 to 79 characters. An empty string on success.
    std::string open(const tcp::Endpoint& endpoint, bool caller, const std::string& passphrase, int latency_ms) {
        if (!passphrase.empty() && (passphrase.size() < 10 || passphrase.size() > 79)) {
            return "the SRT passphrase needs 10 to 79 characters";
        }
        if (!tcp::to_address(endpoint, address_) || srt_startup() < 0) {
            return "cannot start SRT";
        }
        started_ = true;
        caller_ = caller;
        passphrase_ = passphrase;
        latency_ms_ = latency_ms;
        if (!caller_) {
            server_ = make();
            if (server_ == SRT_INVALID_SOCK ||
                srt_bind(server_, reinterpret_cast<const sockaddr*>(&address_), sizeof(address_)) == SRT_ERROR ||
                srt_listen(server_, 1) == SRT_ERROR) {
                return "cannot listen for the SRT input";
            }
        }
        return std::string();
    }

    void poll(Bytes& out, std::size_t limit) {
        if (!caller_) {
            sockaddr_storage from{};
            int length = sizeof(from);
            const SRTSOCKET next = srt_accept(server_, reinterpret_cast<sockaddr*>(&from), &length);
            if (next != SRT_INVALID_SOCK) {
                shut(link_);
                link_ = next;
                const bool no = false;
                srt_setsockflag(link_, SRTO_RCVSYN, &no, sizeof(no));
                connected_ = false;
            }
        } else if (link_ == SRT_INVALID_SOCK) {
            if (wait_ != 0) {
                --wait_;
                return;
            }
            link_ = make();
            if (link_ != SRT_INVALID_SOCK &&
                srt_connect(link_, reinterpret_cast<const sockaddr*>(&address_), sizeof(address_)) == SRT_ERROR) {
                drop();
            }
            connected_ = false;
        }
        if (link_ == SRT_INVALID_SOCK) {
            return;
        }
        const SRT_SOCKSTATUS state = srt_getsockstate(link_);
        if (state == SRTS_CONNECTING || state == SRTS_OPENED) {
            return;
        }
        if (state == SRTS_CONNECTED && !connected_) {
            connected_ = true;
            ++connections_;
            out.clear();
        }
        char buffer[1500];
        std::size_t taken = 0;
        while (taken < limit) {
            const int got = srt_recvmsg(link_, buffer, sizeof(buffer));
            if (got > 0) {
                out.insert(out.end(), buffer, buffer + got);
                taken += static_cast<std::size_t>(got);
                continue;
            }
            if (got == 0 || srt_getlasterror(nullptr) != SRT_EASYNCRCV || state != SRTS_CONNECTED) {
                drop();
            }
            break;
        }
    }

    std::size_t connections() const { return connections_; }

private:
    SRTSOCKET make() const {
        const SRTSOCKET socket = srt_create_socket();
        if (socket == SRT_INVALID_SOCK) {
            return socket;
        }
        const bool no = false;
        const SRT_TRANSTYPE live = SRTT_LIVE;
        srt_setsockflag(socket, SRTO_TRANSTYPE, &live, sizeof(live));
        srt_setsockflag(socket, SRTO_RCVSYN, &no, sizeof(no));
        srt_setsockflag(socket, SRTO_LATENCY, &latency_ms_, sizeof(latency_ms_));
        if (!passphrase_.empty()) {
            srt_setsockflag(socket, SRTO_PASSPHRASE, passphrase_.data(), static_cast<int>(passphrase_.size()));
        }
        return socket;
    }

    static void shut(SRTSOCKET& socket) {
        if (socket != SRT_INVALID_SOCK) {
            srt_close(socket);
            socket = SRT_INVALID_SOCK;
        }
    }

    void drop() {
        shut(link_);
        wait_ = kRetryPolls;
        connected_ = false;
    }

    sockaddr_in address_{};
    std::string passphrase_;
    int latency_ms_ = 120;
    SRTSOCKET server_ = SRT_INVALID_SOCK;
    SRTSOCKET link_ = SRT_INVALID_SOCK;
    std::uint32_t wait_ = 0;
    std::size_t connections_ = 0;
    bool caller_ = false;
    bool connected_ = false;
    bool started_ = false;
};

#else

constexpr bool kAvailable = false;

class Source {
public:
    std::string open(const tcp::Endpoint&, bool, const std::string&, int) { return "this build has no SRT support (libsrt)"; }
    void poll(Bytes&, std::size_t) {}
    std::size_t connections() const { return 0; }
};

#endif

}  // namespace synwave::media::srt
