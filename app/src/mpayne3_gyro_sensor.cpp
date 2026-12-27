// MPayne3-nx (2026-12-26): the controller's turn from the Switch's six-axis sensors, for gyro aiming (mpayne3_gyro.cpp).
//
// From MPayne2-nx's host-switch/gyro.cpp (Max Payne 2's port; MIT, Copyright (c) 2026 sp00nz and maafeu;
// THIRD_PARTY_NOTICES.md): the samples added each for its own time, the turn about gravity's axis whatever way it is held,
// the drift learnt at rest, the soft steadiness threshold. Here: the pad of the console's mode first (docked, player 1's
// own controller before the Joy-Cons on the console), and the settings from this port's keys.
#include "mpayne3_gyro.h"

#include <rex/logging.h>
#include <rex/platform.h>

#if REX_PLATFORM_SWITCH

#include <switch.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace mpayne3::gyro {
namespace {

// The drift is learnt while the controller rests: turning slower than kRestTurn degrees a second with gravity steady for
// kRestTime seconds. Low and slow, so a slow, careful aim is not taken for drift.
constexpr float kRestTurn = 1.5f;
constexpr float kRestTime = 1.0f;
constexpr float kDriftTime = 3.0f;  // learnt over this many seconds of rest
constexpr float kMaxDrift = 3.0f;   // degrees a second; a controller's drift is under one

HidSixAxisSensorHandle g_handles[4];  // the handheld console, a Pro Controller, the Joy-Con pair (left, right)
bool g_started = false;
uint64_t g_last_sample = 0;
std::chrono::steady_clock::time_point g_last_read;
float g_up[3] = {0, 0, 1};  // the direction the accelerometer reads gravity from, smoothed
float g_bias[3] = {};       // the drift, degrees a second
float g_rest = 0;           // seconds at rest
const HidSixAxisSensorHandle* g_sensor = nullptr;  // the drift and gravity above are this sensor's
int g_logged = 0;

void StartSensor() {
  if (g_started) return;
  hidGetSixAxisSensorHandles(&g_handles[0], 1, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld);
  hidGetSixAxisSensorHandles(&g_handles[1], 1, HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey);
  hidGetSixAxisSensorHandles(&g_handles[2], 2, HidNpadIdType_No1, HidNpadStyleTag_NpadJoyDual);
  for (const HidSixAxisSensorHandle& h : g_handles) hidStartSixAxisSensor(h);
  g_started = true;
  g_last_sample = 0;
  g_sensor = nullptr;
  REXLOG_INFO("gyro: sensors on");
}

const HidSixAxisSensorHandle* Handheld() {
  return hidGetNpadStyleSet(HidNpadIdType_Handheld) & HidNpadStyleTag_NpadHandheld ? &g_handles[0] : nullptr;
}

const HidSixAxisSensorHandle* PlayerOne() {
  const u32 style = hidGetNpadStyleSet(HidNpadIdType_No1);
  if (style & HidNpadStyleTag_NpadFullKey) return &g_handles[1];
  if (style & HidNpadStyleTag_NpadJoyDual) return &g_handles[3];  // the right one of the pair
  return nullptr;
}

// The sensor of what is played with: the console in handheld mode, else the Pro Controller or the right Joy-Con.
const HidSixAxisSensorHandle* Current() {
  const bool docked = appletGetOperationMode() == AppletOperationMode_Console;
  const HidSixAxisSensorHandle* first = docked ? PlayerOne() : Handheld();
  return first ? first : docked ? Handheld() : PlayerOne();
}

// A slow turn is scaled down, not cut: a hand's shake fades out, a careful turn still moves the view.
float Soft(float rate, float steadiness) {
  const float r = std::fabs(rate);
  return r < steadiness ? rate * (r / steadiness) : rate;
}

}  // namespace

// The sensor's axes: x to the right, y away from the player, z out of the face; angular_velocity in turns a second,
// acceleration in g (lying face up: 0, 0, -1). The turn about the world's up axis, however the controller is tilted, is the
// turn about the direction the accelerometer reads; that direction points down, so a turn to the right reads positive.
// Looking up and down is the turn about x. HID keeps the last 16 samples (5 ms each): 80 ms, more than two frames at 30.
bool ReadSensor(const SensorSettings& settings, float& right, float& up) {
  StartSensor();
  const auto now = std::chrono::steady_clock::now();
  const float wall = std::chrono::duration<float>(now - g_last_read).count();
  g_last_read = now;
  const HidSixAxisSensorHandle* h = Current();
  if (!h) return false;
  if (h != g_sensor) {  // another controller: its own drift and its own gravity
    g_sensor = h;
    g_last_sample = 0;
    g_rest = 0;
    for (float& b : g_bias) b = 0;
  }
  HidSixAxisSensorState states[16];
  const size_t n = hidGetSixAxisSensorStates(*h, states, 16);
  std::sort(states, states + n, [](const HidSixAxisSensorState& l, const HidSixAxisSensorState& r) {
    return l.sampling_number < r.sampling_number;
  });
  bool first = g_last_sample == 0;
  int fresh = 0;
  for (size_t i = 0; i < n; ++i) fresh += states[i].sampling_number > g_last_sample;
  if (!fresh) return false;
  float yaw = 0, pitch = 0;  // degrees
  for (size_t i = 0; i < n; ++i) {
    const HidSixAxisSensorState& s = states[i];
    if (s.sampling_number <= g_last_sample) continue;
    g_last_sample = s.sampling_number;
    // the sample's own time (nanoseconds); the time since the last call shared out when that reads nonsense
    float dt = float(s.delta_time) * 1e-9f;
    if (!(dt > 0.0005f && dt < 0.05f)) dt = std::clamp(wall / float(fresh), 0.0f, 0.05f);
    float w[3] = {s.angular_velocity.x * 360.0f, s.angular_velocity.y * 360.0f, s.angular_velocity.z * 360.0f};
    const float a[3] = {s.acceleration.x, s.acceleration.y, s.acceleration.z};
    if (g_logged < 3) {
      ++g_logged;
      REXLOG_INFO("gyro: turn {:.1f} {:.1f} {:.1f} deg/s, gravity {:.2f} {:.2f} {:.2f} g, sample {:.2f} ms", w[0], w[1],
                  w[2], a[0], a[1], a[2], dt * 1000.0f);
    }
    const float len = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    // gravity steady: about one g, from the smoothed direction (a hand moving the controller tilts it)
    const float along = len > 0 ? (a[0] * g_up[0] + a[1] * g_up[1] + a[2] * g_up[2]) / len : 0;
    const bool steady = len > 0.95f && len < 1.05f && along > 0.999f;
    if (len > 0.5f && len < 1.5f) {
      const float k = first ? 1.0f : std::min(1.0f, dt / 0.3f);
      for (int j = 0; j < 3; ++j) g_up[j] += (a[j] / len - g_up[j]) * k;
      const float ul = std::sqrt(g_up[0] * g_up[0] + g_up[1] * g_up[1] + g_up[2] * g_up[2]);
      if (ul > 0.01f)
        for (float& u : g_up) u /= ul;
      first = false;
    }
    float raw = 0;
    for (int j = 0; j < 3; ++j) raw += (w[j] - g_bias[j]) * (w[j] - g_bias[j]);
    g_rest = steady && std::sqrt(raw) < kRestTurn ? g_rest + dt : 0;
    if (!settings.drift_fix) {
      for (float& b : g_bias) b = 0;
    } else if (g_rest > kRestTime) {
      const float k = std::min(1.0f, dt / kDriftTime);
      for (int j = 0; j < 3; ++j)
        g_bias[j] = std::clamp(g_bias[j] + (w[j] - g_bias[j]) * k, -kMaxDrift, kMaxDrift);
    }
    for (int j = 0; j < 3; ++j) w[j] -= g_bias[j];
    // turning: about the world's up axis. Leaning: about the level axis away from the player.
    const float turn = w[0] * g_up[0] + w[1] * g_up[1] + w[2] * g_up[2];
    const float fl = std::sqrt(g_up[1] * g_up[1] + g_up[2] * g_up[2]);
    const float lean = fl > 0.3f ? (w[1] * g_up[2] - w[2] * g_up[1]) / fl : 0;
    const float side = settings.turn_with == 1 ? lean : settings.turn_with == 2 ? turn + lean : turn;
    yaw += Soft(side, settings.steadiness) * dt;
    pitch += Soft(w[0], settings.steadiness) * dt;
  }
  if (wall <= 0 || wall > 0.25f || (yaw == 0 && pitch == 0)) return false;  // a pause: no turn piled up
  right = yaw;
  up = pitch;
  return true;
}

void StopSensor() {
  if (!g_started) return;
  for (const HidSixAxisSensorHandle& h : g_handles) hidStopSixAxisSensor(h);
  g_started = false;
  REXLOG_INFO("gyro: sensors off");
}

}  // namespace mpayne3::gyro

#endif  // REX_PLATFORM_SWITCH
