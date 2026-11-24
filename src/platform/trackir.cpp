#include "platform/trackir.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "platform/log.h"

namespace ac04::platform {
namespace {

#pragma pack(push, 1)
struct NpData {
    uint16_t status;  // 0 running
    uint16_t frame;   // changes with each new pose
    uint32_t io_data;
    float roll, pitch, yaw;  // -16383..16383 = -180..180 degrees
    float x, y, z;
    float raw_x, raw_y, raw_z;
    float dx, dy, dz;
    float sx, sy, sz;
};
#pragma pack(pop)

using NpRegisterWindow = int(__stdcall*)(HWND);
using NpVoid = int(__stdcall*)();
using NpUShort = int(__stdcall*)(unsigned short);
using NpQueryVersion = int(__stdcall*)(unsigned short*);
using NpGetData = int(__stdcall*)(NpData*);

// Lock-On: Modern Air Combat, a registered unencrypted TrackIR title (the AC5 mod's profile_id).
constexpr unsigned short kProfileId = 1002;
constexpr float kDeadzoneDeg = 4.0f;
constexpr float kSmoothKeep = 0.35f;
constexpr float kPi = 3.14159265f;

template <typename T>
T Proc(HMODULE m, const char* name) {
    return reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(m, name)));
}

std::wstring RegistryPath() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\NaturalPoint\\NATURALPOINT\\NPClient Location", 0, KEY_READ,
                      &key) != ERROR_SUCCESS)
        return {};
    wchar_t buf[MAX_PATH] = {};
    DWORD type = 0, len = sizeof(buf) - sizeof(wchar_t);
    std::wstring path;
    if (RegQueryValueExW(key, L"Path", nullptr, &type, reinterpret_cast<BYTE*>(buf), &len) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ))
        path = buf;
    RegCloseKey(key);
    return path;
}

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

}  // namespace

float TrackIrSoftDeadzone(float v, float dz) {
    if (dz <= 0.0f) return v;
    const float a = std::fabs(v);
    const float o = a >= 2.0f * dz ? a - dz : a * a / (4.0f * dz);
    return v < 0.0f ? -o : o;
}

float TrackIrAxisDegrees(float raw) { return raw * (180.0f / 16383.0f); }

HeadPose TrackIrShape(float yaw_deg, float pitch_deg, float roll_deg, const TrackIrOptions& o) {
    const float rad = kPi / 180.0f;
    // NPClient: yaw + = left, roll + = left; the game: + = right. Pitch + = up in both.
    float y = -TrackIrSoftDeadzone(yaw_deg, kDeadzoneDeg);
    float p = TrackIrSoftDeadzone(pitch_deg, kDeadzoneDeg);
    float r = o.roll ? -roll_deg : 0.0f;
    if (o.invert_yaw) y = -y;
    if (o.invert_pitch) p = -p;
    HeadPose h;
    h.yaw = std::clamp(y, -180.0f, 180.0f) * rad;
    h.pitch = std::clamp(p, -90.0f, 90.0f) * rad;
    h.roll = std::clamp(r, -90.0f, 90.0f) * rad;
    return h;
}

TrackIr::~TrackIr() { Stop(); }

bool TrackIr::Start(void* hwnd) {
    if (dll_) return true;
    const std::wstring dir = RegistryPath();
    if (dir.empty()) {
        AC04_LOG_INFO("trackir", "NPClient not found (no HKCU\\Software\\NaturalPoint\\NATURALPOINT\\NPClient "
                                 "Location); head tracking idle. Start TrackIR or opentrack and restart the game.");
        return false;
    }
    std::wstring file = dir;
    if (file.size() < 4 || _wcsicmp(file.c_str() + file.size() - 4, L".dll") != 0) {
        if (!file.empty() && file.back() != L'\\' && file.back() != L'/') file += L'\\';
        file += L"NPClient64.dll";
    }
    HMODULE m = LoadLibraryW(file.c_str());
    if (!m) {
        AC04_LOG_WARN("trackir", "NPClient path found but %s failed to load (error %lu); head tracking idle",
                      Narrow(file).c_str(), static_cast<unsigned long>(GetLastError()));
        return false;
    }
    const auto get = Proc<NpGetData>(m, "NP_GetData");
    if (!get) {
        AC04_LOG_WARN("trackir", "%s has no NP_GetData; head tracking idle", Narrow(file).c_str());
        FreeLibrary(m);
        return false;
    }
    dll_ = m;
    fn_get_ = reinterpret_cast<void*>(get);
    fn_stop_ = reinterpret_cast<void*>(Proc<NpVoid>(m, "NP_StopDataTransmission"));
    fn_unregister_ = reinterpret_cast<void*>(Proc<NpVoid>(m, "NP_UnregisterWindowHandle"));
    fn_start_cursor_ = reinterpret_cast<void*>(Proc<NpVoid>(m, "NP_StartCursor"));
    fn_recenter_ = reinterpret_cast<void*>(Proc<NpVoid>(m, "NP_ReCenter"));
    unsigned short ver = 0;
    if (auto q = Proc<NpQueryVersion>(m, "NP_QueryVersion")) q(&ver);
    AC04_LOG_INFO("trackir", "NPClient found: %s (version %u.%02u)", Narrow(file).c_str(), ver >> 8, ver & 0xFF);
    hwnd_ = hwnd;
    started_ = true;
    if (!Register(true))
        AC04_LOG_INFO("trackir", "the tracker software is not ready (start TrackIR or opentrack); trying again every 2 s");
    return true;
}

bool TrackIr::Register(bool log_result) {
    HMODULE m = static_cast<HMODULE>(dll_);
    int r1 = 0, r2 = 0, r3 = 0;
    if (auto f = Proc<NpRegisterWindow>(m, "NP_RegisterWindowHandle")) r1 = f(static_cast<HWND>(hwnd_));
    if (auto f = Proc<NpUShort>(m, "NP_RequestData")) r2 = f(1 | 2 | 4 | 16 | 32 | 64);  // roll pitch yaw x y z
    if (auto f = Proc<NpUShort>(m, "NP_RegisterProgramProfileID")) r3 = f(kProfileId);
    if (auto f = Proc<NpVoid>(m, "NP_StopCursor")) f();
    if (auto f = Proc<NpVoid>(m, "NP_StartDataTransmission")) f();
    registered_ = r1 == 0;
    if (log_result || registered_)
        AC04_LOG_INFO("trackir", "registration: window %d, request %d, profile %u -> %d%s", r1, r2, kProfileId, r3,
                      registered_ ? " (ok)" : "");
    return registered_;
}

void TrackIr::Stop() {
    if (!dll_) return;
    if (started_) {
        if (fn_stop_) reinterpret_cast<NpVoid>(fn_stop_)();
        if (fn_start_cursor_) reinterpret_cast<NpVoid>(fn_start_cursor_)();
        if (fn_unregister_) reinterpret_cast<NpVoid>(fn_unregister_)();
    }
    started_ = false;
    FreeLibrary(static_cast<HMODULE>(dll_));
    dll_ = nullptr;
}

void TrackIr::Poll(const TrackIrOptions& options) {
    if (!dll_ || !fn_get_) return;
    ++polls_;
    if (!registered_ && polls_ % 120u == 0u && fn_unregister_) {
        reinterpret_cast<NpVoid>(fn_unregister_)();
        Register(false);
    }
    NpData d{};
    if (reinterpret_cast<NpGetData>(fn_get_)(&d) != 0) return;
    if (d.frame != last_frame_) {
        last_frame_ = d.frame;
        last_new_ = polls_;
        if (!(std::fabs(d.yaw) <= 16384.0f && std::fabs(d.pitch) <= 16384.0f && std::fabs(d.roll) <= 16384.0f)) {
            if (!range_logged_) AC04_LOG_WARN("trackir", "head data out of range (encrypted profile?); ignored");
            range_logged_ = true;
            return;
        }
        if (!data_seen_) AC04_LOG_INFO("trackir", "receiving head data");
        if (stale_logged_) AC04_LOG_INFO("trackir", "head data resumed");
        data_seen_ = true;
        stale_logged_ = false;
        raw_yaw_ = TrackIrAxisDegrees(d.yaw);
        raw_pitch_ = TrackIrAxisDegrees(d.pitch);
        raw_roll_ = TrackIrAxisDegrees(d.roll);
    } else if (data_seen_ && !stale_logged_ && polls_ - last_new_ > 120u) {
        stale_logged_ = true;
        AC04_LOG_INFO("trackir", "no new head data for 2 s (tracker paused?); holding the last pose");
    }
    if (!data_seen_) return;
    const HeadPose t = TrackIrShape(raw_yaw_ - c_yaw_, raw_pitch_ - c_pitch_, raw_roll_ - c_roll_, options);
    if (!smooth_init_) {
        smooth_ = t;
        smooth_init_ = true;
    }
    const float k = 1.0f - kSmoothKeep;
    smooth_.yaw += (t.yaw - smooth_.yaw) * k;
    smooth_.pitch += (t.pitch - smooth_.pitch) * k;
    smooth_.roll += (t.roll - smooth_.roll) * k;
    pose_ = smooth_;
}

void TrackIr::Recenter() {
    c_yaw_ = raw_yaw_;
    c_pitch_ = raw_pitch_;
    c_roll_ = raw_roll_;
    if (dll_ && fn_recenter_) reinterpret_cast<NpVoid>(fn_recenter_)();
    AC04_LOG_INFO("trackir", "recentred");
}

}  // namespace ac04::platform
