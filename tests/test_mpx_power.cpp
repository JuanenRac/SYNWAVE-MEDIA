// =============================================================================
// SYNWAVE - tests/test_mpx_power.cpp
// Copyright (C) 2026 JuanenRac (Electro Hobby 3D) <electrohobby3d@gmail.com>
// GPL-3.0-or-later - see LICENSE
// =============================================================================
// The MPX power meter against its definition and the gain control in a closed loop. Synthetic signals only.
#include <cmath>
#include <vector>

#include "synwave/mpx_power.hpp"

#include "check.hpp"

using synwave::media::MpxPowerControl;
using synwave::media::MpxPowerMeter;
using synwave::test::kTwoPi;

namespace {

constexpr double kRate = 48000.0;

double tone(std::size_t n, double hz) { return std::sin(kTwoPi * hz * static_cast<double>(n) / kRate); }

int test_reference() {
    MpxPowerMeter meter(kRate);
    CHECK(meter.power_dbr() == -120.0);
    for (std::size_t n = 0; n < 48000 * 2; ++n) {
        meter.push(static_cast<float>(19.0 / 75.0 * tone(n, 1000.0)));
    }
    CHECK(std::fabs(meter.power_dbr()) < 0.01);  // a sine of 19 kHz peak is 0 dBr
    CHECK(std::fabs(meter.peak_khz() - 19.0) < 0.01);
    return 0;
}

int test_window() {
    MpxPowerMeter meter(kRate);
    for (std::size_t n = 0; n < 48000 * 70; ++n) {
        meter.push(n < 48000 * 5 ? static_cast<float>(tone(n, 1000.0)) : 0.0F);
    }
    CHECK(meter.power_dbr() == -120.0 && meter.peak_khz() == 0.0);  // the loud start has left the 60 s
    return 0;
}

// A programme of +3 dBr with a pilot: the control takes the audio down until the whole is at or below 0 dBr.
int test_control(bool on) {
    MpxPowerMeter meter(kRate);
    MpxPowerControl control;
    control.enable(on);
    double highest_late = -120.0;
    for (std::size_t n = 0; n < 48000 * 300; ++n) {
        const double audio = 26.0 / 75.0 * tone(n, 1000.0) * static_cast<double>(control.gain());
        const double pilot = 6.75 / 75.0 * tone(n, 19000.0);
        if (meter.push(static_cast<float>(audio + pilot))) {
            control.update(meter.power_dbr(), meter.recent_dbr());
            if (n > 48000 * 200) {
                highest_late = std::max(highest_late, meter.power_dbr());
            }
        }
    }
    if (on) {
        CHECK(highest_late <= 0.0 && highest_late > -1.5);
        CHECK(control.gain_db() < -1.0 && control.gain_db() > -12.0);
    } else {
        CHECK(highest_late > 2.0 && control.gain_db() == 0.0);
    }
    return 0;
}

}  // namespace

int main() {
    int result = test_reference();
    result = result != 0 ? result : test_window();
    result = result != 0 ? result : test_control(true);
    result = result != 0 ? result : test_control(false);
    return result;
}
