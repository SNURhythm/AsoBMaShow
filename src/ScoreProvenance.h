#pragma once

#include "AssistOptionUtils.h"
#include "audio/PlaybackRate.h"
#include "bms_parser.hpp"
#include "scene/play/Judge.h"
#include "scene/play/GameplayJudgeRules.h"
#include "scene/play/GameplayRuleset.h"
#include "scene/play/RhythmState.h"

#include <cstdint>
#include <array>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

enum class ScoreEligibility : int {
  Verified = 0,
  Modified = 1,
  LegacyUnverified = 2,
};

enum class JudgeRankSource : int {
  Chart = 0,
  CourseConstraint = 1,
  Override = 2,
  Unknown = 3,
};

enum class InputDeviceCategory : int {
  Keyboard = 0,
  GameController = 1,
  Joystick = 2,
  Touch = 3,
  Midi = 4,
  Unknown = 5,
  Gyroscope = 6,
};

struct JudgeWindowProvenance {
  gameplay::JudgeWindowContext context =
      gameplay::JudgeWindowContext::Normal;
  Judgement judgement = None;
  std::int64_t earlyMicros = 0;
  std::int64_t lateMicros = 0;

  bool operator==(const JudgeWindowProvenance &) const = default;
};

struct PlayerOptionProvenance {
  std::string option = "NORMAL";
  std::optional<std::int64_t> seed;

  bool operator==(const PlayerOptionProvenance &) const = default;
};

struct ScoreStageProvenance {
  static constexpr std::int64_t kMaximumPlayDurationSeconds =
      std::numeric_limits<std::int32_t>::max();
  std::string chartMd5;
  std::string chartSha256;
  int longNoteMode = 0;
  std::optional<std::uint64_t> chartRandomSeed;
  std::optional<std::string> chartRandomPrng;
  std::vector<int> chartRandomValues;
  JudgeRankSource judgeRankSource = JudgeRankSource::Unknown;
  std::optional<int> sourceJudgeRank;
  std::optional<int> effectiveJudgeRankPercent;
  int totalNotes = 0;
  // PlayDataAccessor.writeScoreData() adds the last playable note's whole
  // second timestamp to PlayerData.playtime for each persisted local play.
  std::int64_t playDurationSeconds = 0;
  std::optional<double> authoredGaugeTotal;
  double effectiveGaugeTotal = 0.0;
  gameplay::CandidateSelectionMode candidateSelection =
      gameplay::CandidateSelectionMode::Lowest;
  std::vector<JudgeWindowProvenance> effectiveJudgeWindows;

  // Unmarked plays used the original first-line and pulse-zero BPM rules.
  bool revisedBmsHeaders = false;

  bool operator==(const ScoreStageProvenance &) const = default;
};

struct ScoreProvenance {
  static constexpr int kDoublePlayFlipSchemaVersion = 5;
  static constexpr int kPlayDurationSchemaVersion = 6;
  static constexpr int kBmsHeaderSchemaVersion = 7;
  static constexpr int kSchemaVersion = kBmsHeaderSchemaVersion;

  int schemaVersion = kSchemaVersion;
  // Kept only while reading an existing result. Schema upgrades normalize the
  // public provenance shape, but its saved fingerprint must retain the wire
  // schema that originally determined which facts were canonical.
  int fingerprintSchemaVersion = 0;
  RulesetDescriptor ruleset;
  std::vector<ScoreStageProvenance> stages;
  GaugeType gaugeType = GaugeType::Normal;
  GaugeProfile gaugeProfile = GaugeProfile::Standard;
  GaugeAutoShiftMode gaugeAutoShift = GaugeAutoShiftMode::None;
  GaugeType gaugeAutoShiftLowerBound = GaugeType::AssistedEasy;
  PlayerOptionProvenance player1;
  PlayerOptionProvenance player2;
  bool doublePlayFlip = false;
  std::string assistOption = assist_options::kOff;
  std::vector<InputDeviceCategory> inputDevices;
  bool autoPlay = false;
  bool practice = false;
  bool clubMode = false;
  audio::PlaybackRate playback;
  int judgeWindowScalePercent = 100;
  std::optional<int> startingGaugePercent;
  ScoreEligibility eligibility = ScoreEligibility::LegacyUnverified;

  bool operator==(const ScoreProvenance &other) const {
    return std::tie(schemaVersion, ruleset, stages, gaugeType, gaugeProfile,
                    gaugeAutoShift, gaugeAutoShiftLowerBound, player1, player2,
                    doublePlayFlip, assistOption, inputDevices, autoPlay,
                    practice, clubMode, playback, judgeWindowScalePercent,
                    startingGaugePercent, eligibility) ==
           std::tie(other.schemaVersion, other.ruleset, other.stages,
                    other.gaugeType, other.gaugeProfile,
                    other.gaugeAutoShift, other.gaugeAutoShiftLowerBound,
                    other.player1, other.player2, other.doublePlayFlip,
                    other.assistOption, other.inputDevices, other.autoPlay,
                    other.practice, other.clubMode, other.playback,
                    other.judgeWindowScalePercent,
                    other.startingGaugePercent, other.eligibility);
  }

  // Use the same wire shape for durable JSON and canonical result fingerprints.
  [[nodiscard]] int wireSchemaVersion() const noexcept;
  static ScoreProvenance Legacy();
};

namespace score_provenance {

struct SavedChartRandomParseSetup {
  std::optional<unsigned int> randomSeed;
  std::optional<std::string> randomPrng;
  std::optional<std::vector<int>> randomValues;
};

[[nodiscard]] bool stageMatchesChart(const ScoreStageProvenance &stage,
                                     const bms_parser::ChartMeta &chartMeta);

[[nodiscard]] const ScoreStageProvenance *
uniqueStageForChart(const ScoreProvenance &provenance,
                    const bms_parser::ChartMeta &chartMeta);

[[nodiscard]] std::optional<SavedChartRandomParseSetup>
savedChartRandomParseSetup(const ScoreProvenance &provenance,
                           const bms_parser::ChartMeta &chartMeta,
                           std::string &diagnostic) noexcept;

} // namespace score_provenance

struct ScoreProvenanceBuildInput {
  bms_parser::ChartMeta chartMeta;
  int longNoteMode = 0;
  JudgeRankSource judgeRankSource = JudgeRankSource::Chart;
  std::optional<int> sourceJudgeRank;
  std::optional<int> effectiveJudgeRankPercent;
  std::map<Judgement, std::pair<long long, long long>> effectiveJudgeWindows;
  std::array<gameplay::JudgeWindowSet, 4> effectiveJudgeContexts{};
  int totalNotes = 0;
  std::optional<double> authoredGaugeTotal;
  double effectiveGaugeTotal = 0.0;
  gameplay::CandidateSelectionMode candidateSelection =
      gameplay::CandidateSelectionMode::Lowest;
  bool policyCanonical = true;
  GaugeType gaugeType = GaugeType::Normal;
  GaugeProfile gaugeProfile = GaugeProfile::Standard;
  GaugeAutoShiftMode gaugeAutoShift = GaugeAutoShiftMode::None;
  GaugeType gaugeAutoShiftLowerBound = GaugeType::AssistedEasy;
  PlayerOptionProvenance player1;
  PlayerOptionProvenance player2;
  bool doublePlayFlip = false;
  std::string assistOption = assist_options::kOff;
  std::vector<InputDeviceCategory> inputDevices;
  bool autoPlay = false;
  bool practice = false;
  bool clubMode = false;
  audio::PlaybackRate playback;
  int judgeWindowScalePercent = 100;
  std::optional<int> startingGaugePercent;
  RulesetDescriptor ruleset = RulesetDescriptor::Current();
};

[[nodiscard]] std::string
serializeScoreProvenance(const ScoreProvenance &provenance);

[[nodiscard]] std::optional<std::string>
serializeValidatedScoreProvenance(const ScoreProvenance &provenance,
                                  std::string &error);

[[nodiscard]] std::optional<ScoreProvenance>
deserializeScoreProvenance(std::string_view serialized, std::string &error);

[[nodiscard]] ScoreEligibility
scoreEligibilityForProvenance(const ScoreProvenance &provenance);

[[nodiscard]] ScoreProvenance
makeScoreProvenance(const ScoreProvenanceBuildInput &input);

[[nodiscard]] ScoreProvenance
mergeCourseProvenance(std::span<const ScoreProvenance> stages);
