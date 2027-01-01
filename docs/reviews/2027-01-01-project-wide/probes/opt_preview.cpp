#include "scene/SettingsPreviewChart.h"
#include "bms_parser.hpp"
#include <iostream>
#include "scene/play/PlayfieldVisualState.h"

int main() {
  using namespace settings_scene;
  for (int mode : kPreviewKeyModes) {
    const auto chart = makePreviewChart(mode);
    int invisible = 0;
    for (const auto *measure : chart->Measures)
      for (const auto *timeline : measure->TimeLines)
        for (const auto *note : timeline->InvisibleNotes)
          invisible += note != nullptr;
    std::cout << "mode=" << mode << " notes=" << chart->Meta.TotalNotes
              << " invisible=" << invisible << '\n';
  }
  const auto dense = makeCalibrationChart(
      48, {.pattern = CalibrationPattern::Denim, .subdivision = 32});
  const auto model = buildPlayfieldChartVisualModel(*dense, 0);
  std::cout << "denim 48K 32=" << dense->Meta.TotalNotes
            << " visualNotes=" << model.notes.size()
            << " stateSize=" << sizeof(NotePresentationState)
            << " bytes=" << model.notes.size() * sizeof(NotePresentationState) << '\n';
}
