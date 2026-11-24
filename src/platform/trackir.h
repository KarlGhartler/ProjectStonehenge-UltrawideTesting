// TrackIR head tracking (port feature, settings input.trackir): reads the head pose from
// NaturalPoint's NPClient, the interface TrackIR 5 installs and opentrack's "freetrack 2.0
// enhanced" output (TrackIR emulation) provides. The DLL is found as the Ace Combat 5 recomp's
// TrackIR mod finds it: HKCU\Software\NaturalPoint\NATURALPOINT\NPClient Location, value Path, file
// NPClient64.dll. Nothing is bundled: without a tracker installed the port runs as before.
//
// The pose is shaped as in that mod (v1.5): a soft 4-degree deadzone for yaw and pitch, light
// smoothing (35 % of the previous pose kept each tick), roll off unless asked for. The result is in
// the game camera's convention (common/port_hooks.h HeadTracking): radians, yaw + = right, pitch +
// = up, roll + = tilt right. NPClient's own convention is yaw + = left, pitch + = up, roll + = left
// (opentrack freetrackclient/fttypes.h).
#pragma once

#include <cstdint>

namespace ac04::platform {

struct HeadPose {
    float pitch = 0.0f, yaw = 0.0f, roll = 0.0f;  // radians, game convention
};

struct TrackIrOptions {
    bool roll = false;
    bool invert_yaw = false;
    bool invert_pitch = false;
};

// Pose shaping, without the tracker (unit tests).
// Soft deadzone in degrees: 0 at the centre, a quadratic ramp, then linear (|v| - dz) from 2 dz on;
// value and slope are continuous.
float TrackIrSoftDeadzone(float v, float dz);
// NPClient axis value (-16383..16383 = -180..180 degrees) to degrees.
float TrackIrAxisDegrees(float raw);
// Degrees relative to the centre (NPClient convention) to the game convention in radians, before
// smoothing: deadzone, sign flips, roll on/off, limits (yaw 180, pitch 90, roll 90 degrees).
HeadPose TrackIrShape(float yaw_deg, float pitch_deg, float roll_deg, const TrackIrOptions& o);

class TrackIr {
public:
    TrackIr() = default;
    ~TrackIr();
    TrackIr(const TrackIr&) = delete;
    TrackIr& operator=(const TrackIr&) = delete;

    // Loads NPClient64.dll and registers the window. False (logged) when no tracker software is
    // installed or the DLL cannot be used; Poll then does nothing. When the tracker software is not
    // running yet (registration refused), Poll registers again every 2 seconds, so TrackIR can also
    // be started after the game.
    bool Start(void* hwnd);
    void Stop();
    // Once per game tick: reads the newest pose and updates the shaped, smoothed one.
    void Poll(const TrackIrOptions& options);
    // The current head direction becomes straight ahead.
    void Recenter();

    bool Loaded() const { return dll_ != nullptr; }
    // Head data has arrived since Start.
    bool Live() const { return data_seen_; }
    const HeadPose& Pose() const { return pose_; }

private:
    // NP_RegisterWindowHandle .. NP_StartDataTransmission; true when the window was accepted (0).
    bool Register(bool log_result);

    void* dll_ = nullptr;
    void* hwnd_ = nullptr;
    bool registered_ = false;
    bool started_ = false, data_seen_ = false, stale_logged_ = false, range_logged_ = false;
    uint16_t last_frame_ = 0;
    uint32_t polls_ = 0, last_new_ = 0;
    float raw_yaw_ = 0, raw_pitch_ = 0, raw_roll_ = 0;     // degrees, NPClient convention
    float c_yaw_ = 0, c_pitch_ = 0, c_roll_ = 0;           // centre
    HeadPose smooth_;                                       // shaped and smoothed
    bool smooth_init_ = false;
    HeadPose pose_;
    void* fn_get_ = nullptr;
    void* fn_stop_ = nullptr;
    void* fn_unregister_ = nullptr;
    void* fn_start_cursor_ = nullptr;
    void* fn_recenter_ = nullptr;
};

}  // namespace ac04::platform
