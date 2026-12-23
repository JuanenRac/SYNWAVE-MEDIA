// =============================================================================
// SYNWAVE - tests/test_service.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// The service on a simulated clock: files in a temporary directory and the loopback address only.
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "synwave/service.hpp"

#include "check.hpp"

using namespace synwave::media;

namespace {

std::string load(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

int test_settings() {
    service::Config c;
    CHECK(service::parse_config("input = tone:1000\n", c).empty());
    for (const char* bad : {"", "input = tcp:name:1", "input = tone:0", "input = tone:1\nchannels = 3", "input = tone:1\nx = 1",
                            "input = tone:1\ninput_sample_rate_hz = 44150", "input = tone:1\noutput_format = s24"}) {
        CHECK(!service::parse_config(bad, c).empty());
    }
    std::vector<float> samples;
    const std::uint8_t s24[6] = {0x00, 0x00, 0x80, 0xFF, 0xFF, 0x7F};
    service::decode(s24, 1, service::Format::S24, 2, samples);
    CHECK(samples[0] == -1.0F && samples[1] > 0.999F);
    return 0;
}

// A source whose clock is `ppm` fast, for ten minutes of simulated time.
int test_drift(double ppm) {
    DriftBuffer::Settings settings;
    DriftBuffer buffer(settings);
    std::vector<float> in(2 * 481, 0.25F);
    std::vector<float> out;
    double owed = 0.0;
    for (int block = 0; block < 60000; ++block) {
        owed += 480.0 * (1.0 + ppm * 1e-6);
        const auto frames = static_cast<std::size_t>(owed);
        owed -= static_cast<double>(frames);
        buffer.push(in.data(), frames);
        out.clear();
        buffer.pull(480, out);
        CHECK(out.size() == 960);
    }
    CHECK(std::fabs(buffer.ppm() - ppm) < 25.0);
    CHECK(buffer.underruns() == 0 && buffer.dropped_frames() == 0);
    CHECK(buffer.fill() > 2400 && buffer.fill() < 7200);
    CHECK(std::fabs(out.back() - 0.25F) < 1e-4F);
    return 0;
}

int test_tone_and_silence(const std::filesystem::path& dir) {
    service::Config c;
    CHECK(service::parse_config("input = tone:1000\noutput_file = tone.s16\noutput_format = s16\nstatus_file = status.json\n"
                                "output_sample_rate_hz = 48000\n",
                                c)
              .empty());
    service::Service s;
    CHECK(s.open(c, dir.string()).empty());
    for (int i = 0; i < 100; ++i) {
        s.tick();
    }
    CHECK(s.write_status());
    CHECK(load(dir / "tone.s16").size() == 48000U * 4);
    CHECK(load(dir / "status.json").find("\"silent\":false") != std::string::npos);

    std::ofstream(dir / "quiet.raw", std::ios::binary) << std::string(4000, '\0');
    CHECK(service::parse_config("input = file:quiet.raw\nsilence_seconds = 1\n", c).empty());
    service::Service quiet;
    CHECK(quiet.open(c, dir.string()).empty());
    for (int i = 0; i < 101; ++i) {
        quiet.tick();
    }
    CHECK(quiet.silent() && quiet.status().find("\"alarms\":1") != std::string::npos);
    return 0;
}

int test_network() {
    service::Config c;
    CHECK(service::parse_config("input = tcp:127.0.0.1:39461\noutput_tcp_listen = 127.0.0.1:39462\ntarget_ms = 100\n"
                                "output_sample_rate_hz = 48000\n",
                                c)
              .empty());
    service::Service s;
    CHECK(s.open(c, ".").empty());
    sockaddr_in to{};
    CHECK(tcp::to_address({"127.0.0.1", 39461}, to));
    tcp::Handle source = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    CHECK(connect(source, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == 0);
    const std::vector<char> pcm(48 * 4 * 150, 0x10);  // 150 ms
    CHECK(send(source, pcm.data(), static_cast<int>(pcm.size()), 0) == static_cast<int>(pcm.size()));
    for (int i = 0; i < 5; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        s.tick();
    }
    CHECK(s.status().find("\"connections\":1") != std::string::npos);
    CHECK(!s.silent() && s.drift().underruns() == 0);
    for (int i = 0; i < 20; ++i) {
        s.tick();
    }
    CHECK(s.drift().underruns() == 1);  // the source stopped sending
    tcp::detail::shut(source);
    s.tick();
    return 0;
}

}  // namespace

int main() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "synwave_media_service_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    int result = test_settings();
    result = result != 0 ? result : test_drift(200.0);
    result = result != 0 ? result : test_drift(-150.0);
    result = result != 0 ? result : test_tone_and_silence(dir);
    result = result != 0 ? result : test_network();
    std::filesystem::remove_all(dir);
    return result;
}
