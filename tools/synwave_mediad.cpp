// =============================================================================
// SYNWAVE - tools/synwave_mediad.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================

// The audio input service: synwave-mediad --config FILE [--check]. It runs until SIGINT or SIGTERM (or max_blocks).
// --check reads the configuration and stops. See docs/RUNNING.md.

#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#include "synwave/service.hpp"

namespace {

volatile std::sig_atomic_t stop_requested = 0;

void request_stop(int) { stop_requested = 1; }

std::int64_t steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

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
        std::fprintf(stderr, "usage: synwave-mediad --config FILE [--check]\n");
        return 2;
    }
    std::ifstream input(file, std::ios::binary);
    std::ostringstream text;
    text << input.rdbuf();
    if (!input) {
        std::fprintf(stderr, "synwave-mediad: cannot read %s\n", file.c_str());
        return 2;
    }
    service::Config config;
    std::string problem = service::parse_config(text.str(), config);
    service::Service media;
    if (problem.empty()) {
        if (check_only) {
            std::printf("configuration ok\n");
            return 0;
        }
        const std::string directory = std::filesystem::path(file).parent_path().string();
        problem = media.open(config, directory.empty() ? "." : directory);
    }
    if (!problem.empty()) {
        std::fprintf(stderr, "synwave-mediad: %s\n", problem.c_str());
        return 1;
    }
    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);

    std::int64_t start = steady_ms();
    std::int64_t next_report = 0;
    while (stop_requested == 0 && (config.max_blocks == 0 || media.blocks() < config.max_blocks)) {
        if (config.realtime) {
            const std::int64_t wait = start + static_cast<std::int64_t>(media.blocks()) * 10 - steady_ms();
            if (wait > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(wait));
                continue;
            }
            if (wait < -1000) {  // the computer slept: go on from now, without a burst
                start -= wait;
            }
        }
        media.tick();
        media.serve();
        if (steady_ms() >= next_report) {
            next_report = steady_ms() + config.status_interval_ms;
            if (!media.write_status()) {
                std::fprintf(stderr, "synwave-mediad: cannot write the status file\n");
            }
        }
    }
    media.write_status();
    std::fprintf(stderr, "synwave-mediad: stopped after %llu blocks\n", static_cast<unsigned long long>(media.blocks()));
    return 0;
}
