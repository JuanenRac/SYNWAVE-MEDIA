// =============================================================================
// SYNWAVE - include/synwave/rtp.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "synwave/tcp.hpp"

namespace synwave::media::rtp {

// Linear audio over RTP (RFC 3550; L16 of RFC 3551 and L24 of RFC 3190), received and sent over UDP. The stream that
// AES67 equipment exchanges is L24 at 48 kHz in packets of 1 ms. PTP, SAP and SDP are not implemented: the clock of the
// sender is followed by the drift control of the service, and the addresses and the payload type are settings.

using Bytes = std::vector<std::uint8_t>;

struct Packet {
    std::uint8_t payload_type = 0;
    std::uint16_t sequence = 0;
    std::uint32_t timestamp = 0;
    std::uint32_t ssrc = 0;
    const std::uint8_t* payload = nullptr;
    std::size_t size = 0;
};

// False when `data` is not a whole RTP packet of version 2.
inline bool parse(const std::uint8_t* data, std::size_t size, Packet& out) {
    if (size < 12 || (data[0] >> 6) != 2) {
        return false;
    }
    std::size_t at = 12 + 4U * (data[0] & 0x0FU);
    if ((data[0] & 0x10) != 0) {  // header extension
        if (size < at + 4) {
            return false;
        }
        at += 4 + 4U * static_cast<std::size_t>((data[at + 2] << 8) | data[at + 3]);
    }
    std::size_t end = size;
    if ((data[0] & 0x20) != 0) {  // padding: the last byte says how much
        const std::size_t padding = data[size - 1];
        if (padding == 0 || padding > size) {
            return false;
        }
        end -= padding;
    }
    if (at > end) {
        return false;
    }
    const auto word = [data](std::size_t i) {
        return (static_cast<std::uint32_t>(data[i]) << 24) | (static_cast<std::uint32_t>(data[i + 1]) << 16) |
               (static_cast<std::uint32_t>(data[i + 2]) << 8) | static_cast<std::uint32_t>(data[i + 3]);
    };
    out.payload_type = data[1] & 0x7F;
    out.sequence = static_cast<std::uint16_t>((data[2] << 8) | data[3]);
    out.timestamp = word(4);
    out.ssrc = word(8);
    out.payload = data + at;
    out.size = end - at;
    return true;
}

inline Bytes build(const Packet& header, const Bytes& payload) {
    Bytes out{0x80, static_cast<std::uint8_t>(header.payload_type & 0x7F), static_cast<std::uint8_t>(header.sequence >> 8),
              static_cast<std::uint8_t>(header.sequence & 0xFF)};
    for (const std::uint32_t value : {header.timestamp, header.ssrc}) {
        for (int shift = 24; shift >= 0; shift -= 8) {
            out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFF));
        }
    }
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

struct Counters {
    std::uint64_t received = 0;
    std::uint64_t lost = 0;       // given up and filled
    std::uint64_t duplicated = 0;
    std::uint64_t late = 0;       // after its place was given up
    std::uint64_t refused = 0;    // not RTP, another payload type or address, or a length that is no whole number of frames
    std::uint64_t restarts = 0;   // another sender or a jump of the numbering
};

// Puts the packets of one stream in order and turns them into stereo floats. A missing packet is waited for until
// `window` later ones are held; then it is filled by repeating the last one, quieter each time, up to 20 ms, and with
// silence after that. One gap is filled with one second of audio at most: the numbering comes from the network, and a
// larger jump is only counted.
class Assembler {
public:
    struct Settings {
        std::uint8_t payload_type = 97;
        unsigned channels = 2;
        unsigned sample_bytes = 3;  // 2 = L16, 3 = L24
        std::uint32_t rate_hz = 48000;
        std::size_t window = 10;
    };

    explicit Assembler(const Settings& settings) : settings_(settings) {}

    const Counters& counters() const { return counters_; }
    void refuse() { ++counters_.refused; }

    // Appends the audio that is now in order to `out` (interleaved stereo).
    void push(const std::uint8_t* data, std::size_t size, std::vector<float>& out) {
        Packet packet;
        const std::size_t frame = static_cast<std::size_t>(settings_.channels) * settings_.sample_bytes;
        if (!parse(data, size, packet) || packet.payload_type != settings_.payload_type || packet.size == 0 ||
            packet.size % frame != 0) {
            ++counters_.refused;
            return;
        }
        if (!started_ || packet.ssrc != ssrc_) {
            restart(packet, out);
        }
        const auto ahead = static_cast<std::int16_t>(packet.sequence - static_cast<std::uint16_t>(next_));
        if (ahead < -kJump || ahead > kJump) {
            restart(packet, out);
        }
        const auto distance = static_cast<std::int16_t>(packet.sequence - static_cast<std::uint16_t>(next_));
        if (distance < 0) {
            if (recent_.count(packet.sequence) != 0) {
                ++counters_.duplicated;
            } else {
                ++counters_.late;
            }
            return;
        }
        if (!held_.emplace(next_ + distance, decode(packet)).second) {
            ++counters_.duplicated;
            return;
        }
        ++counters_.received;
        release(out);
        while (held_.size() > settings_.window) {
            fill(held_.begin()->first, out);
            release(out);
        }
    }

private:
    static constexpr std::int16_t kJump = 1000;

    void restart(const Packet& packet, std::vector<float>& out) {
        if (started_) {
            ++counters_.restarts;
            while (!held_.empty()) {
                next_ = held_.begin()->first;
                release(out);
            }
        }
        started_ = true;
        ssrc_ = packet.ssrc;
        next_ = packet.sequence;
        held_.clear();
        recent_.clear();
        last_.clear();
        concealed_ = 0;
    }

    std::vector<float> decode(const Packet& packet) const {
        const std::size_t frames = packet.size / (settings_.channels * settings_.sample_bytes);
        std::vector<float> out;
        out.reserve(2 * frames);
        for (std::size_t n = 0; n < frames; ++n) {
            float pair[2] = {};
            for (unsigned c = 0; c < settings_.channels; ++c) {
                const std::uint8_t* p = packet.payload + (n * settings_.channels + c) * settings_.sample_bytes;
                std::int32_t value = (p[0] << 16) | (p[1] << 8) | (settings_.sample_bytes == 3 ? p[2] : 0);
                if (value >= (1 << 23)) {
                    value -= 1 << 24;
                }
                pair[c] = static_cast<float>(value) / 8388608.0F;
            }
            out.push_back(pair[0]);
            out.push_back(settings_.channels == 1 ? pair[0] : pair[1]);
        }
        return out;
    }

    void release(std::vector<float>& out) {
        for (auto it = held_.find(next_); it != held_.end(); it = held_.find(next_)) {
            out.insert(out.end(), it->second.begin(), it->second.end());
            last_ = std::move(it->second);
            concealed_ = 0;
            remember(static_cast<std::uint16_t>(next_));
            held_.erase(it);
            ++next_;
        }
    }

    // Fills the numbers from the expected one up to `until` (the first one held).
    void fill(std::int64_t until, std::vector<float>& out) {
        const std::size_t limit = settings_.rate_hz / 50;  // 20 ms in frames
        while (next_ < until) {
            const std::size_t frames = last_.size() / 2;
            concealed_ += frames;
            if (concealed_ > settings_.rate_hz) {
                counters_.lost += static_cast<std::uint64_t>(until - next_);
                next_ = until;
                return;
            }
            float gain = 0.0F;
            if (frames != 0 && concealed_ <= limit) {
                gain = 1.0F - static_cast<float>(concealed_) / static_cast<float>(limit + frames);
            }
            for (const float v : last_) {
                out.push_back(v * gain);
            }
            ++counters_.lost;
            ++next_;
        }
    }

    void remember(std::uint16_t sequence) {
        recent_[sequence] = true;
        recent_.erase(static_cast<std::uint16_t>(sequence - 512));
    }

    Settings settings_;
    Counters counters_;
    std::map<std::int64_t, std::vector<float>> held_;  // by extended sequence number
    std::map<std::uint16_t, bool> recent_;
    std::vector<float> last_;
    std::int64_t next_ = 0;
    std::uint32_t ssrc_ = 0;
    std::size_t concealed_ = 0;
    bool started_ = false;
};

inline bool is_multicast(const sockaddr_in& address) { return (ntohl(address.sin_addr.s_addr) >> 28) == 0xE; }

// The UDP side of an input. A multicast group is joined on `interface_address` ("0.0.0.0": chosen by the system).
class Receiver {
public:
    Receiver() = default;
    Receiver(const Receiver&) = delete;
    Receiver& operator=(const Receiver&) = delete;
    ~Receiver() { tcp::detail::shut(socket_); }

    bool open(const tcp::Endpoint& endpoint, const std::string& interface_address, const std::string& allowed_source) {
        sockaddr_in local{};
        if (!tcp::detail::startup() || !tcp::to_address(endpoint, local)) {
            return false;
        }
        if (!allowed_source.empty()) {
            in_addr source{};
            if (inet_pton(AF_INET, allowed_source.c_str(), &source) != 1) {
                return false;
            }
            allowed_ = source.s_addr;
        }
        socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (socket_ == tcp::kNone) {
            return false;
        }
        const int on = 1;
        setsockopt(socket_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof(on));
        const int room = 1 << 20;
        setsockopt(socket_, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&room), sizeof(room));
        const bool group = is_multicast(local);
        ip_mreq membership{};
        membership.imr_multiaddr = local.sin_addr;
        if (group && inet_pton(AF_INET, interface_address.c_str(), &membership.imr_interface) != 1) {
            return false;
        }
#ifdef _WIN32
        if (group) {
            local.sin_addr.s_addr = htonl(INADDR_ANY);
        }
#endif
        if (bind(socket_, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0) {
            return false;
        }
        if (group && setsockopt(socket_, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&membership),
                                sizeof(membership)) != 0) {
            return false;
        }
        tcp::detail::non_blocking(socket_);
        return true;
    }

    // Stops once `out` holds `limit` values; what is still waiting is taken at the next call.
    void poll(Assembler& assembler, std::vector<float>& out, std::size_t limit = 1U << 18) {
        char buffer[2048];
        for (int n = 0; n < 1024 && socket_ != tcp::kNone && out.size() < limit; ++n) {
            sockaddr_in from{};
            socklen_t length = sizeof(from);
            const auto got = recvfrom(socket_, buffer, static_cast<int>(sizeof(buffer)), 0, reinterpret_cast<sockaddr*>(&from), &length);
            if (got <= 0) {
                break;
            }
            if (allowed_ && from.sin_addr.s_addr != *allowed_) {
                assembler.refuse();
                continue;
            }
            assembler.push(reinterpret_cast<const std::uint8_t*>(buffer), static_cast<std::size_t>(got), out);
        }
    }

private:
    tcp::Handle socket_ = tcp::kNone;
    std::optional<decltype(in_addr{}.s_addr)> allowed_;
};

// Sends stereo floats as L24 in packets of 1 ms, marked DSCP AF41 as AES67 suggests for media.
class Sender {
public:
    Sender() = default;
    Sender(const Sender&) = delete;
    Sender& operator=(const Sender&) = delete;
    ~Sender() { tcp::detail::shut(socket_); }

    bool open(const tcp::Endpoint& target, std::uint8_t payload_type, std::uint32_t rate_hz, const std::string& interface_address) {
        if (!tcp::detail::startup() || !tcp::to_address(target, to_) || rate_hz % 1000 != 0) {
            return false;
        }
        socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (socket_ == tcp::kNone) {
            return false;
        }
        const int tos = 34 << 2;
        setsockopt(socket_, IPPROTO_IP, IP_TOS, reinterpret_cast<const char*>(&tos), sizeof(tos));
        if (is_multicast(to_)) {
            in_addr out{};
            if (inet_pton(AF_INET, interface_address.c_str(), &out) != 1) {
                return false;
            }
            setsockopt(socket_, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&out), sizeof(out));
        }
        tcp::detail::non_blocking(socket_);
        std::random_device random;
        header_.payload_type = payload_type;
        header_.ssrc = random();
        header_.sequence = static_cast<std::uint16_t>(random());
        header_.timestamp = random();
        frames_ = rate_hz / 1000;
        return true;
    }

    void send(const std::vector<float>& left, const std::vector<float>& right) {
        for (std::size_t n = 0; n < left.size(); ++n) {
            for (const float v : {left[n], right[n]}) {
                const auto whole = static_cast<std::int32_t>(std::lround(std::clamp(v, -1.0F, 1.0F) * 8388607.0F));
                payload_.push_back(static_cast<std::uint8_t>((whole >> 16) & 0xFF));
                payload_.push_back(static_cast<std::uint8_t>((whole >> 8) & 0xFF));
                payload_.push_back(static_cast<std::uint8_t>(whole & 0xFF));
            }
            if (payload_.size() == frames_ * 6) {
                const Bytes packet = build(header_, payload_);
                if (sendto(socket_, reinterpret_cast<const char*>(packet.data()), static_cast<int>(packet.size()), 0,
                           reinterpret_cast<const sockaddr*>(&to_), sizeof(to_)) < 0) {
                    ++errors_;
                }
                ++header_.sequence;
                header_.timestamp += static_cast<std::uint32_t>(frames_);
                payload_.clear();
            }
        }
    }

    std::uint64_t errors() const { return errors_; }

private:
    tcp::Handle socket_ = tcp::kNone;
    sockaddr_in to_{};
    Packet header_;
    Bytes payload_;
    std::size_t frames_ = 48;
    std::uint64_t errors_ = 0;
};

}  // namespace synwave::media::rtp
