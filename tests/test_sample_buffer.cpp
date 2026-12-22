// =============================================================================
// SYNWAVE - tests/test_sample_buffer.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
#include "synwave/sample_buffer.hpp"

#include <cstdio>

#define CHECK(condition) do { if (!(condition)) { std::printf("FAIL line %d\n", __LINE__); return 1; } } while (false)

int main() {
    synwave::media::SampleBuffer buffer(2);
    CHECK(!buffer.pop().has_value());
    buffer.push(1.0F);
    buffer.push(2.0F);
    buffer.push(3.0F);
    CHECK(buffer.size() == 2);
    CHECK(buffer.dropped() == 1);
    CHECK(buffer.pop().value() == 2.0F);

    synwave::media::SampleBuffer none(0);
    none.push(1.0F);
    CHECK(none.size() == 0);
    CHECK(none.dropped() == 1);
    CHECK(!none.pop().has_value());
    none.push(2.0F);
    CHECK(none.size() == 0);
    CHECK(none.dropped() == 2);

    // Capacity one: every push after the first replaces the sample and counts one drop.
    synwave::media::SampleBuffer single(1);
    single.push(1.0F);
    single.push(2.0F);
    single.push(3.0F);
    CHECK(single.size() == 1);
    CHECK(single.dropped() == 2);
    CHECK(single.pop().value() == 3.0F);
    CHECK(single.size() == 0);
    CHECK(!single.pop().has_value());
    CHECK(single.dropped() == 2);

    // Order is first in, first out across many wraps, and the size never passes the capacity.
    synwave::media::SampleBuffer ring(3);
    for (int i = 0; i < 10; ++i) {
        ring.push(static_cast<float>(i));
        CHECK(ring.size() <= 3);
    }
    CHECK(ring.dropped() == 7);
    CHECK(ring.pop().value() == 7.0F);
    CHECK(ring.pop().value() == 8.0F);
    CHECK(ring.pop().value() == 9.0F);
    CHECK(!ring.pop().has_value());
    CHECK(ring.dropped() == 7);

    // Room freed by a pop is reused without dropping anything.
    ring.push(1.0F);
    ring.push(2.0F);
    CHECK(ring.pop().value() == 1.0F);
    ring.push(3.0F);
    ring.push(4.0F);
    CHECK(ring.size() == 3);
    CHECK(ring.dropped() == 7);
    ring.push(5.0F);
    CHECK(ring.dropped() == 8);
    CHECK(ring.pop().value() == 3.0F);
    return 0;
}
