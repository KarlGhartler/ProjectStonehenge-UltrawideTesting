#include <doctest/doctest.h>

#include <cmath>

#include "platform/trackir.h"

using namespace ac04::platform;

namespace {
constexpr float kDeg = 3.14159265f / 180.0f;
}

TEST_CASE("trackir: soft deadzone") {
    CHECK(TrackIrSoftDeadzone(0.0f, 4.0f) == 0.0f);
    CHECK(TrackIrSoftDeadzone(2.0f, 4.0f) == doctest::Approx(0.25f));   // quadratic ramp
    CHECK(TrackIrSoftDeadzone(8.0f, 4.0f) == doctest::Approx(4.0f));    // joins the line at 2 dz
    CHECK(TrackIrSoftDeadzone(30.0f, 4.0f) == doctest::Approx(26.0f));
    CHECK(TrackIrSoftDeadzone(-30.0f, 4.0f) == doctest::Approx(-26.0f));
    CHECK(TrackIrSoftDeadzone(5.0f, 0.0f) == 5.0f);
}

TEST_CASE("trackir: NPClient units and axes to the game camera") {
    CHECK(TrackIrAxisDegrees(16383.0f) == doctest::Approx(180.0f));
    CHECK(TrackIrAxisDegrees(-8191.5f) == doctest::Approx(-90.0f));
    TrackIrOptions o;
    // NPClient yaw + = left -> the game's yaw + = right: turning the head left looks left.
    HeadPose h = TrackIrShape(30.0f, 0.0f, 0.0f, o);
    CHECK(h.yaw == doctest::Approx(-26.0f * kDeg));
    // Pitch + = up in both.
    h = TrackIrShape(0.0f, 30.0f, 0.0f, o);
    CHECK(h.pitch == doctest::Approx(26.0f * kDeg));
    // Roll is off unless asked for; then NPClient + = left -> game + = right, no deadzone.
    h = TrackIrShape(0.0f, 0.0f, 20.0f, o);
    CHECK(h.roll == 0.0f);
    o.roll = true;
    h = TrackIrShape(0.0f, 0.0f, 20.0f, o);
    CHECK(h.roll == doctest::Approx(-20.0f * kDeg));
    // Inverts and limits.
    o.invert_yaw = true;
    o.invert_pitch = true;
    h = TrackIrShape(30.0f, 30.0f, 0.0f, o);
    CHECK(h.yaw == doctest::Approx(26.0f * kDeg));
    CHECK(h.pitch == doctest::Approx(-26.0f * kDeg));
    h = TrackIrShape(0.0f, 170.0f, 0.0f, TrackIrOptions{});
    CHECK(h.pitch == doctest::Approx(90.0f * kDeg));
}

TEST_CASE("trackir: without a started tracker nothing moves") {
    TrackIr t;
    CHECK_FALSE(t.Loaded());
    CHECK_FALSE(t.Live());
    t.Poll({});
    CHECK(t.Pose().yaw == 0.0f);
    CHECK(t.Pose().pitch == 0.0f);
}
