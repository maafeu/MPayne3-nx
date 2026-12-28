// MPayne3-nx (2026-12-26, the user: "Can we look at the gyro for this game as well?"): gyro aiming. Turning the controller
// turns the view. Off by default (mpayne3_gyro = 0): nothing is read and nothing is written.
//
// THE GAME (docs/MPayne3-notes.md, "Gyro aiming")
//   Every gameplay camera has a "look" object (the follow camera's at +324, an aim camera's at +336). sub_828068F8 updates
//   it once a frame from the right stick: +28 the frame's turn to the left and +32 its turn up, in radians. The cameras
//   add these to their heading and pitch: the walking camera as they are (sub_82A78E98), the aim cameras times the
//   zoom (sub_82802DA8, sub_82A8AE90). The stick itself is cut to 8 bits and goes through a dead zone and a curve, so a
//   gyro sent through it would be coarse; its turn is added to +28 and +32 instead (tools/mp3_patch_gyro.py puts the two
//   calls into sub_828068F8).
//   The game eases both values from frame to frame (new = old + (stick - old) * k), so what was added here is taken out
//   again before the next update: Before() puts the game's own values back. A camera change copies one look object's
//   values into another (sub_828050F8), so the values are recognised by what was written, not by where.
//   The turn is the controller's own, in real time: bullet time does not slow it, and the zoom scales it as the stick's.
//   The game's own hold (2026-12-27, the user: no gyro "when character stands still and has gun out"): while Max stands
//   with his gun out, sub_82801468 keeps the view on the point he aims at, from 0.2 s after the right stick was used
//   last; the turn added here was thrown away each frame. A turn of the gyro's starts that timer again, as the stick's.
//
// THE MENU
//   The game menu (A+B+X+Y+L+R) has the rows on the Switch, in the disc's six languages.
#include "mpayne3_gyro.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/platform.h>
#include <rex/ui/imgui_dialog.h>  // GameInputBlocked: the game menu is open

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "game_menu.h"
#include "game_menu_text.h"

REXCVAR_DEFINE_INT32(mpayne3_gyro, 0, "Input",
                     "Gyro aiming (the Switch): turning the controller turns the view. 0 off (the default), 1 while "
                     "aiming, 2 always")
    .range(0, 2);
REXCVAR_DEFINE_INT32(mpayne3_gyro_sensitivity, 150, "Input",
                     "Gyro aiming: how far the view turns for the controller's own turn, in percent (100: the same "
                     "angle; a zoomed aim turns less, as with the stick)")
    .range(10, 1000);
REXCVAR_DEFINE_INT32(mpayne3_gyro_vertical, 100, "Input",
                     "Gyro aiming: the look up and down's share of the sensitivity, in percent")
    .range(0, 300);
REXCVAR_DEFINE_BOOL(mpayne3_gyro_invert_x, false, "Input", "Gyro aiming: left and right swapped");
REXCVAR_DEFINE_BOOL(mpayne3_gyro_invert_y, false, "Input", "Gyro aiming: up and down swapped");
REXCVAR_DEFINE_INT32(mpayne3_gyro_turn_with, 0, "Input",
                     "Gyro aiming: what turns the view left and right: 0 turning the controller, 1 leaning it to the "
                     "side, 2 both")
    .range(0, 2);
REXCVAR_DEFINE_INT32(mpayne3_gyro_steadiness, 10, "Input",
                     "Gyro aiming: turns slower than this, in tenths of a degree a second, are scaled down, so a hand's "
                     "shake fades out. 0: none")
    .range(0, 100);
REXCVAR_DEFINE_BOOL(mpayne3_gyro_drift_fix, true, "Input",
                    "Gyro aiming: the sensor's own drift, learnt while the controller lies still, is taken off");
REXCVAR_DEFINE_STRING(mpayne3_gyro_test, "", "MPayne3",
                      "Test runs only: a made-up turn in place of the sensor's, \"right,up\" in degrees a second: 4 s of "
                      "it, 4 s of nothing, 4 s back, 4 s of nothing, over and over; the log says how far the view went "
                      "in each. Empty = off")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mpayne3::gyro {
namespace {

constexpr float kDegrees = 57.29578f;
constexpr uint32_t kDirector = 0x832EF300;      // the gameplay camera director; +288 the active camera
constexpr uint32_t kFrameCount = 0x831D8A30;    // the game timer's frame count
constexpr uint32_t kHoldTimer = 0x8351AAF8;     // sub_82801468's: +0 its start, +4 its length (ms), +8 running (a byte)
constexpr uint32_t kHoldTime = 0x831D8A40;      // the clock it runs on
constexpr uint32_t kHoldLength = 0x8310F40C;    // 200 ms
// The controls (CControl): 12 bytes each from +3104, the value (0 to 255) at +2. AIM is number 6 of the game's
// list (0x830EDD40), so this follows the game's own controller layout. The camera cannot tell: Max Payne 3 walks with its aim
// camera (camThirdPersonAimMaxPayne) too.
constexpr uint32_t kAimControl = 3104 + 6 * 12 + 2;

uint32_t Load32(const uint8_t* base, uint32_t va) {
  uint32_t v;
  std::memcpy(&v, base + va, 4);
  return __builtin_bswap32(v);
}
void Store32(uint8_t* base, uint32_t va, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + va, &v, 4);
}
float AsFloat(uint32_t v) {
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
uint32_t AsBits(float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  return v;
}

// All of this is the game's update thread's alone (the menu only sets the keys).

// What was written into look objects last, and the game's own values under it.
struct Mark {
  uint32_t heading = 0, pitch = 0;            // as written
  uint32_t own_heading = 0, own_pitch = 0;    // the game's
};
constexpr int kMarks = 8;
Mark g_marks[kMarks];
int g_marked = 0;  // written in all; the last kMarks are kept

// This frame's turn, radians, left and up positive, as the game's values are.
uint32_t g_frame = 0;
float g_left = 0, g_up = 0;
float g_sensor_right = 0, g_sensor_up = 0;  // the same as the sensor read it, degrees
bool g_was_on = false;

// ---- The made-up turn (mpayne3_gyro_test) ----

struct Test {
  bool on = false;
  float right = 0, up = 0;  // degrees a second
};
const Test& TestTurn() {
  static const Test test = [] {
    Test t;
    const std::string text = REXCVAR_GET(mpayne3_gyro_test);
    t.on = std::sscanf(text.c_str(), "%f,%f", &t.right, &t.up) == 2;
    if (t.on)
      REXLOG_INFO("gyro: a made-up turn, {} deg/s right and {} up (test runs only: mpayne3_gyro_test)", t.right, t.up);
    return t;
  }();
  return test;
}

using Clock = std::chrono::steady_clock;
constexpr float kPhase = 4.0f;  // seconds
int g_phase = 0;                // 0 the turn, 1 nothing, 2 back, 3 nothing
float g_phase_time = 0;
float g_fed_left = 0, g_fed_up = 0;        // what the view was given in this phase, degrees, before the zoom
float g_view_left = 0, g_view_up = 0;      // how far it went
float g_last_heading = 0, g_last_pitch = 0;
bool g_have_view = false;
int g_phase_frames = 0, g_phase_aim = 0;

float Wrap(float a) { return a > 180.0f ? a - 360.0f : a < -180.0f ? a + 360.0f : a; }

// The active camera's heading (left positive) and pitch in degrees, from its frame's front axis (+48, as sub_824EAC18).
bool View(const uint8_t* base, float& heading, float& pitch) {
  const uint32_t camera = Load32(base, kDirector + 288);
  if (!camera) return false;
  const float x = AsFloat(Load32(base, camera + 48)), y = AsFloat(Load32(base, camera + 52)),
              z = AsFloat(Load32(base, camera + 56));
  if (!(std::isfinite(x) && std::isfinite(y) && std::isfinite(z))) return false;
  heading = std::atan2(-x, y) * kDegrees;
  pitch = std::asin(std::clamp(z, -1.0f, 1.0f)) * kDegrees;
  return true;
}

bool ReadTest(const uint8_t* base, float& right, float& up) {
  static Clock::time_point last;
  const Clock::time_point now = Clock::now();
  const float dt = std::chrono::duration<float>(now - last).count();
  last = now;
  float heading = 0, pitch = 0;
  const bool view = View(base, heading, pitch);
  if (dt > 0.25f || !view) {  // a menu, a loading screen: the phase from its start
    g_phase_time = g_fed_left = g_fed_up = g_view_left = g_view_up = 0;
    g_phase_frames = g_phase_aim = 0;
    g_have_view = false;
    return false;
  }
  if (g_have_view) {
    g_view_left += Wrap(heading - g_last_heading);
    g_view_up += pitch - g_last_pitch;
  }
  g_last_heading = heading;
  g_last_pitch = pitch;
  g_have_view = true;
  ++g_phase_frames;
  g_phase_time += dt;
  if (g_phase_time >= kPhase) {
    REXLOG_INFO("gyro test: phase {} {:.1f} s, {} frames ({} aiming): given left {:+.1f} up {:+.1f} deg, the view went left "
                "{:+.1f} up {:+.1f} (now heading {:.1f} pitch {:.1f})",
                g_phase, g_phase_time, g_phase_frames, g_phase_aim, g_fed_left, g_fed_up, g_view_left, g_view_up, heading,
                pitch);
    g_phase = (g_phase + 1) % 4;
    g_phase_time = g_fed_left = g_fed_up = g_view_left = g_view_up = 0;
    g_phase_frames = g_phase_aim = 0;
  }
  if (g_phase & 1) return false;
  const float way = g_phase == 0 ? 1.0f : -1.0f;
  right = TestTurn().right * dt * way;
  up = TestTurn().up * dt * way;
  return true;
}

// ---- The log: the gyro at work. One line for each two seconds in which it turned the view by a few degrees ----

constexpr int kMaxReports = 40;
int g_reports = 0;
Clock::time_point g_report_start;
bool g_report_open = false;
float g_report[4] = {};

void Report(bool aiming) {
  if (g_reports >= kMaxReports) return;
  const Clock::time_point now = Clock::now();
  if (!g_report_open) {
    g_report_open = true;
    g_report_start = now;
    std::fill(std::begin(g_report), std::end(g_report), 0.0f);
  }
  g_report[0] += g_sensor_right;
  g_report[1] += g_sensor_up;
  g_report[2] -= g_left * kDegrees;
  g_report[3] += g_up * kDegrees;
  const float seconds = std::chrono::duration<float>(now - g_report_start).count();
  if (seconds < 2.0f) return;
  g_report_open = false;
  if (std::fabs(g_report[0]) < 5.0f && std::fabs(g_report[1]) < 5.0f) return;  // held still
  ++g_reports;
  REXLOG_INFO("gyro: {:.1f} s: the controller right {:+.0f} up {:+.0f} deg -> the view right {:+.0f} up {:+.0f} ({}){}",
              seconds, g_report[0], g_report[1], g_report[2], g_report[3], aiming ? "aiming" : "walking",
              g_reports == kMaxReports ? "; the last such line of this run" : "");
}

// The frame's turn, read once however many cameras are updated in it.
void NewFrame(const uint8_t* base) {
  g_left = g_up = g_sensor_right = g_sensor_up = 0;
  float right = 0, up = 0;
  bool turned = false;
  if (TestTurn().on) {
    turned = ReadTest(base, right, up);
  } else {
#if REX_PLATFORM_SWITCH
    SensorSettings settings;
    settings.steadiness = float(REXCVAR_GET(mpayne3_gyro_steadiness)) * 0.1f;
    settings.drift_fix = REXCVAR_GET(mpayne3_gyro_drift_fix);
    settings.turn_with = REXCVAR_GET(mpayne3_gyro_turn_with);
    turned = ReadSensor(settings, right, up);
#endif
  }
  if (!turned || !std::isfinite(right) || !std::isfinite(up) || rex::ui::GameInputBlocked()) return;
  g_sensor_right = right;
  g_sensor_up = up;
  const float k = float(REXCVAR_GET(mpayne3_gyro_sensitivity)) * 0.01f / kDegrees;
  g_left = (REXCVAR_GET(mpayne3_gyro_invert_x) ? right : -right) * k;
  g_up = (REXCVAR_GET(mpayne3_gyro_invert_y) ? -up : up) * k * float(REXCVAR_GET(mpayne3_gyro_vertical)) * 0.01f;
}

}  // namespace

// At the start of sub_828068F8(look, zoom): the game's own turn back in place of the one with the gyro's added.
void Before(uint8_t* base, uint32_t look) {
  if (g_marked == 0) return;
  const uint32_t heading = Load32(base, look + 28), pitch = Load32(base, look + 32);
  for (int i = 1; i <= std::min(g_marked, kMarks); ++i) {  // the newest first
    const Mark& m = g_marks[(g_marked - i) % kMarks];
    if (m.heading != heading || m.pitch != pitch) continue;
    Store32(base, look + 28, m.own_heading);
    Store32(base, look + 32, m.own_pitch);
    return;
  }
}

// At its end. control: the player's controls (sub_824E0760), 0 while the game has taken them.
void After(uint8_t* base, uint32_t look, uint32_t control) {
  const int mode = REXCVAR_GET(mpayne3_gyro);
  if (mode == 0) {
    if (g_was_on) {
      g_was_on = false;
#if REX_PLATFORM_SWITCH
      StopSensor();
#endif
      REXLOG_INFO("gyro: off");
    }
    return;
  }
  if (!g_was_on) {
    g_was_on = true;
    REXLOG_INFO("gyro: on, {}, sensitivity {} %, up and down {} %, invert x {} y {}, turn with {}, steadiness {}, drift fix {}",
                mode == 1 ? "while aiming" : "always", REXCVAR_GET(mpayne3_gyro_sensitivity),
                REXCVAR_GET(mpayne3_gyro_vertical), REXCVAR_GET(mpayne3_gyro_invert_x),
                REXCVAR_GET(mpayne3_gyro_invert_y), REXCVAR_GET(mpayne3_gyro_turn_with),
                REXCVAR_GET(mpayne3_gyro_steadiness), REXCVAR_GET(mpayne3_gyro_drift_fix));
  }
  // Read in every frame, so that a turn made while it does not count is not kept for later.
  const uint32_t frame = Load32(base, kFrameCount);
  if (frame != g_frame) {
    g_frame = frame;
    NewFrame(base);
  }
  // No controls (a cutscene, dead), or the game leaves the stick out this frame (sub_82805C78's two flags).
  if (!control || ((base[look + 61] | base[look + 62]) & 0x20)) return;
  const bool aiming = base[control + kAimControl] > 127;
  if (TestTurn().on && aiming) ++g_phase_aim;
  if ((mode == 1 && !aiming) || (g_left == 0 && g_up == 0)) return;
  Mark m;
  m.own_heading = Load32(base, look + 28);
  m.own_pitch = Load32(base, look + 32);
  m.heading = AsBits(AsFloat(m.own_heading) + g_left);
  m.pitch = AsBits(AsFloat(m.own_pitch) + g_up);
  Store32(base, look + 28, m.heading);
  Store32(base, look + 32, m.pitch);
  g_marks[g_marked % kMarks] = m;
  if (++g_marked == 2 * kMarks) g_marked = kMarks;
  // The view is being turned: the game's hold on the aimed point waits, as sub_82801468 does it for the right stick.
  Store32(base, kHoldTimer, Load32(base, kHoldTime));
  Store32(base, kHoldTimer + 4, Load32(base, kHoldLength));
  base[kHoldTimer + 8] = 1;
  g_fed_left += g_left * kDegrees;
  g_fed_up += g_up * kDegrees;
  if (!TestTurn().on) Report(aiming);
}

#if REX_PLATFORM_SWITCH
// ---- The game menu's rows (mpayne3_menu_rows.cpp puts them in) ----
namespace {

struct Text {
  const char* gyro;
  const char* gyro_help;
  const char* aiming;
  const char* always;
  const char* sensitivity;
  const char* sensitivity_help;
  const char* vertical;
  const char* vertical_help;
  const char* invert_x;
  const char* invert_x_help;
  const char* invert_y;
  const char* invert_y_help;
  const char* turn_with;
  const char* turn_with_help;
  const char* turning;
  const char* leaning;
  const char* both;
  const char* steadiness;
  const char* steadiness_help;
};

const Text kEnglish = {
    "Gyro aiming",
    "Turning the controller turns the view, together with the right stick. While aiming: only with a weapon raised. In "
    "handheld mode, turn the console itself.",
    "While aiming", "Always",
    "Gyro sensitivity", "How far the view turns for the controller's own turn. 1.0: the same angle. A zoomed aim turns less.",
    "Gyro up and down", "How much of the sensitivity looking up and down gets.",
    "Invert gyro left/right", "Turning the controller left turns the view right.",
    "Invert gyro up/down", "Tilting the controller up turns the view down.",
    "Gyro turns with", "What turns the view left and right: turning the controller, leaning it to the side, or both.",
    "Turning", "Leaning", "Both",
    "Gyro steadiness", "Fades out a hand's slight shake. Higher is steadier, but very slow aiming moves less."};
const Text kFrench = {
    "Visée gyroscopique",
    "Tourner la manette fait tourner la vue, en plus du stick droit. En visant : seulement arme levée. En mode portable, "
    "tournez la console elle-même.",
    "En visant", "Toujours",
    "Sensibilité du gyroscope",
    "De combien la vue tourne quand la manette tourne. 1.0 : le même angle. Une visée zoomée tourne moins.",
    "Gyroscope haut et bas", "La part de la sensibilité pour regarder en haut et en bas.",
    "Inverser gyro gauche/droite", "Tourner la manette à gauche fait tourner la vue à droite.",
    "Inverser gyro haut/bas", "Incliner la manette vers le haut fait baisser la vue.",
    "Le gyroscope tourne avec",
    "Ce qui tourne la vue à gauche et à droite : tourner la manette, la pencher sur le côté, ou les deux.",
    "Rotation", "Inclinaison", "Les deux",
    "Stabilité du gyroscope",
    "Atténue le léger tremblement de la main. Plus haut est plus stable, mais une visée très lente bouge moins."};
const Text kGerman = {
    "Gyro-Zielen",
    "Drehen des Controllers dreht die Sicht, zusätzlich zum rechten Stick. Beim Zielen: nur mit erhobener Waffe. Im "
    "Handheld-Modus die Konsole selbst drehen.",
    "Beim Zielen", "Immer",
    "Gyro-Empfindlichkeit",
    "Wie weit sich die Sicht dreht, wenn sich der Controller dreht. 1.0: derselbe Winkel. Mit Zoom weniger.",
    "Gyro hoch und runter", "Der Anteil der Empfindlichkeit für den Blick nach oben und unten.",
    "Gyro links/rechts umkehren", "Den Controller nach links drehen dreht die Sicht nach rechts.",
    "Gyro hoch/runter umkehren", "Den Controller nach oben neigen senkt die Sicht.",
    "Gyro dreht mit", "Was die Sicht nach links und rechts dreht: den Controller drehen, zur Seite neigen oder beides.",
    "Drehen", "Neigen", "Beides",
    "Gyro-Ruhe", "Dämpft das leichte Zittern der Hand. Höher ist ruhiger, aber sehr langsames Zielen bewegt weniger."};
const Text kItalian = {
    "Mira con giroscopio",
    "Ruotare il controller ruota la visuale, insieme alla levetta destra. Mentre miri: solo con l'arma alzata. In "
    "modalità portatile, ruota la console stessa.",
    "Mentre miri", "Sempre",
    "Sensibilità giroscopio",
    "Quanto ruota la visuale quando ruota il controller. 1.0: lo stesso angolo. Con lo zoom ruota meno.",
    "Giroscopio su e giù", "La parte della sensibilità per guardare in alto e in basso.",
    "Inverti giroscopio sin./des.", "Ruotare il controller a sinistra ruota la visuale a destra.",
    "Inverti giroscopio su/giù", "Inclinare il controller verso l'alto abbassa la visuale.",
    "Il giroscopio ruota con",
    "Cosa ruota la visuale a sinistra e a destra: ruotare il controller, inclinarlo di lato o entrambi.",
    "Rotazione", "Inclinazione", "Entrambi",
    "Stabilità giroscopio",
    "Attenua il leggero tremolio della mano. Più alto è più stabile, ma la mira molto lenta si muove meno."};
const Text kSpanish = {
    "Apuntar con giroscopio",
    "Girar el mando gira la vista, junto con el stick derecho. Al apuntar: solo con el arma levantada. En modo portátil, "
    "gira la propia consola.",
    "Al apuntar", "Siempre",
    "Sensibilidad del giroscopio",
    "Cuánto gira la vista cuando gira el mando. 1.0: el mismo ángulo. Con zoom gira menos.",
    "Giroscopio arriba y abajo", "La parte de la sensibilidad para mirar arriba y abajo.",
    "Invertir giro izq./der.", "Girar el mando a la izquierda gira la vista a la derecha.",
    "Invertir giro arriba/abajo", "Inclinar el mando hacia arriba baja la vista.",
    "El giroscopio gira con",
    "Qué gira la vista a izquierda y derecha: girar el mando, inclinarlo hacia un lado o ambos.",
    "Giro", "Inclinación", "Ambos",
    "Estabilidad del giroscopio",
    "Atenúa el leve temblor de la mano. Más alto es más estable, pero apuntar muy despacio mueve menos."};
const Text kRussian = {
    "Прицел гироскопом",
    "Поворот контроллера поворачивает камеру вместе с правым стиком. При прицеливании: только с поднятым оружием. В "
    "портативном режиме поворачивайте саму консоль.",
    "При прицеливании", "Всегда",
    "Чувствительность гироскопа",
    "Насколько поворачивается камера при повороте контроллера. 1.0: на тот же угол. С приближением меньше.",
    "Гироскоп вверх и вниз", "Доля чувствительности для взгляда вверх и вниз.",
    "Инверсия влево/вправо", "Поворот контроллера влево поворачивает камеру вправо.",
    "Инверсия вверх/вниз", "Наклон контроллера вверх опускает камеру.",
    "Гироскоп поворачивает", "Что поворачивает камеру влево и вправо: поворот контроллера, наклон вбок или оба.",
    "Поворот", "Наклон", "Оба",
    "Устойчивость гироскопа",
    "Сглаживает лёгкое дрожание руки. Больше: устойчивее, но очень медленный прицел движется слабее."};

// The menu's language rows (game_menu_text.h): the disc's own six; the others never show (the disc lacks them).
const Text& TextOf(int row) {
  switch (row) {
    case 1: return kFrench;
    case 2: return kGerman;
    case 3: return kItalian;
    case 4: return kSpanish;
    case 6: return kRussian;
    default: return kEnglish;
  }
}

}  // namespace

void MenuRows(std::vector<blur::GameMenuDialog::Setting>& rows, int language) {
  using Setting = blur::GameMenuDialog::Setting;
  using Choice = blur::GameMenuDialog::Choice;
  const Text& t = TextOf(language);
  const std::string on = blur::GameMenuText(blur::C_ON), off = blur::GameMenuText(blur::C_OFF);
  std::vector<Setting> mine;
  const auto add = [&](const char* label, const char* key, const char* help, std::vector<Choice> choices, int def) {
    Setting s;
    s.label = label;
    s.key = key;
    s.help = help;
    s.always_in_file = false;
    s.choices = std::move(choices);
    s.default_choice = def;
    mine.push_back(std::move(s));
  };
  const auto tenths = [](int v) { return std::to_string(v / 10) + "." + std::to_string(v % 10); };
  const std::vector<Choice> off_on = {{off, "false", "false"}, {on, "true", "true"}};
  add(t.gyro, "mpayne3_gyro", t.gyro_help, {{off, "0", "0"}, {t.aiming, "1", "1"}, {t.always, "2", "2"}}, 0);
  mine.back().always_in_file = true;  // a line of the player's file (app/mpayne3_switch.toml)
  {
    std::vector<Choice> c;
    for (int v = 25; v <= 500; v += v < 300 ? 25 : 50) {
      const std::string n = std::to_string(v);
      c.push_back({std::to_string(v / 100) + "." + (v % 100 < 10 ? "0" : "") + std::to_string(v % 100), n, n});
    }
    add(t.sensitivity, "mpayne3_gyro_sensitivity", t.sensitivity_help, std::move(c), 5);  // 1.50
  }
  {
    std::vector<Choice> c;
    for (int v = 0; v <= 200; v += 10) c.push_back({std::to_string(v) + " %", std::to_string(v), std::to_string(v)});
    add(t.vertical, "mpayne3_gyro_vertical", t.vertical_help, std::move(c), 10);  // 100 %
  }
  add(t.invert_x, "mpayne3_gyro_invert_x", t.invert_x_help, off_on, 0);
  add(t.invert_y, "mpayne3_gyro_invert_y", t.invert_y_help, off_on, 0);
  add(t.turn_with, "mpayne3_gyro_turn_with", t.turn_with_help,
      {{t.turning, "0", "0"}, {t.leaning, "1", "1"}, {t.both, "2", "2"}}, 0);
  {
    std::vector<Choice> c;
    for (int v = 0; v <= 50; v += 5) c.push_back({v ? tenths(v) : off, std::to_string(v), std::to_string(v)});
    add(t.steadiness, "mpayne3_gyro_steadiness", t.steadiness_help, std::move(c), 2);  // 1.0
  }
  auto at = std::find_if(rows.begin(), rows.end(), [](const Setting& s) { return s.key == "input_rumble"; });
  if (at != rows.end()) ++at;  // under Rumble
  rows.insert(at, std::make_move_iterator(mine.begin()), std::make_move_iterator(mine.end()));
}
#endif  // REX_PLATFORM_SWITCH

}  // namespace mpayne3::gyro
