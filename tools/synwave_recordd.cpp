// =============================================================================
// SYNWAVE - tools/synwave_recordd.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================

// The recorder: synwave-recordd --config FILE [--check]. It runs until SIGINT or SIGTERM. See docs/RECORDER.md.

#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#include "synwave/record_service.hpp"

namespace {

volatile std::sig_atomic_t stop_requested = 0;

void request_stop(int) { stop_requested = 1; }

}  // namespace

int main(int argc, char** argv) {
    using namespace synwave::media;
    std::string file;
    bool check_only = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--config" && i + 1 < argc) {
            file = argv[++i];
        } else if (argument == "--check") {
            check_only = true;
        } else {
            file.clear();
            break;
        }
    }
    if (file.empty()) {
        std::fprintf(stderr, "usage: synwave-recordd --config FILE [--check]\n");
        return 2;
    }
    std::ifstream input(file, std::ios::binary);
    std::ostringstream text;
    text << input.rdbuf();
    if (!input) {
        std::fprintf(stderr, "synwave-recordd: cannot read %s\n", file.c_str());
        return 2;
    }
    record::Config config;
    std::string problem = record::parse_config(text.str(), config);
    record::Service service;
    if (problem.empty()) {
        if (check_only) {
            if (config.audio && !codec::available(config.record.audio_codec)) {
                std::fprintf(stderr, "synwave-recordd: warning: cannot record as %s: install %s; audio would be recorded as WAV\n",
                             codec::name(config.record.audio_codec), codec::package(config.record.audio_codec));
            }
            std::printf("configuration ok\n");
            return 0;
        }
        const std::string directory = std::filesystem::path(file).parent_path().string();
        problem = service.open(config, directory.empty() ? "." : directory);
    }
    if (!problem.empty()) {
        std::fprintf(stderr, "synwave-recordd: %s\n", problem.c_str());
        return 1;
    }
    std::string warned;
    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    while (stop_requested == 0) {
        if (service.warning() != warned) {
            warned = service.warning();
            std::fprintf(stderr, "synwave-recordd: warning: %s\n", warned.c_str());
        }
        service.tick(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                         .count());
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    service.recorder().close();
    return 0;
}
