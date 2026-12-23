// =============================================================================
// SYNWAVE - include/synwave/drift.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cstddef>
#include <deque>
#include <vector>

namespace synwave::media {

// Takes up the difference between the clock of a live source and the clock of the service. The source fills a buffer; the
// service takes blocks of a fixed length from it, reading a little faster or slower than one sample for each sample, so
// that the buffer stays at its target. The correction that is needed is the drift of the source, in parts per million.
// Interpolation is cubic on stereo frames; it is meant for corrections of a few hundred ppm, not for changing rates.

class DriftBuffer {
public:
    struct Settings {
        std::size_t target_frames = 4800;  // 100 ms at 48 kHz
        double max_ppm = 500.0;
        bool compensate = true;
        double block_seconds = 0.01;
        double rate_hz = 48000.0;
    };

    explicit DriftBuffer(const Settings& settings) : settings_(settings) {}

    // Interleaved stereo. More than four times the target is cut back to the target and counted.
    void push(const float* frames, std::size_t count) {
        samples_.insert(samples_.end(), frames, frames + 2 * count);
        if (fill() > 4 * settings_.target_frames) {
            const std::size_t drop = fill() - settings_.target_frames;
            samples_.erase(samples_.begin(), samples_.begin() + static_cast<std::ptrdiff_t>(2 * drop));
            dropped_ += drop;
        }
    }

    // Appends `count` frames to `out`. False when they are not there yet: silence is appended, and the buffer waits until
    // it has reached its target again.
    bool pull(std::size_t count, std::vector<float>& out) {
        const std::size_t need = static_cast<std::size_t>(static_cast<double>(count) * (1.0 + settings_.max_ppm * 1e-6)) + 4;
        if (!primed_) {
            primed_ = fill() >= std::max(settings_.target_frames, need);
            smoothed_ = static_cast<double>(fill());
        }
        if (!primed_ || fill() < need) {
            if (primed_) {
                ++underruns_;
                primed_ = false;
            }
            out.insert(out.end(), 2 * count, 0.0F);
            return false;
        }
        control(count);
        const double step = 1.0 + ppm_ * 1e-6;
        double position = fraction_ + 1.0;  // frame 0 is kept as history
        for (std::size_t n = 0; n < count; ++n, position += step) {
            const std::size_t i = static_cast<std::size_t>(position);
            const float t = static_cast<float>(position - static_cast<double>(i));
            for (std::size_t channel = 0; channel < 2; ++channel) {
                const float a = samples_[2 * (i - 1) + channel];
                const float b = samples_[2 * i + channel];
                const float c = samples_[2 * (i + 1) + channel];
                const float d = samples_[2 * (i + 2) + channel];
                out.push_back(t == 0.0F ? b
                                        : b + 0.5F * t * (c - a + t * (2.0F * a - 5.0F * b + 4.0F * c - d + t * (3.0F * (b - c) + d - a))));
            }
        }
        const std::size_t used = static_cast<std::size_t>(position) - 1;
        fraction_ = position - static_cast<double>(used) - 1.0;
        samples_.erase(samples_.begin(), samples_.begin() + static_cast<std::ptrdiff_t>(2 * used));
        return true;
    }

    std::size_t fill() const { return samples_.size() / 2; }
    double ppm() const { return ppm_; }
    std::size_t underruns() const { return underruns_; }
    std::size_t dropped_frames() const { return dropped_; }

private:
    // A slow proportional and integral control of the fill level (about a minute to settle).
    void control(std::size_t count) {
        if (!settings_.compensate) {
            return;
        }
        const double block = static_cast<double>(count) / settings_.rate_hz;
        smoothed_ += (static_cast<double>(fill()) - smoothed_) * std::min(1.0, block / 2.0);
        const double error = (smoothed_ - static_cast<double>(settings_.target_frames)) / settings_.rate_hz;  // seconds
        integral_ = std::clamp(integral_ + 400.0 * error * block, -settings_.max_ppm, settings_.max_ppm);
        ppm_ = std::clamp(40000.0 * error + integral_, -settings_.max_ppm, settings_.max_ppm);
    }

    Settings settings_;
    std::deque<float> samples_;
    double fraction_ = 0.0;
    double smoothed_ = 0.0;
    double integral_ = 0.0;
    double ppm_ = 0.0;
    bool primed_ = false;
    std::size_t underruns_ = 0;
    std::size_t dropped_ = 0;
};

}  // namespace synwave::media
