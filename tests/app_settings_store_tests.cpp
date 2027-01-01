#include "../src/AppSettingsStore.h"
#include "../src/AssistOptionUtils.h"
#include "../src/settings/AppearanceSections.h"
#include "../src/settings/BackgroundSelection.h"
#include "../src/settings/ScratchlessTables.h"
#include "../src/scene/SettingsSearch.h"
#include "../src/i18n/Localization.h"
#include "../src/ScratchlessGameplayPolicy.h"
#include "../src/AtomicFile.h"
#include "../src/VersionedJson.h"
#include "../src/settings/BuiltInNoteEditing.h"
#include "../src/settings/BuiltInScratchGradient.h"
#include "../src/skin/GameplaySkinTraits.h"
#include "../src/skin/SkinTargetTraits.h"
#include "../src/skin/SkinProfileSettings.h"
#include "../src/skin/package/SkinPathPolicy.h"
#include "../yoga/lib/nlohmann/json.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <span>
#include <sstream>
#include <streambuf>
#include <string>
#include <system_error>
#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace {
int failures = 0;

void expect(bool condition, const std::string &message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

bool hasDiagnostic(const std::vector<std::string> &diagnostics,
                   std::string_view key, std::string_view detail) {
  return std::ranges::any_of(diagnostics, [&](const std::string &diagnostic) {
    return diagnostic.find(key) != std::string::npos &&
           diagnostic.find(detail) != std::string::npos;
  });
}

std::filesystem::path fixture(std::string_view name) {
  return std::filesystem::path(__FILE__).parent_path() / "fixtures" /
         "settings" / name;
}

std::string readFile(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input),
          std::istreambuf_iterator<char>()};
}

void writeFile(const std::filesystem::path &path, std::string_view value) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(value.data(), static_cast<std::streamsize>(value.size()));
}

class TempDirectory {
public:
  TempDirectory() {
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("asobmashow-settings-" + std::to_string(nonce));
    std::filesystem::create_directories(path_);
  }

  ~TempDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }

  const std::filesystem::path &path() const { return path_; }

private:
  std::filesystem::path path_;
};

void testChartPreviewSettings() {
  using audio::ChartPreviewMode;
  TempDirectory temp;
  const auto path = temp.path() / "preview.json";
  writeFile(path, R"({"schemaVersion":8})");
  auto loaded = AppSettingsStore::Load(path);
  expect(loaded.settings.chartPreviewMode == ChartPreviewMode::Highlight &&
             loaded.settings.chartPreviewFallbackHighlight,
         "new and existing profiles default to highlight preview and fallback");
  for (const auto mode : {ChartPreviewMode::Highlight, ChartPreviewMode::Beginning,
                          ChartPreviewMode::PreviewFile}) {
    for (const bool highlight : {false, true}) {
      loaded.settings.chartPreviewMode = mode;
      loaded.settings.chartPreviewFallbackHighlight = highlight;
      std::string error;
      expect(AppSettingsStore::Save(path, loaded.settings, error), "preview settings save");
      loaded = AppSettingsStore::Load(path);
      expect(loaded.settings.chartPreviewMode == mode &&
                 loaded.settings.chartPreviewFallbackHighlight == highlight,
             "preview mode and hidden fallback survive restart independently");
      expect(audio::ChartPreviewUsesHighlight(mode, highlight) ==
                 (mode == ChartPreviewMode::Highlight ||
                  (mode == ChartPreviewMode::PreviewFile && highlight)),
             "only preview-file mode uses the hidden fallback");
    }
  }
  writeFile(path, R"({"schemaVersion":8,"chartPreviewMode":99})");
  expect(AppSettingsStore::Load(path).settings.chartPreviewMode == ChartPreviewMode::Highlight,
         "invalid preview modes fall back to highlight");
}

void testMetalDisplayLinkDefaultPersistence() {
  TempDirectory temp;
  const auto path = temp.path() / "metal-display-link.json";
  std::string error;
  expect(AppSettingsStore::Save(path, AppSettings{}, error), "new settings save");
  expect(nlohmann::json::parse(readFile(path)).value("iosMetalDisplayLink", false),
         "new profiles default Metal display link on");
  for (const auto value : {"", ",\"iosMetalDisplayLink\":true",
                           ",\"iosMetalDisplayLink\":false", ",\"iosMetalDisplayLink\":\"true\""}) {
    writeFile(path, std::string("{\"schemaVersion\":8") + value + "}");
    const auto loaded = AppSettingsStore::Load(path);
    expect(AppSettingsStore::Save(path, loaded.settings, error), "Metal preference saves");
    const auto saved = nlohmann::json::parse(readFile(path));
    const bool enabled = std::string_view(value) != ",\"iosMetalDisplayLink\":false";
    expect(saved.contains("iosMetalDisplayLink") && saved["iosMetalDisplayLink"] == enabled,
           "missing preference defaults on while an explicit Off override survives restart");
    if (std::string_view(value).ends_with("\"true\"")) {
      expect(hasDiagnostic(loaded.diagnostics, "iosMetalDisplayLink", "expected boolean"),
             "invalid preference is rejected with a diagnostic");
    }
  }
}

void testAntiAliasingPersistenceAndMigration() {
  TempDirectory temp;
  const auto path = temp.path() / "anti-aliasing.json";
  for (const int samples : {-1, 0, 2, 4, 8, 16, 3, -2, 32}) {
    writeFile(path, "{\"schemaVersion\":8,\"video\":{\"msaaSamples\":" +
                        std::to_string(samples) + "}}");
    const auto loaded = AppSettingsStore::Load(path);
    std::string error;
    expect(AppSettingsStore::Save(path, loaded.settings, error),
           "anti-aliasing settings save");
    const auto json = nlohmann::json::parse(readFile(path));
    const int expected = samples == 3 || samples == -2 || samples == 32 ? -1 : samples;
    expect(json["video"].value("msaaSamples", -99) == expected,
           "anti-aliasing survives restart and invalid samples use platform default");
  }
  writeFile(path, R"({"schemaVersion":8,"video":{}})");
  const auto loaded = AppSettingsStore::Load(path);
  std::string error;
  expect(AppSettingsStore::Save(path, loaded.settings, error), "legacy video saves");
  expect(nlohmann::json::parse(readFile(path))["video"].value("msaaSamples", -99) == -1,
         "existing settings preserve platform anti-aliasing defaults");
}

void testChatteringPreventionSettings() {
  TempDirectory temp;
  const auto path = temp.path() / "chattering.json";
  expect(AppSettings{}.chatteringWindowMicros() == 0, "new profiles leave chattering prevention off");
  const auto check = [&](std::string_view json, bool enabled, int thresholdMs) {
    writeFile(path, json);
    const auto loaded = AppSettingsStore::Load(path);
    expect(loaded.settings.chatteringWindowMicros() == (enabled ? thresholdMs * 1'000LL : 0),
           "only enabled profiles apply the saved interval in microseconds");
    std::string error;
    expect(AppSettingsStore::Save(path, loaded.settings, error), "input settings save");
    const auto saved = nlohmann::json::parse(readFile(path));
    expect(saved.value("chatteringPreventionEnabled", !enabled) == enabled &&
               saved.value("chatteringThresholdMs", -1) == thresholdMs,
           "chattering preference and bounded interval round-trip for " + std::string(json));
  };
  check(R"({"schemaVersion":8})", false, 20);
  check(R"({"schemaVersion":8,"chatteringPreventionEnabled":true,"chatteringThresholdMs":13})", true, 13);
  check(R"({"schemaVersion":8,"chatteringPreventionEnabled":false,"chatteringThresholdMs":37})", false, 37);
  check(R"({"schemaVersion":8,"chatteringThresholdMs":-3})", false, 1);
  check(R"({"schemaVersion":8,"chatteringThresholdMs":101})", false, 100);
  check(R"({"schemaVersion":8,"chatteringPreventionEnabled":"on","chatteringThresholdMs":1.5})", false, 20);
}

void testPrepMetronomeDurationPersistence() {
  TempDirectory temp;
  const auto path = temp.path() / "prep-duration.json";
  expect(AppSettings{}.prepMetronomeMaxDurationMilliseconds == 5000,
         "new profiles default to a 5000 ms prep cutoff");
  writeFile(path, R"({"schemaVersion":8})");
  expect(AppSettingsStore::Load(path).settings.prepMetronomeMaxDurationMilliseconds == 5000,
         "existing profiles receive the 5000 ms default");
  writeFile(path, R"({"schemaVersion":8,"prepMetronomeMaxDurationMilliseconds":7000})");
  const auto loaded = AppSettingsStore::Load(path);
  std::string error;
  expect(AppSettingsStore::Save(path, loaded.settings, error),
         "prep duration settings save");
  const auto saved = nlohmann::json::parse(readFile(path));
  expect(saved.value("prepMetronomeMaxDurationMilliseconds", -1) == 7000,
         "prep metronome cutoff persists in milliseconds");
  auto unlimited = loaded.settings;
  unlimited.prepMetronomeMaxDurationMilliseconds = 0;
  expect(AppSettingsStore::Save(path, unlimited, error) &&
             AppSettingsStore::Load(path).settings.prepMetronomeMaxDurationMilliseconds == 0,
         "no-limit preference survives restart");
  unlimited.prepMetronomeMaxDurationMilliseconds = -1;
  unlimited.sanitize();
  expect(unlimited.prepMetronomeMaxDurationMilliseconds == 0,
         "negative durations are normalized to the minimum");
}

AppSettings makeDistinctSettings() {
  AppSettings value;
  value.audioVideo.audio.outputDeviceId = "device:studio";
  value.audioVideo.audio.requestedSampleRate = 96000;
  value.audioVideo.audio.requestedBufferFrames = 256;
  value.audioVideo.audio.masterVolume = 0.81f;
  value.audioVideo.audio.bgmVolume = 0.62f;
  value.audioVideo.audio.keysoundVolume = 0.43f;
  value.audioVideo.video.mode =
      player_settings::DisplayMode::ExclusiveFullscreen;
  value.audioVideo.video.displayIndex = 2;
  value.audioVideo.video.width = 2560;
  value.audioVideo.video.height = 1440;
  value.audioVideo.video.vsync = true;
  value.audioVideo.video.frameCap = 240;
  value.audioOffsetMs = -23;
  value.visualOffsetMs = 41;
  value.setVisibleTimeGreenNumber(777);
  value.visibleTimeUseMilliseconds = true;
  value.hispeedFixMode = AppSettings::HiSpeedFixMode::Main;
  value.inputKeysoundEnabled = false;
  value.prepMetronomeEnabled = true;
  value.startLaneIndicatorsEnabled = false;
  value.showInvisibleNotes = true;
  value.showPastNotes = true;
  value.notesDisplayTimingMilliseconds = -67;
  value.constantFadeInMilliseconds = -75;
  value.markProcessedNotes = true;
  value.customJudge = true;
  value.showJudgeArea = true;
  value.touchVisualizationEnabled = false;
  value.archiveChartPreviewEnabled = false;
  value.findBmsSkipUnarchivingForNonSolidArchives = true;
  value.bgaEnabled = false;
  value.bgaBrightnessPercent = 37;
  value.bgaBlurStrength = 4.5f;
  value.bgaDisplayMode = AppSettings::BgaDisplayMode::Fill;
  value.presentation().laneAngleDegrees = 19.5f;
  value.presentation().laneLength = 10.25f;
  value.presentation().laneBeamLengthPercent = 61;
  value.presentation().noteStartPositionPercent = 33;
  value.presentation().liftEnabled = true;
  value.presentation().liftRatio = 0.63F;
  value.presentation().hiddenEnabled = true;
  value.presentation().hiddenRatio = 0.37F;
  value.hispeedAutoAdjust = true;
  value.presentation().playAreaWidth4K = 5.1f;
  value.presentation().playAreaWidth5K = 5.2f;
  value.presentation().playAreaWidth6K = 6.3f;
  value.presentation().playAreaWidth7K = 7.4f;
  value.presentation().playAreaWidth8K = 8.5f;
  value.presentation().playAreaWidth10K = 9.6f;
  value.presentation().playAreaWidth14K = 10.7f;
  value.notePriorityMode = AppSettings::NotePriorityMode::Score;
  value.presentation().judgementIndicatorEnabled = false;
  value.presentation().judgementIndicatorY = 0.22f;
  value.presentation().judgementIndicatorWidthScale = 1.45f;
  value.presentation().judgementTextY = 0.73f;
  value.presentation().judgementIndicatorRenderMode =
      AppSettings::JudgementIndicatorRenderMode::Hud2D;
  value.presentation().judgementCounterEnabled = false;
  value.presentation().judgementCounterPosition = AppSettings::JudgementCounterPosition::Left;
  value.presentation().judgementTimingFastSlowCriteria =
      AppSettings::JudgementTimingDisplayCriteria::PGreatOrBelow;
  value.presentation().judgementTimingMillisecondsCriteria =
      AppSettings::JudgementTimingDisplayCriteria::BadOrBelow;
  value.presentation().gaugeBarPosition = AppSettings::GaugeBarPosition::Right;
  value.uiThemeMode = AppSettings::UiThemeMode::Light;
  value.systemPlaybackShowJacket = false;
  value.systemPlaybackShowTitle = false;
  value.systemPlaybackShowArtist = false;
  value.selectedGaugeType = "hard";
  value.selectedGaugeAutoShiftMode = "none";
  value.selectedPlayOption = "R-RANDOM";
  value.selectedLnMode = "CN";
  value.selectedAssistOption = "DRAG";
  value.selectedPacemakerTarget = "AAA";
  value.defaultDifficultyTablesSeeded = true;
  value.skinSafetyLevel = skin::SkinSafetyLevel::Unrestricted;
  value.sanitize();
  return value;
}

void testSfxVolumeRoundTrip() {
  TempDirectory temp;
  const auto path = temp.path() / "sfx-volumes.json";
  const auto check = [&](std::string_view input, float menu, float gameplay) {
    writeFile(path, input);
    const auto loaded = AppSettingsStore::Load(path);
    std::string error;
    expect(AppSettingsStore::Save(path, loaded.settings, error), "SFX settings save");
    const auto audio = nlohmann::json::parse(readFile(path))["audio"];
    expect(audio.value("menuSfxVolume", -1.0f) == menu &&
               audio.value("gameplaySfxVolume", -1.0f) == gameplay,
           "SFX levels survive load/save independently with safe defaults and bounds");
  };
  check(R"({"schemaVersion":8,"audio":{"menuSfxVolume":0.25,"gameplaySfxVolume":0.75}})", 0.25f, 0.75f);
  check(R"({"schemaVersion":8,"audio":{}})", 1.0f, 1.0f);
  check(R"({"schemaVersion":8,"audio":{"menuSfxVolume":-1,"gameplaySfxVolume":2}})", 0.0f, 1.0f);
  check(R"({"schemaVersion":8,"audio":{"menuSfxVolume":"invalid","gameplaySfxVolume":null}})", 1.0f, 1.0f);
}

void testConfirmedAudioDevicePreservesLegacyOrdinal() {
  TempDirectory temp;
  const auto path = temp.path() / "desktop-audio.json";
  const std::string legacy = "portaudio:1122334455667788:1";
  writeFile(path, R"({"schemaVersion":8,"audio":{"outputDeviceId":"portaudio:1122334455667788:1","requestedSampleRate":48000}})");
  auto loaded = AppSettingsStore::Load(path);
  auto &audio = loaded.settings.audioVideo.audio;
  std::string error;
  expect(audio.outputDeviceId == legacy && audio.legacyOutputDeviceId.empty() &&
             AppSettingsStore::Save(path, loaded.settings, error),
         "reading the old profile alone does not confirm a device");
  expect(!nlohmann::json::parse(readFile(path))["audio"].contains("confirmedOutputDeviceId"),
         "unconfirmed device keeps its original layout");
  audio.legacyOutputDeviceId = legacy;
  for (const auto &selection : {"portaudio-uid:abc", ""}) {
    audio.outputDeviceId = selection;
    expect(AppSettingsStore::Save(path, loaded.settings, error), "save confirmed desktop audio");
    const auto encoded = nlohmann::json::parse(readFile(path))["audio"];
    const auto restored = AppSettingsStore::Load(path).settings.audioVideo.audio;
    expect(encoded.at("outputDeviceId") == legacy && encoded.at("confirmedOutputDeviceId") == selection &&
               restored.outputDeviceId == selection && restored.legacyOutputDeviceId == legacy &&
               restored.requestedSampleRate == 48000,
           "confirmed device and explicit system default survive restart alongside the prior ID");
  }
}

void testMonoAudioRoundTrip() {
  TempDirectory temp;
  const auto path = temp.path() / "mono-audio.json";
  writeFile(path, R"({"schemaVersion":8,"audio":{"monoAudio":true}})");
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded, "mono audio settings load");
  std::string error;
  expect(AppSettingsStore::Save(path, loaded.settings, error), "mono audio settings save");
  expect(AppSettingsStore::Load(path).settings.audioVideo.audio.monoAudio,
         "mono audio remains enabled after saving and reloading");
  writeFile(path, R"({"schemaVersion":8,"audio":{}})");
  expect(!AppSettingsStore::Load(path).settings.audioVideo.audio.monoAudio,
         "existing profiles without mono audio retain stereo output");
  writeFile(path, R"({"schemaVersion":8,"audio":{"monoAudio":"invalid"}})");
  const auto invalid = AppSettingsStore::Load(path);
  expect(!invalid.settings.audioVideo.audio.monoAudio && !invalid.diagnostics.empty(),
         "malformed mono audio is diagnosed and retains the stereo default");
}

void testLegacyInvalidNumbersPreserveLastValidSetting() {
  std::istringstream input(
      "audio_offset_ms = +19\naudio_offset_ms=27ms\n"
      "visible_time_green_number=420\nvisible_time_green_number=3.5\n"
      "gameplay_hispeed=2.5\ngameplay_hispeed=NaN\n"
      "bga_blur_strength=3.5\nbga_blur_strength=7px\n"
      "bga_enabled=no\nbga_enabled=maybe\nvisual_offset_ms=-13\n");
  const auto result = AppSettingsStore::LoadLegacyCfgStreamForTesting(input);
  const auto &settings = result.settings;
  expect(result.status == AppSettingsLoadStatus::Loaded &&
             settings.audioOffsetMs == 19 && settings.visualOffsetMs == -13 &&
             settings.visibleTimeGreenNumber() == 420 &&
             settings.gameplayHispeed == 2.5F && settings.bgaBlurStrength == 3.5F &&
             !settings.bgaEnabled,
         "invalid overrides preserve earlier values and later settings still load");
  expect(hasDiagnostic(result.diagnostics, "audio_offset_ms", "") &&
             hasDiagnostic(result.diagnostics, "gameplay_hispeed", "") &&
             !hasDiagnostic(result.diagnostics, "27ms", ""),
         "bad numeric settings identify the key without logging field contents");
}

void testLegacyFixtureLoadsEverySetting() {
  const auto result =
      AppSettingsStore::LoadLegacyCfg(fixture("legacy-full.cfg"));
  AppSettings expected = makeDistinctSettings();
  expected.audioVideo = player_settings::defaultAudioVideoSettingsForPlatform();
  expected.ipadGestureReminderEnabled = false;
  expected.findBmsSkipUnarchivingForNonSolidArchives = false;
  expected.showPastNotes = false;
  expected.notesDisplayTimingMilliseconds = 0;
  expected.constantFadeInMilliseconds = 100;
  expected.markProcessedNotes = false;
  expected.customJudge = false;
  expected.showJudgeArea = false;
  expected.presentation().liftEnabled = false;
  expected.presentation().liftRatio = 0.1F;
  expected.presentation().hiddenEnabled = false;
  expected.presentation().hiddenRatio = 0.1F;
  expected.skinSafetyLevel = skin::SkinSafetyLevel::Standard;
  expected.skinBgaMode = 2;
  // The retired floating-cover UI field must not silently opt legacy users
  // into current-BPM Hi-Speed Auto Adjust.
  expected.hispeedAutoAdjust = false;
  expected.replayPreferences.renderTouchPoints = false;
  auto &portrait = expected.presentation(AppSettings::PresentationOrientation::Portrait);
  portrait.playAreaWidth9K = portrait.playAreaWidth24K = portrait.playAreaWidth48K = 8;
  expected.sanitize();
  expect(result.status == AppSettingsLoadStatus::Loaded,
         "complete legacy fixture loads");
  expect(result.settings == expected,
         "complete legacy fixture preserves every legacy field");
  expect(result.settings.selectedPacemakerTarget == "AAA",
         "legacy fixture discriminates pacemaker persistence");
}

void testJsonRoundTripIncludesAudioAndVideo() {
  TempDirectory temp;
  const auto path = temp.path() / "settings.json";
  AppSettings expected = makeDistinctSettings();
  expected.selectedPacemakerTarget = "GOAL";
  expected.selectedPacemakerGoalId = 42;
  expected.audioOffsetMs = -1000;
  expected.visualOffsetMs = 1000;
  expected.presentation().noteStartPositionPercent = 33.4F;
  expected.selectedPlaybackRatePercent = 75;
  expected.selectedPlaybackMode = audio::PlaybackMode::PitchShift;
  expected.musicPlayerPlaybackRatePercent = 135;
  expected.musicPlayerPlaybackMode = audio::PlaybackMode::TimeStretch;
  expected.gameplayClubModeEnabled = true;
  expected.musicPlayerClubModeEnabled = true;
  expected.presentation().judgementIndicatorRangeMilliseconds = 333;
  expected.selectedGameplayRuleset = "beatoraja";
  expected.gameplayHispeed = 1.75F;
  expected.hispeedMargin = 0.5F;
  expected.presentation().laneCoverEnabled = false;
  expected.irProviders["tachi"] = {
      .enabled = true,
      .autoSubmit = true,
      .serverOrigin = "https://scores.example.test:8443",
  };
  const auto package = skin::normalizePackageId("ModernChic");
  const auto entry =
      skin::normalizeEntryPath(*package.package, "play/7key.luaskin");
  expected.presentation().skin.gameplayCompatibilityEnabled = true;
  expected.presentation().skin.selected7KeyEntry = *entry.entry;
  expected.presentation().skin.selectedGameplayEntries.emplace(0, *entry.entry);
  expected.presentation().skin.selectedSkinEntries.emplace(0, *entry.entry);
  expected.presentation().skin.entries[*entry.entry] = {
      .options = {{"Lane", 101}},
      .filePaths = {{"Judge", "parts/judge.png"}},
      .offsets = {{"Judge offset",
                   {.x = 1, .y = -2, .w = 3, .h = 4, .r = 5, .a = -6}}},
      .viewport = {.mode = skin::ViewportMode::Custom,
                   .customBase = skin::CustomViewportBase::Stretch,
                   .scaleX = 1.25F,
                   .scaleY = 0.75F,
                   .translateX = 123.0F,
                   .translateY = -456.0F,
                   .centerPlayArea = true,
                   .keepHudFixed = true,
                   .playAreaZoom = 1.25F,
                   .playAreaBottomPaddingPercent = 12.5F},
      .fastSlowCriteria = AppSettings::JudgementTimingDisplayCriteria::BadOrBelow,
      .millisecondsCriteria = AppSettings::JudgementTimingDisplayCriteria::GoodOrBelow,
  };
  expected.sanitize();
  const std::string expectedConfigurationDigest =
      skin::skinConfigurationDigest(expected.presentation().skin.entries.at(*entry.entry));
  std::string error;
  expect(AppSettingsStore::Save(path, expected, error),
         "versioned settings save succeeds: " + error);
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded, "saved settings load");
  expect(loaded.settings == expected,
         "JSON round trip preserves every setting including audio/video");
  expect(skin::skinConfigurationDigest(loaded.settings.presentation().skin.entries.at(
             *entry.entry)) == expectedConfigurationDigest,
         "restart reconstructs the exact configuration digest from persisted "
         "entry maps");
  expect(readFile(path).find("\"schemaVersion\": 8") != std::string::npos,
         "saved JSON declares schema version 8");
  expect(readFile(path).find("\"visibleTimeDurationMilliseconds\": 1295") !=
             std::string::npos,
         "saved JSON persists exact canonical visible duration milliseconds");
  expect(readFile(path).find("\"visibleTimeGreenNumber\"") ==
             std::string::npos,
         "saved JSON does not persist a competing green-number source value");
  expect(readFile(path).find("configurationDigest") == std::string::npos,
         "schema 5 does not persist a competing configuration digest map");
  expect(readFile(path).find("\"selectedSkinEntries\"") !=
             std::string::npos,
         "new settings persist selection by skin type");
  expect(readFile(path).find("\"selected7KeyEntry\"") ==
             std::string::npos &&
             readFile(path).find("\"gameplayCompatibilityEnabled\"") ==
                 std::string::npos,
         "new settings do not write legacy gameplay selection aliases");
  expect(readFile(path).find("\"package\": \"ModernChic\"") !=
                 std::string::npos &&
             readFile(path).find("\"path\": \"play/7key.luaskin\"") !=
                 std::string::npos &&
             readFile(path).find("collisionKey") == std::string::npos,
         "skin IDs serialize as package/path objects without collision keys");
  expect(readFile(path).find("\"selectedGameplayRuleset\": \"beatoraja\"") !=
             std::string::npos,
         "saved JSON includes the per-profile gameplay ruleset");
  expect(readFile(path).find("\"startLaneIndicatorsEnabled\": false") !=
             std::string::npos,
         "saved JSON includes the start lane indicator setting");
  expect(readFile(path).find("\"showPastNotes\": true") !=
             std::string::npos,
         "saved JSON includes the Beatoraja past-note setting");
  expect(readFile(path).find("\"notesDisplayTimingMilliseconds\": -67") !=
             std::string::npos,
         "saved JSON includes the Beatoraja display-timing setting");
  expect(readFile(path).find("\"constantFadeInMilliseconds\": -75") !=
             std::string::npos,
         "saved JSON includes the Beatoraja Constant fade setting");
  expect(readFile(path).find("\"markProcessedNotes\": true") !=
             std::string::npos,
         "saved JSON includes the Beatoraja processed-note marker setting");
  const std::string saved = readFile(path);
  expect(saved.find("\"gameplayHispeed\": 1.75") !=
                 std::string::npos &&
             saved.find("\"hispeedMargin\": 0.5") !=
                 std::string::npos &&
             saved.find("\"laneCoverEnabled\": false") !=
                 std::string::npos,
         "saved JSON includes source-faithful Hi-Speed and lane-cover state");
  expect(saved.find("\"liftEnabled\": true") != std::string::npos &&
             saved.find("\"liftRatio\":") != std::string::npos &&
             saved.find("\"hiddenEnabled\": true") != std::string::npos &&
             saved.find("\"hiddenRatio\":") != std::string::npos,
         "saved JSON includes the pinned PlayConfig Lift and HIDDEN state");
  expect(saved.find("\"hispeedAutoAdjust\": true") != std::string::npos,
         "saved JSON persists the Beatoraja Hi-Speed Auto Adjust setting");
  expect(saved.find("floatingLaneCoverEnabled") == std::string::npos,
         "saved JSON no longer emits the retired floating lane-cover toggle");
  expect(readFile(path).find("\"judgementIndicatorRangeMilliseconds\": 333") !=
             std::string::npos,
         "saved JSON includes the judgement indicator range");
  expect(readFile(path).find("\"selectedPlaybackRatePercent\": 75") !=
             std::string::npos,
         "saved JSON includes the selected normal-play rate");
  expect(readFile(path).find("\"selectedPlaybackMode\": 0") !=
             std::string::npos,
         "saved JSON includes the selected pitch-shift mode");
  expect(readFile(path).find("\"musicPlayerPlaybackRatePercent\": 135") !=
             std::string::npos,
         "saved JSON includes the music player rate");
  expect(readFile(path).find("\"musicPlayerPlaybackMode\": 1") !=
             std::string::npos,
         "saved JSON includes the music player mode");
  expect(readFile(path).find("\"gameplayClubModeEnabled\": true") !=
             std::string::npos,
         "saved JSON includes gameplay Club mode");
  expect(readFile(path).find("\"musicPlayerClubModeEnabled\": true") !=
             std::string::npos,
         "saved JSON includes music-player Club mode");
  expect(readFile(path).find(
             "\"serverOrigin\": \"https://scores.example.test:8443\"") !=
             std::string::npos,
         "saved JSON includes non-secret IR provider settings");
  expect(readFile(path).find("sentinel-api-key") == std::string::npos,
         "serialized settings contain no API key material");
}

void testGameplaySkinPlayerConfigSelectorsRoundTrip() {
  TempDirectory temp;
  const auto path = temp.path() / "gameplay-skin-player-config.json";
  AppSettings expected;
  expected.notesDisplayTimingAutoAdjust = true;
  expected.autoSaveReplay = {1, 2, 3, 10};
  expected.guideSoundEffects = true;
  expected.extraNoteDepth = 23;
  expected.mineMode = 3;
  expected.scrollMode = 1;
  expected.longNoteModifierMode = 4;
  expected.sevenToNinePattern = 6;
  expected.sevenToNineType = 2;
  expected.constantScroll = true;

  std::string error;
  expect(AppSettingsStore::Save(path, expected, error),
         "gameplay skin PlayerConfig selector settings save: " + error);
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded &&
             loaded.settings.notesDisplayTimingAutoAdjust ==
                 expected.notesDisplayTimingAutoAdjust &&
             loaded.settings.autoSaveReplay == expected.autoSaveReplay &&
             loaded.settings.guideSoundEffects == expected.guideSoundEffects &&
             loaded.settings.extraNoteDepth == expected.extraNoteDepth &&
             loaded.settings.mineMode == expected.mineMode &&
             loaded.settings.scrollMode == expected.scrollMode &&
             loaded.settings.longNoteModifierMode ==
                 expected.longNoteModifierMode &&
             loaded.settings.sevenToNinePattern == expected.sevenToNinePattern &&
             loaded.settings.sevenToNineType == expected.sevenToNineType &&
             loaded.settings.constantScroll == expected.constantScroll,
         "gameplay skin PlayerConfig selectors survive settings round trip");
}

void testGameplaySkinPlayerConfigSelectorsUseBeatorajaBounds() {
  AppSettings lower;
  lower.notesDisplayTimingMilliseconds = -501;
  lower.constantFadeInMilliseconds = -1001;
  lower.extraNoteDepth = -1;
  lower.mineMode = -1;
  lower.scrollMode = -1;
  lower.longNoteModifierMode = -1;
  lower.sevenToNinePattern = -1;
  lower.sevenToNineType = -1;
  lower.sanitize();
  expect(lower.notesDisplayTimingMilliseconds == -500 &&
             lower.constantFadeInMilliseconds == -1000 &&
             lower.extraNoteDepth == 0 && lower.mineMode == 0 &&
             lower.scrollMode == 0 && lower.longNoteModifierMode == 0 &&
             lower.sevenToNinePattern == 0 && lower.sevenToNineType == 0,
         "gameplay skin PlayerConfig selectors clamp to Beatoraja's lower "
         "bounds");

  AppSettings upper;
  upper.notesDisplayTimingMilliseconds = 501;
  upper.constantFadeInMilliseconds = 1001;
  upper.extraNoteDepth = 101;
  upper.mineMode = 5;
  upper.scrollMode = 3;
  upper.longNoteModifierMode = 6;
  upper.sevenToNinePattern = 7;
  upper.sevenToNineType = 3;
  upper.sanitize();
  expect(upper.notesDisplayTimingMilliseconds == 500 &&
             upper.constantFadeInMilliseconds == 1000 &&
             upper.extraNoteDepth == 100 && upper.mineMode == 4 &&
             upper.scrollMode == 2 && upper.longNoteModifierMode == 5 &&
             upper.sevenToNinePattern == 6 && upper.sevenToNineType == 2,
         "gameplay skin PlayerConfig selectors clamp to Beatoraja's upper "
         "bounds");
}

void testPlayerConfigurationSkinStringsRoundTrip() {
  // The values are StringPropertyFactory's direct PlayerConfig outputs, not
  // labels synthesized by a gameplay skin.
  TempDirectory temp;
  const auto path = temp.path() / "player-config-skin-strings.json";
  AppSettings settings;
  settings.skinModeFilterName = "24KEY";
  settings.skinSortId = "MISSCOUNT";
  settings.skinDifficultyFilterName = "LONG NOTE CHART";
  settings.skinChartReplicationMode = "RIVALCHART";

  std::string error;
  expect(AppSettingsStore::Save(path, settings, error),
         "player-config skin strings save successfully: " + error);
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded &&
             loaded.settings.skinModeFilterName == "24KEY" &&
             loaded.settings.skinSortId == "MISSCOUNT" &&
             loaded.settings.skinDifficultyFilterName == "LONG NOTE CHART" &&
             loaded.settings.skinChartReplicationMode == "RIVALCHART",
         "PlayerConfig string values survive settings persistence verbatim");
}

void testSkinSelectSoundSetPathRoundTrips() {
  TempDirectory temp;
  const auto path = temp.path() / "skin-select-sound-set.json";
  AppSettings defaults;
  expect(defaults.skinSelectSoundSetPath.empty(),
         "the music-select sound-set folder defaults empty, keeping the "
         "bundled assets fallback");
  expect(defaults.skinSelectSoundSetBookmark.empty(),
         "the music-select sound-set bookmark defaults empty");

  std::string error;
  expect(AppSettingsStore::Save(path, defaults, error),
         "default sound-set folder saves: " + error);
  const auto emptyLoaded = AppSettingsStore::Load(path);
  expect(emptyLoaded.status == AppSettingsLoadStatus::Loaded &&
             emptyLoaded.settings.skinSelectSoundSetPath.empty(),
         "an empty sound-set folder round-trips as empty");

  AppSettings configured;
  configured.skinSelectSoundSetPath =
      "/Users/example/Downloads/Skins/ModernChic/Sound";
  configured.skinSelectSoundSetBookmark =
      "/////AQAAAA4AAAACAAQAAAAEAAAAAAAAAAAAAAAAAAAAAAAQAAAAAB4AAAAA";
  expect(AppSettingsStore::Save(path, configured, error),
         "configured sound-set folder saves: " + error);
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded &&
             loaded.settings.skinSelectSoundSetPath ==
                 configured.skinSelectSoundSetPath &&
             loaded.settings.skinSelectSoundSetBookmark ==
                 configured.skinSelectSoundSetBookmark,
         "the configured sound-set path and bookmark survive a JSON round "
         "trip");
  expect(readFile(path).find("\"skinSelectSoundSetPath\": "
                             "\"/Users/example/Downloads/Skins/ModernChic/"
                             "Sound\"") != std::string::npos,
         "saved JSON contains the sound-set path");
  expect(readFile(path).find("\"skinSelectSoundSetBookmark\": "
                             "\"/////AQAAAA4AAAACAAQAAAAEAAAAAAAAAAAAAAAAAAAA"
                             "AAAQAAAAAB4AAAAA\"") != std::string::npos,
         "saved JSON contains the sound-set bookmark");
}

void testMusicSelectInputConfigurationUsesBeatorajaDefaultsAndBounds() {
  TempDirectory temp;
  const auto path = temp.path() / "music-select-input.json";
  AppSettings defaults;
  expect(defaults.skinMusicSelectInput == 0 &&
             defaults.skinMusicSelectScrollDurationLow == 300 &&
             defaults.skinMusicSelectScrollDurationHigh == 50 &&
             defaults.skinMusicSelectAnalogTicksPerScroll == 3 &&
             defaults.skinMusicSelectMaxSearchBarCount == 10,
         "music-select input configuration uses Beatoraja defaults");

  AppSettings configured;
  configured.skinMusicSelectInput = 2;
  configured.skinMusicSelectScrollDurationLow = 875;
  configured.skinMusicSelectScrollDurationHigh = 125;
  configured.skinMusicSelectAnalogTicksPerScroll = 19;
  configured.skinMusicSelectMaxSearchBarCount = 37;
  std::string error;
  expect(AppSettingsStore::Save(path, configured, error),
         "music-select input configuration saves: " + error);
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded &&
             loaded.settings.skinMusicSelectInput == 2 &&
             loaded.settings.skinMusicSelectScrollDurationLow == 875 &&
             loaded.settings.skinMusicSelectScrollDurationHigh == 125 &&
             loaded.settings.skinMusicSelectAnalogTicksPerScroll == 19 &&
             loaded.settings.skinMusicSelectMaxSearchBarCount == 37,
         "music-select input configuration survives persistence");

  AppSettings lower;
  lower.skinMusicSelectInput = -1;
  lower.skinMusicSelectScrollDurationLow = 1;
  lower.skinMusicSelectScrollDurationHigh = 0;
  lower.skinMusicSelectAnalogTicksPerScroll = 0;
  lower.skinMusicSelectMaxSearchBarCount = 0;
  lower.sanitize();
  expect(lower.skinMusicSelectInput == 0 &&
             lower.skinMusicSelectScrollDurationLow == 2 &&
             lower.skinMusicSelectScrollDurationHigh == 1 &&
             lower.skinMusicSelectAnalogTicksPerScroll == 1 &&
             lower.skinMusicSelectMaxSearchBarCount == 1,
         "music-select input configuration uses Beatoraja lower bounds");

  AppSettings upper;
  upper.skinMusicSelectInput = 3;
  upper.skinMusicSelectScrollDurationLow = 1001;
  upper.skinMusicSelectScrollDurationHigh = 1001;
  upper.skinMusicSelectAnalogTicksPerScroll = 1001;
  upper.skinMusicSelectMaxSearchBarCount = 101;
  upper.sanitize();
  expect(upper.skinMusicSelectInput == 2 &&
             upper.skinMusicSelectScrollDurationLow == 1000 &&
             upper.skinMusicSelectScrollDurationHigh == 1000 &&
             upper.skinMusicSelectAnalogTicksPerScroll == 1000 &&
             upper.skinMusicSelectMaxSearchBarCount == 100,
         "music-select input configuration uses Beatoraja upper bounds");
}

void testMusicSelectOptionConfigurationUsesBeatorajaDefaultsAndBounds() {
  TempDirectory temp;
  const auto path = temp.path() / "music-select-options.json";
  AppSettings defaults;
  expect(defaults.skinPlayer2RandomOption == 0 &&
             !defaults.independentPlayer2Option &&
             defaults.skinDoublePlayOption == 0 &&
             defaults.skinBgaMode == 0 && defaults.skinBgaExpandMode == 1,
         "music-select option configuration uses Beatoraja defaults");

  AppSettings configured;
  configured.skinPlayer2RandomOption = 9;
  configured.independentPlayer2Option = true;
  configured.skinDoublePlayOption = 3;
  configured.skinBgaMode = 2;
  configured.skinBgaExpandMode = 2;
  std::string error;
  expect(AppSettingsStore::Save(path, configured, error),
         "music-select option configuration saves: " + error);
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded &&
             loaded.settings.skinPlayer2RandomOption == 9 &&
             loaded.settings.independentPlayer2Option &&
             loaded.settings.skinDoublePlayOption == 3 &&
             loaded.settings.skinBgaMode == 2 &&
             loaded.settings.skinBgaExpandMode == 2,
         "music-select option configuration survives persistence");

  AppSettings lower;
  lower.skinPlayer2RandomOption = -1;
  lower.skinDoublePlayOption = -1;
  lower.skinBgaMode = -1;
  lower.skinBgaExpandMode = -1;
  lower.sanitize();
  expect(lower.skinPlayer2RandomOption == 0 &&
             lower.skinDoublePlayOption == 0 && lower.skinBgaMode == 0 &&
             lower.skinBgaExpandMode == 0,
         "music-select option configuration clamps to Beatoraja lower bounds");

  AppSettings upper;
  upper.skinPlayer2RandomOption = 10;
  upper.skinDoublePlayOption = 4;
  upper.skinBgaMode = 3;
  upper.skinBgaExpandMode = 3;
  upper.sanitize();
  expect(upper.skinPlayer2RandomOption == 9 &&
             upper.skinDoublePlayOption == 3 && upper.skinBgaMode == 2 &&
             upper.skinBgaExpandMode == 2,
         "music-select option configuration clamps to Beatoraja upper bounds");
}

void testMissingBgaExpandSelectorMigratesFromDisplayMode() {
  TempDirectory temp;
  const auto path = temp.path() / "bga-expand.json";
  for (const int schemaVersion : {1, AppSettingsStore::kCurrentSchemaVersion}) {
    for (const auto &[displayMode, selector] :
         {std::pair{AppSettings::BgaDisplayMode::Fit, 1},
          std::pair{AppSettings::BgaDisplayMode::Fill, 1},
          std::pair{AppSettings::BgaDisplayMode::Stretch, 0},
          std::pair{AppSettings::BgaDisplayMode::NoExpand, 2}}) {
      const nlohmann::json document = {
          {"schemaVersion", schemaVersion},
          {"bgaDisplayMode", static_cast<int>(displayMode)}};
      writeFile(path, document.dump());
      const auto loaded = AppSettingsStore::Load(path);
      expect(loaded.status == AppSettingsLoadStatus::Loaded &&
                 loaded.settings.skinBgaExpandMode == selector &&
                 loaded.settings.bgaDisplayMode == displayMode,
             "missing BGA expand selector migrates display mode " +
                 std::to_string(static_cast<int>(displayMode)) +
                 " in schema " + std::to_string(schemaVersion));
    }
  }

  for (const auto &[encoded, expected] :
       {std::pair{nlohmann::json(0), 0}, {nlohmann::json(1), 1},
        {nlohmann::json(2), 2}, {nlohmann::json(-1), 0},
        {nlohmann::json(3), 2}, {nlohmann::json("bad"), 1},
        {nlohmann::json(nullptr), 1}}) {
    const nlohmann::json document = {
        {"schemaVersion", AppSettingsStore::kCurrentSchemaVersion},
        {"bgaDisplayMode", 2}, {"skinBgaExpandMode", encoded}};
    writeFile(path, document.dump());
    const auto loaded = AppSettingsStore::Load(path);
    expect(loaded.status == AppSettingsLoadStatus::Loaded &&
               loaded.settings.skinBgaExpandMode == expected &&
               loaded.settings.bgaDisplayMode ==
                   AppSettings::BgaDisplayMode::Stretch,
           "explicit BGA expand selector keeps existing validation: " +
               encoded.dump());
    if (!encoded.is_number_integer()) {
      expect(hasDiagnostic(loaded.diagnostics, "skinBgaExpandMode", ""),
             "invalid explicit BGA expand selector remains diagnostic");
    }
  }

  writeFile(path, R"({"schemaVersion":7})");
  const auto defaults = AppSettingsStore::Load(path);
  expect(defaults.status == AppSettingsLoadStatus::Loaded &&
             defaults.settings.skinBgaExpandMode == 1,
         "missing BGA display mode and selector retain the default");
}

void testConfiguredTargetListSkinStringsRoundTrip() {
  // The bridge must keep PlayerConfig.targetid and targetlist raw: source
  // TargetProperty performs lookup and fallback only when a skin asks.
  TempDirectory temp;
  const auto path = temp.path() / "target-list-skin-strings.json";
  AppSettings settings;
  settings.skinTargetId = "custom-target";
  settings.skinTargetList = {"custom-target", "RATE_50", "RIVAL_2"};

  std::string error;
  expect(AppSettingsStore::Save(path, settings, error),
         "target-list skin strings save successfully: " + error);
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded &&
             loaded.settings.skinTargetId == "custom-target" &&
             loaded.settings.skinTargetList ==
                 std::vector<std::string>{"custom-target", "RATE_50", "RIVAL_2"},
         "PlayerConfig target strings survive settings persistence verbatim");
}

void testPlayerConfigurationSkinStringsAreBounded() {
  const std::string oversized(
      AppSettings::kMaximumSkinPropertyStringBytes + 1, 'x');
  AppSettings direct;
  direct.skinModeFilterName = oversized;
  direct.skinSortId = oversized;
  direct.skinDifficultyFilterName = oversized;
  direct.skinChartReplicationMode = oversized;
  direct.skinTargetId = oversized;
  direct.skinTargetList.assign(
      AppSettings::kMaximumSkinTargetListEntries + 50, "target");
  direct.skinTargetList.front() = oversized;
  direct.skinSelectSoundSetPath = oversized;
  direct.sanitize();
  std::size_t directTargetBytes = 0;
  for (const auto &target : direct.skinTargetList) {
    directTargetBytes += target.size();
  }
  expect(direct.skinModeFilterName == "ALL" &&
             direct.skinSortId == "TITLE" &&
             direct.skinDifficultyFilterName == "ALL" &&
             direct.skinChartReplicationMode == "RIVALCHART" &&
             direct.skinTargetId == "MAX" &&
             direct.skinTargetList.size() ==
                 AppSettings::kMaximumSkinTargetListEntries &&
             directTargetBytes <= AppSettings::kMaximumSkinTargetListBytes &&
             std::ranges::none_of(
                 direct.skinTargetList, [](const std::string &value) {
                   return value.size() >
                          AppSettings::kMaximumSkinPropertyStringBytes;
                 }),
         "sanitization bounds every per-frame PlayerConfig skin string");
  expect(direct.skinSelectSoundSetPath == oversized,
         "the sound-set folder is a plain path string that sanitization does "
         "not clamp");

  TempDirectory temp;
  const auto path = temp.path() / "bounded-player-config-strings.json";
  nlohmann::json targetList = nlohmann::json::array();
  targetList.push_back(oversized);
  for (std::size_t index = 0;
       index < AppSettings::kMaximumSkinTargetListEntries + 50; ++index) {
    targetList.push_back("target-" + std::to_string(index));
  }
  const nlohmann::json document = {
      {"schemaVersion", AppSettingsStore::kCurrentSchemaVersion},
      {"skinModeFilterName", oversized},
      {"skinSortId", oversized},
      {"skinDifficultyFilterName", oversized},
      {"skinChartReplicationMode", oversized},
      {"skinTargetId", oversized},
      {"skinTargetList", std::move(targetList)},
      {"skinSelectSoundSetPath", oversized},
  };
  writeFile(path, document.dump());
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded &&
             loaded.settings.skinModeFilterName == "ALL" &&
             loaded.settings.skinSortId == "TITLE" &&
             loaded.settings.skinDifficultyFilterName == "ALL" &&
             loaded.settings.skinChartReplicationMode == "RIVALCHART" &&
             loaded.settings.skinTargetId == "MAX" &&
             loaded.settings.skinTargetList.size() <=
                 AppSettings::kMaximumSkinTargetListEntries &&
             loaded.settings.skinSelectSoundSetPath == oversized &&
             hasDiagnostic(loaded.diagnostics, "skinTargetList", "limit"),
         "settings decode rejects oversized PlayerConfig strings before "
         "copying them into the runtime settings object while retaining the "
         "plain sound-set path string");
}

void testCompatibleSkinModesPersistIndependentConfigurations() {
  TempDirectory temp;
  const auto path = temp.path() / "settings.json";
  AppSettings settings;
  const auto package = skin::normalizePackageId("SharedSkin");
  const auto entry = *skin::normalizeEntryPath(*package.package, "play7.luaskin").entry;
  settings.presentation().skin.selectedSkinEntries = {{0, entry}, {-6, entry}, {-8, entry}};
  settings.presentation().skin.entries[entry].options["Lane"] = 7;
  settings.presentation().skin.selectedSkinEntries[-5] = entry;
  settings.presentation().skin.selectedSkinEntries[-7] = entry;
  settings.presentation().skin.modeEntries[-5][entry].options["Lane"] = 5;
  settings.presentation().skin.modeEntries[-7][entry].options["Lane"] = 70;
  settings.presentation().skin.modeEntries[-6][entry].options["Lane"] = 6;
  settings.presentation().skin.modeEntries[-8][entry].options["Lane"] = 8;
  settings.presentation().skin.modeEntries[-6][entry].viewport.scaleX = 1.5F;
  settings.presentation().skin.modeEntries[-8][entry].viewport.scaleX = 2.0F;
  settings.presentation().skin.modeEntries[-6][entry].viewport.playAreaBottomPaddingPercent = 8.0F;
  settings.presentation().skin.modeEntries[-8][entry].viewport.playAreaBottomPaddingPercent = 16.0F;
  settings.presentation().skin.modeEntries[-8][entry].fastSlowCriteria =
      AppSettings::JudgementTimingDisplayCriteria::Off;
  std::string error;
  expect(AppSettingsStore::Save(path, settings, error), "independent mode settings save: " + error);
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.settings.presentation().skin.selectedSkinEntries == settings.presentation().skin.selectedSkinEntries,
         "compatible modes retain separate skin selections");
  expect(loaded.settings.presentation().skin.modeEntries == settings.presentation().skin.modeEntries &&
             loaded.settings.presentation().skin.entries.at(entry).options.at("Lane") == 7,
         "same skin retains separate mode options and viewport after restart");
}

void testSkinTargetSelectionsSurviveRestart() {
  TempDirectory temp;
  const auto path = temp.path() / "settings.json";
  AppSettings settings;
  std::map<int, skin::SkinEntryId> expectedSelections;
  for (const auto &trait : skin::skinTargetTraits()) {
    const auto package = skin::normalizePackageId(
        "Trait" + std::to_string(trait.skinType) + "Skin");
    const auto entry = skin::normalizeEntryPath(
        *package.package,
        "skin/trait-" + std::to_string(trait.skinType) + ".luaskin");
    settings.presentation().skin.selectedSkinEntries.emplace(trait.skinType, *entry.entry);
    settings.presentation().skin.entries.emplace(*entry.entry, skin::EntryProfileSettings{});
    expectedSelections.emplace(trait.skinType, *entry.entry);
  }

  std::string error;
  expect(AppSettingsStore::Save(path, settings, error),
         "all skin target selections save: " + error);
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded,
         "all skin target selections load after restart");
  expect(loaded.settings.presentation().skin.selectedSkinEntries == expectedSelections,
         "restart preserves every selected skin target, including results");
  expect(loaded.settings.presentation().skin.selected7KeyEntry == expectedSelections.at(0),
         "the legacy alias remains a derived projection of only the 7K trait");
}

void testBpmGuideAssistOptionPersists() {
  TempDirectory temp;
  const auto path = temp.path() / "settings.json";
  AppSettings settings;
  settings.selectedAssistOption = "bpm guide";
  settings.sanitize();
  expect(settings.selectedAssistOption == "BPM-GUIDE",
         "BPM Guide normalizes to its canonical assist-option ID");

  std::string error;
  expect(AppSettingsStore::Save(path, settings, error),
         "BPM Guide settings save succeeds: " + error);
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded &&
             loaded.settings.selectedAssistOption == "BPM-GUIDE",
         "BPM Guide survives settings round trip");

  settings.selectedAssistOption = assist_options::kDragBpmGuide;
  expect(AppSettingsStore::Save(path, settings, error),
         "combined assists save successfully: " + error);
  const auto combined = AppSettingsStore::Load(path);
  const auto &option = combined.settings.selectedAssistOption;
  expect(combined.status == AppSettingsLoadStatus::Loaded &&
             option == "DRAG+BPM-GUIDE" && assist_options::isDragMode(option) &&
             assist_options::isBpmGuide(option),
         "Drag and BPM Guide stay enabled together after reload");
}

void testSchemaThreeMigrationDisablesCompatibility() {
  TempDirectory temp;
  const auto path = temp.path() / "schema3.json";
  writeFile(path, R"({"schemaVersion":3,"audioOffsetMs":11})");
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded,
         "schema 3 settings migrate to the current schema");
  expect(!loaded.settings.presentation().skin.gameplayCompatibilityEnabled,
         "schema 3 migration disables compatibility");
  expect(loaded.settings.skinSafetyLevel == skin::SkinSafetyLevel::Standard,
         "schema 3 migration defaults skin safety to Standard");
  expect(!loaded.settings.presentation().skin.selected7KeyEntry.has_value(),
         "schema 3 migration has no selected gameplay skin");
  expect(loaded.settings.presentation().skin.entries.empty(),
         "schema 3 migration starts with no remembered skin entries");
}

void testLegacy7KeySelectionMigratesToTraitSelection() {
  TempDirectory temp;
  const auto path = temp.path() / "legacy-skin.json";
  writeFile(path, R"JSON({
    "schemaVersion": 4,
    "skin": {
      "gameplayCompatibilityEnabled": true,
      "selected7KeyEntry": {"package":"Pack","path":"play/main.luaskin"},
      "entries": [{
        "entry":{"package":"Pack","path":"play/main.luaskin"},
        "settings":{}
      }]
    }
  })JSON");

  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded,
         "legacy gameplay skin selection loads");
  const auto selection = loaded.settings.presentation().skin.selectedSkinEntries.find(0);
  expect(selection != loaded.settings.presentation().skin.selectedSkinEntries.end() &&
             loaded.settings.presentation().skin.selected7KeyEntry == selection->second &&
             loaded.settings.presentation().skin.gameplayCompatibilityEnabled,
         "enabled legacy 7K selection migrates to the 7K trait");

  std::string error;
  expect(AppSettingsStore::Save(path, loaded.settings, error),
         "migrated settings save: " + error);
  const auto persisted = readFile(path);
  expect(persisted.find("\"selectedSkinEntries\"") != std::string::npos &&
             persisted.find("\"selected7KeyEntry\"") == std::string::npos,
         "migration rewrites the selection using the trait map only");
}

void testSkinSettingsRejectUntrustedIdentityAndSanitizeBounds() {
  TempDirectory temp;
  const auto path = temp.path() / "skin.json";
  writeFile(path, R"JSON({
    "schemaVersion": 4,
    "skin": {
      "gameplayCompatibilityEnabled": true,
      "selected7KeyEntry": {"package":"Pack","path":"play/main.luaskin","collisionKey":"forged"},
      "entries": [{
        "entry":{"package":"Pack","path":"play/main.luaskin","collisionKey":"forged"},
        "settings":{
          "options":{"ok":7},
          "filePaths":{"file":"parts/a.png"},
          "offsets":{"offset":{"x":-99999,"y":99999,"w":1,"h":2,"r":3,"a":4}},
          "viewport":{"mode":"bogus","customBase":"bogus","scaleX":1e100,"scaleY":-2,"translateX":1e100,"translateY":-1e100}
        }
      }]
    }
  })JSON");
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded,
         "schema 4 skin settings migrate and load");
  expect(loaded.settings.presentation().skin.selected7KeyEntry.has_value() &&
             loaded.settings.presentation().skin.entries.size() == 1,
         "valid typed selection and matching entry survive");
  if (loaded.settings.presentation().skin.selected7KeyEntry) {
    const auto &id = *loaded.settings.presentation().skin.selected7KeyEntry;
    expect(id.package.collisionKey == "pack" &&
               id.collisionKey == "pack/play/main.luaskin",
           "collision keys are rederived rather than trusted from JSON");
    const auto &entry = loaded.settings.presentation().skin.entries.at(id);
    expect(entry.offsets.at("offset").x == -99999 &&
               entry.offsets.at("offset").y == 99999,
           "offset components preserve their authored integer values");
    expect(entry.viewport.mode == skin::ViewportMode::Fit &&
               entry.viewport.customBase == skin::CustomViewportBase::Fit &&
               entry.viewport.scaleX == 1.0F && entry.viewport.scaleY == 1.0F &&
               entry.viewport.translateX == 0.0F &&
               entry.viewport.translateY == 0.0F,
           "invalid viewport enums and transforms reset deterministically");
  }
}

void testSkinPlayAreaBottomPaddingDefaultsAndBounds() {
  TempDirectory temp;
  const auto path = temp.path() / "settings.json";
  AppSettings settings;
  const auto package = skin::normalizePackageId("PaddingSkin");
  const auto entry = *skin::normalizeEntryPath(*package.package, "play.luaskin").entry;
  auto &viewport = settings.presentation().skin.entries[entry].viewport;
  viewport.centerPlayArea = true;
  viewport.playAreaZoom = 1.5F;
  viewport.playAreaBottomPaddingPercent = 12.5F;
  std::string error;
  expect(AppSettingsStore::Save(path, settings, error), error);
  auto document = nlohmann::json::parse(readFile(path));
  document["presentations"]["landscape"]["skin"]["entries"][0]
          ["settings"]["viewport"].erase("playAreaBottomPaddingPercent");
  document["presentations"]["landscape"]["skin"]["entries"][0]
          ["settings"].erase("fastSlowCriteria");
  document["presentations"]["landscape"]["skin"]["entries"][0]
          ["settings"].erase("millisecondsCriteria");
  writeFile(path, document.dump());
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.settings.presentation().skin.entries.at(entry).millisecondsCriteria ==
             AppSettings::JudgementTimingDisplayCriteria::GreatOrBelow,
         "existing skins default millisecond timing to GREAT or below");
  expect(loaded.settings.presentation().skin.entries.at(entry).fastSlowCriteria ==
             AppSettings::JudgementTimingDisplayCriteria::GreatOrBelow,
         "existing skin profiles default FAST/SLOW to GREAT or below");
  settings.presentation().skin.entries.at(entry).fastSlowCriteria =
      static_cast<AppSettings::JudgementTimingDisplayCriteria>(99);
  settings.presentation().skin.entries.at(entry).millisecondsCriteria =
      static_cast<AppSettings::JudgementTimingDisplayCriteria>(99);
  settings.sanitize();
  expect(settings.presentation().skin.entries.at(entry).fastSlowCriteria ==
             AppSettings::JudgementTimingDisplayCriteria::GreatOrBelow,
         "invalid FAST/SLOW criteria fall back to GREAT or below");
  expect(settings.presentation().skin.entries.at(entry).millisecondsCriteria ==
             AppSettings::JudgementTimingDisplayCriteria::GreatOrBelow,
         "invalid millisecond criteria default to GREAT or below");
  const auto &migrated = loaded.settings.presentation().skin.entries.at(entry).viewport;
  expect(migrated.playAreaBottomPaddingPercent == 0.0F &&
             migrated.centerPlayArea && migrated.playAreaZoom == 1.5F,
         "missing bottom padding preserves the existing framed viewport with zero padding");
  for (const auto &[input, expected] : {
           std::pair{-1.0F, 0.0F}, std::pair{80.0F, 50.0F},
           std::pair{12.5F, 12.5F},
           std::pair{std::numeric_limits<float>::quiet_NaN(), 0.0F},
           std::pair{std::numeric_limits<float>::infinity(), 0.0F}}) {
    settings.presentation().skin.entries.at(entry).viewport.playAreaBottomPaddingPercent = input;
    settings.sanitize();
    expect(settings.presentation().skin.entries.at(entry).viewport.playAreaBottomPaddingPercent == expected,
           "bottom padding sanitizes to a finite percentage from zero to fifty");
  }
}

void testSkinSettingsDeterministicallyEnforceFixedLimits() {
  AppSettings settings;
  settings.presentation().skin.gameplayCompatibilityEnabled = true;
  for (int index = 99; index >= 0; --index) {
    const auto package =
        skin::normalizePackageId("package-" + std::to_string(index));
    const auto entry =
        skin::normalizeEntryPath(*package.package, "main.luaskin");
    skin::EntryProfileSettings remembered;
    for (int key = 299; key >= 0; --key) {
      const std::string name = "key-" + std::to_string(key + 1000);
      remembered.options[name] = key;
      remembered.filePaths[name] = "parts/" + std::to_string(key) + ".png";
      remembered.offsets[name] = {
          .x = key, .y = key, .w = key, .h = key, .r = key, .a = key};
    }
    remembered.options[std::string(129, 'x')] = 1;
    remembered.filePaths["absolute"] = "/Users/example/secret.png";
    settings.presentation().skin.entries[*entry.entry] = std::move(remembered);
  }
  settings.presentation().skin.sanitize();
  expect(settings.presentation().skin.entries.size() == 100,
         "skin profile retains every valid entry without an app-defined limit");
  expect(settings.presentation().skin.entries.begin()->first.package.directoryName ==
             "package-0",
         "entry truncation is deterministic map order");
  for (const auto &[entry, remembered] : settings.presentation().skin.entries) {
    (void)entry;
    expect(remembered.options.size() == 301 &&
               remembered.filePaths.size() == 300 &&
               remembered.offsets.size() == 300,
           "each configuration map retains every valid authored declaration");
    expect(!remembered.filePaths.contains("absolute"),
           "host filesystem paths are never retained in profile settings");
  }
}

void testHostileSkinJsonIsBoundedDuringDecode() {
  TempDirectory temp;
  const auto path = temp.path() / "hostile-skin.json";
  nlohmann::json entries = nlohmann::json::array();
  for (int entryIndex = 0; entryIndex < 70; ++entryIndex) {
    nlohmann::json options = nlohmann::json::object();
    nlohmann::json files = nlohmann::json::object();
    nlohmann::json offsets = nlohmann::json::object();
    for (int keyIndex = 0; keyIndex < 270; ++keyIndex) {
      const std::string key = "key-" + std::to_string(keyIndex + 1000);
      options[key] = keyIndex;
      files[key] = "parts/" + std::to_string(keyIndex) + ".png";
      offsets[key] = {{"x", keyIndex}};
    }
    options[std::string(129, 'k')] = 1;
    files["000-oversized-value"] = std::string(1025, 'v');
    entries.push_back({{"entry",
                        {{"package", "Package-" + std::to_string(entryIndex)},
                         {"path", "play/main.luaskin"}}},
                       {"settings",
                        {{"options", std::move(options)},
                         {"filePaths", std::move(files)},
                         {"offsets", std::move(offsets)}}}});
  }
  entries.push_back(
      {{"entry",
        {{"package", std::string(129, 'p')}, {"path", "main.luaskin"}}},
       {"settings", nlohmann::json::object()}});
  nlohmann::json document = {
      {"schemaVersion", 4},
      {"skin",
       {{"gameplayCompatibilityEnabled", false},
        {"selected7KeyEntry", nullptr},
        {"entries", std::move(entries)}}},
  };
  writeFile(path, document.dump());

  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded &&
             loaded.settings.presentation().skin.entries.size() == 70,
         "skin JSON retains every valid persisted entry without an app-defined "
         "count limit");
  if (!loaded.settings.presentation().skin.entries.empty()) {
    const auto &settings = loaded.settings.presentation().skin.entries.begin()->second;
    expect(settings.options.size() == 271 && settings.filePaths.size() == 271 &&
               settings.offsets.size() == 270,
           "skin JSON retains every valid persisted configuration declaration");
    expect(settings.filePaths.contains("000-oversized-value") &&
               settings.filePaths.at("000-oversized-value").size() == 1025,
           "valid Beatoraja file selections are not rejected by an app-defined "
           "text limit");
  }
  expect(!hasDiagnostic(loaded.diagnostics, "options", "limit") &&
             !hasDiagnostic(loaded.diagnostics, "filePaths", "limit") &&
             !hasDiagnostic(loaded.diagnostics, "offsets", "limit"),
         "configuration persistence does not impose count limits absent from "
         "Beatoraja");
}

void testSkinEntryCollisionKeysDeduplicateDeterministically() {
  const auto upperPackage = skin::normalizePackageId("Pack");
  const auto lowerPackage = skin::normalizePackageId("pack");
  const auto upperEntry =
      skin::normalizeEntryPath(*upperPackage.package, "play/main.luaskin");
  const auto lowerEntry =
      skin::normalizeEntryPath(*lowerPackage.package, "play/main.luaskin");
  expect(upperEntry.entry->collisionKey == lowerEntry.entry->collisionKey,
         "collision fixture has one derived case-fold identity");

  skin::SkinProfileSettings direct;
  direct.entries[*lowerEntry.entry].options["variant"] = 2;
  direct.entries[*upperEntry.entry].options["variant"] = 1;
  direct.selected7KeyEntry = *lowerEntry.entry;
  direct.gameplayCompatibilityEnabled = true;
  direct.sanitize();
  expect(direct.entries.size() == 1 &&
             direct.entries.begin()->first.package.directoryName == "Pack" &&
             direct.entries.begin()->second.options.at("variant") == 1 &&
             direct.selected7KeyEntry == direct.entries.begin()->first,
         "sanitize keeps the lexically first derived collision and remaps "
         "selection");

  TempDirectory temp;
  const auto path = temp.path() / "collision-skin.json";
  writeFile(path, R"JSON({
    "schemaVersion":4,
    "skin":{
      "gameplayCompatibilityEnabled":true,
      "selected7KeyEntry":{"package":"pack","path":"play/main.luaskin"},
      "entries":[
        {"entry":{"package":"pack","path":"play/main.luaskin"},"settings":{"options":{"variant":2}}},
        {"entry":{"package":"Pack","path":"play/main.luaskin"},"settings":{"options":{"variant":1}}}
      ]
    }
  })JSON");
  const auto loaded = AppSettingsStore::Load(path);
  expect(
      loaded.status == AppSettingsLoadStatus::Loaded &&
          loaded.settings.presentation().skin.entries.size() == 1 &&
          loaded.settings.presentation().skin.entries.begin()->first.package.directoryName ==
              "Pack" &&
          loaded.settings.presentation().skin.entries.begin()->second.options.at("variant") ==
              1 &&
          loaded.settings.presentation().skin.selected7KeyEntry ==
              loaded.settings.presentation().skin.entries.begin()->first,
      "JSON load deduplicates derived collisions independent of array "
      "order");
}

std::string nfcAliasKey(int variant) {
  std::string key = "alias-";
  for (int bit = 0; bit < 9; ++bit) {
    key += (variant & (1 << bit)) != 0 ? "\xC3\xA9" : "e\xCC\x81";
  }
  return key;
}

std::string caseAliasPackage(int variant) {
  std::string package = "ALIASPKG";
  for (int bit = 0; bit < 8; ++bit) {
    if ((variant & (1 << bit)) != 0) {
      package[static_cast<std::size_t>(bit)] =
          static_cast<char>(package[static_cast<std::size_t>(bit)] - 'A' + 'a');
    }
  }
  return package;
}

void testDecodeBoundsDerivedUniqueIdentitiesBeforeAllocatingValues() {
  TempDirectory temp;
  const auto path = temp.path() / "unique-bounds-skin.json";
  nlohmann::json entries = nlohmann::json::array();
  nlohmann::json options = nlohmann::json::object();
  nlohmann::json files = nlohmann::json::object();
  nlohmann::json offsets = nlohmann::json::object();
  for (int alias = 0; alias < 257; ++alias) {
    const auto key = nfcAliasKey(alias);
    options[key] = alias;
    files[key] = alias == 0 ? "winner.png" : "other.png";
    offsets[key] = {{"x", alias == 0 ? 123 : alias}};
  }
  options["zzzz-later-unique"] = 9001;
  files["zzzz-later-unique"] = "later.png";
  offsets["zzzz-later-unique"] = {{"x", 321}};
  entries.push_back(
      {{"entry", {{"package", "AAA-NESTED"}, {"path", "play/main.luaskin"}}},
       {"settings",
        {{"options", std::move(options)},
         {"filePaths", std::move(files)},
         {"offsets", std::move(offsets)}}}});
  for (int alias = 0; alias < 65; ++alias) {
    entries.push_back({{"entry",
                        {{"package", caseAliasPackage(alias)},
                         {"path", "play/main.luaskin"}}},
                       {"settings", {{"options", {{"entryWinner", alias}}}}}});
  }
  entries.push_back(
      {{"entry", {{"package", "zzzz-unique"}, {"path", "play/main.luaskin"}}},
       {"settings", {{"options", {{"selected", 1}}}}}});
  nlohmann::json document = {
      {"schemaVersion", 4},
      {"skin",
       {{"gameplayCompatibilityEnabled", true},
        {"selected7KeyEntry",
         {{"package", "zzzz-unique"}, {"path", "play/main.luaskin"}}},
        {"entries", std::move(entries)}}},
  };
  writeFile(path, document.dump());

  const auto loaded = AppSettingsStore::Load(path);
  const auto selectedPackage = skin::normalizePackageId("zzzz-unique");
  const auto selectedEntry =
      skin::normalizeEntryPath(*selectedPackage.package, "play/main.luaskin");
  const auto aliasPackage = skin::normalizePackageId("ALIASPKG");
  const auto aliasEntry =
      skin::normalizeEntryPath(*aliasPackage.package, "play/main.luaskin");
  const auto nestedPackage = skin::normalizePackageId("AAA-NESTED");
  const auto nestedEntry =
      skin::normalizeEntryPath(*nestedPackage.package, "play/main.luaskin");
  const auto selected = loaded.settings.presentation().skin.entries.find(*selectedEntry.entry);
  const auto winner = loaded.settings.presentation().skin.entries.find(*aliasEntry.entry);
  const auto nested = loaded.settings.presentation().skin.entries.find(*nestedEntry.entry);
  const std::string normalizedAlias = "alias-"
                                      "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9"
                                      "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9";
  expect(loaded.status == AppSettingsLoadStatus::Loaded &&
             loaded.settings.presentation().skin.entries.size() == 3 &&
             loaded.settings.presentation().skin.selected7KeyEntry == selectedEntry.entry &&
             selected != loaded.settings.presentation().skin.entries.end() &&
             winner != loaded.settings.presentation().skin.entries.end() &&
             nested != loaded.settings.presentation().skin.entries.end(),
         "entry bounds count derived collision identities so a later unique "
         "selected entry survives duplicate aliases");
  if (nested != loaded.settings.presentation().skin.entries.end()) {
    expect(nested->second.options.size() == 2 &&
               nested->second.options.at(normalizedAlias) == 0 &&
               nested->second.options.at("zzzz-later-unique") == 9001 &&
               nested->second.filePaths.size() == 2 &&
               nested->second.filePaths.at(normalizedAlias) == "winner.png" &&
               nested->second.filePaths.at("zzzz-later-unique") ==
                   "later.png" &&
               nested->second.offsets.size() == 2 &&
               nested->second.offsets.at(normalizedAlias).x == 123 &&
               nested->second.offsets.at("zzzz-later-unique").x == 321,
           "nested bounds count NFC identities, keep the lexical alias "
           "winner, and retain later unique values");
  }
  if (winner != loaded.settings.presentation().skin.entries.end()) {
    expect(winner->second.options.at("entryWinner") == 0,
           "entry collision aliases deterministically keep the lexical "
           "winner's settings");
  }
}

void testScreenOrientationRoundTripAndDefaults() {
  TempDirectory temp;
  const auto path = temp.path() / "settings.json";
  expect(AppSettings{}.screenOrientation == screen_orientation::Mode::Landscape,
         "new settings default to landscape");
  expect(AppSettingsStore::Load(path).settings.screenOrientation == screen_orientation::Mode::Landscape,
         "a first launch without saved settings defaults to landscape");
  for (const auto &[input, expected] :
       {std::pair{nlohmann::json(0), 0}, {nlohmann::json(1), 1},
        {nlohmann::json(2), 2}, {nlohmann::json(99), 1},
        {nlohmann::json("portrait"), 1}, {nlohmann::json(nullptr), 1}}) {
    nlohmann::json document = {{"schemaVersion", AppSettingsStore::kCurrentSchemaVersion}};
    if (!input.is_null()) document["screenOrientation"] = input;
    writeFile(path, document.dump());
    auto loaded = AppSettingsStore::Load(path);
    std::string error;
    expect(AppSettingsStore::Save(path, loaded.settings, error), "save orientation setting");
    const auto saved = nlohmann::json::parse(readFile(path));
    expect(saved.value("screenOrientation", -1) == expected,
           "orientation survives restart; missing and invalid settings default to Landscape");
  }
}

void testQuickRetryRoundTrip() {
  TempDirectory temp;
  const auto path = temp.path() / "quick-retry.json";
  writeFile(path, R"({"schemaVersion":4})");
  auto settings = AppSettingsStore::Load(path).settings;
  expect(!settings.quickRetryEnabled && !settings.quickRetryNewPattern,
         "existing profiles do not automatically retry and default to same pattern");
  expect(settings.quickRetryGauge && settings.quickRetryPacemaker && settings.quickRetryGoals,
         "all retry conditions default on behind the disabled master switch");
  expect(!settings.quickRetryAllConditionsFail, "existing profiles retry on any failed condition");
  settings.quickRetryAllConditionsFail = true;
  settings.quickRetryEnabled = true;
  settings.quickRetryNewPattern = true;
  settings.quickRetryGauge = false;
  settings.quickRetryPacemaker = false;
  settings.quickRetryGoals = false;
  std::string error;
  expect(AppSettingsStore::Save(path, settings, error), "quick retry settings save");
  const auto loaded = AppSettingsStore::Load(path).settings;
  expect(loaded.quickRetryAllConditionsFail, "All failure policy survives settings reload");
  expect(loaded.quickRetryEnabled && loaded.quickRetryNewPattern,
         "quick retry and new pattern survive settings reload");
  expect(!loaded.quickRetryGauge && !loaded.quickRetryPacemaker && !loaded.quickRetryGoals,
         "each disabled retry condition survives settings reload");
}

void testPacemakerDisplayModeRoundTrip() {
  TempDirectory temp;
  const auto path = temp.path() / "pacemaker-display.json";
  writeFile(path, R"({"schemaVersion":4})");
  auto settings = AppSettingsStore::Load(path).settings;
  expect(settings.pacemakerDisplayMode == "pace", "existing profiles retain paced comparison");
  for (const auto *mode : {"score_minus", "score_plus"}) {
    settings.pacemakerDisplayMode = mode;
    std::string error;
    expect(AppSettingsStore::Save(path, settings, error), "pacemaker display mode saves");
    expect(AppSettingsStore::Load(path).settings.pacemakerDisplayMode == mode,
           "pacemaker display mode survives reload");
  }
  settings.pacemakerDisplayMode = "unknown";
  settings.sanitize();
  expect(settings.pacemakerDisplayMode == "pace", "invalid display mode falls back to Pace");
}

void testIpadGestureReminderRoundTrip() {
  TempDirectory temp;
  expect(AppSettings{}.ipadGestureReminderEnabled,
         "iPad gesture reminder defaults on for newcomers");
  const auto path = temp.path() / "gesture-reminder.json";
  expect(AppSettingsStore::Load(path).settings.ipadGestureReminderEnabled,
         "a fresh profile starts with the reminder enabled");
  writeFile(path, R"({"schemaVersion":4})");
  expect(!AppSettingsStore::Load(path).settings.ipadGestureReminderEnabled,
         "existing profiles without the reminder remain off");
  expect(!AppSettingsStore::LoadLegacyCfg(fixture("legacy-full.cfg"))
              .settings.ipadGestureReminderEnabled,
         "legacy profiles keep the reminder off during migration");
  writeFile(path, R"({"schemaVersion":4,"ipadGestureReminderEnabled":true})");
  const auto loaded = AppSettingsStore::Load(path);
  std::string error;
  expect(AppSettingsStore::Save(path, loaded.settings, error),
         "gesture reminder settings save: " + error);
  const auto document = nlohmann::json::parse(readFile(path));
  expect(document.value("ipadGestureReminderEnabled", false),
         "enabled iPad reminder survives settings restart");
  auto disabled = loaded.settings;
  disabled.ipadGestureReminderEnabled = false;
  expect(AppSettingsStore::Save(path, disabled, error),
         "disabled gesture reminder settings save: " + error);
  expect(!AppSettingsStore::Load(path).settings.ipadGestureReminderEnabled,
         "explicitly disabling the reminder survives settings restart");
}

void testReplayPreferencesSurviveSettingsRoundTrip() {
  TempDirectory temp;
  const auto path = temp.path() / "replay-options.json";
  const nlohmann::json preferences = {
      {"exportFps", 60}, {"exportFullResolution", false},
      {"renderTouchPoints", false}, {"renderGhosts", false},
      {"autoKeySound", true}};
  writeFile(path, nlohmann::json({{"schemaVersion", 3},
                                {"replayPreferences", preferences}}).dump());
  const auto loaded = AppSettingsStore::Load(path);
  std::string error;
  expect(AppSettingsStore::Save(path, loaded.settings, error),
         "replay preferences save: " + error);
  const auto saved = nlohmann::json::parse(readFile(path));
  expect(saved.contains("replayPreferences") &&
             saved["replayPreferences"] == preferences,
         "all five replay choices survive loading and saving settings");
  const auto reloaded = AppSettingsStore::Load(path);
  expect(reloaded.settings.replayPreferences.exportFps == 60 &&
             !reloaded.settings.replayPreferences.exportFullResolution &&
             !reloaded.settings.replayPreferences.renderTouchPoints &&
             !reloaded.settings.replayPreferences.renderGhosts &&
             reloaded.settings.replayPreferences.autoKeySound,
         "saved replay preferences restore after restarting");

  writeFile(path, R"({"schemaVersion":3,"touchVisualizationEnabled":false})");
  const auto old = AppSettingsStore::Load(path);
  expect(old.settings.replayPreferences.exportFps == 120 &&
             old.settings.replayPreferences.exportFullResolution &&
             !old.settings.replayPreferences.renderTouchPoints &&
             old.settings.replayPreferences.renderGhosts &&
             !old.settings.replayPreferences.autoKeySound,
         "old settings inherit touch visualization and keep other replay defaults");
  writeFile(path, R"({"schemaVersion":3,"replayPreferences":{
      "exportFps":75,"exportFullResolution":"bad","renderGhosts":false}})");
  const auto malformed = AppSettingsStore::Load(path);
  expect(malformed.settings.replayPreferences.exportFps == 120 &&
             malformed.settings.replayPreferences.exportFullResolution &&
             !malformed.settings.replayPreferences.renderGhosts,
         "invalid replay settings use supported defaults without losing valid fields");
}

void testFindBmsArchivePreferenceDefaultsAndRoundTrips() {
  AppSettings defaults;
  expect(!defaults.findBmsSkipUnarchivingForNonSolidArchives,
         "Find BMS archive preservation defaults off");

  TempDirectory temp;
  const auto missingPath = temp.path() / "missing-find-bms-option.json";
  writeFile(missingPath, R"({"schemaVersion":3})");
  const auto missing = AppSettingsStore::Load(missingPath);
  expect(missing.status == AppSettingsLoadStatus::Loaded &&
             !missing.settings.findBmsSkipUnarchivingForNonSolidArchives,
         "old settings without the field retain the false default");

  const auto enabledPath = temp.path() / "enabled-find-bms-option.json";
  AppSettings enabled;
  enabled.findBmsSkipUnarchivingForNonSolidArchives = true;
  std::string error;
  expect(AppSettingsStore::Save(enabledPath, enabled, error),
         "Find BMS preference saves: " + error);
  const auto loaded = AppSettingsStore::Load(enabledPath);
  expect(loaded.status == AppSettingsLoadStatus::Loaded &&
             loaded.settings.findBmsSkipUnarchivingForNonSolidArchives,
         "Find BMS preference survives a JSON round trip");
  expect(readFile(enabledPath)
                 .find("\"findBmsSkipUnarchivingForNonSolidArchives\": true") !=
             std::string::npos,
         "saved JSON contains the Find BMS preference");
}

void testJudgementIndicatorColorization() {
  using namespace judgement_indicator;
  Colorization settings;
  for (const auto mode : {ColorizationMode::Default, ColorizationMode::PerJudgement,
                          ColorizationMode::PerRange}) {
    settings.mode = mode;
    for (int judge = PGreat; judge <= Poor; ++judge) {
      for (const long long timing : {-500'000LL, -20'000LL, 0LL, 60'000LL, 150'000LL}) {
        const auto style = resolveEventStyle(settings, static_cast<Judgement>(judge), timing);
        expect(style.visible && style.color.value_or(defaultEventColor(static_cast<Judgement>(judge))) ==
                   defaultEventColor(static_cast<Judgement>(judge)),
               "unmodified custom modes exactly preserve default event appearance");
      }
    }
  }
  settings.mode = ColorizationMode::PerJudgement;
  settings.judgements[Great] = {false, 0x123456U};
  expect(!resolveEventStyle(settings, Great, 0).visible &&
             resolveEventStyle(settings, Good, 0).visible,
         "judgement visibility overrides are independent");
  settings.mode = ColorizationMode::Default;
  expect(resolveEventStyle(settings, Great, 0).visible,
         "default mode ignores retained custom rules");
  settings.mode = ColorizationMode::PerRange;
  settings.ranges = {{-31, 12, {false, 0xABCDEFU}},
                     {12, 70, {true, 0x123456U}}};
  expect(!resolveEventStyle(settings, Great, -31'000).visible &&
             !resolveEventStyle(settings, Great, 11'999).visible &&
             resolveEventStyle(settings, Great, 12'000).color == 0x123456U &&
             !resolveEventStyle(settings, Great, 70'000).color.has_value(),
         "asymmetric ranges use inclusive lower/exclusive upper bounds");
  expect(!resolveEventStyle(settings, Great, -31'001).visible &&
             !resolveEventStyle(settings, Great, 70'000).visible,
         "uncovered outer timings are automatically hidden");
  settings.ranges[1].fromMilliseconds = 20;
  expect(resolveEventStyle(settings, Great, 15'000) == EventStyle{},
         "interior gaps inherit the default rule");
  auto edited = settings;
  edited.ranges.clear();
  expect(!resolveEventStyle(edited, Great, 0).visible,
         "removing every range hides every timing event");
  expect(addColorRange(edited) && edited.ranges.size() == 1 &&
             edited.ranges.front().style == EventStyle{},
         "adding a range to an empty list inherits default appearance");
  expect(addColorRange(edited) && edited.ranges.size() == 2 &&
             edited.ranges[0].toMilliseconds == edited.ranges[1].fromMilliseconds,
         "adding to a full interval splits it without overlap");
  edited.ranges = {{-3000, -2000, {}}, {40, 60, {}}, {-30, 20, {}}, {10, 50, {}}};
  sanitizeColorization(edited);
  expect(edited.ranges.size() == 2 && edited.ranges[0].fromMilliseconds == -30 &&
             edited.ranges[1].fromMilliseconds == 40,
         "invalid and overlapping ranges are removed and survivors sorted");
  settings.outerRange = {true, 0xFEDCBAU};
  expect(resolveEventStyle(settings, Good, -31'001) == settings.outerRange &&
             resolveEventStyle(settings, Bad, 70'000) == settings.outerRange,
         "fixed outer range supports editable visibility and color on both sides");
  AppSettings app;
  app.presentation().judgementIndicatorColorization = settings;
  TempDirectory temp;
  const auto path = temp.path() / "indicator-colors.json";
  std::string error;
  expect(AppSettingsStore::Save(path, app, error), "save indicator colors");
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.settings.presentation().judgementIndicatorColorization == settings,
         "mode, judgement overrides and range rules survive restart");
  expect(loaded.settings.presentation(AppSettings::PresentationOrientation::Portrait)
             .judgementIndicatorColorization == Colorization{},
         "colorization remains independent by orientation");
}

void testJudgementIndicatorDimensions() {
  AppSettings settings;
  auto &presentation = settings.presentation();
  expect(presentation.judgementIndicatorLineThicknessPercent == 100,
         "indicator dimension defaults preserve existing geometry");
  presentation.judgementIndicatorLineThicknessPercent = 900;
  expect(presentation.judgementIndicatorEventHeightPercent == 100,
         "indicator dimension defaults preserve existing geometry");
  presentation.judgementIndicatorEventHeightPercent = 900;
  expect(presentation.judgementIndicatorEventThicknessPercent == 100,
         "indicator dimension defaults preserve existing geometry");
  presentation.judgementIndicatorEventThicknessPercent = 900;
  settings.sanitize();
  expect(presentation.judgementIndicatorLineThicknessPercent == 400,
         "indicator dimension is bounded");
  expect(presentation.judgementIndicatorEventHeightPercent == 400,
         "indicator dimension is bounded");
  expect(presentation.judgementIndicatorEventThicknessPercent == 400,
         "indicator dimension is bounded");
  TempDirectory temp;
  const auto path = temp.path() / "indicator-dimensions.json";
  settings.presentation(AppSettings::PresentationOrientation::Portrait).judgementIndicatorLineThicknessPercent = -1;
  settings.presentation(AppSettings::PresentationOrientation::Portrait).judgementIndicatorEventHeightPercent = -1;
  settings.presentation(AppSettings::PresentationOrientation::Portrait).judgementIndicatorEventThicknessPercent = -1;
  settings.sanitize();
  std::string error;
  expect(AppSettingsStore::Save(path, settings, error), "save indicator dimensions");
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.settings.presentation(AppSettings::PresentationOrientation::Portrait).judgementIndicatorLineThicknessPercent == 25,
         "portrait dimension clamps independently and survives restart");
  expect(loaded.settings.presentation(AppSettings::PresentationOrientation::Portrait).judgementIndicatorEventHeightPercent == 25,
         "portrait dimension clamps independently and survives restart");
  expect(loaded.settings.presentation(AppSettings::PresentationOrientation::Portrait).judgementIndicatorEventThicknessPercent == 25,
         "portrait dimension clamps independently and survives restart");

  expect(loaded.settings.presentation().judgementIndicatorLineThicknessPercent == 400,
         "indicator dimension survives restart");
  expect(loaded.settings.presentation().judgementIndicatorEventHeightPercent == 400,
         "indicator dimension survives restart");
  expect(loaded.settings.presentation().judgementIndicatorEventThicknessPercent == 400,
         "indicator dimension survives restart");
}

void testJudgementIndicatorRangeDefaultsAndSanitization() {
  AppSettings defaults;
  defaults.sanitize();
  expect(defaults.presentation().judgementIndicatorRangeMilliseconds == 180,
         "judgement indicator range defaults to 180 ms");

  AppSettings invalid;
  invalid.presentation().judgementIndicatorRangeMilliseconds = 0;
  invalid.sanitize();
  expect(invalid.presentation().judgementIndicatorRangeMilliseconds == 180,
         "non-positive stored range uses the default");

  AppSettings excessive;
  excessive.presentation().judgementIndicatorRangeMilliseconds = 1001;
  excessive.sanitize();
  expect(excessive.presentation().judgementIndicatorRangeMilliseconds == 1000,
         "stored range clamps to the 1000 ms hard cap");

  TempDirectory temp;
  const auto path = temp.path() / "legacy-range-settings.json";
  writeFile(path, R"({"schemaVersion":3,"audioOffsetMs":12})");
  const auto legacy = AppSettingsStore::Load(path);
  expect(legacy.status == AppSettingsLoadStatus::Loaded,
         "settings written before range configuration still load");
  expect(legacy.settings.presentation().judgementIndicatorRangeMilliseconds == 180,
         "settings without the range field use 180 ms");

  const auto malformedPath = temp.path() / "malformed-range-settings.json";
  writeFile(
      malformedPath,
      R"({"schemaVersion":3,"judgementIndicatorRangeMilliseconds":"wide"})");
  const auto malformed = AppSettingsStore::Load(malformedPath);
  expect(malformed.status == AppSettingsLoadStatus::Loaded,
         "malformed range does not invalidate the settings document");
  expect(malformed.settings.presentation().judgementIndicatorRangeMilliseconds == 180,
         "malformed range falls back to 180 ms");
  expect(hasDiagnostic(malformed.diagnostics,
                       "judgementIndicatorRangeMilliseconds",
                       "expected integer"),
         "malformed range emits a setting diagnostic");
}

void testLaneAngleAcceptsZeroAndPreservesItAcrossRestart() {
  TempDirectory temp;
  for (const float angle : {0.0f, 0.5f, 3.5f}) {
    AppSettings settings;
    settings.presentation().laneAngleDegrees = angle;
    settings.sanitize();
    expect(settings.presentation().laneAngleDegrees == angle,
           "lane angles below four degrees remain selectable");
    const auto path = temp.path() / "lane-angle.json";
    std::string error;
    expect(AppSettingsStore::Save(path, settings, error),
           "lane angle saves: " + error);
    const auto loaded = AppSettingsStore::Load(path);
    expect(loaded.status == AppSettingsLoadStatus::Loaded &&
               loaded.settings.presentation().laneAngleDegrees == angle,
           "low lane angles survive an application restart");
  }
  AppSettings belowMinimum;
  belowMinimum.presentation().laneAngleDegrees = -1.0f;
  belowMinimum.sanitize();
  expect(belowMinimum.presentation().laneAngleDegrees == 0.0f,
         "negative lane angles clamp to zero");
}

void testBeatorajaStartSelectDurationRange() {
  AppSettings lower;
  lower.visibleTimeDurationMilliseconds = 0;
  lower.sanitize();
  expect(lower.visibleTimeDurationMilliseconds == 1,
         "Start/Select duration preserves Beatoraja's minimum of one");

  AppSettings upper;
  upper.visibleTimeDurationMilliseconds = 20'000;
  upper.sanitize();
  expect(upper.visibleTimeDurationMilliseconds == 10'000,
         "Start/Select duration preserves Beatoraja's maximum of 10000");
}

void testVisibleTimeDurationKeepsBeatorajaMillisecondsCanonical() {
  AppSettings settings;
  settings.visibleTimeDurationMilliseconds = 1'000;
  settings.sanitize();
  expect(settings.visibleTimeGreenNumber() == 600,
         "1000 ms derives the Beatoraja green number 600");

  settings.visibleTimeDurationMilliseconds = 1'001;
  settings.sanitize();
  expect(settings.visibleTimeDurationMilliseconds == 1'001,
         "an exact millisecond duration is not rounded through green number");
  expect(settings.visibleTimeGreenNumber() == 600,
         "green number uses IntegerPropertyFactory's integer duration * 3 / 5");

  settings.setVisibleTimeGreenNumber(2);
  expect(settings.visibleTimeDurationMilliseconds == 4 &&
             settings.visibleTimeGreenNumber() == 2,
         "green input selects the smallest millisecond duration with that green value");
}

void testGameplayRulesetDefaultsMigrationAndValidation() {
  expect(AppSettings{}.selectedGameplayRuleset == "lr2",
         "new settings default gameplay to LR2");

  TempDirectory temp;
  const auto schema2Path = temp.path() / "schema-2.json";
  writeFile(schema2Path,
            R"({"schemaVersion":2,"selectedPlayOption":"MIRROR"})");
  const auto migrated = AppSettingsStore::Load(schema2Path);
  expect(migrated.status == AppSettingsLoadStatus::Loaded,
         "schema-2 settings migrate to schema 3");
  expect(migrated.settings.selectedGameplayRuleset == "lr2",
         "schema-2 migration inserts the LR2 default");
  expect(migrated.settings.selectedPlayOption == "MIRROR",
         "ruleset migration preserves unrelated settings");

  const auto missingPath = temp.path() / "missing-ruleset.json";
  writeFile(missingPath, R"({"schemaVersion":3})");
  const auto missing = AppSettingsStore::Load(missingPath);
  expect(missing.status == AppSettingsLoadStatus::Loaded &&
             missing.settings.selectedGameplayRuleset == "lr2",
         "a current document missing the field still defaults to LR2");

  const auto validPath = temp.path() / "beatoraja.json";
  writeFile(validPath,
            R"({"schemaVersion":3,"selectedGameplayRuleset":"beatoraja"})");
  const auto valid = AppSettingsStore::Load(validPath);
  expect(valid.status == AppSettingsLoadStatus::Loaded &&
             valid.settings.selectedGameplayRuleset == "beatoraja",
         "a valid Beatoraja selection survives loading");

  const auto invalidPath = temp.path() / "invalid-ruleset.json";
  writeFile(
      invalidPath,
      R"({"schemaVersion":3,"selectedGameplayRuleset":"future-ruleset"})");
  const auto invalid = AppSettingsStore::Load(invalidPath);
  expect(invalid.status == AppSettingsLoadStatus::Loaded &&
             invalid.settings.selectedGameplayRuleset == "lr2",
         "an invalid ruleset selection falls back to LR2");
  expect(hasDiagnostic(invalid.diagnostics, "selectedGameplayRuleset",
                       "lr2 or beatoraja"),
         "invalid ruleset emits a field-specific diagnostic");
  expect(std::ranges::none_of(
             invalid.diagnostics,
             [](const std::string &diagnostic) {
               return diagnostic.find("api") != std::string::npos ||
                      diagnostic.find("secret") != std::string::npos ||
                      diagnostic.find("selectedGaugeType") != std::string::npos;
             }),
         "ruleset diagnostics mention neither secrets nor unrelated fields");

  std::istringstream legacyValid("selected_gameplay_ruleset=beatoraja\n");
  const auto parsedValid =
      AppSettingsStore::LoadLegacyCfgStreamForTesting(legacyValid);
  expect(parsedValid.status == AppSettingsLoadStatus::Loaded &&
             parsedValid.settings.selectedGameplayRuleset == "beatoraja",
         "manual legacy CFG can select Beatoraja");
  std::istringstream legacyMissing("selected_play_option=RANDOM\n");
  const auto parsedMissing =
      AppSettingsStore::LoadLegacyCfgStreamForTesting(legacyMissing);
  expect(parsedMissing.settings.selectedGameplayRuleset == "lr2",
         "legacy CFG without a ruleset remains LR2");
}

void testIrDefaultsMigrationAndOriginSanitization() {
  AppSettings defaults;
  const auto defaultProvider = defaults.irProviders.find("tachi");
  expect(defaultProvider != defaults.irProviders.end(),
         "settings include the stable Tachi provider by default");
  if (defaultProvider != defaults.irProviders.end()) {
    expect(!defaultProvider->second.enabled &&
               !defaultProvider->second.autoSubmit &&
               defaultProvider->second.serverOrigin == "https://boku.tachi.ac",
           "Tachi defaults are disabled with the production origin");
  }

  TempDirectory temp;
  const auto migratedPath = temp.path() / "schema-1.json";
  writeFile(migratedPath, R"({"schemaVersion":1,"audioOffsetMs":17})");
  const auto migrated = AppSettingsStore::Load(migratedPath);
  expect(migrated.status == AppSettingsLoadStatus::Loaded,
         "schema-1 settings migrate to schema 2");
  expect(migrated.settings.audioOffsetMs == 17,
         "schema-1 migration preserves existing settings");
  expect(migrated.settings.irProviders.at("tachi") == ir::IrProviderSettings{},
         "schema-1 migration inserts default Tachi settings");

  const auto normalizedPath = temp.path() / "normalized.json";
  writeFile(
      normalizedPath,
      R"({"schemaVersion":2,"ir":{"providers":{"tachi":{"enabled":true,"autoSubmit":true,"serverOrigin":"HTTPS://BOKU.TACHI.AC:443/"}}}})");
  const auto normalized = AppSettingsStore::Load(normalizedPath);
  expect(normalized.status == AppSettingsLoadStatus::Loaded,
         "valid provider settings load");
  expect(normalized.settings.irProviders.at("tachi").serverOrigin ==
             "https://boku.tachi.ac",
         "origin normalization lowercases and removes default syntax");

  const auto insecurePath = temp.path() / "insecure-origin.json";
  writeFile(
      insecurePath,
      R"({"schemaVersion":2,"ir":{"providers":{"tachi":{"enabled":true,"autoSubmit":true,"serverOrigin":"http://LOCALHOST:80/"}}}})");
  const auto insecure = AppSettingsStore::Load(insecurePath);
  expect(insecure.status == AppSettingsLoadStatus::Loaded &&
             insecure.settings.irProviders.at("tachi").serverOrigin ==
                 "http://localhost" &&
             !insecure.settings.irProviders.at("tachi").autoSubmit,
         "HTTP origins remain stored but automatic authenticated work is "
         "disabled");

  const auto invalidPath = temp.path() / "invalid-origin.json";
  writeFile(
      invalidPath,
      R"({"schemaVersion":2,"ir":{"providers":{"tachi":{"enabled":true,"autoSubmit":true,"serverOrigin":"https://secret@example.test/path?key=value#fragment"}}}})");
  const auto invalid = AppSettingsStore::Load(invalidPath);
  expect(invalid.status == AppSettingsLoadStatus::Loaded,
         "invalid origin is an individual setting error");
  expect(invalid.settings.irProviders.at("tachi").serverOrigin ==
             "https://boku.tachi.ac",
         "invalid stored origin falls back to production");
  expect(hasDiagnostic(invalid.diagnostics, "serverOrigin", "origin"),
         "invalid stored origin emits a non-secret diagnostic");
  expect(std::ranges::none_of(invalid.diagnostics,
                              [](const std::string &diagnostic) {
                                return diagnostic.find("secret") !=
                                           std::string::npos ||
                                       diagnostic.find("key=value") !=
                                           std::string::npos;
                              }),
         "origin diagnostics do not echo rejected URL contents");

  for (const auto &[input, expected] :
       {std::pair<std::string_view, std::string_view>{"http://LOCALHOST:80/",
                                                      "http://localhost"},
        {"https://Example.Test:444", "https://example.test:444"},
        {"https://[::1]:443/", "https://[::1]"}}) {
    const auto origin = ir::normalizeServerOrigin(input);
    expect(origin && *origin == expected,
           std::string("normalizes origin: ") + std::string(input));
  }
  const std::vector<std::string> rejectedOrigins = {
      "ftp://example.test",
      "https://",
      "https://user@example.test",
      "https://example.test/path",
      "https://example.test?query",
      "https://example.test#fragment",
      "https://example.test\\path",
      std::string("https://example.test/") + std::string(2048, 'x'),
  };
  for (const std::string &input : rejectedOrigins) {
    expect(!ir::normalizeServerOrigin(input),
           "rejects a non-origin server URL");
  }
}

void testPlaybackSelectionSanitizationAndLegacyDefaults() {
  AppSettings rounded;
  rounded.selectedPlaybackRatePercent = 73;
  rounded.selectedPlaybackMode = audio::PlaybackMode::TimeStretch;
  rounded.sanitize();
  expect(rounded.selectedPlaybackRatePercent == 75 &&
             rounded.selectedPlaybackMode == audio::PlaybackMode::TimeStretch,
         "normal-play rate rounds without changing time stretch");

  AppSettings clamped;
  clamped.selectedPlaybackRatePercent = 250;
  clamped.selectedPlaybackMode = static_cast<audio::PlaybackMode>(99);
  clamped.sanitize();
  expect(clamped.selectedPlaybackRatePercent == 200 &&
             clamped.selectedPlaybackMode == audio::PlaybackMode::PitchShift,
         "normal play clamps excessive rates and resets unknown modes");

  AppSettings musicPlayerRounded;
  musicPlayerRounded.musicPlayerPlaybackRatePercent = 73;
  musicPlayerRounded.sanitize();
  expect(musicPlayerRounded.musicPlayerPlaybackRatePercent == 75,
         "music-player rate rounds to the nearest supported step");

  AppSettings invalidMusicPlayerMode;
  invalidMusicPlayerMode.musicPlayerPlaybackMode =
      static_cast<audio::PlaybackMode>(99);
  invalidMusicPlayerMode.sanitize();
  expect(invalidMusicPlayerMode.musicPlayerPlaybackMode ==
             audio::PlaybackMode::PitchShift,
         "invalid music-player mode falls back to pitch shift");

  TempDirectory temp;
  const auto stretchPath = temp.path() / "time-stretch-settings.json";
  std::string error;
  expect(AppSettingsStore::Save(stretchPath, rounded, error),
         "time-stretch settings save");
  const auto restored = AppSettingsStore::Load(stretchPath);
  expect(restored.status == AppSettingsLoadStatus::Loaded &&
             restored.settings.selectedPlaybackRatePercent == 75 &&
             restored.settings.selectedPlaybackMode == audio::PlaybackMode::TimeStretch &&
             restored.settings.musicPlayerPlaybackMode == audio::PlaybackMode::PitchShift,
         "gameplay time stretch round-trips independently of music player mode");

  const auto path = temp.path() / "legacy-neutral-settings.json";
  writeFile(path, R"({"schemaVersion":1,"audioOffsetMs":12})");
  const auto legacy = AppSettingsStore::Load(path);
  expect(legacy.status == AppSettingsLoadStatus::Loaded,
         "settings written before normal-play controls still load");
  expect(legacy.settings.selectedPlaybackRatePercent == 100,
         "legacy settings default to neutral playback rate");
  expect(legacy.settings.selectedPlaybackMode ==
             audio::PlaybackMode::PitchShift,
         "legacy settings default to pitch-shift playback mode");
  expect(legacy.settings.musicPlayerPlaybackRatePercent == 100,
         "legacy settings default to neutral music-player rate");
  expect(legacy.settings.musicPlayerPlaybackMode ==
             audio::PlaybackMode::PitchShift,
         "legacy settings default to pitch-shift music-player mode");
  expect(!legacy.settings.gameplayClubModeEnabled &&
             !legacy.settings.musicPlayerClubModeEnabled,
         "legacy settings default both Club modes off");
  expect(legacy.settings.startLaneIndicatorsEnabled,
         "settings without the field default start lane indicators on");
}

void testBackgroundSelectorPersistence() {
  TempDirectory temp;
  const auto path = temp.path() / "background.json";
  std::string error;
  writeFile(path, R"({"schemaVersion":8,"bgaEnabled":false,"bgaDisplayMode":2,"skinBgaMode":0,"skinBgaExpandMode":1})");
  auto settings = AppSettingsStore::Load(path).settings;
  settings.audioOffsetMs = 17;
  expect(AppSettingsStore::Save(path, settings, error), error);
  settings = AppSettingsStore::Load(path).settings;
  expect(!settings.bgaEnabled && settings.bgaDisplayMode == AppSettings::BgaDisplayMode::Stretch &&
             settings.skinBgaMode == 0 && settings.skinBgaExpandMode == 1 &&
             background_selection::playbackIndex(settings) == 2 &&
             background_selection::aspectIndex(settings.bgaDisplayMode) == 0,
         "reading or saving another field preserves conflicting old selectors");
  background_selection::setAspect(settings, AppSettings::BgaDisplayMode::Fill);
  expect(settings.skinBgaMode == 0 && !settings.bgaEnabled, "aspect edit leaves playback untouched");
  settings.bgaEnabled = true;
  settings.skinBgaMode = 1;
  expect(AppSettingsStore::Save(path, settings, error), error);
  settings = AppSettingsStore::Load(path).settings;
  expect(settings.bgaDisplayMode == AppSettings::BgaDisplayMode::Fill &&
             settings.skinBgaMode == 1 && settings.skinBgaExpandMode == 1,
         "AUTO and Fill retain their distinct behavior on reload");
}

void testNumericSelectionRecovery() {
  TempDirectory temp;
  const auto path = temp.path() / "controls.json";
  const std::string original =
      R"({"schemaVersion":8,"autoSaveReplay":[10,10.75,4294967297,3],"selectedPlaybackRatePercent":75,)"
      R"("selectedPlaybackMode":257,"musicPlayerPlaybackMode":1})";
  writeFile(path, original);
  auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded && readFile(path) == original,
         "a malformed control does not reject or rewrite the profile");
  expect(loaded.settings.autoSaveReplay == std::array<int, 4>{10, 0, 0, 3} &&
             hasDiagnostic(loaded.diagnostics, "autoSaveReplay[1]", "integer") &&
             hasDiagnostic(loaded.diagnostics, "autoSaveReplay[2]", "integer"),
         "invalid slots are diagnosed independently without shifting valid entries");
  expect(loaded.settings.selectedPlaybackRatePercent == 75 &&
             loaded.settings.selectedPlaybackMode == audio::PlaybackMode::PitchShift &&
             loaded.settings.musicPlayerPlaybackMode == audio::PlaybackMode::TimeStretch &&
             hasDiagnostic(loaded.diagnostics, "selectedPlaybackMode", "range"),
         "gameplay mode overflow leaves both rate and music-player mode unchanged");
  std::string error;
  loaded.settings.audioOffsetMs = 41;
  expect(AppSettingsStore::Save(path, loaded.settings, error) &&
             readFile(temp.path() / "controls.json.bak") == original,
         "the first unrelated save preserves the original document in the atomic backup");

  for (int mode : {-255, -1, 2, 255, 256, 257}) {
    const nlohmann::json document = {
        {"autoSaveReplay", {-1, 11, true, 5}}, {"selectedPlaybackMode", 1},
        {"musicPlayerPlaybackMode", mode}, {"skinSafetyLevel", mode}};
    writeFile(path, document.dump());
    loaded = AppSettingsStore::Load(path);
    expect(loaded.settings.autoSaveReplay == std::array<int, 4>{0, 0, 0, 5} &&
               loaded.settings.selectedPlaybackMode == audio::PlaybackMode::TimeStretch &&
               loaded.settings.musicPlayerPlaybackMode == audio::PlaybackMode::PitchShift &&
               hasDiagnostic(loaded.diagnostics, "musicPlayerPlaybackMode", "Invalid"),
           "invalid playback and replay selectors do not narrow to valid choices");
    if (mode < 0 || mode > 255) {
      expect(hasDiagnostic(loaded.diagnostics, "skinSafetyLevel", "range") &&
                 loaded.settings.skinSafetyLevel == skin::SkinSafetyLevel::Standard,
             "other byte-sized enums reject values outside their representation");
    }
  }
}

void testAllPresentationWidths() {
  using Orientation = AppSettings::PresentationOrientation;
  using settings_edit::AppearanceSection;
  TempDirectory temp;
  const auto path = temp.path() / "width.json";
  std::string error;
  for (const auto *document : {"{}", R"({"schemaVersion":8,"presentations":{"portrait":{}}})"}) {
    writeFile(path, document);
    auto old = AppSettingsStore::Load(path).settings;
    expect(AppSettingsStore::Save(path, old, error), error);
    auto saved = AppSettingsStore::Load(path).settings;
    for (auto *settings : {&old, &saved}) {
      settings->setActivePresentationOrientation(Orientation::Portrait);
      for (int mode : {9, 24, 48}) {
        expect(settings->playAreaWidthForKeyMode(mode) == 8, "old portrait width retained");
      }
      expect(settings->playAreaWidthForKeyMode(7) == 9.5F, "other portrait defaults retained");
    }
  }
  writeFile(path, "play_area_width_7k=7\n");
  auto migrated = AppSettingsStore::LoadLegacyCfg(path).settings;
  migrated.setActivePresentationOrientation(Orientation::Portrait);
  expect(migrated.playAreaWidthForKeyMode(48) == 8, "cfg migration keeps old width");
  AppSettings settings;
  for (auto orientation : player_settings::kPresentationOrientations) {
    settings.setActivePresentationOrientation(orientation);
    auto &presentation = settings.presentation();
    presentation.skin.follow5K1S = presentation.skin.follow7K1S = false;
    for (int mode : built_in_notes::kModes) {
      const float initial = orientation == Orientation::Portrait ? 9.5F : 8.0F;
      expect(settings.playAreaWidthForKeyMode(mode) == initial, "orientation-specific width");
      settings.setPlayAreaWidthForKeyMode(mode, 11);
      expect(settings.playAreaWidthForKeyMode(mode) == 11, "all modes can be resized");
    }
  }
  expect(AppSettingsStore::Save(path, settings, error), error);
  auto loaded = AppSettingsStore::Load(path).settings;
  for (auto orientation : player_settings::kPresentationOrientations) {
    loaded.setActivePresentationOrientation(orientation);
    for (int mode : built_in_notes::kModes) {
      expect(loaded.playAreaWidthForKeyMode(mode) == 11, "width survives reload");
      settings_edit::resetAppearanceSection(loaded.presentation(), AppearanceSection::Lane,
                                            mode, orientation);
      expect(loaded.playAreaWidthForKeyMode(mode) ==
                 (orientation == Orientation::Portrait ? 9.5F : 8.0F), "reset width");
      settings_edit::copyAppearanceSection(loaded.presentation(), settings.presentation(),
                                           AppearanceSection::Lane, mode, orientation);
      expect(loaded.playAreaWidthForKeyMode(mode) == 11, "copy width");
    }
  }
  auto &portrait = loaded.presentation(Orientation::Portrait);
  auto &landscape = loaded.presentation(Orientation::Landscape);
  portrait.playAreaWidth24K = 15;
  settings_edit::copyAppearanceSection(landscape, portrait, AppearanceSection::Lane,
                                       24, Orientation::Landscape);
  expect(landscape.playAreaWidth24K == 12 && portrait.playAreaWidth24K == 15 &&
             landscape.playAreaWidth48K == 11, "copy clamps only selected destination");
}

void testVersionFixturesAndNoRewrite() {
  TempDirectory missingTemp;
  const auto missing =
      AppSettingsStore::Load(missingTemp.path() / "missing.json");
  AppSettings defaults;
  defaults.sanitize();
  expect(missing.status == AppSettingsLoadStatus::Missing,
         "missing settings report Missing");
  expect(missing.settings == defaults, "missing settings return defaults");

  const auto v0 = AppSettingsStore::Load(fixture("settings-v0.json"));
  expect(v0.status == AppSettingsLoadStatus::Loaded,
         "missing schema version migrates from v0");
  AppSettings expectedV0 = makeDistinctSettings();
  expectedV0.ipadGestureReminderEnabled = false;
  expectedV0.findBmsSkipUnarchivingForNonSolidArchives = false;
  expectedV0.skinBgaMode = 2;
  expectedV0.hispeedAutoAdjust = false;
  expectedV0.replayPreferences.renderTouchPoints = false;
  expectedV0.showPastNotes = false;
  expectedV0.notesDisplayTimingMilliseconds = 0;
  expectedV0.constantFadeInMilliseconds = 100;
  expectedV0.markProcessedNotes = false;
  expectedV0.customJudge = false;
  expectedV0.showJudgeArea = false;
  expectedV0.presentation().liftEnabled = false;
  expectedV0.presentation().liftRatio = 0.1F;
  expectedV0.presentation().hiddenEnabled = false;
  expectedV0.presentation().hiddenRatio = 0.1F;
  expectedV0.skinSafetyLevel = skin::SkinSafetyLevel::Standard;
  expectedV0.presentation().judgementTimingY = 0.73f +
      (AppSettings::kDefaultJudgementTimingY - AppSettings::kDefaultJudgementTextY);
  auto &portrait = expectedV0.presentation(AppSettings::PresentationOrientation::Portrait);
  portrait.playAreaWidth9K = portrait.playAreaWidth24K = portrait.playAreaWidth48K = 8;
  expectedV0.sanitize();
  expect(v0.settings == expectedV0, "v0 migration is lossless");

  const auto v1 = AppSettingsStore::Load(fixture("settings-v1.json"));
  expect(v1.status == AppSettingsLoadStatus::Loaded,
         "v1 fixture loads without migration");
  expect(v1.settings == v0.settings, "v0 migration is idempotent with v1");

  TempDirectory temp;
  for (const auto &[name, expectedStatus] :
       {std::pair{"malformed.json", AppSettingsLoadStatus::Invalid},
        std::pair{"array.json", AppSettingsLoadStatus::Invalid},
        std::pair{"future.json", AppSettingsLoadStatus::FutureVersion}}) {
    const auto target = temp.path() / name;
    if (name == std::string_view("malformed.json")) {
      writeFile(target, "{not-json");
    } else if (name == std::string_view("array.json")) {
      writeFile(target, "[1,2,3]");
    } else {
      writeFile(target, readFile(fixture("settings-future.json")));
    }
    const std::string before = readFile(target);
    const auto result = AppSettingsStore::Load(target);
    expect(result.status == expectedStatus,
           std::string(name) + " fails closed");
    expect(readFile(target) == before,
           std::string(name) + " is never rewritten on load");
  }
}

void testMigrationRunsExactlyOnce() {
  TempDirectory temp;
  const auto v0Path = temp.path() / "observable-v0.json";
  writeFile(v0Path, R"({"value":"before"})");
  int migrationCalls = 0;
  const std::array<versioned_json::Migration, 1> migrations = {
      [&](nlohmann::json &document, std::string &) {
        ++migrationCalls;
        document["value"] = "after";
        return true;
      }};
  const auto migrated = versioned_json::loadAndMigrate(v0Path, 1, migrations);
  expect(migrated.status == versioned_json::LoadStatus::Loaded,
         "observable v0 document migrates");
  expect(migrationCalls == 1, "v0 migration runs exactly once");
  expect(migrated.document.at("schemaVersion") == 1,
         "migration stamps the resulting schema version");
  expect(migrated.document.at("value") == "after",
         "migration result is observable");

  const auto v1Path = temp.path() / "observable-v1.json";
  writeFile(v1Path, R"({"schemaVersion":1,"value":"current"})");
  migrationCalls = 0;
  const auto current = versioned_json::loadAndMigrate(v1Path, 1, migrations);
  expect(current.status == versioned_json::LoadStatus::Loaded,
         "current document loads");
  expect(migrationCalls == 0, "current document does not rerun migration");
  expect(current.document.at("value") == "current",
         "current document remains unchanged");
}

void testOversizedVersionsAndSettingsFailClosed() {
  TempDirectory temp;
  for (const auto &[name, encodedVersion] :
       {std::pair{"future-int.json", "2147483648"},
        std::pair{"future-uint.json", "4294967296"},
        std::pair{"future-max.json", "18446744073709551615"}}) {
    const auto path = temp.path() / name;
    writeFile(path, std::string("{\"schemaVersion\":") + encodedVersion +
                        ",\"audioOffsetMs\":12}");
    const std::string before = readFile(path);
    const auto loaded = AppSettingsStore::Load(path);
    expect(loaded.status == AppSettingsLoadStatus::FutureVersion,
           std::string(name) + " is rejected as a future version");
    expect(readFile(path) == before,
           std::string(name) + " remains byte-for-byte unchanged");
  }

  const auto negativeVersionPath = temp.path() / "invalid-negative.json";
  writeFile(negativeVersionPath,
            R"({"schemaVersion":-2147483649,"audioOffsetMs":12})");
  const std::string negativeBefore = readFile(negativeVersionPath);
  const auto negative = AppSettingsStore::Load(negativeVersionPath);
  expect(negative.status == AppSettingsLoadStatus::Invalid,
         "schema version below INT_MIN is invalid without narrowing");
  expect(readFile(negativeVersionPath) == negativeBefore,
         "invalid negative schema remains byte-for-byte unchanged");

  const auto valuesPath = temp.path() / "oversized-values.json";
  writeFile(
      valuesPath,
      R"({"schemaVersion":1,"audioOffsetMs":4294967296,"visualOffsetMs":-2147483649,"audio":{"requestedSampleRate":4294967296,"requestedBufferFrames":-1}})");
  const auto values = AppSettingsStore::Load(valuesPath);
  expect(values.status == AppSettingsLoadStatus::Loaded,
         "representability failures remain individual-value errors");
  expect(values.settings.audioOffsetMs == 0,
         "oversized signed setting falls back without wrapping");
  expect(values.settings.visualOffsetMs == 0,
         "undersized signed setting falls back without wrapping");
  expect(values.settings.audioVideo.audio.requestedSampleRate == 0,
         "oversized unsigned setting falls back without wrapping");
  expect(values.settings.audioVideo.audio.requestedBufferFrames == 0,
         "negative unsigned setting falls back without wrapping");
  expect(hasDiagnostic(values.diagnostics, "audioOffsetMs", "out of range"),
         "oversized signed setting emits a key-specific range diagnostic");
  expect(hasDiagnostic(values.diagnostics, "visualOffsetMs", "out of range"),
         "undersized signed setting emits a key-specific range diagnostic");
  expect(
      hasDiagnostic(values.diagnostics, "requestedSampleRate", "out of range"),
      "oversized unsigned setting emits a key-specific range diagnostic");
  expect(hasDiagnostic(values.diagnostics, "requestedBufferFrames",
                       "out of range"),
         "negative unsigned setting emits a key-specific range diagnostic");
}

class FailingReadBuffer final : public std::streambuf {
public:
  FailingReadBuffer(std::string contents, std::size_t failAfter)
      : contents_(std::move(contents)), failAfter_(failAfter) {}

protected:
  int_type underflow() override {
    if (position_ >= failAfter_) {
      throw std::ios_base::failure("injected legacy read failure");
    }
    if (position_ >= contents_.size()) {
      return traits_type::eof();
    }
    current_ = contents_[position_++];
    setg(&current_, &current_, &current_ + 1);
    return traits_type::to_int_type(current_);
  }

private:
  std::string contents_;
  std::size_t failAfter_ = 0;
  std::size_t position_ = 0;
  char current_ = 0;
};

void testLegacyIoFailuresAreInvalid() {
  TempDirectory temp;
  const auto directoryAtFilePath = temp.path() / "settings.cfg";
  std::filesystem::create_directory(directoryAtFilePath);
  const auto openFailure = AppSettingsStore::LoadLegacyCfg(directoryAtFilePath);
  expect(openFailure.status == AppSettingsLoadStatus::Invalid,
         "legacy open failure is not reported as loaded defaults");

#ifndef _WIN32
  const auto unreadablePath = temp.path() / "unreadable.cfg";
  writeFile(unreadablePath, "audio_offset_ms=17\n");
  std::filesystem::permissions(unreadablePath, std::filesystem::perms::none);
  const auto actualOpenFailure =
      AppSettingsStore::LoadLegacyCfg(unreadablePath);
  std::filesystem::permissions(unreadablePath,
                               std::filesystem::perms::owner_all);
  expect(actualOpenFailure.status == AppSettingsLoadStatus::Invalid,
         "regular legacy file open failure is reported as invalid");
  expect(hasDiagnostic(actualOpenFailure.diagnostics, "Unable to open", ""),
         "regular legacy file open failure emits an opener diagnostic");
#endif

  FailingReadBuffer buffer("audio_offset_ms=17\nvisual_offset_ms=29\n", 25);
  std::istream failingStream(&buffer);
  const auto readFailure =
      AppSettingsStore::LoadLegacyCfgStreamForTesting(failingStream);
  expect(readFailure.status == AppSettingsLoadStatus::Invalid,
         "legacy mid-read failure is not reported as loaded partial data");
  AppSettings defaults;
  defaults.sanitize();
  expect(readFailure.settings == defaults,
         "legacy read failure discards partially parsed settings");
}

void testInvalidValuesAreSanitizedWithDiagnostics() {
  TempDirectory temp;
  const auto path = temp.path() / "settings.json";
  writeFile(
      path,
      R"({"schemaVersion":1,"audioOffsetMs":9999,"visualOffsetMs":-9999,"laneLength":"bad","audio":{"masterVolume":-2.0},"video":{"frameCap":1001}})");
  const auto result = AppSettingsStore::Load(path);
  expect(result.status == AppSettingsLoadStatus::Loaded,
         "document with invalid individual values still loads");
  expect(result.settings.audioOffsetMs == 1000 && result.settings.visualOffsetMs == -1000,
         "offsets outside the supported range clamp to plus or minus 1000 ms");
  expect(result.settings.presentation().laneLength == AppSettings::kDefaultLaneLength,
         "wrong-typed value falls back");
  expect(result.settings.audioVideo.audio.masterVolume == 0.0f,
         "nested audio value is sanitized");
  expect(result.settings.audioVideo.video.frameCap == 0,
         "nested video value is sanitized");
  expect(!result.diagnostics.empty(), "invalid values produce diagnostics");
}

void testAtomicWritesPreserveRacingStagingEntries() {
  for (const bool withBackup : {false, true}) {
    TempDirectory temp;
    const auto target = temp.path() / "settings.json";
    const auto staging = temp.path() / (withBackup ? "settings.json.bak.pending"
                                                   : "settings.json.tmp");
    const auto other = temp.path() / "other";
    writeFile(target, "current");
    writeFile(other, "unrelated");
    auto operations = withBackup ? atomic_file::defaultOperations()
                                 : atomic_file::privateFileOperations();
    const auto create = operations.writeAndSync;
    operations.writeAndSync = [&](const auto &path, auto bytes, auto &error) {
      if (path == staging) {
        std::filesystem::create_hard_link(other, staging);
      }
      return create(path, bytes, error);
    };
    const std::string replacement = "replacement";
    const auto bytes = std::as_bytes(std::span(replacement));
    std::string error;
    const bool saved = withBackup
                           ? atomic_file::writeWithBackup(target, bytes, error, &operations)
                           : atomic_file::writeWithoutBackup(target, bytes, error, &operations);
    expect(!saved && !error.empty() && readFile(target) == "current",
           "a collision during staging fails before replacing the destination");
    expect(readFile(other) == "unrelated" && readFile(staging) == "unrelated",
           "failed staging neither truncates nor deletes a racing hard link");
  }
}

void testNonRegularSettingsFiles() {
  TempDirectory temp;
  const auto path = temp.path() / "settings.json";
#ifdef _WIN32
  std::filesystem::create_directory(path);
#else
  if (::mkfifo(path.c_str(), 0600) != 0) {
    expect(false, "create settings FIFO fixture");
    return;
  }
#endif
  expect(versioned_json::loadAndMigrate(path, 0, {}).status ==
             versioned_json::LoadStatus::IoError,
         "settings load rejects non-regular entries before opening them");
  std::string diagnostic;
  expect(!atomic_file::writeWithBackup(path, {}, diagnostic) &&
             !std::filesystem::exists(temp.path() / "settings.json.tmp"),
         "backup never opens a special file or leaves a staging file");
}

void testAtomicFailureRestoresDestinationAndExistingBackup() {
  TempDirectory temp;
  const auto target = temp.path() / "settings.json";
  const auto backup = temp.path() / "settings.json.bak";
  writeFile(target, "current");
  writeFile(backup, "older-backup");

  atomic_file::Operations operations = atomic_file::defaultOperations();
  const auto realReplace = operations.replace;
  bool failedFinalInstall = false;
  bool observedMissingCanonicalPath = false;
  operations.replace = [&](const auto &from, const auto &to,
                           std::string &error) {
    if (!failedFinalInstall && from == target.string() + ".tmp" &&
        to == target) {
      failedFinalInstall = true;
      error = "injected final replacement failure";
      return false;
    }
    const bool replaced = realReplace(from, to, error);
    if (replaced && !std::filesystem::exists(target)) {
      observedMissingCanonicalPath = true;
    }
    return replaced;
  };

  const std::string replacement = "replacement";
  const auto bytes = std::as_bytes(std::span(replacement));
  std::string error;
  expect(!atomic_file::writeWithBackup(target, bytes, error, &operations),
         "injected atomic replacement fails");
  expect(failedFinalInstall, "failure reached final install phase");
  expect(!observedMissingCanonicalPath,
         "backup preparation never vacates the canonical path");
  expect(readFile(target) == "current", "prior destination is restored");
  expect(readFile(backup) == "older-backup", "pre-existing backup is restored");
  expect(!std::filesystem::exists(target.string() + ".tmp"),
         "failed temporary file is cleaned");
}

void testAtomicSuccessRotatesOneBackupGeneration() {
  TempDirectory temp;
  const auto target = temp.path() / "settings.json";
  const auto backup = temp.path() / "settings.json.bak";
  writeFile(target, "current");
  writeFile(backup, "older-backup");
  const std::string replacement = "replacement";
  std::string error;
  expect(atomic_file::writeWithBackup(
             target, std::as_bytes(std::span(replacement)), error),
         "atomic replacement succeeds: " + error);
  expect(readFile(target) == replacement,
         "successful atomic write installs replacement");
  expect(readFile(backup) == "current",
         "successful atomic write retains one prior generation");
  expect(!std::filesystem::exists(target.string() + ".bak.previous"),
         "successful atomic write removes backup staging file");
}

void testAtomicFirstSaveCreatesNestedParents() {
  TempDirectory temp;
  const auto target = temp.path() / "new" / "profile" / "settings.json";
  const std::string contents = "first-save";
  std::string error;
  expect(atomic_file::writeWithBackup(
             target, std::as_bytes(std::span(contents)), error),
         "atomic first save creates and syncs nested parents: " + error);
  expect(readFile(target) == contents,
         "atomic first save installs content under nested parents");
}

void testAtomicUnicodeBackupLifecycle() {
  TempDirectory temp;
  const auto directory = temp.path() / u8"\u97f3\u697d_\U0001F3B5";
  const auto target = directory / u8"\u8a2d\u5b9a.json";
  const auto backup = directory / u8"\u8a2d\u5b9a.json.bak";
  const auto pending = directory / u8"\u8a2d\u5b9a.json.bak.pending";
  const auto previous = directory / u8"\u8a2d\u5b9a.json.bak.previous";
  const auto temporary = directory / u8"\u8a2d\u5b9a.json.tmp";
  std::string error;
  try {
    for (const std::string contents : {"first", "second", "third"}) {
      const bool saved = atomic_file::writeWithBackup(
          target, std::as_bytes(std::span(contents)), error);
      expect(saved, "atomic Unicode save succeeds: " + error);
      expect(readFile(target) == contents,
             "atomic Unicode save installs the requested contents");
    }
    expect(readFile(backup) == "second",
           "atomic Unicode replacement rotates the previous generation");
    expect(!std::filesystem::exists(temporary) &&
               !std::filesystem::exists(pending) &&
               !std::filesystem::exists(previous),
           "atomic Unicode replacement removes staging files");
    writeFile(pending, "pending");
    writeFile(previous, "previous");
    writeFile(temporary, "interrupted");
    const bool cleaned = atomic_file::removeBackupArtifacts(target, error);
    expect(cleaned, "atomic Unicode backup cleanup succeeds: " + error);
    expect(!std::filesystem::exists(backup) &&
               !std::filesystem::exists(pending) &&
               !std::filesystem::exists(previous) &&
               !std::filesystem::exists(temporary),
           "atomic Unicode cleanup removes every backup artifact");
    expect(readFile(target) == "third",
           "atomic Unicode backup cleanup preserves the destination");
  } catch (const std::system_error &error) {
    expect(false, std::string("atomic Unicode backup lifecycle threw: ") +
                      error.what());
  }
}

void testAtomicUnicodeWriteWithoutBackup() {
  TempDirectory temp;
  const auto directory = temp.path() / u8"\u97f3\u697d_\U0001F3B5";
  const auto target = directory / u8"\u8a2d\u5b9a.json";
  const auto backup = directory / u8"\u8a2d\u5b9a.json.bak";
  const auto pending = directory / u8"\u8a2d\u5b9a.json.bak.pending";
  const auto previous = directory / u8"\u8a2d\u5b9a.json.bak.previous";
  const auto temporary = directory / u8"\u8a2d\u5b9a.json.tmp";
  writeFile(target, "current");
  for (const auto &artifact : {backup, pending, previous, temporary}) {
    writeFile(artifact, "stale");
  }
  const std::string contents = "replacement";
  std::string error;
  try {
    const bool saved = atomic_file::writeWithoutBackup(
        target, std::as_bytes(std::span(contents)), error);
    expect(saved, "atomic Unicode write without backup succeeds: " + error);
    expect(readFile(target) == contents,
           "atomic Unicode write without backup replaces the destination");
    for (const auto &artifact : {backup, pending, previous, temporary}) {
      expect(!std::filesystem::exists(artifact),
             "atomic Unicode write without backup removes stale artifacts");
    }
  } catch (const std::system_error &error) {
    expect(false, std::string("atomic Unicode write without backup threw: ") +
                      error.what());
  }
}

void testAtomicUnicodeCleanupFailureReportsPath() {
  TempDirectory temp;
  const auto directory = temp.path() / u8"\u97f3\u697d_\U0001F3B5";
  const auto target = directory / u8"\u8a2d\u5b9a.json";
  const auto backup = directory / u8"\u8a2d\u5b9a.json.bak";
  writeFile(target, "current");
  writeFile(backup / "child", "cannot remove a nonempty directory");
  std::string error;
  try {
    expect(!atomic_file::removeBackupArtifacts(target, error),
           "atomic Unicode cleanup reports an unremovable artifact");
    const auto expectedPath = backup.u8string();
    expect(error.find(std::string(expectedPath.begin(), expectedPath.end())) !=
               std::string::npos,
           "atomic cleanup failure includes the artifact path as UTF-8");
    expect(readFile(target) == "current",
           "failed atomic Unicode cleanup preserves the destination");
  } catch (const std::system_error &error) {
    expect(false, std::string("atomic Unicode cleanup diagnostic threw: ") +
                      error.what());
  }
}

void testAtomicFirstSaveCreatesRelativeNestedParents() {
  TempDirectory temp;
  const auto previousDirectory = std::filesystem::current_path();
  std::filesystem::current_path(temp.path());
  const std::filesystem::path target =
      std::filesystem::path("relative") / "profile" / "settings.json";
  const std::string contents = "relative-first-save";
  std::string error;
  const bool saved = atomic_file::writeWithBackup(
      target, std::as_bytes(std::span(contents)), error);
  std::filesystem::current_path(previousDirectory);
  expect(saved, "atomic relative first save syncs nested parents: " + error);
  expect(readFile(temp.path() / target) == contents,
         "atomic relative first save installs nested content");
}
} // namespace

void testOrientationPresentationMigrationAndIndependentRoundTrip() {
  TempDirectory temp;
  const auto path = temp.path() / "settings.json";
  writeFile(path, R"({"schemaVersion":7,"laneLength":11,"notePriorityMode":3,
                     "audioOffsetMs":23,"gameplayHispeed":2.5,
                     "skin":{"selectedSkinEntries":{"0":{"package":"Example","path":"play.json"}},
                       "entries":[{"entry":{"package":"Example","path":"play.json"},
                                   "settings":{"options":{"Style":3}}}]}})");
  auto loaded = AppSettingsStore::Load(path);
  expect(loaded.status == AppSettingsLoadStatus::Loaded,
         "legacy orientation settings load");
  std::string error;
  expect(AppSettingsStore::Save(path, loaded.settings, error), error);
  auto document = nlohmann::json::parse(readFile(path));
  expect(document.contains("presentations"),
         "saving migrated settings retains two presentation blocks");
  if (!document.contains("presentations")) return;
  auto &landscape = document["presentations"]["landscape"];
  auto &portrait = document["presentations"]["portrait"];
  expect(document.value("notePriorityMode", -1) == 3 &&
             !landscape.contains("notePriorityMode") &&
             !portrait.contains("notePriorityMode"),
         "legacy judgement candidate strategy stays shared across orientations");
  expect(landscape["laneLength"] == 11,
         "migration preserves legacy landscape lane length");
  expect(portrait["laneLength"] == 16 && portrait["laneAngleDegrees"] == 0,
         "migration initializes flat tall portrait lanes");
  expect(portrait["skin"] == landscape["skin"],
         "migration seeds both skin configurations from existing settings");
  portrait["skin"]["entries"][0]["settings"]["options"]["Style"] = 7;
  portrait["playAreaWidth7K"] = 15;
  portrait["laneLength"] = 32;
  portrait["scratchLaneOnRight"] = true;
  portrait["judgementTextSizePercent"] = 150;
  portrait["judgementTextBold"] = true;
  portrait["judgementTimingSizePercent"] = 75;
  portrait["judgementTimingBold"] = false;
  landscape["judgementTextSizePercent"] = 10;
  landscape["judgementTimingSizePercent"] = 900;
  landscape["judgementTimingBold"] = true;
  landscape["laneLength"] = 100;
  writeFile(path, document.dump());
  loaded = AppSettingsStore::Load(path);
  expect(AppSettingsStore::Save(path, loaded.settings, error), error);
  document = nlohmann::json::parse(readFile(path));
  expect(document["presentations"]["portrait"]["playAreaWidth7K"] == 15 &&
             document["presentations"]["portrait"]["laneLength"] == 32,
         "portrait extended geometry survives restart");
  expect(document["presentations"]["landscape"]["playAreaWidth7K"] == 8 &&
             document["presentations"]["landscape"]["laneLength"] == 12,
         "landscape uses its own values and accepted bounds");
  expect(document["presentations"]["portrait"]["scratchLaneOnRight"] == true &&
             document["presentations"]["landscape"]["scratchLaneOnRight"] == false,
         "scratch position persists independently for each orientation");
  expect(document["presentations"]["portrait"]["judgementTextSizePercent"] == 150 &&
             document["presentations"]["portrait"]["judgementTextBold"] == true &&
             document["presentations"]["portrait"]["judgementTimingSizePercent"] == 75 &&
             document["presentations"]["portrait"]["judgementTimingBold"] == false,
         "judgement and timing text styles persist independently");
  expect(document["presentations"]["landscape"]["judgementTextSizePercent"] == 25 &&
             document["presentations"]["landscape"]["judgementTextBold"] == false &&
             document["presentations"]["landscape"]["judgementTimingSizePercent"] == 500 &&
             document["presentations"]["landscape"]["judgementTimingBold"] == true,
         "feedback styles use independent orientation values and clamp invalid sizes");
  expect(loaded.settings.audioOffsetMs == 23 &&
             loaded.settings.gameplayHispeed == 2.5f,
         "presentation migration preserves shared play preferences");
  expect(document["presentations"]["landscape"]["skin"]["entries"][0]
                     ["settings"]["options"]["Style"] == 3 &&
             document["presentations"]["portrait"]["skin"]["entries"][0]
                     ["settings"]["options"]["Style"] == 7,
         "editing portrait skin options cannot overwrite landscape options");
  document["presentations"]["portrait"] = "invalid";
  writeFile(path, document.dump());
  loaded = AppSettingsStore::Load(path);
  expect(AppSettingsStore::Save(path, loaded.settings, error), error);
  document = nlohmann::json::parse(readFile(path));
  expect(document["presentations"]["landscape"]["laneLength"] == 12,
         "malformed portrait settings do not erase valid landscape settings");
}

void testPresentationValidationAndRuntimeSelection() {
  using Orientation = AppSettings::PresentationOrientation;
  AppSettings settings;
  const auto &portraitDefaults = settings.presentation(Orientation::Portrait);
  expect(portraitDefaults.playAreaWidth7K == 9.5F &&
             portraitDefaults.judgementIndicatorRenderMode == AppSettings::JudgementIndicatorRenderMode::Hud2D &&
             portraitDefaults.judgementCounterPosition == AppSettings::JudgementCounterPosition::Left &&
             portraitDefaults.gaugeBarPosition == AppSettings::GaugeBarPosition::Right,
         "portrait defaults use wider lanes and a left-counter/right-gauge 2D HUD");
  const auto &landscapeDefaults = settings.presentation(Orientation::Landscape);
  expect(landscapeDefaults.playAreaWidth7K == 8 &&
             landscapeDefaults.judgementIndicatorRenderMode == AppSettings::JudgementIndicatorRenderMode::World3D &&
             landscapeDefaults.judgementCounterPosition == AppSettings::JudgementCounterPosition::Right &&
             landscapeDefaults.gaugeBarPosition == AppSettings::GaugeBarPosition::World,
         "landscape presentation defaults stay unchanged");
  settings.presentation(Orientation::Landscape).laneLength = 11;
  settings.setActivePresentationOrientation(Orientation::Portrait);
  settings.presentation().laneAngleDegrees = std::numeric_limits<float>::quiet_NaN();
  settings.presentation().laneLength = std::numeric_limits<float>::infinity();
  settings.setPlayAreaWidthForKeyMode(14, 15);
  settings.sanitize();
  expect(settings.presentation().laneAngleDegrees == 0 &&
             settings.presentation().laneLength == 16 &&
             settings.playAreaWidthForKeyMode(14) == 15,
         "portrait validation uses portrait defaults and width bounds");
  AppSettings copy = settings;
  copy.setActivePresentationOrientation(Orientation::Landscape);
  expect(copy == settings && copy.presentation().laneLength == 11,
         "runtime orientation selects independent values without changing saved equality");
  TempDirectory temp;
  const auto path = temp.path() / "settings.json";
  std::string error;
  expect(AppSettingsStore::Save(path, settings, error), error);
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.settings == settings &&
             loaded.settings.activePresentationOrientation() == Orientation::Landscape,
         "saving from portrait retains both blocks without persisting runtime selection");
}

void testFeedbackDefaultsAndScaleMigration() {
  TempDirectory temp;
  const auto path = temp.path() / "settings.json";
  std::string error;
  expect(AppSettingsStore::Save(path, AppSettings{}, error), error);
  auto document = nlohmann::json::parse(readFile(path));
  const auto &defaults = document["presentations"]["landscape"];
  expect(defaults["judgementTextSizePercent"] == 50 &&
             defaults["judgementTimingSizePercent"] == 50 &&
             defaults["pacemakerDiffSizePercent"] == 100 &&
             defaults["judgementTextBold"] == false &&
             defaults["judgementTimingBold"] == false &&
             defaults["pacemakerDiffBold"] == false,
         "feedback defaults retain the original sizes and regular weight");
  writeFile(path, R"({"schemaVersion":7,"judgementTextY":0.4,
      "judgementTextSizePercent":200,"judgementTimingSizePercent":50,
      "judgementTextBold":false})");
  const auto migrated = AppSettingsStore::Load(path);
  expect(AppSettingsStore::Save(path, migrated.settings, error), error);
  document = nlohmann::json::parse(readFile(path));
  auto &landscape = document["presentations"]["landscape"];
  expect(landscape["judgementTextSizePercent"] == 100 &&
             landscape["judgementTimingSizePercent"] == 25 &&
             landscape["judgementTextBold"] == false,
         "legacy feedback sizes convert once while preserving explicit weight");
  landscape["pacemakerDiffY"] = 0.9;
  landscape["pacemakerDiffSizePercent"] = 500;
  landscape["pacemakerDiffBold"] = false;
  landscape["judgementTextY"] = 0.2;
  landscape["judgementTimingY"] = 0.8;
  landscape["judgementTextSizePercent"] = 25;
  landscape["judgementTimingSizePercent"] = 500;
  writeFile(path, document.dump());
  const auto reloaded = AppSettingsStore::Load(path);
  expect(AppSettingsStore::Save(path, reloaded.settings, error), error);
  document = nlohmann::json::parse(readFile(path));
  const auto &saved = document["presentations"]["landscape"];
  expect(saved["judgementTextY"] == 0.2f && saved.value("judgementTimingY", -1.0f) == 0.8f,
         "judgement and timing positions round trip independently");
  expect(saved.value("pacemakerDiffY", -1.0f) == 0.9f &&
             saved.value("pacemakerDiffSizePercent", 0) == 500 &&
             !saved.value("pacemakerDiffBold", true),
         "pacemaker difference settings persist independently");
  expect(saved["judgementTextSizePercent"] == 25 && saved["judgementTimingSizePercent"] == 500,
         "new feedback scale supports both endpoints without repeated migration");
}

void testSeparatedComboSettingsRoundTrip() {
  TempDirectory temp;
  const auto path = temp.path() / "combo-layout.json";
  std::string error;
  expect(AppSettingsStore::Save(path, AppSettings{}, error), error);
  auto document = nlohmann::json::parse(readFile(path));
  auto &landscape = document["presentations"]["landscape"];
  expect(landscape.value("judgementComboSeparated", true) == false,
         "existing profiles keep combined judgement and combo by default");
  landscape["judgementComboSeparated"] = true;
  landscape["comboTextY"] = 0.3;
  landscape["comboTextSizePercent"] = 125;
  landscape["comboTextBold"] = true;
  writeFile(path, document.dump());
  expect(AppSettingsStore::Save(path, AppSettingsStore::Load(path).settings, error), error);
  document = nlohmann::json::parse(readFile(path));
  const auto &saved = document["presentations"]["landscape"];
  expect(saved.value("judgementComboSeparated", false) &&
             saved.value("comboTextY", -1.0f) == 0.3f &&
             saved.value("comboTextSizePercent", 0) == 125 &&
             saved.value("comboTextBold", false),
         "separated combo layout and styling survive reload independently of judgement settings");
  expect(!document["presentations"]["portrait"].value("judgementComboSeparated", true) &&
             !document["presentations"]["portrait"].value("comboTextBold", true),
         "landscape combo changes leave portrait defaults intact");
  document["presentations"]["landscape"]["comboTextY"] = -2.0;
  document["presentations"]["landscape"]["comboTextSizePercent"] = 900;
  writeFile(path, document.dump());
  expect(AppSettingsStore::Save(path, AppSettingsStore::Load(path).settings, error), error);
  document = nlohmann::json::parse(readFile(path));
  expect(document["presentations"]["landscape"].value("comboTextY", -1.0f) == 0.0f &&
             document["presentations"]["landscape"].value("comboTextSizePercent", 0) == 500,
         "combo position and size are clamped to supported bounds");
}

void testJudgementLabelVisibilityRoundTrip() {
  TempDirectory temp;
  const auto path = temp.path() / "judgement-visibility.json";
  std::string error;
  expect(AppSettingsStore::Save(path, AppSettings{}, error), error);
  auto document = nlohmann::json::parse(readFile(path));
  const nlohmann::json selected = {{"PGREAT", false}, {"GREAT", true},
      {"GOOD", false}, {"BAD", true}, {"POOR", false}, {"KPOOR", true}, {"COMBO", false}};
  document["presentations"]["landscape"]["judgementTextVisibility"] = selected;
  writeFile(path, document.dump());
  const auto loaded = AppSettingsStore::Load(path);
  expect(AppSettingsStore::Save(path, loaded.settings, error), error);
  document = nlohmann::json::parse(readFile(path));
  expect(document["presentations"]["landscape"]["judgementTextVisibility"] == selected,
         "individual judgement visibility survives save and reload");
  const nlohmann::json allVisible = {{"PGREAT", true}, {"GREAT", true},
      {"GOOD", true}, {"BAD", true}, {"POOR", true}, {"KPOOR", true}, {"COMBO", true}};
  expect(document["presentations"]["portrait"]["judgementTextVisibility"] == allVisible,
         "judgement visibility is independent by orientation and defaults to visible");

  writeFile(path, R"({"schemaVersion":7,"judgementTextY":0.4})");
  expect(AppSettingsStore::Save(path, AppSettingsStore::Load(path).settings, error), error);
  document = nlohmann::json::parse(readFile(path));
  expect(document["presentations"]["landscape"]["judgementTextVisibility"] == allVisible,
         "older profiles retain visible judgement labels");
  document["presentations"]["landscape"]["judgementTextVisibility"] =
      {{"PGREAT", "hidden"}, {"GOOD", false}, {"POOR", 0}};
  writeFile(path, document.dump());
  const auto invalid = AppSettingsStore::Load(path);
  expect(!invalid.diagnostics.empty(), "invalid visibility values produce diagnostics");
  expect(AppSettingsStore::Save(path, invalid.settings, error), error);
  document = nlohmann::json::parse(readFile(path));
  auto expected = allVisible;
  expected["GOOD"] = false;
  expect(document["presentations"]["landscape"]["judgementTextVisibility"] == expected,
         "missing or invalid flags remain visible while valid flags load independently");
}

void testScratchlessBuiltInPreferencesRoundTrip() {
  TempDirectory temp;
  const auto path = temp.path() / "scratchless.json";
  AppSettings settings;
  expect(settings.presentation().hideEmptyScratchLane5K &&
             settings.presentation().hideEmptyScratchLane7K,
         "empty scratch lanes are hidden by default in built-in 5K and 7K");
  settings.presentation().hideEmptyScratchLane5K = false;
  settings.setPlayAreaWidthForKeyMode(-5, 6.0F);
  settings.setPlayAreaWidthForKeyMode(-7, 7.0F);
  settings.setPlayAreaWidthForKeyMode(5, 9.0F);
  settings.setPlayAreaWidthForKeyMode(7, 10.0F);
  settings.presentation().skin.follow5K1S = true;
  std::string error;
  expect(AppSettingsStore::Save(path, settings, error), "scratchless preferences save");
  auto loaded = AppSettingsStore::Load(path).settings;
  expect(loaded.presentation().skin.follow5K1S && !loaded.presentation().skin.follow7K1S,
         "follow selections persist independently from built-in and custom choices");
  expect(!loaded.presentation().hideEmptyScratchLane5K &&
             loaded.presentation().hideEmptyScratchLane7K &&
             loaded.presentation(AppSettings::PresentationOrientation::Portrait).hideEmptyScratchLane5K,
         "scratchless toggles persist independently by key mode and orientation");
  expect(loaded.playAreaWidthForKeyMode(-5) == 9.0F &&
             loaded.playAreaWidthForKeyMode(-7) == 7.0F &&
             loaded.playAreaWidthForKeyMode(5) == 9.0F &&
             loaded.playAreaWidthForKeyMode(7) == 10.0F,
         "followed width comes from original mode while independent mode retains its width");
  loaded.setPlayAreaWidthForKeyMode(-5, 11.0F);
  expect(loaded.playAreaWidthForKeyMode(-5) == 11.0F &&
             loaded.playAreaWidthForKeyMode(5) == 11.0F,
         "followed scratchless width controls update the visible source mode");
  loaded.presentation().skin.follow7K1S = true;
  loaded.setPlayAreaWidthForKeyMode(-7, 12.0F);
  expect(loaded.playAreaWidthForKeyMode(-7) == 12.0F &&
             loaded.playAreaWidthForKeyMode(7) == 12.0F,
         "7K follow writes use the same effective mode as reads");
  loaded.presentation().skin.follow7K1S = false;
  expect(loaded.playAreaWidthForKeyMode(-7) == 7.0F,
         "follow writes preserve the dormant independent 7K width");
  loaded.presentation().skin.follow5K1S = false;
  expect(loaded.playAreaWidthForKeyMode(-5) == 6.0F,
         "leaving Follow restores the child width without overwriting its parent");
}

void testBuiltInNoteAppearancePersists() {
  TempDirectory temporary;
  const auto path = temporary.path() / "notes.json";
  AppSettings defaults;
  std::string error;
  expect(AppSettingsStore::Save(path, defaults, error), "save note defaults");
  auto document = nlohmann::json::parse(readFile(path));
  auto &notes = document["presentations"]["landscape"]["builtInNotes"];
  notes = {{"7", {{"0", {{"normal", {{"color", "12ABEF"}, {"thickness", 150}}}}}}}};
  notes["48"]["47"]["normal"] = {{"color", "AB1234"}, {"thickness", 175}};
  notes["7"]["0"]["long_body_off"] = {{"color", "123456"}};
  notes["7"]["0"]["long_body_on"] = {{"color", "123456"}, {"thickness", 100}};
  writeFile(path, document.dump());
  const auto loaded = AppSettingsStore::Load(path);
  expect(loaded.settings.builtInNotesForKeyMode(7).at(0).at(built_in_notes::Type::LongBodyOff).thickness == 80 &&
             loaded.settings.builtInNotesForKeyMode(7).at(0).at(built_in_notes::Type::LongBodyOn).thickness == 100,
         "missing body widths use 80 percent while explicit saved widths remain unchanged");
  notes["7"]["0"]["long_body_off"]["thickness"] = 80;
  expect(AppSettingsStore::Save(path, loaded.settings, error), "save note overrides");
  const auto saved = nlohmann::json::parse(readFile(path));
  expect(saved["presentations"]["landscape"].contains("builtInNotes") &&
             saved["presentations"]["landscape"]["builtInNotes"] == notes,
         "lane and type note appearance survives load and save");
}

void testBuiltInNoteGeometryAndIsolation() {
  using namespace built_in_notes;
  AppSettings settings;
  const auto gray = defaultStyle(Palette::Gray, Type::Normal);
  const auto blue = defaultStyle(Palette::Blue, Type::Normal);
  expect(gray.color == 0xCCCCCC && blue.color == 0x3399CC,
         "normal defaults match raw sprite RGB pixels");
  expect(height(128, Type::Normal, gray) == 20 &&
             height(128, Type::Mine, gray) == 20 &&
             height(128, Type::LongHead, gray) == 20 &&
             height(128, Type::LongTail, gray) == 20 &&
             height(128, Type::HellHead, gray) == 20 &&
             height(128, Type::HellTail, gray) == 20,
         "normal notes, mines, and all long-note endpoints share the same default height");
  expect(height(128, Type::Normal, {0, 500}) == 100 &&
             height(128, Type::LongHead, {0, 500}) == 100 &&
             height(128, Type::HellTail, {0, 500}) == 100,
         "note heights support 500 percent without changing their default size");
  auto &notes = settings.presentation().builtInNotes;
  notes[7][0][Type::Normal] = {0x123456, 150};
  notes[7][0][Type::LongHead] = {0xABCDEF, 75};
  notes[7][1][Type::Normal] = {0xABC123, 200};
  const auto &mode = settings.builtInNotesForKeyMode(7);
  expect(height(128, Type::Normal, resolve(mode, 0, Type::Normal, Palette::Gray)) == 30,
         "custom thickness scales the visible height exactly once");
  expect(resolve(mode, 0, Type::LongHead, Palette::Gray).color == 0xABCDEF &&
             resolve(mode, 1, Type::Normal, Palette::Blue).color == 0xABC123 &&
             resolve(mode, 2, Type::Normal, Palette::Gray) == gray,
         "customization is isolated by lane and note type");
  expect(settings.builtInNotesForKeyMode(5).empty(), "note settings do not leak across modes");
  settings.presentation().skin.follow7K1S = true;
  expect(settings.builtInNotesForKeyMode(-7) == mode, "scratchless follow resolves parent notes");
  settings.presentation().skin.follow7K1S = false;
  expect(settings.builtInNotesForKeyMode(-7).empty(), "independent scratchless notes stay independent");
  expect(settings.presentation(AppSettings::PresentationOrientation::Portrait).builtInNotes.empty(),
         "portrait notes are independent from landscape");
  for (const auto palette : {Palette::Gray, Palette::Blue, Palette::Scratch}) {
    for (const auto type : {Type::LongBodyOff, Type::LongBodyOn, Type::HellBodyOff,
                            Type::HellBodyOn, Type::HellDamage}) {
      const auto body = defaultStyle(palette, type);
      expect(body.thickness == 80 && std::abs(bodyWidth(100, body) - 80.0F) < 0.001F,
             "all LN/CN/HCN body states default to 80 percent lane width");
      ModeStyles custom;
      const std::array<LaneTarget, 1> target{{{0, palette}}};
      editSelected(custom, target, type, EditKind::Color, 0x123456);
      expect(custom[0][type] == Style{0x123456, 80},
             "color-only body edits retain the default 80 percent width");
      editSelected(custom, target, type, EditKind::Thickness, 60);
      expect(resolve(custom, 0, type, palette).thickness == 60,
             "explicit custom body widths override the new default");
      editSelected(custom, target, type, EditKind::ResetThickness);
      expect(custom[0][type] == Style{0x123456, 80},
             "body width reset restores 80 percent without changing custom color");
    }
  }
  expect(bodyWidth(128, {0, 50}) == 64 && bodyWidth(128, {0, 300}) == 128,
         "body width is adjustable without crossing lane boundaries");
  expect(parseColor("#12abEF") == 0x12ABEF && !parseColor("12ZZ34") &&
             !parseColor("#123") && !parseColor("1234567"),
         "custom colors accept six hex digits and reject malformed input");
  notes[7][0][Type::Normal].thickness = -10;
  notes[7][0][Type::LongHead].thickness = 999;
  notes[7][0][Type::LongBodyOn] = {0xFFFFFFFF, 999};
  notes[9][8][Type::Normal] = {0x112233, 150};
  notes[24][23][Type::Normal] = {0x445566, 175};
  notes[48][47][Type::Normal] = {0x778899, 200};
  notes[999][99][Type::Normal] = {};
  notes[7][-1][Type::Normal] = {};
  settings.sanitize();
  expect(notes.contains(9) && notes.contains(24) && notes.contains(48) &&
             notes.at(48).contains(47),
         "every exposed gameplay mode and its last lane remains customizable");
  expect(notes[7][0][Type::Normal].thickness == 25 &&
             notes[7][0][Type::LongHead].thickness == 500 &&
             notes[7][0][Type::LongBodyOn] == Style{0xFFFFFF, 100} &&
             !notes.contains(999) && !notes[7].contains(-1),
         "invalid style dimensions and identities are bounded");
}

void testBuiltInNoteBulkEditing() {
  using namespace built_in_notes;
  AppSettings settings;
  auto &mode = settings.presentation().builtInNotes[7];
  mode[0][Type::Normal] = {0x123456, 150};
  mode[1][Type::Normal] = {0x654321, 200};
  mode[2][Type::Normal] = {0xABCDEF, 75};
  mode[0][Type::LongHead] = {0x112233, 125};
  const std::array<LaneTarget, 3> selected{{
      {0, Palette::Gray}, {1, Palette::Blue}, {7, Palette::Scratch}}};
  expect(!commonStyle(mode, selected, Type::Normal).color &&
             !commonStyle(mode, selected, Type::Normal).thickness,
         "bulk editor reports mixed properties independently");
  editSelected(mode, selected, Type::Normal, EditKind::Color, 0xFF9524);
  expect(mode[0][Type::Normal] == Style{0xFF9524, 150} &&
             mode[1][Type::Normal] == Style{0xFF9524, 200} &&
             mode[7][Type::Normal] == Style{0xFF9524, 100},
         "bulk colors preserve each selected lane's own thickness");
  expect(commonStyle(mode, selected, Type::Normal).color == 0xFF9524 &&
             !commonStyle(mode, selected, Type::Normal).thickness,
         "shared color is displayed even when thickness is mixed");
  editSelected(mode, selected, Type::Normal, EditKind::AdjustThickness, 10);
  expect(mode[0][Type::Normal].thickness == 160 &&
             mode[1][Type::Normal].thickness == 210 &&
             mode[7][Type::Normal].thickness == 110,
         "bulk thickness steps adjust each selected lane relatively");
  editSelected(mode, selected, Type::Normal, EditKind::ResetColor);
  expect(mode[0][Type::Normal] == Style{0xCCCCCC, 160} &&
             mode[1][Type::Normal] == Style{0x3399CC, 210} &&
             mode[7][Type::Normal] == Style{0xDB3625, 110},
         "color reset restores lane-specific defaults without changing thickness");
  mode[1][Type::Normal].color = 0x123456;
  editSelected(mode, selected, Type::Normal, EditKind::ResetThickness);
  expect(mode[0][Type::Normal] == Style{0xCCCCCC, 100} &&
             mode[1][Type::Normal] == Style{0x123456, 100} &&
             mode[7][Type::Normal] == Style{0xDB3625, 100},
         "thickness reset preserves custom lane colors");
  editSelected(mode, selected, Type::Normal, EditKind::ResetColor);
  expect(!commonStyle(mode, selected, Type::Normal).color &&
             commonStyle(mode, selected, Type::Normal).thickness == 100,
         "shared thickness is displayed even when colors are mixed");
  editSelected(mode, selected, Type::Normal, EditKind::Thickness, 999);
  editSelected(mode, selected, Type::LongBodyOn, EditKind::Thickness, 999);
  expect(mode[1][Type::Normal] == Style{0x3399CC, 500} &&
             mode[1][Type::LongBodyOn] == Style{0x3399CC, 100},
         "bulk absolute thickness respects endpoint and body bounds");
  editSelected(mode, selected, Type::Normal, EditKind::Thickness, -10);
  expect(mode[1][Type::Normal] == Style{0x3399CC, 25},
         "bulk thickness respects the minimum");
  const auto beforeEmptyEdit = mode;
  editSelected(mode, {}, Type::Normal, EditKind::Color, 0);
  expect(mode == beforeEmptyEdit && !commonStyle(mode, {}, Type::Normal).color &&
             !commonStyle(mode, {}, Type::Normal).thickness,
         "an empty selection cannot change settings or display a shared value");
  expect(mode[2][Type::Normal] == Style{0xABCDEF, 75} &&
             mode[0][Type::LongHead] == Style{0x112233, 125},
         "bulk edits leave unselected lanes and note types untouched");
  TempDirectory temporary;
  const auto path = temporary.path() / "bulk-notes.json";
  std::string error;
  expect(AppSettingsStore::Save(path, settings, error), "save bulk note edits");
  expect(AppSettingsStore::Load(path).settings.builtInNotesForKeyMode(7) == mode,
         "bulk note edits survive save and reload");
}

void testBuiltInLaneAppearance() {
  using Style = built_in_lane::Style;
  AppSettings settings;
  expect(settings.builtInLaneForKeyMode(7) == Style{} &&
             built_in_lane::measureLineHeight({}) == 0.05F &&
             built_in_lane::backgroundAlpha({}) == 122,
         "lane appearance retains the existing measure line and background defaults");
  settings.presentation().builtInLanes[7] = {0x12ABEF, 500, 0};
  settings.presentation().builtInLanes[-7] = {0x654321, 75, 100};
  settings.presentation(AppSettings::PresentationOrientation::Portrait).builtInLanes[7] =
      {0x112233, 125, 25};
  expect(built_in_lane::measureLineHeight(settings.builtInLaneForKeyMode(7)) == 0.25F &&
             built_in_lane::backgroundAlpha(settings.builtInLaneForKeyMode(7)) == 0 &&
             built_in_lane::backgroundAlpha(settings.builtInLaneForKeyMode(-7)) == 255 &&
             settings.builtInLaneForKeyMode(5) == Style{},
         "lane appearance supports thick lines and transparent or opaque backgrounds by mode");
  settings.presentation().skin.follow7K1S = true;
  expect(settings.builtInLaneForKeyMode(-7) == settings.builtInLaneForKeyMode(7),
         "scratchless follow uses the parent lane appearance");
  settings.presentation().skin.follow7K1S = false;
  TempDirectory temporary;
  const auto path = temporary.path() / "lane-appearance.json";
  std::string error;
  expect(AppSettingsStore::Save(path, settings, error), "save lane appearance");
  const auto loaded = AppSettingsStore::Load(path).settings;
  expect(loaded.builtInLaneForKeyMode(7) == Style{0x12ABEF, 500, 0} &&
             loaded.builtInLaneForKeyMode(-7) == Style{0x654321, 75, 100} &&
             loaded.presentation(AppSettings::PresentationOrientation::Portrait).builtInLanes.at(7) ==
                 Style{0x112233, 125, 25},
         "measure line and lane opacity persist by mode and orientation");
  auto document = nlohmann::json::parse(readFile(path));
  auto &lanes = document["presentations"]["landscape"]["builtInLanes"];
  lanes["7"] = {{"measureLineColor", "bad"}, {"measureLineThicknessPercent", 900},
                 {"backgroundOpacityPercent", -10}};
  lanes["5"] = {{"measureLineColor", "123456"}, {"measureLineThicknessPercent", -1},
                 {"backgroundOpacityPercent", 150}};
  lanes["999"] = {{"backgroundOpacityPercent", 50}};
  writeFile(path, document.dump());
  const auto invalid = AppSettingsStore::Load(path);
  expect(invalid.settings.builtInLaneForKeyMode(7) == Style{0xFFFFFF, 500, 0} &&
             invalid.settings.builtInLaneForKeyMode(5) == Style{0x123456, 25, 100} &&
             !invalid.settings.presentation().builtInLanes.contains(999),
         "invalid lane colors fall back and thickness, opacity, and modes are bounded");
}

void testBuiltInJudgeLineAppearance() {
  using Style = built_in_judge_line::Style;
  AppSettings settings;
  expect(settings.builtInJudgeLineForKeyMode(7) == Style{0xFFFFFF, 100} &&
             built_in_judge_line::height(128, {}) == 20,
         "judge line retains its original white color and base height");
  settings.presentation().builtInJudgeLines[7] = {0x12ABEF, 500};
  settings.presentation().builtInJudgeLines[-7] = {0x654321, 75};
  settings.presentation(AppSettings::PresentationOrientation::Portrait).builtInJudgeLines[7] =
      {0x112233, 125};
  expect(built_in_judge_line::height(128, settings.builtInJudgeLineForKeyMode(7)) == 100 &&
             settings.builtInJudgeLineForKeyMode(5) == Style{},
         "judge-line height supports 500 percent and stays independent by mode");
  settings.presentation().skin.follow7K1S = true;
  expect(settings.builtInJudgeLineForKeyMode(-7) == Style{0x12ABEF, 500},
         "scratchless follow uses the parent judge line");
  settings.presentation().skin.follow7K1S = false;
  expect(settings.builtInJudgeLineForKeyMode(-7) == Style{0x654321, 75},
         "leaving follow restores the independent judge line");
  TempDirectory temporary;
  const auto path = temporary.path() / "judge-lines.json";
  std::string error;
  expect(AppSettingsStore::Save(path, settings, error), "save judge-line appearance");
  const auto loaded = AppSettingsStore::Load(path).settings;
  expect(loaded.builtInJudgeLineForKeyMode(7) == Style{0x12ABEF, 500} &&
             loaded.builtInJudgeLineForKeyMode(-7) == Style{0x654321, 75} &&
             loaded.presentation(AppSettings::PresentationOrientation::Portrait).builtInJudgeLines.at(7) ==
                 Style{0x112233, 125},
         "judge-line color and height persist by mode and orientation");
  auto document = nlohmann::json::parse(readFile(path));
  auto &lines = document["presentations"]["landscape"]["builtInJudgeLines"];
  lines["7"] = {{"color", "not-a-color"}, {"heightPercent", 999}};
  lines["5"] = {{"color", "123456"}, {"heightPercent", -20}};
  lines["999"] = {{"color", "123456"}, {"heightPercent", 100}};
  writeFile(path, document.dump());
  const auto invalid = AppSettingsStore::Load(path);
  expect(invalid.settings.builtInJudgeLineForKeyMode(7) == Style{0xFFFFFF, 500} &&
             invalid.settings.builtInJudgeLineForKeyMode(5) == Style{0x123456, 25} &&
             !invalid.settings.presentation().builtInJudgeLines.contains(999),
         "invalid judge-line colors fall back and heights and modes are bounded");
}

void testBuiltInScratchGradient() {
  using namespace built_in_notes;
  for (const auto type : {Type::Normal, Type::LongHead, Type::LongTail, Type::HellHead, Type::HellTail})
    expect(hasScratchGradient(type), "scratch notes and endpoints receive the gradient");
  for (const auto type : {Type::Mine, Type::Invisible, Type::LongBodyOff, Type::LongBodyOn,
                          Type::HellBodyOff, Type::HellBodyOn, Type::HellDamage})
    expect(!hasScratchGradient(type), "mines, outlines and bodies have no scratch decoration");
  const auto stops = scratchGradient(0x3399CC);
  std::uint32_t peakRed = 0;
  for (const auto &stop : stops) peakRed = std::max(peakRed, (stop.color >> 16) & 255U);
  expect(stops.front().position == 0 && stops.back().position == 1 &&
             peakRed >= 100 && peakRed <= 130 &&
             ((stops.front().color >> 16) & 255U) < 51 &&
             ((stops.back().color >> 16) & 255U) < 51,
         "scratch sheen keeps the chosen hue with a restrained highlight and gentle edge shading");
  expect(scratchGradient(0).at(3).color > 0x404040 &&
             scratchGradient(0xFFFFFF).front().color < 0xEEEEEE,
         "scratch gradients remain visible on black and white custom colors");
}

void testBuiltInAppearancePresetColors() {
  using namespace built_in_notes;
  const auto check = [](std::uint32_t defaultColor) {
    auto colors = colorPresets(defaultColor);
    expect(!colors.empty() && colors.front() == defaultColor,
           "appearance presets keep the current type's default first");
    std::sort(colors.begin(), colors.end());
    expect(std::adjacent_find(colors.begin(), colors.end()) == colors.end(),
           "appearance presets never repeat the default or a fixed swatch");
    expect(std::binary_search(colors.begin(), colors.end(), 0xFFFFFF) &&
               std::binary_search(colors.begin(), colors.end(), 0x3399CC) &&
               std::binary_search(colors.begin(), colors.end(), 0xCC0000),
           "deduplicating presets preserves the shared palette");
  };
  for (const auto palette : {Palette::Gray, Palette::Blue, Palette::Scratch})
    for (std::size_t i = 0; i < kTypeNames.size(); ++i)
      check(defaultStyle(palette, static_cast<Type>(i)).color);
  check(built_in_judge_line::Style{}.color);
}

void testScratchlessPolicyDefaultsPersist() {
  TempDirectory temp;
  const auto path = temp.path() / "scratchless-policy.json";
  std::string error;
  expect(AppSettingsStore::Save(path, AppSettings{}, error), "default policy saves");
  const auto json = nlohmann::json::parse(readFile(path));
  for (const auto &key : {"scratchless5K", "scratchless7K"}) {
    const auto policy = json.value(key, nlohmann::json::object());
    expect(policy.value("mode", -1) == 2,
           std::string(key) + " defaults to selected difficulty tables");
    const std::string url = std::string(key) == "scratchless5K"
        ? "https://asumatoki.kr/table/aery/header.json"
        : "https://asumatoki.kr/table/aery7/header.json";
    expect(policy.value("tableUrls", std::vector<std::string>{}) ==
               std::vector<std::string>{url},
           std::string(key) + " defaults only to its matching Aery table");
  }
}

void testScratchlessPolicyRoundTripAndSelection() {
  TempDirectory temp;
  const auto path = temp.path() / "scratchless-policy.json";
  const AppSettings defaults;
  const std::vector<std::string> otherTable{"https://example.com/other.json"};
  std::string error;
  for (int keyMode : {5, 7}) {
    AppSettings settings;
    const int otherMode = keyMode == 5 ? 7 : 5;
    const auto otherDefault = settings.scratchlessForKeyMode(otherMode);
    auto &policy = settings.scratchlessForKeyMode(keyMode);
    expect(gameplay::scratchlessAllowed(settings, keyMode, policy.tableUrls),
           "matching Aery table enables its key mode by default");
    expect(!gameplay::scratchlessAllowed(settings, keyMode, otherDefault.tableUrls),
           "other Aery table is not selected by default");
    expect(!gameplay::scratchlessAllowed(settings, keyMode, {}) &&
               !gameplay::scratchlessAllowed(settings, keyMode, otherTable),
           "unmatched candidates are excluded");
    policy.tableUrls.push_back(otherTable.front());
    policy.tableUrls.push_back(otherDefault.tableUrls.front());
    expect(gameplay::scratchlessAllowed(settings, keyMode, otherTable) &&
               gameplay::scratchlessAllowed(settings, keyMode, otherDefault.tableUrls),
           "each key mode permits multiple independently selected tables");
    for (const auto mode : {AppSettings::ScratchlessMode::Disabled,
                            AppSettings::ScratchlessMode::Enabled,
                            AppSettings::ScratchlessMode::SelectedTables}) {
      policy.mode = mode;
      expect(AppSettingsStore::Save(path, settings, error), "per-mode policy saves");
      const auto loaded = AppSettingsStore::Load(path).settings;
      expect(loaded.scratchlessForKeyMode(keyMode) == policy &&
                 loaded.scratchlessForKeyMode(-keyMode) == policy &&
                 loaded.scratchlessForKeyMode(otherMode) == otherDefault,
             "mode and multiple tables persist without changing the other key mode");
      expect(gameplay::scratchlessAllowed(loaded, keyMode, policy.tableUrls) ==
                 (mode != AppSettings::ScratchlessMode::Disabled),
             "disabled overrides matching tables only for this key mode");
      expect(gameplay::scratchlessAllowed(loaded, keyMode, {}) ==
                 (mode == AppSettings::ScratchlessMode::Enabled),
             "enabled permits charts without membership only for this key mode");
    }
    policy.tableUrls.clear();
    expect(AppSettingsStore::Save(path, settings, error), "empty selection saves");
    const auto empty = AppSettingsStore::Load(path).settings;
    expect(empty.scratchlessForKeyMode(keyMode).tableUrls.empty() &&
               empty.scratchlessForKeyMode(otherMode) == otherDefault,
           "deselecting every table preserves the other mode and does not restore Aery");
  }
  writeFile(path, R"({"schemaVersion":8,"scratchless5K":{"mode":99},"scratchless7K":{"mode":0}})");
  const auto invalid = AppSettingsStore::Load(path).settings;
  expect(invalid.scratchless5K == defaults.scratchless5K &&
             invalid.scratchless7K.mode == AppSettings::ScratchlessMode::Disabled,
         "invalid mode sanitization is independent");
  writeFile(path, R"({"schemaVersion":8})");
  const auto legacy = AppSettingsStore::Load(path).settings;
  expect(legacy.scratchless5K == defaults.scratchless5K &&
             legacy.scratchless7K == defaults.scratchless7K,
         "existing profiles receive mode-specific Aery defaults");
}

void testScratchlessSelectionLimits() {
  TempDirectory temp;
  const auto path = temp.path() / "tables.json";
  AppSettings settings;
  for (int keyMode : {-5, -7}) {
    auto &urls = settings.scratchlessForKeyMode(keyMode).tableUrls;
    const auto defaultTable = urls.front();
    expect(!scratchless_tables::canAppend(urls, defaultTable),
           "the default counts once toward the per-mode limit");
    for (int i = 0; i < 254; ++i) {
      expect(scratchless_tables::toggle(urls, "table" + std::to_string(i)),
             "selections below the limit are accepted");
    }
    expect(urls.size() == 255 && !scratchless_tables::toggle(urls, std::string(4097, 'x')) &&
               scratchless_tables::toggle(urls, std::string(4096, 'x')),
           "the byte limit applies before adding a table");
    const auto full = urls;
    expect(full.size() == 256 && !scratchless_tables::toggle(urls, "257") && urls == full,
           "a rejected addition cannot change the selection or reorder tables");
    expect(scratchless_tables::toggle(urls, defaultTable) &&
               scratchless_tables::toggle(urls, defaultTable) && urls.back() == defaultTable,
           "a full selection still allows removal and reselection");
  }
  std::string error;
  expect(AppSettingsStore::Save(path, settings, error), error);
  const auto saved = AppSettingsStore::Load(path).settings;
  expect(saved.scratchless5K == settings.scratchless5K &&
             saved.scratchless7K == settings.scratchless7K,
         "every accepted table survives profile reload in its original order");
}

void testSharedScratchlessPolicyMigration() {
  TempDirectory temp;
  const auto path = temp.path() / "shared-scratchless.json";
  const AppSettings defaults;
  nlohmann::json shared = {
      {"schemaVersion", 8}, {"scratchlessMode", 2},
      {"scratchlessTableUrls", {defaults.scratchless5K.tableUrls.front(),
                                defaults.scratchless7K.tableUrls.front()}}};
  writeFile(path, shared.dump());
  const auto split = AppSettingsStore::Load(path).settings;
  expect(split.scratchless5K == defaults.scratchless5K &&
             split.scratchless7K == defaults.scratchless7K,
         "the former shared Aery defaults split into matching tables");
  for (const auto &urls : {std::vector<std::string>{},
                          std::vector<std::string>{"https://example.com/a.json",
                                                   "https://example.com/b.json"}}) {
    shared["scratchlessMode"] = 0;
    shared["scratchlessTableUrls"] = urls;
    writeFile(path, shared.dump());
    const auto migrated = AppSettingsStore::Load(path).settings;
    for (int keyMode : {5, 7}) {
      const auto &policy = migrated.scratchlessForKeyMode(keyMode);
      expect(policy.mode == AppSettings::ScratchlessMode::Disabled && policy.tableUrls == urls,
             "shared explicit mode and customized or empty selections are retained");
    }
    shared["scratchless7K"] = {{"mode", 1}, {"tableUrls", {"https://example.com/7.json"}}};
    writeFile(path, shared.dump());
    const auto overridden = AppSettingsStore::Load(path).settings;
    expect(overridden.scratchless5K == migrated.scratchless5K &&
               overridden.scratchless7K.mode == AppSettings::ScratchlessMode::Enabled &&
               overridden.scratchless7K.tableUrls == std::vector<std::string>{"https://example.com/7.json"},
           "per-mode settings override legacy shared values");
    shared.erase("scratchless7K");
  }
}

void testKeybombSettingsPersist() {
  TempDirectory temporary;
  const auto path = temporary.path() / "keybombs.json";
  std::string error;
  expect(AppSettingsStore::Save(path, AppSettings{}, error), "save keybomb defaults");
  auto document = nlohmann::json::parse(readFile(path));
  auto &modes = document["presentations"]["landscape"]["keybombs"];
  modes = nlohmann::json::object();
  for (const int mode : built_in_notes::kModes) {
    modes[std::to_string(mode)] = {
        {"PGREAT", {{"visible", false}, {"sizePercent", 100 + mode},
                     {"opacityPercent", 35}, {"color", "E83FA0"}}},
        {"POOR", {{"visible", true}, {"sizePercent", 999}, {"opacityPercent", -1}}},
        {"GREAT", {{"color", "not-a-color"}}}, {"GOOD", {{"color", 42}}}};
  }
  modes["999"] = modes["7"];
  document["presentations"]["portrait"]["keybombs"]["7"] = {
      {"PGREAT", {{"visible", true}, {"sizePercent", 250}, {"opacityPercent", 80}, {"color", "112233"}}}};
  writeFile(path, document.dump());
  const auto loaded = AppSettingsStore::Load(path);
  expect(AppSettingsStore::Save(path, loaded.settings, error), "save loaded keybombs");
  const auto saved = nlohmann::json::parse(readFile(path));
  const auto &savedModes = saved["presentations"]["landscape"]["keybombs"];
  for (const int mode : built_in_notes::kModes) {
    const auto id = std::to_string(mode);
    expect(savedModes.contains(id), "keybomb configuration survives restart for each mode");
    if (!savedModes.contains(id)) continue;
    const auto &bombs = savedModes[id];
    expect(bombs["PGREAT"] == modes[id]["PGREAT"],
           "visibility, size, opacity and color persist independently per mode and judgement");
    expect(!bombs["GREAT"].contains("color") && !bombs["GOOD"].contains("color"),
           "malformed keybomb colors retain their default palettes");
    expect(bombs["POOR"]["sizePercent"] == 300 && bombs["POOR"]["opacityPercent"] == 0,
           "keybomb size and opacity are bounded");
  }
  expect(!savedModes.contains("999"), "unsupported keybomb modes are discarded");
  const auto &portraitModes = saved["presentations"]["portrait"]["keybombs"];
  expect(portraitModes.contains("7") && portraitModes["7"]["PGREAT"] ==
             document["presentations"]["portrait"]["keybombs"]["7"]["PGREAT"],
         "landscape mode edits do not change portrait keybomb styles");
}

void testKeybombModeResolution() {
  AppSettings settings;
  expect(settings.keybombsForKeyMode(7) == keybomb::Settings{},
         "unconfigured modes use default keybomb settings");
  settings.presentation().keybombs[7][PGreat] = {false, 175, 35, 0xE83FA0};
  settings.presentation().keybombs[5][PGreat] = {true, 200, 60, 0x112233};
  settings.presentation().keybombs[-7][PGreat] = {true, 125, 80, 0x445566};
  settings.presentation().skin.follow7K1S = true;
  settings.presentation().skin.follow5K1S = true;
  expect(settings.keybombsForKeyMode(-7) == settings.keybombsForKeyMode(7) &&
             settings.keybombsForKeyMode(-5) == settings.keybombsForKeyMode(5),
         "scratchless keybombs follow the selected parent skin policy");
  settings.presentation().skin.follow7K1S = false;
  expect(settings.keybombsForKeyMode(-7)[PGreat] == keybomb::Style{true, 125, 80, 0x445566} &&
             settings.keybombsForKeyMode(7)[PGreat] == keybomb::Style{false, 175, 35, 0xE83FA0} &&
             settings.keybombsForKeyMode(14) == keybomb::Settings{},
         "independent scratchless styles and other modes do not overwrite each other");
}

void testAudioDeviceTimingProfiles() {
  TempDirectory temp;
  const auto path = temp.path() / "audio-profiles.json";
  writeFile(path, R"({"schemaVersion":8,"audioOffsetMs":123,"visualOffsetMs":-45,"inputKeysoundEnabled":false})");
  auto settings = AppSettingsStore::Load(path).settings;
  settings.selectAudioTimingProfile(true);
  expect(settings.audioOffsetMs == 123 && settings.visualOffsetMs == -45 &&
             !settings.inputKeysoundEnabled, "legacy values migrate to Bluetooth");
  settings.audioOffsetMs = 250;
  settings.visualOffsetMs = 12;
  settings.inputKeysoundEnabled = true;
  settings.selectAudioTimingProfile(false);
  expect(settings.audioOffsetMs == 123 && settings.visualOffsetMs == -45 &&
             !settings.inputKeysoundEnabled, "legacy non-Bluetooth values remain independent");
  settings.audioOffsetMs = 7;
  std::string error;
  expect(AppSettingsStore::Save(path, settings, error), "save independent audio profiles");
  settings = AppSettingsStore::Load(path).settings;
  expect(settings.audioOffsetMs == 7, "non-Bluetooth edits survive restart");
  settings.selectAudioTimingProfile(true);
  expect(settings.audioOffsetMs == 250 && settings.visualOffsetMs == 12 &&
             settings.inputKeysoundEnabled, "Bluetooth edits survive restart");
  settings.audioOffsetMs = 300;
  expect(AppSettingsStore::Save(path, settings, error), "save while Bluetooth is active");
  settings = AppSettingsStore::Load(path).settings;
  settings.selectAudioTimingProfile(true);
  expect(settings.audioOffsetMs == 300, "active Bluetooth edits are captured on save");
  settings.selectAudioTimingProfile(false);
  expect(settings.audioOffsetMs == 7, "saving Bluetooth does not overwrite other output");
  auto legacy = AppSettingsStore::LoadLegacyCfg(fixture("legacy-full.cfg")).settings;
  const int offset = legacy.audioOffsetMs;
  const int visual = legacy.visualOffsetMs;
  const bool keysound = legacy.inputKeysoundEnabled;
  legacy.selectAudioTimingProfile(true);
  expect(legacy.audioOffsetMs == offset && legacy.visualOffsetMs == visual &&
             legacy.inputKeysoundEnabled == keysound, "legacy cfg migrates both profiles");
}

void testAudioTimingProfileValidation() {
  TempDirectory temp;
  const auto path = temp.path() / "audio-profiles.json";
  writeFile(path, R"({"schemaVersion":8,"audioOffsetMs":17,"visualOffsetMs":-23,
    "inputKeysoundEnabled":false,"audioTimingProfiles":{
      "nonBluetooth":{"audioOffsetMs":-99999},
      "bluetooth":{"audioOffsetMs":99999,"visualOffsetMs":99999,"inputKeysoundEnabled":"bad"}}})");
  auto loaded = AppSettingsStore::Load(path);
  expect(!loaded.diagnostics.empty(), "malformed timing profile reports diagnostics");
  auto &settings = loaded.settings;
  expect(settings.audioOffsetMs == -1000 && settings.visualOffsetMs == -23 &&
             !settings.inputKeysoundEnabled, "partial profile inherits legacy values and clamps offsets");
  settings.audioOffsetMs = 8;
  expect(!settings.selectAudioTimingProfile(false) && settings.audioOffsetMs == 8,
         "same route preserves unsaved active edits");
  settings.selectAudioTimingProfile(true);
  expect(settings.audioOffsetMs == 1000 && settings.visualOffsetMs == 1000 &&
             !settings.inputKeysoundEnabled, "inactive Bluetooth profile is sanitized too");
  settings.selectAudioTimingProfile(false);
  expect(settings.audioOffsetMs == 8, "switching captures the current profile before restoring another");
  writeFile(path, R"({"schemaVersion":8,"audioOffsetMs":37,"inputKeysoundEnabled":false,
    "audioTimingProfiles":{"bluetooth":null}})");
  settings = AppSettingsStore::Load(path).settings;
  settings.selectAudioTimingProfile(true);
  expect(settings.audioOffsetMs == 37 && !settings.inputKeysoundEnabled,
         "malformed profile falls back to migrated legacy values");
}

void testAppearanceSections() {
  using namespace settings_edit;
  using Orientation = AppSettings::PresentationOrientation;
  AppSettings::PresentationSettings source(Orientation::Landscape);
  AppSettings::PresentationSettings destination(Orientation::Portrait);
  source.judgementCounterPosition = AppSettings::JudgementCounterPosition::Right;
  source.judgementIndicatorY = 0.2F;
  source.judgementTextY = 0.3F;
  source.builtInNotes[7][0][built_in_notes::Type::Normal].thickness = 200;
  destination.builtInNotes[5][0][built_in_notes::Type::Normal].thickness = 150;
  const auto untouched = destination;
  copyAppearanceSection(destination, source, AppearanceSection::SharedOverlays, 7, Orientation::Portrait);
  expect(destination.judgementIndicatorY == source.judgementIndicatorY &&
             destination.judgementCounterPosition == source.judgementCounterPosition,
         "overlay copy uses the source orientation values");
  expect(destination.judgementTextY == untouched.judgementTextY &&
             destination.builtInNotes == untouched.builtInNotes && destination.skin == untouched.skin,
         "overlay copy preserves built-in appearance and skin selection");
  copyAppearanceSection(destination, source, AppearanceSection::Notes, 7, Orientation::Portrait);
  expect(destination.builtInNotes.at(7) == source.builtInNotes.at(7) &&
             destination.builtInNotes.at(5) == untouched.builtInNotes.at(5),
         "note copy only replaces the requested mode");
  resetAppearanceSection(destination, AppearanceSection::Notes, 7, Orientation::Portrait);
  expect(!destination.builtInNotes.contains(7) && destination.builtInNotes.contains(5),
         "reset restores implicit defaults without erasing other modes");
  resetAppearanceSection(destination, AppearanceSection::SharedOverlays, 7, Orientation::Portrait);
  expect(destination.judgementCounterPosition == untouched.judgementCounterPosition,
         "reset uses portrait defaults");
  destination.judgementTimingY = 0.1F;
  resetAppearanceSection(destination, AppearanceSection::Hud, 7, Orientation::Portrait);
  expect(destination.judgementTimingY == untouched.judgementTimingY,
         "HUD reset uses portrait timing position");
  destination.setLaneCoverState({.laneCoverPercent = 35, .laneCoverEnabled = false});
  copyAppearanceSection(destination, source, AppearanceSection::LaneCovers, 7, Orientation::Portrait);
  expect(destination.laneCoverState() == source.laneCoverState() &&
             source.judgementIndicatorY == 0.2F,
         "cover copy preserves its source");
  source.laneAngleDegrees = -90;
  copyAppearanceSection(destination, source, AppearanceSection::Lane, 7, Orientation::Portrait);
  expect(destination.laneAngleDegrees >= player_settings::presentationGeometryPolicy(Orientation::Portrait).angle.minimum,
         "geometry copy clamps to destination orientation limits");
}

void testSettingsSearch() {
  using namespace settings_search;
  const auto resolve = [](std::string_view id) { return i18n::tr(id.data()); };
  const auto previousLanguage = i18n::language();
  for (const auto language : {i18n::Language::English, i18n::Language::Korean, i18n::Language::Japanese,
                              i18n::Language::SimplifiedChinese, i18n::Language::TraditionalChinese}) {
    i18n::setLanguage(language);
    const auto sfx = search("SFX", resolve);
    expect(sfx.size() == 2 && sfx[0].title == "settings.audio.volume.gameplay_sfx.label" &&
               sfx[1].title == "settings.audio.volume.menu_sfx.label",
           "SFX finds both volume controls in every locale");
    for (const auto key : {"settings.audio.volume.gameplay_sfx.label", "settings.audio.volume.menu_sfx.label",
                           "settings.audio.count_in.label"}) {
      const auto query = std::string(i18n::tr("settings.navigation.audio.label")) + " " + i18n::tr(key);
      const auto matches = search(query, resolve);
      expect(std::ranges::any_of(matches, [key](const Result &entry) {
        return entry.destination == Destination::Audio && entry.title == key;
      }), "a localized Audio breadcrumb reaches the named control");
    }
    const auto countIn = search("Count-in", resolve);
    expect(countIn.size() == 1 && countIn[0].title == "settings.audio.count_in.label",
           "the hyphenated Count-in alias resolves directly to the setting");
  }
  const auto sameResults = [&](const std::string &plain, const std::string &variant) {
    const auto original = variant;
    const auto expected = search(plain, resolve);
    const auto actual = search(variant, resolve);
    expect(!expected.empty() && variant == original &&
               std::ranges::equal(expected, actual, [](const Result &a, const Result &b) {
                 return a.destination == b.destination && a.title == b.title;
               }), "equivalent Unicode input keeps the same ordered settings and the original text");
  };
  i18n::setLanguage(i18n::Language::Japanese);
  sameResults("オーディオ カウントイン", "オーディオ　カウントイン");
  sameResults("オーディオ", "オーテ\u3099ィオ");
  sameResults("Audio", "Ａｕｄｉｏ");
  i18n::setLanguage(i18n::Language::Korean);
  sameResults("오디오", "오디오");
  expect(search("　\u00a0", resolve).empty(), "Unicode spaces alone produce no results");
  for (const auto query : {"채터링", "debounce"}) {
    const auto matches = search(query, resolve);
    expect(matches.size() == 1 && matches.front().destination == Destination::Input,
           "chattering prevention is searchable under Input");
  }
  const auto timing = search("  +/- MS  ", resolve);
  expect(!timing.empty() && timing.front().destination == Destination::Skin,
         "search accepts aliases and routes custom timing to selected skin");
  expect(!search("FAST/SLOW", resolve).empty() && !search("+-ms", resolve).empty(),
         "search matches the displayed timing labels exactly");
  const auto localized = search("공유", resolve);
  expect(!localized.empty() && localized.front().destination == Destination::Overlays,
         "search uses localized section titles");
  expect(search("not-a-setting-xyz", resolve).empty(), "unknown search has no matches");
  expect(search("   ", resolve).empty(), "empty query does not cover the settings page");
  i18n::setLanguage(previousLanguage);
}

int main() {
  testAppearanceSections();
  testSettingsSearch();
  testAudioDeviceTimingProfiles();
  testAudioTimingProfileValidation();
  testConfirmedAudioDevicePreservesLegacyOrdinal();
  testMonoAudioRoundTrip();
  testSfxVolumeRoundTrip();
  testKeybombSettingsPersist();
  testKeybombModeResolution();
  testScratchlessPolicyDefaultsPersist();
  testScratchlessPolicyRoundTripAndSelection();
  testScratchlessSelectionLimits();
  testSharedScratchlessPolicyMigration();
  testBuiltInAppearancePresetColors();
  testBuiltInLaneAppearance();
  testBuiltInJudgeLineAppearance();
  testBuiltInScratchGradient();
  testBuiltInNoteBulkEditing();
  testBuiltInNoteAppearancePersists();
  testBuiltInNoteGeometryAndIsolation();
  testJudgementLabelVisibilityRoundTrip();
  testScratchlessBuiltInPreferencesRoundTrip();
  testFeedbackDefaultsAndScaleMigration();
  testSeparatedComboSettingsRoundTrip();
  testOrientationPresentationMigrationAndIndependentRoundTrip();
  testPresentationValidationAndRuntimeSelection();
  testLegacyFixtureLoadsEverySetting();
  testLegacyInvalidNumbersPreserveLastValidSetting();
  testJsonRoundTripIncludesAudioAndVideo();
  testGameplaySkinPlayerConfigSelectorsRoundTrip();
  testGameplaySkinPlayerConfigSelectorsUseBeatorajaBounds();
  testPlayerConfigurationSkinStringsRoundTrip();
  testSkinSelectSoundSetPathRoundTrips();
  testMusicSelectInputConfigurationUsesBeatorajaDefaultsAndBounds();
  testMusicSelectOptionConfigurationUsesBeatorajaDefaultsAndBounds();
  testMissingBgaExpandSelectorMigratesFromDisplayMode();
  testConfiguredTargetListSkinStringsRoundTrip();
  testPlayerConfigurationSkinStringsAreBounded();
  testCompatibleSkinModesPersistIndependentConfigurations();
  testSkinTargetSelectionsSurviveRestart();
  testBpmGuideAssistOptionPersists();
  testSchemaThreeMigrationDisablesCompatibility();
  testLegacy7KeySelectionMigratesToTraitSelection();
  testSkinSettingsRejectUntrustedIdentityAndSanitizeBounds();
  testSkinPlayAreaBottomPaddingDefaultsAndBounds();
  testSkinSettingsDeterministicallyEnforceFixedLimits();
  testHostileSkinJsonIsBoundedDuringDecode();
  testSkinEntryCollisionKeysDeduplicateDeterministically();
  testDecodeBoundsDerivedUniqueIdentitiesBeforeAllocatingValues();
  testChartPreviewSettings();
  testAntiAliasingPersistenceAndMigration();
  testMetalDisplayLinkDefaultPersistence();
  testChatteringPreventionSettings();
  testPrepMetronomeDurationPersistence();
  testQuickRetryRoundTrip();
  testPacemakerDisplayModeRoundTrip();
  testIpadGestureReminderRoundTrip();
  testScreenOrientationRoundTripAndDefaults();
  testReplayPreferencesSurviveSettingsRoundTrip();
  testFindBmsArchivePreferenceDefaultsAndRoundTrips();
  testJudgementIndicatorColorization();
  testJudgementIndicatorDimensions();
  testJudgementIndicatorRangeDefaultsAndSanitization();
  testLaneAngleAcceptsZeroAndPreservesItAcrossRestart();
  testBeatorajaStartSelectDurationRange();
  testVisibleTimeDurationKeepsBeatorajaMillisecondsCanonical();
  testGameplayRulesetDefaultsMigrationAndValidation();
  testIrDefaultsMigrationAndOriginSanitization();
  testPlaybackSelectionSanitizationAndLegacyDefaults();
  testNumericSelectionRecovery();
  testBackgroundSelectorPersistence();
  testAllPresentationWidths();
  testVersionFixturesAndNoRewrite();
  testMigrationRunsExactlyOnce();
  testOversizedVersionsAndSettingsFailClosed();
  testLegacyIoFailuresAreInvalid();
  testInvalidValuesAreSanitizedWithDiagnostics();
  testAtomicWritesPreserveRacingStagingEntries();
  testNonRegularSettingsFiles();
  testAtomicFailureRestoresDestinationAndExistingBackup();
  testAtomicSuccessRotatesOneBackupGeneration();
  testAtomicFirstSaveCreatesNestedParents();
  testAtomicUnicodeBackupLifecycle();
  testAtomicUnicodeWriteWithoutBackup();
  testAtomicUnicodeCleanupFailureReportsPath();
  testAtomicFirstSaveCreatesRelativeNestedParents();
  if (failures != 0) {
    std::cerr << failures << " app settings store assertion(s) failed\n";
    return 1;
  }
  std::cout << "app settings store tests passed\n";
  return 0;
}
