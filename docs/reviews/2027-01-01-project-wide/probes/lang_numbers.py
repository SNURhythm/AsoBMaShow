"""저장소 루트에서 실행한다. 실제 입력 분석 함수와 범위 갱신 코드를 임시 파일에서 검사한다."""
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory


def section(path, start, stop):
    text = Path(path).read_text()
    begin = text.index(start)
    return text[begin:text.index(stop, begin)]


menu = "src/scene/MainMenuScene.cpp"
filters = "src/ChartRecordFilters.h"
source = r"""
#include "i18n/Localization.h"
#include "BmsMetadataText.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
"""
source += section("src/scene/MusicPlayerScene.cpp", "std::string trimPlaylistName(", "bool sameTrackList(")
source += section(menu, "std::string trimAsciiWhitespace(", "void normalizeDifficultyFilterRange(")
source += "struct ChartRecordFilters { std::optional<double> bpmMin, bpmMax; };\nnamespace chart_record_filters {\n"
source += section(filters, "inline bool normalizeBpmRange(", "inline std::optional<size_t>")
source += """
}
struct MainMenuScene {
  ChartRecordFilters chartRecordFilters;
  std::string chartBpmMinText, chartBpmMaxText;
  void reloadChartList() {}
  void refreshChartFilterPanel() {}
  void setChartBpmMinFilter(const std::string &text);
  void setChartBpmMaxFilter(const std::string &text);
};
"""
source += section(menu, "void MainMenuScene::setChartBpmMinFilter(", "void MainMenuScene::setChartDifficultyMinFilter(")
source += r"""
int main() {
  for (auto input : {"1.5h", "1,5h", "1h,30m", "1..5h", "0.0000001s", "0s", "1시간"}) {
    std::string error;
    auto duration = parseSleepTimerDurationMicros(input, error);
    std::cout << input << ' ' << (duration ? std::to_string(*duration) + "μs" : error) << '\n';
  }
  for (auto input : {"150", "１５０", "150.5", "150,5", "0x80"}) {
    MainMenuScene screen;
    screen.setChartBpmMinFilter(input);
    auto value = screen.chartRecordFilters.bpmMin;
    std::cout << "입력 [" << screen.chartBpmMinText << "] 적용 "
              << (value ? std::to_string(*value) : "없음") << '\n';
  }
  for (auto name : {" ", "　", " ", "　곡　", "곡"}) {
    const auto label = trimPlaylistName(name);
    const auto stored = asobmshow::bms_metadata::trimCopy(label);
    std::cout << "이름 [" << name << "] 화면·저장 전 바이트 " << label.size() << ' ' << stored.size() << '\n';
  }
  MainMenuScene stepwise;
  stepwise.setChartBpmMinFilter("120");
  for (auto digit : {"1", "8", "0"}) {
    stepwise.setChartBpmMaxFilter(stepwise.chartBpmMaxText + digit);
    std::cout << digit << " 입력 뒤 " << stepwise.chartBpmMinText << " ~ " << stepwise.chartBpmMaxText << '\n';
  }
  MainMenuScene once;
  once.setChartBpmMinFilter("120");
  once.setChartBpmMaxFilter("180");
  std::cout << "한 번에 입력 " << once.chartBpmMinText << " ~ " << once.chartBpmMaxText << '\n';
  std::cout << i18n::format("music_player.playlist.track_count", {{"count", "1"}}) << '\n';
  std::cout << i18n::format("music_player.queue.track_count", {{"count", "1"}}) << '\n';
  std::cout << i18n::format("music_player.playlist_group.summary", {{"name", "A"}, {"lists", "1"}, {"tracks", "1"}}) << '\n';
}
"""
with TemporaryDirectory(prefix="asobmashow-lang-") as folder:
    path = Path(folder)
    (path / "input.cpp").write_text(source)
    program = path / "input"
    run(["clang++", "-std=c++20", "-Isrc", path / "input.cpp",
         "src/i18n/Localization.cpp", "-o", program], check=True)
    run([program], cwd=folder, check=True)
