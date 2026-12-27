// MPayne3-nx (2026-12-26): the game's own rows of the game menu (A+B+X+Y+L+R on the Switch, F8 on the PC). The menu has one
// slot for them (game_menu.h, SetGameMenuRows): gyro aiming's (mpayne3_gyro.cpp, the Switch only) and the cutscenes'
// (mpayne3_cutscene_skip.cpp), in the disc's six languages.
#include <rex/platform.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "game_menu.h"
#include "game_menu_text.h"
#include "mpayne3_gyro.h"

namespace mpayne3 {
namespace {

using Setting = blur::GameMenuDialog::Setting;

struct Text {
  const char* label;
  const char* help;
};
const Text kEnglish = {
    "Skip cutscenes",
    "Cutscenes skip themselves as soon as the game allows it. Between two chapters, the movie plays until the next one has "
    "loaded. Many scenes within a chapter can never be skipped. Off: A skips the others."};
const Text kFrench = {
    "Passer les cinématiques",
    "Les cinématiques se passent d'elles-mêmes dès que le jeu le permet. Entre deux chapitres, le film continue jusqu'à la "
    "fin du chargement. Beaucoup de scènes dans un chapitre ne peuvent jamais être passées. Sans cette option : A passe les "
    "autres."};
const Text kGerman = {
    "Zwischensequenzen überspringen",
    "Zwischensequenzen werden übersprungen, sobald das Spiel es erlaubt. Zwischen zwei Kapiteln läuft der Film, bis das "
    "nächste geladen ist. Viele Szenen innerhalb eines Kapitels lassen sich nie überspringen. Ohne diese Option: die anderen "
    "mit A."};
const Text kItalian = {
    "Salta i filmati",
    "I filmati si saltano da soli appena il gioco lo permette. Tra due capitoli il filmato continua finché il successivo non è "
    "caricato. Molte scene dentro un capitolo non si possono mai saltare. Senza questa opzione: le altre con A."};
const Text kSpanish = {
    "Saltar las escenas",
    "Las escenas se saltan solas en cuanto el juego lo permite. Entre dos capítulos, la película sigue hasta que el siguiente "
    "ha cargado. Muchas escenas dentro de un capítulo no se pueden saltar nunca. Sin esta opción: las demás con A."};
const Text kRussian = {
    "Пропуск роликов",
    "Ролики пропускаются сами, как только игра это позволяет. Между главами ролик идёт, пока не загрузится следующая. "
    "Многие сцены внутри глав пропустить нельзя никогда. Без этой опции: остальные кнопкой A."};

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

void Rows(std::vector<Setting>& rows, int language, const std::string&) {
#if REX_PLATFORM_SWITCH
  gyro::MenuRows(rows, language);
#endif
  const Text& t = TextOf(language);
  Setting s;
  s.label = t.label;
  s.key = "mpayne3_skip_cutscenes";
  s.help = t.help;
  s.always_in_file = true;  // a line of the player's file (app/mpayne3_switch.toml)
  s.choices = {{blur::GameMenuText(blur::C_OFF), "false", "false"}, {blur::GameMenuText(blur::C_ON), "true", "true"}};
  s.default_choice = 0;
  // under the gyro's rows, or under Rumble without them
  auto at = std::find_if(rows.begin(), rows.end(), [](const Setting& r) { return r.key == "mpayne3_gyro_steadiness"; });
  if (at == rows.end())
    at = std::find_if(rows.begin(), rows.end(), [](const Setting& r) { return r.key == "input_rumble"; });
  if (at != rows.end()) ++at;
  rows.insert(at, std::move(s));
}

// Before the menu is first drawn (SetGameMenuRows only keeps the pointer).
[[maybe_unused]] const bool g_rows_set = (blur::SetGameMenuRows(&Rows), true);

}  // namespace
}  // namespace mpayne3
