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
    return 0;
}
