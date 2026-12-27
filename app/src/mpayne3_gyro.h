// MPayne3-nx (2026-12-26): gyro aiming (mpayne3_gyro.cpp: the view; mpayne3_gyro_sensor.cpp: the Switch's sensors).
#pragma once

#include <vector>

#include "game_menu.h"

namespace mpayne3::gyro {

// What the sensor's samples are turned into; read from the keys once a frame.
struct SensorSettings {
  float steadiness = 1.0f;  // degrees a second: slower turns are scaled down (0: none)
  bool drift_fix = true;    // the sensor's drift, learnt while the controller lies still, is taken off
  int turn_with = 0;        // what turns the view left and right: 0 turning, 1 leaning, 2 both
};

// Switch only. The turn since the last call in degrees, right and up positive; false: none (no sensor, no new sample, or
// more than a quarter of a second since the last call: a menu, a loading screen). Starts the sensors at the first call.
bool ReadSensor(const SensorSettings& settings, float& right, float& up);
// The sensors off (the option was turned off).
void StopSensor();
// Switch only. The gyro's rows of the game menu, under Rumble (mpayne3_menu_rows.cpp).
void MenuRows(std::vector<blur::GameMenuDialog::Setting>& rows, int language);

}  // namespace mpayne3::gyro
