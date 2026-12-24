// =============================================================================
// SYNWAVE - include/synwave/decoder.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace synwave::media {

// A decoder of compressed audio as a separate program chosen by the user (for example ffmpeg, installed by the user with
// the codecs and licences it brings): compressed bytes go to its standard input and raw PCM comes from its standard
// output. No shell is involved: the command is split at blanks. Nothing here waits. Not available on Windows.

class Decoder {
public:
    using Bytes = std::vector<std::uint8_t>;
    static constexpr std::size_t kMaxPending = 1U << 20;
    static constexpr std::uint32_t kRestartCalls = 100;  // 1 s at 10 ms a call

    Decoder() = default;
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;
    ~Decoder() { stop(); }

    bool open(const std::string& command) {
#ifdef _WIN32
        (void)command;
        return false;
#else
        std::istringstream words(command);
        std::string word;
        words_.clear();
        while (words >> word) {
            words_.push_back(word);
        }
        std::signal(SIGPIPE, SIG_IGN);  // a decoder that ends must not end the service
        return !words_.empty() && start();
#endif
    }

    // A new stream: the decoder starts again.
    void restart() {
        stop();
        pending_.clear();
        wait_ = 0;
        start();
    }

    // Takes `in` (emptied) and appends at most `limit` decoded bytes to `out`.
    void exchange(Bytes& in, Bytes& out, std::size_t limit) {
        if (pending_.size() + in.size() > kMaxPending) {
            dropped_ += in.size();
        } else {
            pending_.insert(pending_.end(), in.begin(), in.end());
        }
        in.clear();
#ifndef _WIN32
        if (input_ < 0) {
            if (wait_ != 0) {
                --wait_;
                return;
            }
            if (pending_.empty() || !start()) {
                return;
            }
            ++restarts_;
        }
        if (!pending_.empty()) {
            const ssize_t sent = write(input_, pending_.data(), pending_.size());
            if (sent > 0) {
                pending_.erase(pending_.begin(), pending_.begin() + sent);
            }
        }
        std::uint8_t buffer[8192];
        std::size_t taken = 0;
        while (taken < limit) {
            const ssize_t got = read(output_, buffer, sizeof(buffer));
            if (got > 0) {
                out.insert(out.end(), buffer, buffer + got);
                taken += static_cast<std::size_t>(got);
                continue;
            }
            if (got == 0 || (errno != EAGAIN && errno != EINTR)) {
                stop();  // it ended: start again after a pause
                wait_ = kRestartCalls;
            }
            break;
        }
#else
        (void)out;
        (void)limit;
#endif
    }

    std::uint64_t restarts() const { return restarts_; }
    std::uint64_t dropped_bytes() const { return dropped_; }

private:
    bool start() {
#ifdef _WIN32
        return false;
#else
        int to[2];
        int from[2];
        if (pipe(to) != 0) {
            return false;
        }
        if (pipe(from) != 0) {
            close(to[0]);
            close(to[1]);
            return false;
        }
        std::vector<char*> arguments;
        for (std::string& word : words_) {
            arguments.push_back(word.data());
        }
        arguments.push_back(nullptr);
        const long open_max = sysconf(_SC_OPEN_MAX);
        child_ = fork();
        if (child_ == 0) {
            dup2(to[0], 0);
            dup2(from[1], 1);
            // the sockets and files of the service stay with the service
            for (int fd = 3; fd < (open_max > 0 && open_max < 4096 ? static_cast<int>(open_max) : 4096); ++fd) {
                close(fd);
            }
            execvp(arguments[0], arguments.data());
            _exit(127);
        }
        close(to[0]);
        close(from[1]);
        if (child_ < 0) {
            close(to[1]);
            close(from[0]);
            return false;
        }
        input_ = to[1];
        output_ = from[0];
        fcntl(input_, F_SETFL, O_NONBLOCK);
        fcntl(output_, F_SETFL, O_NONBLOCK);
        return true;
#endif
    }

    void stop() {
#ifndef _WIN32
        if (input_ >= 0) {
            close(input_);
            close(output_);
            input_ = -1;
            output_ = -1;
        }
        if (child_ > 0) {
            kill(child_, SIGKILL);
            waitpid(child_, nullptr, 0);
            child_ = -1;
        }
#endif
    }

    std::vector<std::string> words_;
    Bytes pending_;
    std::uint64_t restarts_ = 0;
    std::uint64_t dropped_ = 0;
    std::uint32_t wait_ = 0;
#ifndef _WIN32
    pid_t child_ = -1;
    int input_ = -1;
    int output_ = -1;
#endif
};

}  // namespace synwave::media
