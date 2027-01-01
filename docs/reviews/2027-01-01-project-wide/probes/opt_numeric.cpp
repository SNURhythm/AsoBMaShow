#include "AppSettingsStore.h"
#include <fstream>
#include <iostream>

int main() {
  for (int value : {0, 1, 2, 257, -255}) {
    std::ofstream("mode.json")
        << R"({"schemaVersion":8,"selectedPlaybackMode":)" << value
        << R"(,"musicPlayerPlaybackMode":)" << value << '}';
    const auto loaded = AppSettingsStore::Load("mode.json");
    std::cout << "input=" << value
              << " gameplay=" << int(loaded.settings.selectedPlaybackMode)
              << " player=" << int(loaded.settings.musicPlayerPlaybackMode)
              << " diagnostics=" << loaded.diagnostics.size() << '\n';
  }
}
