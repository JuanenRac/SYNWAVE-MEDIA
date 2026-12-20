// =============================================================================
// SYNWAVE - include/synwave/sample_buffer.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>

namespace synwave::media {

// A queue of samples that never grows past its capacity: when it is full the oldest sample is dropped and counted.
class SampleBuffer {
public:
    explicit SampleBuffer(std::size_t capacity) : capacity_(capacity) {}

    void push(float sample) {
        if (capacity_ == 0) {
            ++dropped_;
            return;
        }
        if (samples_.size() == capacity_) {
            samples_.pop_front();
            ++dropped_;
        }
        samples_.push_back(sample);
    }

    std::optional<float> pop() {
        if (samples_.empty()) {
            return std::nullopt;
        }
        const float sample = samples_.front();
        samples_.pop_front();
        return sample;
    }

    std::size_t size() const { return samples_.size(); }
    std::uint64_t dropped() const { return dropped_; }

private:
    std::size_t capacity_;
    std::uint64_t dropped_ = 0;
    std::deque<float> samples_;
};

}  // namespace synwave::media
