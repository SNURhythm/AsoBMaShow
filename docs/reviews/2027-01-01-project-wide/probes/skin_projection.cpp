#include "scene/GameplaySkinSettingsPresentation.h"
#include <algorithm>
#include <chrono>
#include <iostream>

using namespace skin;
using Clock = std::chrono::steady_clock;
int main() {
  GameplaySkinSettingsSnapshot s{.state=GameplaySkinSettingsState::Ready};
  s.cachedPresentationKey="v3";
  for (int size : {10,100,500}) {
    while (s.entries.size() < size) {
      const auto name = "Pack" + std::to_string(s.entries.size());
      GameplaySkinEntryRow row{
          .entry = {{name, name}, "play.luaskin", name+"/play.luaskin"},
          .metadata = {.displayName=name, .skinType=0, .authoredWidth=1280, .authoredHeight=720},
          .revisionDigest=std::string(64,'a'), .configurationDigest=std::string(64,'b'),
          .validation=SkinValidationDisposition::SelectableGameplay};
      for (int n=0;n<16;++n) {
        row.metadata.options.push_back({.name="Option "+std::to_string(n),
            .choices={{"Standard",0},{"Alternate",1},{"Random",-1}}});
      }
      s.entries.push_back(std::move(row));
    }
    const auto prior = gameplaySkinSettingsLayoutKey(s);
    std::size_t total=0;
    double ms[21];
    for (double &sample : ms) {
      auto start = Clock::now();
      auto current = gameplaySkinSettingsLayoutKey(s);
      if (prior != current) return 1;
      total+=current.size();
      sample=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    }
    std::ranges::sort(ms);
    std::cout << "rows=" << size << " bytes/update=" << total / 21 << " median_ms=" << ms[10] << '\n';
  }
  for (int size : {32,128,256}) {
    SkinEntryMetadataSnapshot m;
    for (int i=0;i<size;++i) {
      auto label="Choice-"+std::to_string(i);
      m.options.push_back({.category=label,.name=label});
      if (i%16==0) m.categories.push_back({.name="Group "+std::to_string(i/16)});
      m.categories.back().items.push_back(label);
    }
    double ms[21];
    for (double &sample : ms) {
      auto start=Clock::now();
      auto rows=gameplaySkinSettingsCatalogItems(m);
      if (rows.size()!=size+2*size/16) return 2;
      sample=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    }
    std::ranges::sort(ms);
    std::cout << "options=" << size << " median_ms=" << ms[10] << '\n';
  }
}
