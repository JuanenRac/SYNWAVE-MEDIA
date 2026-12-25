// =============================================================================
// SYNWAVE - include/synwave/sap.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstdint>
#include <string>

#include "synwave/rtp.hpp"

namespace synwave::media::sap {

// Announces the multicast RTP output with SAP (RFC 2974) carrying its SDP (RFC 8866), so that receivers can find it.
// Off unless `output_sap = on`. The packets stay in the local network (TTL 1).

constexpr const char* kGroup = "224.2.127.254";
constexpr std::uint16_t kPort = 9875;

// The session description of the L24 output. Characters that would break a line are left out of the name.
inline std::string description(const std::string& name, const std::string& group, std::uint16_t port, std::uint8_t payload_type,
                               std::uint32_t rate_hz, const std::string& origin) {
    std::string clean;
    for (const char c : name) {
        if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) {
            clean += c;
        }
    }
    const std::string type = std::to_string(payload_type);
    return "v=0\r\no=- " + std::to_string(port) + " 1 IN IP4 " + origin + "\r\ns=" + (clean.empty() ? "SYNWAVE" : clean) +
           "\r\nc=IN IP4 " + group + "/1\r\nt=0 0\r\nm=audio " + std::to_string(port) + " RTP/AVP " + type +
           "\r\na=rtpmap:" + type + " L24/" + std::to_string(rate_hz) + "/2\r\na=ptime:1\r\na=recvonly\r\n";
}

// One SAP packet; `deletion` takes the announcement back. `origin` is in network byte order, `sdp` is what is announced.
inline rtp::Bytes packet(const std::string& sdp, std::uint32_t origin, bool deletion) {
    std::uint32_t hash = 2166136261U;  // FNV-1a: the same description keeps the same message identifier
    for (const char c : sdp) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 16777619U;
    }
    rtp::Bytes out{static_cast<std::uint8_t>(deletion ? 0x24 : 0x20), 0, static_cast<std::uint8_t>((hash >> 8) & 0xFF),
                   static_cast<std::uint8_t>(hash & 0xFF)};
    const auto* address = reinterpret_cast<const std::uint8_t*>(&origin);
    out.insert(out.end(), address, address + 4);
    const std::string type = "application/sdp";
    out.insert(out.end(), type.begin(), type.end());
    out.push_back(0);
    out.insert(out.end(), sdp.begin(), sdp.end());
    return out;
}

class Announcer {
public:
    Announcer() = default;
    Announcer(const Announcer&) = delete;
    Announcer& operator=(const Announcer&) = delete;
    ~Announcer() {
        send(true);
        tcp::detail::shut(socket_);
    }

    // `group` must be a multicast address. `interface_address` "0.0.0.0": the system chooses.
    bool open(const tcp::Endpoint& group, const std::string& name, std::uint8_t payload_type, std::uint32_t rate_hz,
              const std::string& interface_address) {
        sockaddr_in target{};
        in_addr out{};
        if (!tcp::detail::startup() || !tcp::to_address(group, target) || !rtp::is_multicast(target) ||
            inet_pton(AF_INET, interface_address.c_str(), &out) != 1 ||
            !tcp::to_address(tcp::Endpoint{kGroup, kPort}, to_)) {
            return false;
        }
        socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (socket_ == tcp::kNone) {
            return false;
        }
        if (out.s_addr != 0) {
            setsockopt(socket_, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&out), sizeof(out));
        } else {
            out = route();
        }
        tcp::detail::non_blocking(socket_);
        char text[INET_ADDRSTRLEN] = {};
        char destination[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &out, text, sizeof(text));
        inet_ntop(AF_INET, &target.sin_addr, destination, sizeof(destination));
        origin_ = out.s_addr;
        sdp_ = description(name, destination, static_cast<std::uint16_t>(group.port), payload_type, rate_hz, text);
        return true;
    }

    void announce() { send(false); }
    const std::string& sdp() const { return sdp_; }

private:
    // The address this computer would send from: only the route is asked, no packet leaves.
    in_addr route() const {
        in_addr found{};
        const tcp::Handle probe = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (probe != tcp::kNone) {
            sockaddr_in local{};
            socklen_t length = sizeof(local);
            if (connect(probe, reinterpret_cast<const sockaddr*>(&to_), sizeof(to_)) == 0 &&
                getsockname(probe, reinterpret_cast<sockaddr*>(&local), &length) == 0) {
                found = local.sin_addr;
            }
            tcp::detail::shut(probe);
        }
        return found;
    }

    void send(bool deletion) {
        if (socket_ == tcp::kNone || sdp_.empty()) {
            return;
        }
        const rtp::Bytes data = packet(sdp_, origin_, deletion);
        sendto(socket_, reinterpret_cast<const char*>(data.data()), static_cast<int>(data.size()), 0,
               reinterpret_cast<const sockaddr*>(&to_), sizeof(to_));
    }

    tcp::Handle socket_ = tcp::kNone;
    sockaddr_in to_{};
    std::uint32_t origin_ = 0;
    std::string sdp_;
};

}  // namespace synwave::media::sap
