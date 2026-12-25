// =============================================================================
// SYNWAVE - tests/test_network_inputs.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// The network inputs against simulated equipment on the loopback address: an AES67-like RTP sender that loses, repeats and
// reorders packets, a simulated Icecast server, a simulated SRT caller (where libsrt is present) and a stand-in decoder.
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "synwave/service.hpp"

#include "check.hpp"

using namespace synwave::media;

namespace {

void pause_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

std::uint64_t field(const std::string& status, const std::string& name) {
    const std::size_t at = status.find("\"" + name + "\":");
    return at == std::string::npos ? ~0ULL : std::stoull(status.substr(at + name.size() + 3));
}

// 1 ms of stereo L24 with the value `level` (of 1.0) on both channels.
rtp::Bytes payload(double level) {
    const auto whole = static_cast<std::int32_t>(level * 8388607.0);
    rtp::Bytes out;
    for (int i = 0; i < 96; ++i) {
        out.push_back(static_cast<std::uint8_t>((whole >> 16) & 0xFF));
        out.push_back(static_cast<std::uint8_t>((whole >> 8) & 0xFF));
        out.push_back(static_cast<std::uint8_t>(whole & 0xFF));
    }
    return out;
}

rtp::Bytes packet(std::uint16_t sequence, double level, std::uint32_t ssrc = 7) {
    rtp::Packet header;
    header.payload_type = 97;
    header.sequence = sequence;
    header.timestamp = sequence * 48U;
    header.ssrc = ssrc;
    return rtp::build(header, payload(level));
}

int test_sap() {
    const std::string sdp = sap::description("Radio\r\nm=x", "239.69.0.1", 5004, 97, 48000, "192.0.2.1");
    CHECK(sdp.find("s=Radiom=x\r\n") != std::string::npos);
    CHECK(sdp.find("c=IN IP4 239.69.0.1/1\r\n") != std::string::npos);
    CHECK(sdp.find("a=rtpmap:97 L24/48000/2\r\n") != std::string::npos);
    const rtp::Bytes said = sap::packet(sdp, 0, false);
    const rtp::Bytes gone = sap::packet(sdp, 0, true);
    CHECK(said[0] == 0x20 && gone[0] == 0x24 && said[2] == gone[2] && said[3] == gone[3]);
    CHECK(said.size() == 8 + 16 + sdp.size());

    service::Config c;
    const std::string base = "input = tone:1000\nchannels = 2\ninput_sample_rate_hz = 48000\noutput_sample_rate_hz = 48000\n";
    CHECK(service::parse_config(base + "output_rtp = 239.69.0.1:5004\n", c).empty());
    CHECK(!c.output_sap);  // off unless asked for
    CHECK(service::parse_config(base + "output_rtp = 239.69.0.1:5004\noutput_sap = on\n", c).empty());
    CHECK(c.output_sap);
    CHECK(!service::parse_config(base + "output_sap = on\n", c).empty());
    CHECK(!service::parse_config(base + "output_rtp = 127.0.0.1:5004\noutput_sap = on\n", c).empty());
    return 0;
}

int test_sap_switch(const std::filesystem::path& dir) {
    service::Config c;
    const std::string base = "input = tone:1000\nchannels = 2\ninput_sample_rate_hz = 48000\noutput_sample_rate_hz = 48000\n";
    {
        CHECK(service::parse_config(base, c).empty());
        service::Service s;
        CHECK(s.open(c, dir.string()).empty());
        CHECK(s.handle({{"action", "sap"}, {"value", "on"}}).find("rejected") != std::string::npos);  // nothing to announce
        CHECK(s.status().find("\"sap\"") == std::string::npos);
    }
    CHECK(service::parse_config(base + "output_rtp = 239.69.0.1:5004\nsap_file = sap.txt\n", c).empty());
    {
        service::Service s;
        CHECK(s.open(c, dir.string()).empty());
        CHECK(s.status().find("\"sap\":false") != std::string::npos);
        CHECK(s.handle({{"action", "sap"}, {"value", "maybe"}}).find("rejected") != std::string::npos);
        CHECK(s.handle({{"action", "sap"}, {"value", "on"}}).find("completed") != std::string::npos);
        CHECK(s.status().find("\"sap\":true") != std::string::npos);
    }
    {
        service::Service s;  // the choice is kept
        CHECK(s.open(c, dir.string()).empty());
        CHECK(s.status().find("\"sap\":true") != std::string::npos);
        CHECK(s.handle({{"action", "sap"}, {"value", "off"}}).find("completed") != std::string::npos);
        CHECK(s.status().find("\"sap\":false") != std::string::npos);
    }
    c.output_sap = true;  // the choice made later wins over the settings file
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());
    CHECK(s.status().find("\"sap\":false") != std::string::npos);
    return 0;
}

int test_assembler() {
    rtp::Assembler::Settings settings;
    settings.window = 3;
    rtp::Assembler a(settings);
    std::vector<float> out;
    const auto send = [&](std::uint16_t n) {
        const rtp::Bytes p = packet(n, 0.5);
        a.push(p.data(), p.size(), out);
    };
    // across the wrap: 65535 missing for a while, 2 twice, 1 lost for good
    for (const std::uint16_t n : {std::uint16_t{65534}, std::uint16_t{0}, std::uint16_t{65535}, std::uint16_t{2}, std::uint16_t{2},
                                  std::uint16_t{3}, std::uint16_t{4}, std::uint16_t{5}, std::uint16_t{6}}) {
        send(n);
    }
    CHECK(a.counters().lost == 1 && a.counters().duplicated == 1 && a.counters().received == 8);
    CHECK(out.size() == 9U * 96);
    CHECK(std::fabs(out[3 * 96] - 0.5F * (1.0F - 48.0F / 1008.0F)) < 1e-4F);  // the lost packet: the last one, quieter
    send(1);
    CHECK(a.counters().late == 1);
    // a long gap fades to silence after 20 ms
    out.clear();
    for (std::uint16_t n = 57; n < 62; ++n) {
        send(n);
    }
    CHECK(a.counters().lost == 1 + 50 && std::fabs(out.back() - 0.5F) < 1e-6F && out[49 * 96] == 0.0F);
    // another sender, and rubbish
    const rtp::Bytes other = packet(100, 0.25, 9);
    a.push(other.data(), other.size(), out);
    a.push(other.data(), 11, out);
    rtp::Bytes wrong = other;
    wrong[1] = 96;
    a.push(wrong.data(), wrong.size(), out);
    wrong = other;
    wrong.pop_back();
    a.push(wrong.data(), wrong.size(), out);
    CHECK(a.counters().restarts == 1 && a.counters().refused == 3 && std::fabs(out.back() - 0.25F) < 1e-6F);
    return 0;
}

// A jump of the numbering from the network must not make much more audio than it brought.
int test_assembler_gap_bound() {
    rtp::Assembler::Settings settings;
    settings.channels = 1;
    settings.sample_bytes = 2;
    settings.window = 0;
    rtp::Assembler a(settings);
    rtp::Packet header;
    header.payload_type = 97;
    header.ssrc = 7;
    const rtp::Bytes audio(2036, 0);  // 1018 frames of mono L16
    std::vector<float> out;
    for (const std::uint16_t sequence : {std::uint16_t{0}, std::uint16_t{1000}}) {
        header.sequence = sequence;
        const rtp::Bytes p = rtp::build(header, audio);
        a.push(p.data(), p.size(), out);
    }
    CHECK(a.counters().lost == 999);
    CHECK(a.counters().received == 2);
    CHECK(out.size() <= 2 * (settings.rate_hz + 2 * 1018));
    return 0;
}

int test_rtp_round_trip(const std::filesystem::path& dir) {
    service::Config c;
    CHECK(service::parse_config("input = rtp:127.0.0.1:39481\nrtp_source = 127.0.0.1\noutput_file = a.f32\n"
                                "output_rtp = 127.0.0.1:39482\n",
                                c)
              .empty());
    service::Config far;
    CHECK(service::parse_config("input = rtp:127.0.0.1:39482\ntarget_ms = 40\n", far).empty());
    service::Service first;
    service::Service second;
    CHECK(second.open(far, dir.string()).empty());
    CHECK(first.open(c, dir.string()).empty());
    rtp::Sender equipment;  // the simulated AES67 sender
    CHECK(equipment.open({"127.0.0.1", 39481}, 97, 48000, "0.0.0.0"));
    const std::vector<float> ms10(480, 0.25F);
    for (int i = 0; i < 40; ++i) {
        equipment.send(ms10, ms10);
        pause_ms(2);
        first.tick();
        pause_ms(2);
        second.tick();
    }
    CHECK(field(first.status(), "received") == 400 && field(first.status(), "lost") == 0);
    CHECK(field(second.status(), "received") > 200 && field(second.status(), "lost") == 0);
    CHECK(!first.silent() && second.status().find("\"level_dbfs\":-12.0") != std::string::npos);
    return 0;
}

struct Peer {
    tcp::Handle server = tcp::kNone;
    tcp::Handle client = tcp::kNone;
    std::string request;

    ~Peer() {
        tcp::detail::shut(client);
        tcp::detail::shut(server);
    }

    bool accept_request() {
        for (int i = 0; i < 200 && client == tcp::kNone; ++i) {
            client = accept(server, nullptr, nullptr);
            pause_ms(1);
        }
        return client != tcp::kNone;
    }

    void read() {
        char buffer[1024];
        const auto got = recv(client, buffer, sizeof(buffer), 0);
        if (got > 0) {
            request.append(buffer, static_cast<std::size_t>(got));
        }
    }

    bool write(const std::string& data) {
        return ::send(client, data.data(), static_cast<int>(data.size()), 0) == static_cast<int>(data.size());
    }
};

// A simulated Icecast server: PCM with ICY metadata every 1000 bytes, then it ends the stream and is called again.
int test_icecast(const std::filesystem::path& dir, const std::string& decoder) {
    std::ofstream(dir / "auth") << "listener:secret\n";
    Peer icecast;
    icecast.server = tcp::detail::listener({"127.0.0.1", 39483});
    CHECK(icecast.server != tcp::kNone);
    service::Config c;
    CHECK(service::parse_config("input = icecast:http://127.0.0.1:39483/live\nicecast_auth_file = auth\ntarget_ms = 20\n" + decoder, c)
              .empty());
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());

    std::string body = "HTTP/1.0 200 OK\r\nContent-Type: audio/L16\r\nicy-metaint: 1000\r\n\r\n";
    std::string title = "StreamTitle='A \"test\" song';";
    title.resize(48, '\0');
    for (int block = 0; block < 20; ++block) {
        body.append(1000, '\x10');
        body.push_back(block == 0 ? '\x03' : '\0');
        if (block == 0) {
            body += title;
        }
    }
    bool sent = false;
    bool heard = false;
    for (int i = 0; i < 300 && !heard; ++i) {
        s.tick();
        if (icecast.client == tcp::kNone) {
            CHECK(icecast.accept_request());
            tcp::detail::non_blocking(icecast.client);
        }
        icecast.read();
        if (!sent && icecast.request.find("\r\n\r\n") != std::string::npos) {
            CHECK(icecast.write(body));
            sent = true;
        }
        pause_ms(2);
        heard = sent && s.status().find("\"level_dbfs\":-18.") != std::string::npos;
    }
    CHECK(heard);  // 0x1010 is -18 dBFS: the metadata did not get into the audio
    CHECK(icecast.request.rfind("GET /live HTTP/1.0\r\n", 0) == 0);
    CHECK(icecast.request.find("Icy-MetaData: 1\r\n") != std::string::npos);
    CHECK(icecast.request.find("Authorization: Basic bGlzdGVuZXI6c2VjcmV0\r\n") != std::string::npos);
    CHECK(s.status().find("\"title\":\"A \\\"test\\\" song\"") != std::string::npos);
    tcp::detail::shut(icecast.client);
    icecast.request.clear();
    for (int i = 0; i < 230; ++i) {
        s.tick();
    }
    CHECK(icecast.accept_request());  // it calls again after 2 s of ticks
    return 0;
}

int test_http_refused(const std::filesystem::path& dir) {
    Peer icecast;
    icecast.server = tcp::detail::listener({"127.0.0.1", 39484});
    service::Config c;
    CHECK(service::parse_config("input = icecast:http://127.0.0.1:39484/x\n", c).empty());
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());
    s.tick();
    CHECK(icecast.accept_request());
    CHECK(icecast.write("HTTP/1.0 401 Unauthorized\r\n\r\n"));
    for (int i = 0; i < 5; ++i) {
        pause_ms(2);
        s.tick();
    }
    CHECK(field(s.status(), "connections") == 0);
    return 0;
}

int test_srt(const std::filesystem::path& dir) {
    std::ofstream(dir / "pass") << "0123456789abcdef\n";
    service::Config c;
    CHECK(service::parse_config("input = srt:127.0.0.1:39485\nsrt_passphrase_file = pass\ntarget_ms = 20\n", c).empty());
    service::Service s;
    if (!srt::kAvailable) {
        CHECK(s.open(c, dir.string()).find("no SRT support") != std::string::npos);
        return 0;
    }
    CHECK(s.open(c, dir.string()).empty());
#ifdef SYNWAVE_WITH_SRT
    sockaddr_in to{};
    CHECK(tcp::to_address({"127.0.0.1", 39485}, to));
    const SRTSOCKET caller = srt_create_socket();
    const std::string passphrase = "0123456789abcdef";
    CHECK(srt_setsockflag(caller, SRTO_PASSPHRASE, passphrase.data(), static_cast<int>(passphrase.size())) != SRT_ERROR);
    CHECK(srt_connect(caller, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) != SRT_ERROR);
    const std::vector<char> pcm(1316, 0x10);
    bool heard = false;
    for (int i = 0; i < 300 && !heard; ++i) {
        for (int n = 0; n < 2; ++n) {
            CHECK(srt_sendmsg(caller, pcm.data(), static_cast<int>(pcm.size()), -1, 1) == static_cast<int>(pcm.size()));
        }
        pause_ms(10);
        s.tick();
        heard = s.status().find("\"level_dbfs\":-18.") != std::string::npos;
    }
    srt_close(caller);
    CHECK(heard && field(s.status(), "connections") == 1);
#endif
    return 0;
}

int test_settings() {
    service::Config c;
    CHECK(service::parse_config("input = rtp:239.69.1.2:5004\nrtp_interface = 127.0.0.1\n", c).empty());
    CHECK(c.input_format == service::Format::S24);
    CHECK(service::parse_config("input = srt-caller:127.0.0.1:9000\ndecoder = x -\n", c).empty() && c.srt_caller);
    for (const char* bad : {"input = rtp:host:1", "input = icecast:https://127.0.0.1:1/", "input = icecast:http://name:1/",
                            "input = rtp:127.0.0.1:1\ninput_format = f32", "input = tone:1\ndecoder = cat",
                            "input = tone:1\noutput_rtp = 127.0.0.1:1\noutput_sample_rate_hz = 44100", "input = srt:127.0.0.1"}) {
        CHECK(!service::parse_config(bad, c).empty());
    }
    return 0;
}

}  // namespace

int main() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "synwave_media_network_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    int result = test_settings();
    result = result != 0 ? result : test_sap();
    result = result != 0 ? result : test_sap_switch(dir);
    result = result != 0 ? result : test_assembler();
    result = result != 0 ? result : test_assembler_gap_bound();
    result = result != 0 ? result : test_rtp_round_trip(dir);
    result = result != 0 ? result : test_icecast(dir, "");
#ifndef _WIN32
    result = result != 0 ? result : test_icecast(dir, "decoder = cat\n");
#endif
    result = result != 0 ? result : test_http_refused(dir);
    result = result != 0 ? result : test_srt(dir);
    std::filesystem::remove_all(dir);
    return result;
}
