// =============================================================================
// SYNWAVE - include/synwave/audio_codec.hpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef _WIN32
#include <dlfcn.h>
#endif

#include "synwave/resampler.hpp"

namespace synwave::media::codec {

// Compressed audio for the recorder: Opus in Ogg (lossy, small) or FLAC (lossless). Both libraries (libopus and libFLAC,
// BSD licences, compatible with the GPL) are loaded when the program runs, so neither is needed to build and a computer
// without them still records, as WAV. Both forms are a chain of self-contained pages or frames: a file cut by a power
// loss plays up to the last one written. See docs/RECORDER.md.

enum class AudioCodec { Wav, Opus, Flac };

using Bytes = std::vector<std::uint8_t>;

inline const char* name(AudioCodec codec) {
    return codec == AudioCodec::Opus ? "opus" : codec == AudioCodec::Flac ? "flac" : "wav";
}

inline const char* extension(AudioCodec codec) {
    return codec == AudioCodec::Opus ? ".opus" : codec == AudioCodec::Flac ? ".flac" : ".wav";
}

// The Debian packages that bring the library.
inline const char* package(AudioCodec codec) { return codec == AudioCodec::Opus ? "libopus0" : "libflac12 or libflac14"; }

namespace detail {

template <typename Function>
bool symbol(void* library, const char* symbol_name, Function& out) {
#ifndef _WIN32
    void* found = library != nullptr ? dlsym(library, symbol_name) : nullptr;
    static_assert(sizeof(found) == sizeof(out));
    std::memcpy(&out, &found, sizeof(out));
    return found != nullptr;
#else
    (void)library;
    (void)symbol_name;
    (void)out;
    return false;
#endif
}

inline void* load(std::initializer_list<const char*> names) {
#ifndef _WIN32
    for (const char* one : names) {
        if (void* library = dlopen(one, RTLD_NOW | RTLD_LOCAL)) {
            return library;
        }
    }
#else
    (void)names;
#endif
    return nullptr;
}

// The few functions used, as declared by the public headers of the two libraries.
struct Opus {
    void* (*create)(std::int32_t, int, int, int*) = nullptr;
    std::int32_t (*encode)(void*, const float*, int, unsigned char*, std::int32_t) = nullptr;
    int (*ctl)(void*, int, ...) = nullptr;
    void (*destroy)(void*) = nullptr;
    bool ok = false;
};

inline const Opus& opus() {
    static const Opus api = [] {
        Opus a;
        void* library = load({"libopus.so.0"});
        a.ok = symbol(library, "opus_encoder_create", a.create) && symbol(library, "opus_encode_float", a.encode) &&
               symbol(library, "opus_encoder_ctl", a.ctl) && symbol(library, "opus_encoder_destroy", a.destroy);
        return a;
    }();
    return api;
}

using FlacWrite = int (*)(const void*, const std::uint8_t*, std::size_t, std::uint32_t, std::uint32_t, void*);

struct Flac {
    void* (*create)() = nullptr;
    int (*set_channels)(void*, std::uint32_t) = nullptr;
    int (*set_bits)(void*, std::uint32_t) = nullptr;
    int (*set_rate)(void*, std::uint32_t) = nullptr;
    int (*set_level)(void*, std::uint32_t) = nullptr;
    int (*init)(void*, FlacWrite, void*, void*, void*, void*) = nullptr;
    int (*process)(void*, const std::int32_t*, std::uint32_t) = nullptr;
    int (*finish)(void*) = nullptr;
    void (*destroy)(void*) = nullptr;
    bool ok = false;
};

inline const Flac& flac() {
    static const Flac api = [] {
        Flac a;
        void* library = load({"libFLAC.so.14", "libFLAC.so.12", "libFLAC.so.8"});
        a.ok = symbol(library, "FLAC__stream_encoder_new", a.create) &&
               symbol(library, "FLAC__stream_encoder_set_channels", a.set_channels) &&
               symbol(library, "FLAC__stream_encoder_set_bits_per_sample", a.set_bits) &&
               symbol(library, "FLAC__stream_encoder_set_sample_rate", a.set_rate) &&
               symbol(library, "FLAC__stream_encoder_set_compression_level", a.set_level) &&
               symbol(library, "FLAC__stream_encoder_init_stream", a.init) &&
               symbol(library, "FLAC__stream_encoder_process_interleaved", a.process) &&
               symbol(library, "FLAC__stream_encoder_finish", a.finish) &&
               symbol(library, "FLAC__stream_encoder_delete", a.destroy);
        return a;
    }();
    return api;
}

inline void put(Bytes& out, std::uint64_t value, int size) {  // little endian
    for (int i = 0; i < size; ++i) {
        out.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xFFU));
    }
}

// The checksum of an Ogg page (RFC 3533): polynomial 0x04c11db7, not reflected, starting at zero.
inline std::uint32_t ogg_crc(const std::uint8_t* data, std::size_t size) {
    std::uint32_t crc = 0;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= static_cast<std::uint32_t>(data[i]) << 24;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x80000000U) != 0 ? (crc << 1) ^ 0x04c11db7U : crc << 1;
        }
    }
    return crc;
}

}  // namespace detail

inline bool available(AudioCodec codec) {
    return codec == AudioCodec::Wav || (codec == AudioCodec::Opus ? detail::opus().ok : detail::flac().ok);
}

// One file of compressed audio. Takes the PCM of the recorder (two channels, s16 or f32, little endian, in pieces of any
// size) and appends to `out` the bytes of the file that are ready.
class Encoder {
public:
    Encoder() = default;
    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;
    virtual ~Encoder() = default;

    void encode(const std::uint8_t* data, std::size_t size, Bytes& out) {
        const std::size_t frame = real_ ? 8 : 4;
        rest_.insert(rest_.end(), data, data + size);
        const std::size_t whole = rest_.size() / frame * frame;
        take(rest_.data(), whole / frame, out);
        rest_.erase(rest_.begin(), rest_.begin() + static_cast<std::ptrdiff_t>(whole));
    }

    // The end of the file.
    virtual void finish(Bytes& out) = 0;
    // What can only be written once the file is closed; the file plays without it.
    virtual void seal(const std::filesystem::path&) {}

protected:
    explicit Encoder(bool real) : real_(real) {}

    virtual void take(const std::uint8_t* data, std::size_t frames, Bytes& out) = 0;

    // One sample between -1 and +1; a value that is not a number becomes silence.
    float sample(const std::uint8_t* data, std::size_t index) const {
        if (real_) {
            float v = 0.0F;
            std::memcpy(&v, data + 4 * index, sizeof v);
            return std::isfinite(v) ? std::clamp(v, -1.0F, 1.0F) : 0.0F;
        }
        return static_cast<float>(static_cast<std::int16_t>(data[2 * index] | (data[2 * index + 1] << 8))) / 32768.0F;
    }

    bool real_;

private:
    Bytes rest_;
};

// Ogg Opus (RFC 7845): 20 ms packets, a page every second.
class OggOpus final : public Encoder {
public:
    static constexpr std::uint32_t kRate = 48000;
    static constexpr std::size_t kFrame = 960;
    static constexpr std::size_t kPacketsPerPage = 50;

    static std::unique_ptr<Encoder> open(std::uint32_t rate_hz, bool real, std::uint32_t kbps, std::uint32_t serial, Bytes& out) {
        if (!detail::opus().ok) {
            return nullptr;
        }
        std::unique_ptr<OggOpus> one(new OggOpus(real, serial));
        if (rate_hz != kRate) {  // Opus works at 48 kHz
            ResamplerConfig config;
            config.input_rate_hz = rate_hz;
            config.output_rate_hz = kRate;
            config.passband_edge_hz = std::min(20000.0, 0.45 * static_cast<double>(rate_hz));
            try {
                one->resampler_ = std::make_unique<StereoResampler>(config);
            } catch (const std::invalid_argument&) {
                return nullptr;
            }
        }
        int error = 0;
        one->encoder_ = detail::opus().create(static_cast<std::int32_t>(kRate), 2, 2049 /* audio */, &error);
        if (one->encoder_ == nullptr || error != 0) {
            return nullptr;
        }
        detail::opus().ctl(one->encoder_, 4002 /* bit rate */, static_cast<std::int32_t>(kbps * 1000));
        detail::opus().ctl(one->encoder_, 4006 /* variable rate */, static_cast<std::int32_t>(1));
        detail::opus().ctl(one->encoder_, 4020 /* constrained */, static_cast<std::int32_t>(1));
        std::int32_t lookahead = 0;
        detail::opus().ctl(one->encoder_, 4027 /* lookahead */, &lookahead);
        one->skip_ = static_cast<std::uint64_t>(std::max<std::int32_t>(lookahead, 0));
        if (one->resampler_) {
            one->skip_ += static_cast<std::uint64_t>(std::llround(one->resampler_->channel().latency_output_samples()));
        }
        Bytes head = {'O', 'p', 'u', 's', 'H', 'e', 'a', 'd', 1, 2};
        detail::put(head, one->skip_, 2);
        detail::put(head, rate_hz, 4);
        detail::put(head, 0, 3);  // gain 0, channel mapping 0
        one->add(head);
        one->page(out, 0, 0x02);
        Bytes tags = {'O', 'p', 'u', 's', 'T', 'a', 'g', 's'};
        const std::string vendor = "synwave-recordd";
        detail::put(tags, vendor.size(), 4);
        tags.insert(tags.end(), vendor.begin(), vendor.end());
        detail::put(tags, 0, 4);
        one->add(tags);
        one->page(out, 0, 0);
        return one;
    }

    ~OggOpus() override {
        if (encoder_ != nullptr) {
            detail::opus().destroy(encoder_);
        }
    }

    void finish(Bytes& out) override {
        if (resampler_) {  // what is still inside the filter
            const std::size_t tail = resampler_->channel().latency_input_samples();
            const std::vector<float> zeros(tail, 0.0F);
            resample(zeros, zeros);
        }
        // Silence until the decoder can give back all the audio; the last granule position cuts it off again.
        const std::uint64_t end = skip_ + received_;
        frames(out);
        while (encoded_ < end) {
            pcm_.resize(2 * kFrame, 0.0F);
            frames(out);
        }
        page(out, end, 0x04);
    }

private:
    OggOpus(bool real, std::uint32_t serial) : Encoder(real), serial_(serial) {}

    void take(const std::uint8_t* data, std::size_t count, Bytes& out) override {
        if (resampler_) {
            std::vector<float> left(count);
            std::vector<float> right(count);
            for (std::size_t i = 0; i < count; ++i) {
                left[i] = sample(data, 2 * i);
                right[i] = sample(data, 2 * i + 1);
            }
            received_in_ += count;
            resample(left, right);
            received_ = received_in_ * kRate / resampler_->channel().config().input_rate_hz;
        } else {
            for (std::size_t i = 0; i < 2 * count; ++i) {
                pcm_.push_back(sample(data, i));
            }
            received_ += count;
        }
        frames(out);
    }

    void resample(const std::vector<float>& left, const std::vector<float>& right) {
        std::vector<float> l;
        std::vector<float> r;
        resampler_->process(left, right, l, r);
        for (std::size_t i = 0; i < l.size(); ++i) {
            pcm_.push_back(l[i]);
            pcm_.push_back(r[i]);
        }
    }

    void frames(Bytes& out) {
        std::size_t used = 0;
        while (pcm_.size() - used >= 2 * kFrame) {
            unsigned char packet[4000];
            const std::int32_t size = detail::opus().encode(encoder_, pcm_.data() + used, static_cast<int>(kFrame), packet,
                                                            static_cast<std::int32_t>(sizeof packet));
            used += 2 * kFrame;
            // A page goes out when the next packet arrives, so that the last one always has a packet to close the file.
            if (packets_ >= kPacketsPerPage || lacing_.size() + 17 > 255) {
                page(out, encoded_, 0);
            }
            encoded_ += kFrame;
            if (size > 0) {
                add(Bytes(packet, packet + size));
            }
        }
        pcm_.erase(pcm_.begin(), pcm_.begin() + static_cast<std::ptrdiff_t>(used));
    }

    void add(const Bytes& packet) {
        for (std::size_t left = packet.size();; left -= 255) {
            lacing_.push_back(static_cast<std::uint8_t>(std::min<std::size_t>(left, 255)));
            if (left < 255) {
                break;
            }
        }
        body_.insert(body_.end(), packet.begin(), packet.end());
        ++packets_;
    }

    void page(Bytes& out, std::uint64_t granule, std::uint8_t type) {
        Bytes page = {'O', 'g', 'g', 'S', 0, type};
        detail::put(page, granule, 8);
        detail::put(page, serial_, 4);
        detail::put(page, sequence_++, 4);
        detail::put(page, 0, 4);  // the checksum, below
        page.push_back(static_cast<std::uint8_t>(lacing_.size()));
        page.insert(page.end(), lacing_.begin(), lacing_.end());
        page.insert(page.end(), body_.begin(), body_.end());
        const std::uint32_t crc = detail::ogg_crc(page.data(), page.size());
        for (int i = 0; i < 4; ++i) {
            page[22 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((crc >> (8 * i)) & 0xFFU);
        }
        out.insert(out.end(), page.begin(), page.end());
        lacing_.clear();
        body_.clear();
        packets_ = 0;
    }

    void* encoder_ = nullptr;
    std::unique_ptr<StereoResampler> resampler_;
    std::vector<float> pcm_;  // interleaved, 48 kHz, waiting for a whole frame
    Bytes lacing_;
    Bytes body_;
    std::size_t packets_ = 0;
    std::uint32_t serial_;
    std::uint32_t sequence_ = 0;
    std::uint64_t skip_ = 0;
    std::uint64_t encoded_ = 0;      // samples of each channel given to the encoder
    std::uint64_t received_ = 0;     // samples of each channel of the programme, at 48 kHz
    std::uint64_t received_in_ = 0;  // the same at the rate of the input
};

// FLAC, 16 bits. Float input is rounded to 16 bits; s16 input is kept exactly.
class Flac final : public Encoder {
public:
    static std::unique_ptr<Encoder> open(std::uint32_t rate_hz, bool real, Bytes& out) {
        const detail::Flac& api = detail::flac();
        if (!api.ok) {
            return nullptr;
        }
        std::unique_ptr<Flac> one(new Flac(real));
        one->encoder_ = api.create();
        if (one->encoder_ == nullptr) {
            return nullptr;
        }
        api.set_channels(one->encoder_, 2);
        api.set_bits(one->encoder_, 16);
        api.set_rate(one->encoder_, rate_hz);
        api.set_level(one->encoder_, 5);
        if (api.init(one->encoder_, &Flac::written, nullptr, nullptr, nullptr, one.get()) != 0) {
            return nullptr;
        }
        one->hand_over(out);
        return one;
    }

    ~Flac() override {
        if (encoder_ != nullptr) {
            detail::flac().destroy(encoder_);
        }
    }

    void finish(Bytes& out) override {
        detail::flac().finish(encoder_);
        hand_over(out);
    }

    // The number of samples in STREAMINFO (36 bits, from the middle of byte 21), so that players show the length.
    void seal(const std::filesystem::path& file) override {
        std::fstream f(file, std::ios::binary | std::ios::in | std::ios::out);
        char byte = 0;
        if (!f.seekg(21) || !f.get(byte)) {
            return;
        }
        char bytes[5];
        bytes[0] = static_cast<char>((static_cast<unsigned char>(byte) & 0xF0U) | ((total_ >> 32) & 0x0FU));
        for (int i = 1; i < 5; ++i) {
            bytes[i] = static_cast<char>((total_ >> (8 * (4 - i))) & 0xFFU);
        }
        f.seekp(21);
        f.write(bytes, sizeof bytes);
    }

private:
    explicit Flac(bool real) : Encoder(real) {}

    static int written(const void*, const std::uint8_t* data, std::size_t size, std::uint32_t, std::uint32_t, void* self) {
        Bytes& ready = static_cast<Flac*>(self)->ready_;
        ready.insert(ready.end(), data, data + size);
        return 0;
    }

    void hand_over(Bytes& out) {
        out.insert(out.end(), ready_.begin(), ready_.end());
        ready_.clear();
    }

    void take(const std::uint8_t* data, std::size_t count, Bytes& out) override {
        if (count != 0) {
            std::vector<std::int32_t> pcm(2 * count);
            for (std::size_t i = 0; i < pcm.size(); ++i) {
                pcm[i] = static_cast<std::int32_t>(std::clamp(std::lrintf(sample(data, i) * 32768.0F), -32768L, 32767L));
            }
            detail::flac().process(encoder_, pcm.data(), static_cast<std::uint32_t>(count));
            total_ += count;
        }
        hand_over(out);
    }

    void* encoder_ = nullptr;
    Bytes ready_;
    std::uint64_t total_ = 0;
};

// A new file in this codec; the start of it is appended to `out`. Null when the codec is WAV, its library is missing or
// it cannot take this rate.
inline std::unique_ptr<Encoder> make(AudioCodec codec, std::uint32_t rate_hz, bool real, std::uint32_t kbps,
                                     std::uint32_t serial, Bytes& out) {
    if (codec == AudioCodec::Opus) {
        return OggOpus::open(rate_hz, real, kbps, serial, out);
    }
    if (codec == AudioCodec::Flac) {
        return Flac::open(rate_hz, real, out);
    }
    return nullptr;
}

}  // namespace synwave::media::codec
